// Reactive Svelte 5 store for Vocal MOE Voice (Web Speech API STT + TTS).

import {
  clampSpeechRate,
  isSttSupported,
  isTtsSupported,
  listSpeechVoices,
  nativeTtsVoices,
  stripMarkdownForSpeech,
  speakText,
  stopSpeaking as cancelSpeech,
  type VoiceOption,
} from '../lib/voice';
import { desktop, desktopBridge, desktopHas } from '../lib/desktop';

const STORAGE_KEY = 'vocal_moe.voice';

interface SavedVoicePrefs {
  ttsEnabled?: boolean;
  voiceURI?: string;
  rate?: number;
}

export { VOICE_RATE_MIN, VOICE_RATE_MAX, VOICE_RATE_STEP, formatSpeechRate } from '../lib/voice';

export const VOICE_RATES = [
  0.5, 0.6, 0.7, 0.8, 0.9, 1.0, 1.1, 1.2, 1.3, 1.4, 1.5, 1.6, 1.7, 1.8, 1.9, 2.0,
] as const;

function loadPrefs(): SavedVoicePrefs {
  if (typeof localStorage === 'undefined') return {};
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    return raw ? (JSON.parse(raw) as SavedVoicePrefs) : {};
  } catch {
    return {};
  }
}

class VoiceStore {
  ttsEnabled = $state(false);
  voiceURI = $state('');
  rate = $state(1);
  speaking = $state(false);
  listening = $state(false);
  sttAvailable = $state(false);
  ttsAvailable = $state(false);
  voices = $state<VoiceOption[]>([]);

  constructor() {
    const saved = loadPrefs();
    this.ttsEnabled = Boolean(saved.ttsEnabled);
    this.voiceURI = typeof saved.voiceURI === 'string' ? saved.voiceURI : '';
    this.rate = clampSpeechRate(saved.rate ?? 1);

    if (typeof window !== 'undefined') {
      this.sttAvailable = isSttSupported();
      this.ttsAvailable = isTtsSupported();
      this.refreshVoices();
      if (this.ttsAvailable && 'speechSynthesis' in window) {
        window.speechSynthesis.addEventListener?.('voiceschanged', () => this.refreshVoices());
      }
      void this.useNativeTts();
    }
  }

  /** Windows speech (SAPI 5) through the desktop app, when the app has it; else window.speechSynthesis. */
  private native = false;
  private poll: ReturnType<typeof setInterval> | null = null;
  private utterance = 0;

  private async useNativeTts(): Promise<void> {
    const b = desktopBridge();
    if (!b || !desktopHas('ttsVoices')) return;
    const found = nativeTtsVoices(await desktop.ttsVoices());
    if (!found.available) return;
    this.native = true;
    this.ttsAvailable = true;
    this.voices = found.voices;
  }

  refreshVoices(): void {
    if (this.native) {
      void desktop.ttsVoices()
        .then((a) => {
          const found = nativeTtsVoices(a);
          if (found.available) this.voices = found.voices;
        });
      return;
    }
    this.voices = listSpeechVoices();
  }

  private stopPolling(): void {
    if (this.poll !== null) clearInterval(this.poll);
    this.poll = null;
  }

  /** Clears `speaking` once Windows speech has finished. */
  private watchNative(id: number): void {
    this.stopPolling();
    this.poll = setInterval(() => {
      void desktop.ttsStatus()
        .then((s) => {
          if (id !== this.utterance) return;
          if (!(s as { speaking?: boolean } | null)?.speaking) {
            this.stopPolling();
            this.speaking = false;
          }
        });
    }, 300);
  }

  private persist(): void {
    if (typeof localStorage === 'undefined') return;
    try {
      localStorage.setItem(
        STORAGE_KEY,
        JSON.stringify({
          ttsEnabled: this.ttsEnabled,
          voiceURI: this.voiceURI,
          rate: this.rate,
        }),
      );
    } catch {
      // Ignore storage quota errors.
    }
  }

  setTtsEnabled(on: boolean): void {
    this.ttsEnabled = on;
    if (!on) this.stopSpeaking();
    this.persist();
  }

  setVoiceURI(uri: string): void {
    this.voiceURI = uri;
    this.persist();
  }

  setRate(rate: number): void {
    this.rate = clampSpeechRate(rate);
    this.persist();
  }

  speak(text: string): boolean {
    if (!this.ttsAvailable || !this.ttsEnabled) return false;
    if (this.native) return this.speakNative(text);
    return speakText(text, {
      voiceURI: this.voiceURI || undefined,
      rate: this.rate,
      onStart: () => (this.speaking = true),
      onEnd: () => (this.speaking = false),
      onError: () => (this.speaking = false),
    });
  }

  private speakNative(text: string): boolean {
    const cleaned = stripMarkdownForSpeech(text);
    if (!cleaned) return false;
    const id = ++this.utterance;
    this.stopPolling();
    this.speaking = true;
    void desktop.ttsSpeak(cleaned, this.voiceURI, this.rate)
      .then((r) => {
        if (id !== this.utterance) return;
        if ((r as { ok?: boolean } | null)?.ok !== true) {
          this.speaking = false;
          return;
        }
        this.watchNative(id);
      });
    return true;
  }

  stopSpeaking(): void {
    if (this.native) {
      this.utterance++;
      this.stopPolling();
      void desktop.ttsStop();
      this.speaking = false;
      return;
    }
    cancelSpeech();
    this.speaking = false;
  }
}

export const voice = new VoiceStore();
