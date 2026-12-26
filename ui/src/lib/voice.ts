// Web Speech API helpers for Vocal MOE Windows WebView2 (Edge Chromium) & browsers.
// Provides speech-to-text (SpeechRecognition / webkitSpeechRecognition) and text-to-speech
// (window.speechSynthesis), with graceful unavailable fallbacks.

export interface SpeechRecognitionResultLike {
  readonly isFinal: boolean;
  readonly 0: { readonly transcript: string };
}

export interface SpeechRecognitionEventLike {
  readonly resultIndex: number;
  readonly results: ArrayLike<SpeechRecognitionResultLike>;
}

export interface SpeechRecognitionLike {
  continuous: boolean;
  interimResults: boolean;
  lang: string;
  onresult: ((ev: SpeechRecognitionEventLike) => void) | null;
  onerror: ((ev: { error?: string }) => void) | null;
  onend: (() => void) | null;
  start(): void;
  stop(): void;
}

export interface SpeechRecognitionCtor {
  new (): SpeechRecognitionLike;
}

export interface VoiceHostWindow {
  SpeechRecognition?: SpeechRecognitionCtor;
  webkitSpeechRecognition?: SpeechRecognitionCtor;
  speechSynthesis?: SpeechSynthesis;
  SpeechSynthesisUtterance?: typeof SpeechSynthesisUtterance;
}

function defaultHost(): VoiceHostWindow | null {
  return typeof window !== 'undefined' ? (window as unknown as VoiceHostWindow) : null;
}

export function getSpeechRecognitionCtor(host: VoiceHostWindow | null = defaultHost()): SpeechRecognitionCtor | null {
  if (!host) return null;
  return host.SpeechRecognition ?? host.webkitSpeechRecognition ?? null;
}

export function isSttSupported(host: VoiceHostWindow | null = defaultHost()): boolean {
  return getSpeechRecognitionCtor(host) !== null;
}

export function isTtsSupported(host: VoiceHostWindow | null = defaultHost()): boolean {
  return Boolean(host?.speechSynthesis && typeof host.speechSynthesis.speak === 'function');
}

export interface VoiceOption {
  voiceURI: string;
  name: string;
  lang: string;
}

export function listSpeechVoices(host: VoiceHostWindow | null = defaultHost()): VoiceOption[] {
  if (!isTtsSupported(host) || !host?.speechSynthesis) return [];
  try {
    return host.speechSynthesis.getVoices().map((v) => ({
      voiceURI: v.voiceURI,
      name: v.name,
      lang: v.lang,
    }));
  } catch {
    return [];
  }
}

/** Strips Markdown syntax and citation tags so spoken replies sound clean and natural. */
export function stripMarkdownForSpeech(text: string): string {
  return text
    .replace(/```[\s\S]*?```/g, ' ')
    .replace(/`([^`]+)`/g, '$1')
    .replace(/!\[[^\]]*\]\([^)]*\)/g, ' ')
    .replace(/\[([^\]]+)\]\([^)]*\)/g, '$1')
    .replace(/\[\d+\]/g, '')
    .replace(/^#{1,6}\s+/gm, '')
    .replace(/^\s*[-*+]\s+/gm, '')
    .replace(/[*_~]+/g, '')
    // Stage directions such as {tilts head slightly} are shown in chat but not read aloud.
    .replace(/\{[^{}]*\}/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
}

export const VOICE_RATE_MIN = 0.5;
export const VOICE_RATE_MAX = 2.0;
export const VOICE_RATE_STEP = 0.1;

export function clampSpeechRate(rate: number): number {
  if (!Number.isFinite(rate)) return 1;
  const clamped = Math.min(VOICE_RATE_MAX, Math.max(VOICE_RATE_MIN, rate));
  return Math.round(clamped * 10) / 10;
}

export function formatSpeechRate(rate: number): string {
  return `${clampSpeechRate(rate).toFixed(1)}x`;
}

export interface SpeakOptions {
  voiceURI?: string;
  rate?: number;
  onStart?: () => void;
  onEnd?: () => void;
  onError?: () => void;
}

export function speakText(text: string, opts: SpeakOptions = {}, host: VoiceHostWindow | null = defaultHost()): boolean {
  if (!isTtsSupported(host) || !host?.speechSynthesis) return false;
  const cleaned = stripMarkdownForSpeech(text);
  if (!cleaned) return false;

  const UtteranceCtor = host.SpeechSynthesisUtterance ?? (typeof SpeechSynthesisUtterance !== 'undefined' ? SpeechSynthesisUtterance : null);
  if (!UtteranceCtor) return false;

  try {
    host.speechSynthesis.cancel();
    const u = new UtteranceCtor(cleaned);
    u.rate = clampSpeechRate(opts.rate ?? 1);
    if (opts.voiceURI) {
      const match = host.speechSynthesis.getVoices().find((v) => v.voiceURI === opts.voiceURI);
      if (match) u.voice = match;
    }
    u.onstart = () => opts.onStart?.();
    u.onend = () => opts.onEnd?.();
    u.onerror = () => opts.onError?.();
    host.speechSynthesis.speak(u);
    return true;
  } catch {
    opts.onError?.();
    return false;
  }
}

export function stopSpeaking(host: VoiceHostWindow | null = defaultHost()): void {
  if (!isTtsSupported(host) || !host?.speechSynthesis) return;
  try {
    host.speechSynthesis.cancel();
  } catch {
    // Ignore cancellation errors.
  }
}

export interface DictationCallbacks {
  onTranscript: (finalText: string, interimText: string) => void;
  onError?: (code: string) => void;
  onEnd?: () => void;
}

export interface DictationController {
  readonly supported: boolean;
  start(): boolean;
  stop(): void;
}

export function createDictationController(
  callbacks: DictationCallbacks,
  host: VoiceHostWindow | null = defaultHost(),
): DictationController {
  const Ctor = getSpeechRecognitionCtor(host);
  if (!Ctor) {
    return {
      supported: false,
      start: () => false,
      stop: () => {},
    };
  }
  let rec: SpeechRecognitionLike | null = null;
  return {
    supported: true,
    start(): boolean {
      try {
        rec = new Ctor();
        rec.continuous = true;
        rec.interimResults = true;
        rec.lang = typeof navigator !== 'undefined' && navigator.language ? navigator.language : 'en-US';
        rec.onresult = (ev) => {
          let finalText = '';
          let interimText = '';
          for (let i = ev.resultIndex; i < ev.results.length; i++) {
            const res = ev.results[i];
            const part = res[0]?.transcript ?? '';
            if (res.isFinal) finalText += part;
            else interimText += part;
          }
          callbacks.onTranscript(finalText, interimText);
        };
        rec.onerror = (ev) => {
          callbacks.onError?.(ev.error ?? 'unknown');
        };
        rec.onend = () => {
          rec = null;
          callbacks.onEnd?.();
        };
        rec.start();
        return true;
      } catch {
        rec = null;
        return false;
      }
    },
    stop(): void {
      if (rec) {
        try {
          rec.stop();
        } catch {
          // Ignore stop errors.
        }
        rec = null;
      }
    },
  };
}

// Windows speech (SAPI 5) through the desktop app (lib/desktop ttsVoices/ttsSpeak/ttsStop/ttsStatus),
// which lists the classic SAPI 5 voices, NeuVoice among them, that window.speechSynthesis does not.

/** What the app's ttsVoices answers. */
export interface NativeTtsVoices {
  available?: boolean;
  voices?: { voiceURI?: unknown; name?: unknown; lang?: unknown; isDefault?: unknown }[];
}

/** The app's SAPI 5 voices as dropdown options; [] when the app has no Windows speech. */
export function nativeTtsVoices(answer: unknown): { available: boolean; voices: VoiceOption[] } {
  const a = answer as NativeTtsVoices | null | undefined;
  if (!a || typeof a !== 'object' || a.available !== true || !Array.isArray(a.voices)) return { available: false, voices: [] };
  const voices: VoiceOption[] = [];
  for (const v of a.voices) {
    if (!v || typeof v.voiceURI !== 'string' || !v.voiceURI) continue;
    voices.push({
      voiceURI: v.voiceURI,
      name: typeof v.name === 'string' && v.name ? v.name : v.voiceURI,
      lang: typeof v.lang === 'string' && v.lang ? v.lang : 'en-US',
    });
  }
  return { available: true, voices };
}

/** The desktop bridge's Windows speech calls, when this page runs in an app that has them. */
export interface NativeTtsBridge {
  ttsVoices(): Promise<unknown>;
  ttsSpeak(text: string, voiceURI: string, rate: number): Promise<unknown>;
  ttsStop(): Promise<unknown>;
  ttsStatus(): Promise<unknown>;
}
