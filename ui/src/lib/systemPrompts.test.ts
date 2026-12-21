import { describe, expect, it } from 'vitest';
import {
  isSavedSystemPrompts,
  normalizePresetName,
  removePreset,
  upsertPreset,
  type SystemPromptPreset,
} from './systemPrompts';

describe('systemPrompts helpers', () => {
  it('validates saved system prompts payloads', () => {
    expect(isSavedSystemPrompts({ default_text: 'Be brief.', presets: [{ id: '1', name: 'Brief', text: 'Be brief.' }] })).toBe(true);
    expect(isSavedSystemPrompts({ default_text: '', presets: [] })).toBe(true);
    expect(isSavedSystemPrompts({ default_text: 42, presets: [] })).toBe(false);
    expect(isSavedSystemPrompts({ default_text: '', presets: [{ id: '1', name: 'No text' }] })).toBe(false);
  });

  it('normalizes preset names', () => {
    expect(normalizePresetName('  Helpful   Tutor  ')).toBe('Helpful Tutor');
    expect(normalizePresetName('a'.repeat(120)).length).toBe(80);
  });

  it('adds new presets and updates existing ones case-insensitively', () => {
    let list: SystemPromptPreset[] = [];
    list = upsertPreset(list, 'Concise', 'Keep answers short.', () => 'sp_1');
    expect(list).toEqual([{ id: 'sp_1', name: 'Concise', text: 'Keep answers short.' }]);

    list = upsertPreset(list, '  concise  ', 'One paragraph max.', () => 'sp_2');
    expect(list).toEqual([{ id: 'sp_1', name: 'concise', text: 'One paragraph max.' }]);

    list = upsertPreset(list, 'Coder', 'Write clean TypeScript.', () => 'sp_3');
    expect(list).toHaveLength(2);
    expect(list[1].id).toBe('sp_3');
  });

  it('removes presets by id', () => {
    const list: SystemPromptPreset[] = [
      { id: 'sp_1', name: 'A', text: 'a' },
      { id: 'sp_2', name: 'B', text: 'b' },
    ];
    expect(removePreset(list, 'sp_1')).toEqual([{ id: 'sp_2', name: 'B', text: 'b' }]);
  });
});
