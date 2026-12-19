import { describe, expect, it } from 'vitest';
import { loadBody, setVisionChoice, visionChoice, visionOptions, VISION_AUTO, VISION_NONE } from './visionChoice';

function mem() {
  const m = new Map<string, string>();
  return { getItem: (k: string) => m.get(k) ?? null, setItem: (k: string, v: string) => void m.set(k, v), removeItem: (k: string) => void m.delete(k) };
}

const files = [
  { path: 'C:/models/gemma.gguf', name: 'gemma.gguf', role: 'model' },
  { path: 'C:/models/mmproj-gemma-f16.gguf', name: 'mmproj-gemma-f16.gguf', role: 'projector' },
  { path: 'C:/models/mmproj-other.gguf', name: 'mmproj-other.gguf', role: 'projector' },
] as never[];

describe('vision file choice per model', () => {
  it('is Automatic by default and sends no mmproj', () => {
    const s = mem();
    expect(visionChoice('C:/models/gemma.gguf', s)).toBe(VISION_AUTO);
    expect(loadBody('C:/models/gemma.gguf', s)).toEqual({ model: 'C:/models/gemma.gguf' });
    expect(loadBody(undefined, s)).toEqual({});
  });
  it('sends the chosen projector with the load', () => {
    const s = mem();
    setVisionChoice('C:/models/gemma.gguf', 'C:/models/mmproj-gemma-f16.gguf', s);
    expect(loadBody('C:/models/gemma.gguf', s)).toEqual({ model: 'C:/models/gemma.gguf', mmproj: 'C:/models/mmproj-gemma-f16.gguf' });
    expect(loadBody('C:/models/other.gguf', s)).toEqual({ model: 'C:/models/other.gguf' });
  });
  it('sends none for text only', () => {
    const s = mem();
    setVisionChoice('C:/models/gemma.gguf', VISION_NONE, s);
    expect(loadBody('C:/models/gemma.gguf', s)).toEqual({ model: 'C:/models/gemma.gguf', mmproj: 'none' });
  });
  it('going back to Automatic forgets the choice', () => {
    const s = mem();
    setVisionChoice('C:/models/gemma.gguf', VISION_NONE, s);
    setVisionChoice('C:/models/gemma.gguf', VISION_AUTO, s);
    expect(visionChoice('C:/models/gemma.gguf', s)).toBe(VISION_AUTO);
  });
  it('lists Automatic, None and the projectors by name', () => {
    const s = mem();
    const o = visionOptions('C:/models/gemma.gguf', files, 0, s);
    expect(o.map((x) => x.value)).toEqual([VISION_AUTO, VISION_NONE, 'C:/models/mmproj-gemma-f16.gguf', 'C:/models/mmproj-other.gguf']);
    expect(o[2].label).toBe('mmproj-gemma-f16.gguf');
  });
  it('keeps a saved projector that is gone, named by its file', () => {
    const s = mem();
    setVisionChoice('C:/models/gemma.gguf', 'D:/gone/mmproj-missing.gguf', s);
    const o = visionOptions('C:/models/gemma.gguf', files, 0, s);
    expect(o[o.length - 1]).toEqual({ value: 'D:/gone/mmproj-missing.gguf', label: 'mmproj-missing.gguf' });
  });
});
