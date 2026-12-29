// The context each conversation last used, from its prompt reads and the end of each generation.
import { isPrefillEvent } from './agent';
import { isDoneSummary, isObject } from './guards';
import type { SseEvent } from './sse';

export const CONTEXT_PARAM = 'ctx-size';

export class ContextTracker {
  /** The conversation whose prompt was read last: done itself does not name one. */
  private active = '';

  update(ev: SseEvent, current: { id: string; route: string }): { id: string; used: number } | null {
    if (ev.event !== 'prefill' && ev.event !== 'done' && ev.event !== 'conversation') return null;
    let data: unknown;
    try {
      data = JSON.parse(ev.data);
    } catch {
      return null;
    }
    if (ev.event === 'prefill' && isPrefillEvent(data) && data.conversation) {
      this.active = data.conversation;
      return valid(data.total) ? { id: data.conversation, used: data.total } : null;
    }
    if (ev.event === 'done' && isDoneSummary(data)) {
      const id = this.active || (current.route === 'local' ? current.id : '');
      this.active = '';
      return id && valid(data.n_past) ? { id, used: data.n_past } : null;
    }
    if (ev.event === 'conversation' && isObject(data) && data.id === this.active &&
        typeof data.state === 'string' && data.state !== 'running' && data.state !== 'waiting') {
      this.active = '';
    }
    return null;
  }
}

function valid(n: unknown): n is number {
  return typeof n === 'number' && Number.isFinite(n) && n >= 0;
}

function compact(n: number): string {
  if (n < 1000) return String(Math.round(n));
  if (n < 999950) return String(Number((n / 1000).toFixed(1))) + 'k';
  return String(Number((n / 1000000).toFixed(1))) + 'M';
}

export function contextUsageText(used: number, limit: number): string {
  const u = valid(used) ? used : 0;
  if (!valid(limit) || limit === 0) return u > 0 ? compact(u) + ' ctx' : 'Context';
  const total = limit >= 1024 && limit % 1024 === 0 ? String(limit / 1024) + 'k' : compact(limit);
  return compact(u) + ' / ' + total + ' ctx';
}
