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

export interface McpMemoryNamespace {
  ns: string;
  active: number;
}

export interface McpMemoryEntry {
  id: number;
  ns: string;
  key: string | null;
  version: number;
  content: string;
  tags?: string[];
  created_at?: string;
}

export interface McpMemoriesResponse {
  available: boolean;
  server?: string;
  namespaces?: McpMemoryNamespace[];
  entries?: McpMemoryEntry[];
  error?: string;
}

export interface McpMemoryWrite {
  ns: string;
  content: string;
  key?: string;
  tags?: string[];
  replace_id?: number;
}

export const isMcpMemoryEntry = (v: unknown): v is McpMemoryEntry =>
  isObject(v) && typeof v.id === 'number' && typeof v.ns === 'string' && typeof v.content === 'string';

export const isMcpMemoriesResponse = (v: unknown): v is McpMemoriesResponse =>
  isObject(v) &&
  typeof v.available === 'boolean' &&
  (v.namespaces === undefined || Array.isArray(v.namespaces)) &&
  (v.entries === undefined || (Array.isArray(v.entries) && v.entries.every(isMcpMemoryEntry)));

/**
 * Namespace tabs for the MCP memories modal: active chatter (lowercased) first when set,
 * then 'household', then any other namespaces reported by memory_namespaces (including 'chatter').
 */
export function orderedMcpNamespaces(
  reported: readonly McpMemoryNamespace[],
  activeChatter: string,
): McpMemoryNamespace[] {
  const counts = new Map<string, number>();
  for (const item of reported) {
    const k = item.ns.trim().toLowerCase();
    if (!k) continue;
    counts.set(k, (counts.get(k) ?? 0) + item.active);
  }
  const out: McpMemoryNamespace[] = [];
  const seen = new Set<string>();
  const add = (ns: string) => {
    const k = ns.trim().toLowerCase();
    if (!k || seen.has(k)) return;
    seen.add(k);
    out.push({ ns: k, active: counts.get(k) ?? 0 });
  };
  const chatterNs = activeChatter.trim().toLowerCase();
  if (chatterNs) add(chatterNs);
  add('household');
  for (const item of reported) add(item.ns);
  return out;
}
