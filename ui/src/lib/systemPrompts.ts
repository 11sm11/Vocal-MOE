// Saved system prompt presets and optional default system prompt for new conversations.
// Synced with the host server (/api/system-prompts) so remote browsers share them, with a
// localStorage mirror/fallback for older servers or offline startup.
import { isObject } from './guards';
import { readKey, writeKey } from './storage';

export interface SystemPromptPreset {
  id: string;
  name: string;
  text: string;
}

export interface SavedSystemPrompts {
  default_text: string;
  presets: SystemPromptPreset[];
}

export const SYSTEM_PROMPTS_KEY = 'vocal_moe.system_prompts';
export const MAX_PRESETS = 50;
export const MAX_PRESET_NAME_CHARS = 80;

export const EMPTY_SAVED_SYSTEM_PROMPTS: SavedSystemPrompts = {
  default_text: '',
  presets: [],
};

export const isSystemPromptPreset = (v: unknown): v is SystemPromptPreset =>
  isObject(v) && typeof v.id === 'string' && typeof v.name === 'string' && typeof v.text === 'string';

export const isSavedSystemPrompts = (v: unknown): v is SavedSystemPrompts =>
  isObject(v) &&
  typeof v.default_text === 'string' &&
  Array.isArray(v.presets) &&
  v.presets.every(isSystemPromptPreset);

export function normalizePresetName(raw: string): string {
  return raw.replace(/\s+/g, ' ').trim().slice(0, MAX_PRESET_NAME_CHARS).trim();
}

/** Adds a preset or updates an existing preset with the same name (case-insensitive). */
export function upsertPreset(
  presets: readonly SystemPromptPreset[],
  rawName: string,
  text: string,
  makeId: () => string = () => `sp_${Date.now().toString(36)}_${Math.random().toString(36).slice(2, 8)}`,
): SystemPromptPreset[] {
  const name = normalizePresetName(rawName);
  if (!name) return presets.slice();
  const key = name.toLowerCase();
  const idx = presets.findIndex((p) => p.name.trim().toLowerCase() === key);
  if (idx >= 0) {
    const next = presets.slice();
    next[idx] = { ...next[idx], name, text };
    return next;
  }
  const added: SystemPromptPreset = { id: makeId(), name, text };
  return [...presets, added].slice(-MAX_PRESETS);
}

export function removePreset(presets: readonly SystemPromptPreset[], id: string): SystemPromptPreset[] {
  return presets.filter((p) => p.id !== id);
}

export function readLocalSystemPrompts(): SavedSystemPrompts {
  const raw = readKey(SYSTEM_PROMPTS_KEY);
  if (!raw) return { default_text: '', presets: [] };
  try {
    const parsed: unknown = JSON.parse(raw);
    if (isSavedSystemPrompts(parsed)) {
      return {
        default_text: parsed.default_text,
        presets: parsed.presets.map((p) => ({ ...p })),
      };
    }
  } catch {
    // Ignore malformed storage data.
  }
  return { default_text: '', presets: [] };
}

export function writeLocalSystemPrompts(data: SavedSystemPrompts): void {
  try {
    writeKey(SYSTEM_PROMPTS_KEY, JSON.stringify(data));
  } catch {
    // Ignore storage quota errors.
  }
}
