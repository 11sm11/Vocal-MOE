import { describe, expect, it, beforeEach } from 'vitest';
import { readKey, writeKey } from './storage';

describe('wideChat preference storage', () => {
  beforeEach(() => {
    const store = new Map<string, string>();
    Object.defineProperty(globalThis, 'localStorage', {
      configurable: true,
      value: {
        getItem: (k: string) => store.get(k) ?? null,
        setItem: (k: string, v: string) => {
          store.set(k, String(v));
        },
        removeItem: (k: string) => {
          store.delete(k);
        },
      },
    });
  });

  it('persists wide and standard chat width choices under bmoe.wideChat', () => {
    expect(readKey('bmoe.wideChat')).toBeNull();
    writeKey('bmoe.wideChat', 'wide');
    expect(readKey('bmoe.wideChat')).toBe('wide');
    writeKey('bmoe.wideChat', 'standard');
    expect(readKey('bmoe.wideChat')).toBe('standard');
  });
});
