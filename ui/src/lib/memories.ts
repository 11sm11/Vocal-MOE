// Household (family) facts and per-chatter memories, kept on the host server (/api/memories) so
// every device chatting as the same person shares them.
import { isObject } from './guards';

export interface Memories {
  household: string;
  chatters: Record<string, string>;
}

export const MEMORY_MAX_CHARS = 4000;

export const EMPTY_MEMORIES: Memories = { household: '', chatters: {} };

export const isMemories = (v: unknown): v is Memories =>
  isObject(v) &&
  typeof v.household === 'string' &&
  isObject(v.chatters) &&
  Object.values(v.chatters).every((t) => typeof t === 'string');

/** A chatter's saved memory, matched case-insensitively; '' when there is none. */
export function chatterMemory(memories: Memories, name: string): string {
  const key = name.trim().toLowerCase();
  if (!key) return '';
  for (const [k, text] of Object.entries(memories.chatters)) if (k.trim().toLowerCase() === key) return text;
  return '';
}

/** What PUT /api/memories takes: only the fields being changed. */
export interface MemoriesUpdate {
  household?: string;
  chatter?: string;
  text?: string;
}
