// Per-device family profile helpers: normalizes the person's name, tags new conversation titles
// ("Name · ..."), filters the sidebar list, and adds a short line to the system prompt so the model
// knows who is chatting on a shared host.
import type { ConversationSummary } from './agent';

export const TITLE_SEP = ' · ';
export const PROFILE_MAX_CHARS = 32;
export const TITLE_MAX_CHARS = 60;

export type ProfileFilter = 'all' | 'mine' | (string & {});

/** Trims, collapses whitespace, removes the title separator, and caps length. */
export function normalizeProfileName(raw: string): string {
  return raw
    .replace(/·/g, ' ')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, PROFILE_MAX_CHARS)
    .trim();
}

/** Formats a new chat's title with the active profile prefix ("Summer · ..."), or '' when unnamed. */
export function formatTaggedTitle(profileName: string, openingText: string, maxChars = TITLE_MAX_CHARS): string {
  const name = normalizeProfileName(profileName);
  if (!name) return '';
  const clean = openingText.replace(/\s+/g, ' ').trim();
  const prefix = `${name}${TITLE_SEP}`;
  if (!clean) return `${prefix}Chat`;
  const room = Math.max(8, maxChars - prefix.length);
  if (clean.length <= room) return `${prefix}${clean}`;
  const cut = clean.slice(0, Math.max(1, room - 1)).trimEnd();
  return `${prefix}${cut}…`;
}

/** Reads the leading profile name from a tagged title ("Summer · ..."), or null if untagged. */
export function extractProfileFromTitle(title: string): string | null {
  const idx = title.indexOf(TITLE_SEP);
  if (idx <= 0 || idx > PROFILE_MAX_CHARS) return null;
  const candidate = normalizeProfileName(title.slice(0, idx));
  return candidate || null;
}

/** Unique profile names present in the conversation list (case-insensitive dedup, active first). */
export function knownProfiles(conversations: readonly ConversationSummary[], activeProfile = ''): string[] {
  const seen = new Map<string, string>();
  const add = (raw: string | null) => {
    if (!raw) return;
    const name = normalizeProfileName(raw);
    if (!name) return;
    const key = name.toLowerCase();
    if (!seen.has(key)) seen.set(key, name);
  };
  add(activeProfile);
  for (const c of conversations) add(extractProfileFromTitle(c.title || ''));
  return [...seen.values()];
}

/** Whether a conversation matches the active sidebar profile filter. */
export function matchesProfileFilter(
  c: ConversationSummary,
  filter: ProfileFilter,
  activeProfile: string,
): boolean {
  if (filter === 'all') return true;
  const target = filter === 'mine' ? normalizeProfileName(activeProfile) : normalizeProfileName(filter);
  if (!target) return true;
  const owner = extractProfileFromTitle(c.title || '');
  return owner !== null && owner.toLowerCase() === target.toLowerCase();
}

/** Appends a short speaker note to a conversation's system prompt when a profile name is set. */
export function applyProfileToSystemPrompt(systemPrompt: string, profileName: string): string {
  const name = normalizeProfileName(profileName);
  const base = systemPrompt.trim();
  if (!name) return systemPrompt;
  const note = `You are chatting with ${name}.`;
  if (base.toLowerCase().includes(note.toLowerCase())) return base;
  return base ? `${base}\n\n${note}` : note;
}
