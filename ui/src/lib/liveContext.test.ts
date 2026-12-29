import { describe, expect, it } from 'vitest';
import { ContextTracker, contextUsageText } from './liveContext';

const ev = (event: string, data: unknown) => ({ event, data: JSON.stringify(data) });
const done = (n_past: number) => ev('done', { cancelled: false, tokens: 10, tok_s: 1, n_past });

describe('live context', () => {
  it('formats an empty conversation, live usage and no loaded model', () => {
    expect(contextUsageText(0, 32768)).toBe('0 / 32k ctx');
    expect(contextUsageText(512, 32768)).toBe('512 / 32k ctx');
    expect(contextUsageText(12400, 32768)).toBe('12.4k / 32k ctx');
    expect(contextUsageText(1000, 30000)).toBe('1k / 30k ctx');
    expect(contextUsageText(0, 0)).toBe('Context');
    expect(contextUsageText(12400, 0)).toBe('12.4k ctx');
  });

  it('updates while the prompt is read and when each generation ends', () => {
    const c = new ContextTracker();
    const current = { id: 'a', route: 'local' };
    expect(c.update(ev('prefill', { conversation: 'a', total: 1200, cached: 0, processed: 0 }), current)).toEqual({ id: 'a', used: 1200 });
    expect(c.update(done(1350), current)).toEqual({ id: 'a', used: 1350 });
    expect(c.update(ev('prefill', { conversation: 'a', total: 1100, cached: 800, processed: 0 }), current)).toEqual({ id: 'a', used: 1100 });
    expect(c.update(done(1200), current)).toEqual({ id: 'a', used: 1200 });
  });

  it('keeps a finished generation with its own conversation after switching', () => {
    const c = new ContextTracker();
    c.update(ev('prefill', { conversation: 'a', total: 1200, cached: 0, processed: 0 }), { id: 'a', route: 'local' });
    expect(c.update(done(1300), { id: 'b', route: 'local' })).toEqual({ id: 'a', used: 1300 });
  });

  it('uses the open local conversation when no prompt read was seen, and ignores malformed data', () => {
    const c = new ContextTracker();
    expect(c.update(done(800), { id: 'a', route: 'local' })).toEqual({ id: 'a', used: 800 });
    expect(c.update(done(800), { id: 'a', route: 'provider/model' })).toBeNull();
    expect(c.update(done(800), { id: '', route: 'local' })).toBeNull();
    expect(c.update(done(-1), { id: 'a', route: 'local' })).toBeNull();
    expect(c.update({ event: 'prefill', data: '{' }, { id: 'a', route: 'local' })).toBeNull();
  });

  it('forgets a generation whose conversation ended before its summary', () => {
    const c = new ContextTracker();
    c.update(ev('prefill', { conversation: 'a', total: 1200, cached: 0, processed: 0 }), { id: 'a', route: 'local' });
    c.update(ev('conversation', { id: 'a', state: 'error' }), { id: 'a', route: 'local' });
    expect(c.update(done(900), { id: 'b', route: 'local' })).toEqual({ id: 'b', used: 900 });
  });
});
