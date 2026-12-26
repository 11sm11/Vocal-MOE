import { describe, expect, it } from 'vitest';
import { chatterMemory, isMemories } from './memories';

describe('memories', () => {
  it('accepts the server shape only', () => {
    expect(isMemories({ household: '', chatters: { Alex: 'tea' } })).toBe(true);
    expect(isMemories({ household: '', chatters: { Alex: 1 } })).toBe(false);
    expect(isMemories({ chatters: {} })).toBe(false);
  });
  it('finds a chatter case-insensitively', () => {
    const m = { household: 'h', chatters: { Alex: 'tea' } };
    expect(chatterMemory(m, 'alex')).toBe('tea');
    expect(chatterMemory(m, 'Sam')).toBe('');
    expect(chatterMemory(m, '')).toBe('');
  });
});
