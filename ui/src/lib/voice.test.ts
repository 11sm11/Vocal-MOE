import { describe, expect, it, vi } from 'vitest';
import { classifyDocumentFile, formatAttachedDocumentsPrompt } from './documentFiles';
import {
  clampSpeechRate,
  formatSpeechRate,
  createDictationController,
  isSttSupported,
  isTtsSupported,
  speakText,
  stripMarkdownForSpeech,
  nativeTtsVoices,
  type SpeechRecognitionLike,
  type VoiceHostWindow,
} from './voice';

describe('voice helpers', () => {
  it('gracefully reports unavailable when Web Speech APIs are absent', () => {
    const emptyHost: VoiceHostWindow = {};
    expect(isSttSupported(emptyHost)).toBe(false);
    expect(isTtsSupported(emptyHost)).toBe(false);

    const ctrl = createDictationController({ onTranscript: () => {} }, emptyHost);
    expect(ctrl.supported).toBe(false);
    expect(ctrl.start()).toBe(false);
    expect(speakText('Hello', {}, emptyHost)).toBe(false);
  });

  it('handles dictation lifecycle with a mocked webkitSpeechRecognition', () => {
    let instance: SpeechRecognitionLike | null = null;
    class MockRec implements SpeechRecognitionLike {
      continuous = false;
      interimResults = false;
      lang = '';
      onresult: SpeechRecognitionLike['onresult'] = null;
      onerror: SpeechRecognitionLike['onerror'] = null;
      onend: SpeechRecognitionLike['onend'] = null;
      start = vi.fn();
      stop = vi.fn(() => this.onend?.());
      constructor() {
        instance = this;
      }
    }

    const onTranscript = vi.fn();
    const onEnd = vi.fn();
    const ctrl = createDictationController({ onTranscript, onEnd }, { webkitSpeechRecognition: MockRec });
    expect(ctrl.supported).toBe(true);
    expect(ctrl.start()).toBe(true);
    expect(instance).not.toBeNull();

    instance!.onresult?.({
      resultIndex: 0,
      results: {
        length: 2,
        0: { isFinal: true, 0: { transcript: 'hello ' } },
        1: { isFinal: false, 0: { transcript: 'world' } },
      },
    });
    expect(onTranscript).toHaveBeenCalledWith('hello ', 'world');

    ctrl.stop();
    expect(onEnd).toHaveBeenCalledTimes(1);
  });

  it('strips markdown and citations for speech and clamps speech rate', () => {
    const clean = stripMarkdownForSpeech('## Heading\nSee [docs](https://example.com) [1] and `code`!\n```js\nconst x = 1;\n```');
    expect(clean).toBe('Heading See docs and code!');
    expect(clampSpeechRate(0.1)).toBe(0.5);
    expect(clampSpeechRate(3.5)).toBe(2);
    expect(clampSpeechRate(Number.NaN)).toBe(1);
    expect(clampSpeechRate(1.1000000000000001)).toBe(1.1);
    expect(clampSpeechRate(1.24)).toBe(1.2);
    expect(clampSpeechRate(1.26)).toBe(1.3);
    expect(formatSpeechRate(1)).toBe('1.0x');
    expect(formatSpeechRate(1.1000000000000001)).toBe('1.1x');
    expect(formatSpeechRate(2.5)).toBe('2.0x');
  });

  it('drops {stage directions} from speech and leaves other text as before', () => {
    expect(stripMarkdownForSpeech('{tilts head slightly} Hello {smirks}')).toBe('Hello');
    expect(stripMarkdownForSpeech('{crinkles face with a smirk} That is a good one.')).toBe('That is a good one.');
    // Only the spoken copy is cleaned; the chat text itself is not changed by it.
    const chat = '{tilts head slightly} Hello {smirks}';
    stripMarkdownForSpeech(chat);
    expect(chat).toBe('{tilts head slightly} Hello {smirks}');
    // A reply that is only a stage direction has nothing to say.
    expect(stripMarkdownForSpeech('{nods}')).toBe('');
    // Code blocks and normal text behave as before.
    expect(stripMarkdownForSpeech('Plain text, as written.')).toBe('Plain text, as written.');
    expect(stripMarkdownForSpeech('Before\n```js\nif (a) { b(); }\n```\nAfter')).toBe('Before After');
    expect(stripMarkdownForSpeech('## Heading\nSee [docs](https://example.com) [1] and `code`!')).toBe('Heading See docs and code!');
  });
});

describe('documentFiles helpers', () => {
  it('classifies PDF and plain text and rejects .doc/.docx', () => {
    expect(classifyDocumentFile('a.pdf')).toBe('pdf');
    expect(classifyDocumentFile('notes.md')).toBe('text');
    expect(classifyDocumentFile('old.doc')).toBe('unsupported_doc');
    expect(classifyDocumentFile('new.docx')).toBe('unsupported_doc');
    expect(classifyDocumentFile('photo.png')).toBe('unsupported_type');
  });

  it('formats attached text documents into the outgoing prompt', () => {
    const out = formatAttachedDocumentsPrompt(
      [{ id: '1', name: 'memo.txt', kind: 'text', text: 'Quarterly summary' }],
      'Summarize this',
    );
    expect(out).toContain('[Attached file: memo.txt]');
    expect(out).toContain('Quarterly summary');
    expect(out).toContain('Summarize this');
  });
});

describe('Windows speech (SAPI 5) voices from the desktop app', () => {
  it('lists the SAPI 5 voices the app reports, NeuVoice among them', () => {
    const found = nativeTtsVoices({
      available: true,
      voices: [
        { voiceURI: 'HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens\\TTS_MS_EN-US_DAVID_11.0', name: 'Microsoft David Desktop', lang: 'en-US', isDefault: false },
        { voiceURI: 'HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices\\Tokens\\NeuVoice', name: 'NeuVoice', lang: 'en-US', isDefault: true },
      ],
    });
    expect(found.available).toBe(true);
    expect(found.voices.map((v) => v.name)).toEqual(['Microsoft David Desktop', 'NeuVoice']);
  });

  it('falls back to window.speechSynthesis when the app has no Windows speech', () => {
    expect(nativeTtsVoices(null)).toEqual({ available: false, voices: [] });
    expect(nativeTtsVoices({ available: false, voices: [] })).toEqual({ available: false, voices: [] });
    expect(nativeTtsVoices('nope')).toEqual({ available: false, voices: [] });
  });

  it('skips malformed entries and fills a missing name or language', () => {
    const found = nativeTtsVoices({ available: true, voices: [null, { name: 'x' }, { voiceURI: 'id-1' }] });
    expect(found.voices).toEqual([{ voiceURI: 'id-1', name: 'id-1', lang: 'en-US' }]);
  });
});
