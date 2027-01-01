import { describe, expect, it } from 'vitest';
import { DEFAULT_ROUTE, parseHash } from './route';
import { keepsStartupConversation, openedOnDefault } from './startupScreen';

describe('startup screen', () => {
  it('opens on a new conversation when the address names no screen', () => {
    expect(openedOnDefault('')).toBe(true);
    expect(parseHash('')).toBe('chat');
    expect(DEFAULT_ROUTE).toBe('chat');
  });

  it('keeps a screen the address names', () => {
    expect(openedOnDefault('#/models')).toBe(false);
    expect(openedOnDefault('#/chat/abc')).toBe(false);
  });

  it('the startup load leaves the new conversation on screen', () => {
    expect(keepsStartupConversation(true, 'chat')).toBe(true);
  });

  it('a later load, or one seen from another screen, still opens the Wizard', () => {
    expect(keepsStartupConversation(false, 'chat')).toBe(false);
    expect(keepsStartupConversation(true, 'models')).toBe(false);
  });
});
