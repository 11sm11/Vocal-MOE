import { describe, expect, it } from 'vitest';
import { configuredLoras, formatLoras, loraName, loraUpdate, parseLoras } from './loras';

describe('multiple LoRA adapters', () => {
  const win = ['C:', 'adapters', 'first.gguf'].join(String.fromCharCode(92));

  it('reads an empty list and a single adapter', () => {
    expect(parseLoras('')).toEqual([]);
    expect(parseLoras('/models/a.gguf:0.5')).toEqual([{ path: '/models/a.gguf', scale: 0.5 }]);
  });

  it('reads Windows paths and defaults an omitted strength to 1', () => {
    expect(parseLoras(win + ':2,/models/b.gguf:-1,/models/c.gguf:0,' + win)).toEqual([
      { path: win, scale: 2 },
      { path: '/models/b.gguf', scale: -1 },
      { path: '/models/c.gguf', scale: 0 },
      { path: win, scale: 1 },
    ]);
    expect(loraName(win)).toBe('first.gguf');
  });

  it('round trips paths containing commas', () => {
    const list = [
      { path: '/models/a,b.gguf', scale: 1.5 },
      { path: win, scale: 0.25 },
    ];
    expect(parseLoras(formatLoras(list))).toEqual(list);
  });

  it('combines an existing single adapter with the list and moves it on edit', () => {
    const list = configuredLoras({ lora: '/models/old.gguf', 'lora-scale': 0.75, 'lora-scaled': '/models/new.gguf:2' });
    expect(list).toEqual([
      { path: '/models/old.gguf', scale: 0.75 },
      { path: '/models/new.gguf', scale: 2 },
    ]);
    expect(loraUpdate(list)).toEqual({
      values: { lora: '', 'lora-scale': 1, 'lora-scaled': '/models/old.gguf:0.75,/models/new.gguf:2' },
    });
    expect(loraUpdate([])).toEqual({ values: { lora: '', 'lora-scale': 1, 'lora-scaled': '' } });
  });
});
