import { describe, expect, it } from 'vitest';
import { chatterMemory, isMcpMemoriesResponse, isMemories, orderedMcpNamespaces } from './memories';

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
  it('validates MCP memories responses and fallback shape', () => {
    expect(isMcpMemoriesResponse({ available: false })).toBe(true);
    expect(
      isMcpMemoriesResponse({
        available: true,
        server: 'agent-mem',
        namespaces: [{ ns: 'household', active: 2 }],
        entries: [{ id: 1, ns: 'household', key: 'wifi', version: 1, content: 'guest network' }],
      }),
    ).toBe(true);
    expect(isMcpMemoriesResponse({ available: 'yes' })).toBe(false);
  });
  it('orders MCP namespaces with active chatter first, then household, then others', () => {
    const tabs = orderedMcpNamespaces(
      [
        { ns: 'chatter', active: 3 },
        { ns: 'household', active: 2 },
        { ns: 'casey', active: 1 },
        { ns: 'alex', active: 4 },
      ],
      'Alex',
    );
    expect(tabs).toEqual([
      { ns: 'alex', active: 4 },
      { ns: 'household', active: 2 },
      { ns: 'chatter', active: 3 },
      { ns: 'casey', active: 1 },
    ]);
    // Always includes household even when reported list is empty.
    expect(orderedMcpNamespaces([], '')).toEqual([{ ns: 'household', active: 0 }]);
  });
});
