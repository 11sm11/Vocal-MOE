import { describe, expect, it } from 'vitest';
import type { ConversationSummary } from './agent';
import {
  applyProfileToSystemPrompt,
  extractProfileFromTitle,
  formatTaggedTitle,
  knownProfiles,
  matchesProfileFilter,
  normalizeProfileName,
} from './profile';

const conv = (id: string, title: string): ConversationSummary => ({
  id,
  title,
  workspace: null,
  mode: 'ask',
  route: 'local',
  state: 'idle',
  updated: 1,
});

describe('profile helpers', () => {
  it('normalizes profile names cleanly', () => {
    expect(normalizeProfileName('  Summer   Z  ')).toBe('Summer Z');
    expect(normalizeProfileName('Adam · Test')).toBe('Adam Test');
    expect(normalizeProfileName('   ')).toBe('');
    expect(normalizeProfileName('a'.repeat(50)).length).toBe(32);
  });

  it('tags new conversation titles with the profile prefix', () => {
    expect(formatTaggedTitle('', 'Hello world')).toBe('');
    expect(formatTaggedTitle('Summer', 'Grocery list for dinner')).toBe('Summer · Grocery list for dinner');
    expect(formatTaggedTitle('Summer', '   ')).toBe('Summer · Chat');
    const long = formatTaggedTitle('Summer', 'a '.repeat(50), 30);
    expect(long.startsWith('Summer · ')).toBe(true);
    expect(long.length).toBeLessThanOrEqual(30);
    expect(long.endsWith('…')).toBe(true);
  });

  it('extracts profile names from tagged titles only', () => {
    expect(extractProfileFromTitle('Summer · Grocery list')).toBe('Summer');
    expect(extractProfileFromTitle('Plain untagged chat')).toBeNull();
    expect(extractProfileFromTitle(' · Leading separator')).toBeNull();
  });

  it('collects known profiles deduplicated case-insensitively with active first', () => {
    const list = [
      conv('1', 'Adam · NQ notes'),
      conv('2', 'summer · Recipes'),
      conv('3', 'Untagged'),
      conv('4', 'ADAM · More notes'),
    ];
    expect(knownProfiles(list, 'Summer')).toEqual(['Summer', 'Adam']);
    expect(knownProfiles(list, '')).toEqual(['Adam', 'summer']);
  });

  it('filters conversations by all, mine, or a specific person', () => {
    const summer = conv('1', 'Summer · Recipes');
    const adam = conv('2', 'Adam · Scripts');
    const plain = conv('3', 'General chat');

    expect(matchesProfileFilter(plain, 'all', 'Summer')).toBe(true);
    expect(matchesProfileFilter(summer, 'mine', 'Summer')).toBe(true);
    expect(matchesProfileFilter(adam, 'mine', 'Summer')).toBe(false);
    expect(matchesProfileFilter(plain, 'mine', 'Summer')).toBe(false);
    // When no active profile is set, 'mine' falls back to showing all.
    expect(matchesProfileFilter(plain, 'mine', '')).toBe(true);
    expect(matchesProfileFilter(adam, 'Adam', 'Summer')).toBe(true);
    expect(matchesProfileFilter(summer, 'Adam', 'Summer')).toBe(false);
  });

  it('appends the speaker line to system prompts without duplicating', () => {
    expect(applyProfileToSystemPrompt('Be concise.', '')).toBe('Be concise.');
    expect(applyProfileToSystemPrompt('', 'Summer')).toBe('You are chatting with Summer.');
    expect(applyProfileToSystemPrompt('Be concise.', 'Summer')).toBe('Be concise.\n\nYou are chatting with Summer.');
    expect(applyProfileToSystemPrompt('Be concise.\n\nYou are chatting with Summer.', 'Summer')).toBe(
      'Be concise.\n\nYou are chatting with Summer.',
    );
  });
});
