import { describe, expect, it } from 'vitest';
import { approvalTitle, mayReach, readToolsState, TOOL_PROVIDERS } from './tools';

const state = {
  master: true, web: true, device: true, location: false, calendar: false, clipboard: false, custom: true,
  provider: 'brave', braveKey: 'k', tavilyKey: '', searxUrl: '', running: true,
  tools: [{ name: 'gold_price', description: 'Gold', hosts: ['api.example.com'], code: 'return 1', version: 2, source: 'written by the model', enabled: false, added: 1700000000000 }],
  approval: { id: 3, tool: { name: 'gold_price', description: 'Gold', hosts: [], code: 'x', version: 1 }, origin: 'written by the model', replaces: 2 },
};

describe('tools state from the Windows app', () => {
  it('reads the settings, saved tools and the waiting approval', () => {
    const s = readToolsState(state)!;
    expect(s.provider).toBe('brave');
    expect(s.tools[0]).toMatchObject({ name: 'gold_price', enabled: false, hosts: ['api.example.com'] });
    expect(s.approval).toMatchObject({ id: 3, replaces: 2, origin: 'written by the model' });
    expect(approvalTitle(s.approval!)).toBe('Update the tool gold_price?');
  });
  it('is null when the app has no tools', () => {
    expect(readToolsState(null)).toBeNull();
    expect(readToolsState({})).toBeNull();
  });
  it('fills defaults and rejects an unknown provider', () => {
    const s = readToolsState({ master: false, provider: 'other' })!;
    expect(s.provider).toBe('duckduckgo');
    expect(s.web).toBe(true);
    expect(s.location).toBe(false);
    expect(s.approval).toBeNull();
  });
  it('words a new tool and its sites as Android does', () => {
    const a = { id: 1, tool: { name: 'w', description: '', hosts: [], code: '', version: 1, source: '', enabled: true, added: 0 }, origin: 'o', replaces: null };
    expect(approvalTitle(a)).toBe('Add the tool w?');
    expect(mayReach(a.tool, true)).toBe('May reach: no website (works offline)');
  });
  it('offers the free search sites and the keyed services', () => {
    expect(TOOL_PROVIDERS.map((p) => p.id)).toEqual(['duckduckgo', 'bing', 'yahoo', 'startpage', 'brave_web', 'google', 'brave', 'tavily', 'searxng']);
  });
});
