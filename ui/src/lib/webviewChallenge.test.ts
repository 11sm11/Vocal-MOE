import { describe, expect, it } from 'vitest';
import {
  browserViewportForDisplay,
  displayHost,
  keyInputPayload,
  parseWebViewChallengeState,
  scaleClientPoint,
  scaleWheelDelta,
  wheelEventDelta,
} from './webviewChallenge';

describe('webviewChallenge helpers', () => {
  it('parses active and inactive states safely', () => {
    expect(parseWebViewChallengeState(null).active).toBe(false);
    expect(parseWebViewChallengeState({ active: false }).active).toBe(false);
    const active = parseWebViewChallengeState({
      active: true,
      sessionId: 4,
      url: 'https://example.com/verify',
      title: 'Just a moment',
      reason: 'challenge',
      viewportWidth: 1024,
      viewportHeight: 768,
      frameSeq: 12,
    });
    expect(active).toEqual({
      active: true,
      sessionId: 4,
      url: 'https://example.com/verify',
      title: 'Just a moment',
      reason: 'challenge',
      viewportWidth: 1024,
      viewportHeight: 768,
      frameSeq: 12,
    });
  });

  it('scopes the browser state to its owning conversation', () => {
    const state = { active: true, sessionId: 4, conversation_id: 'chat-a' };
    expect(parseWebViewChallengeState(state).conversationId).toBe('chat-a');
    expect(parseWebViewChallengeState(state, 'chat-a')).toMatchObject({ active: true, conversationId: 'chat-a' });
    expect(parseWebViewChallengeState(state, 'chat-b').active).toBe(false);
    expect(parseWebViewChallengeState(state, '').active).toBe(false);
    expect(parseWebViewChallengeState({ active: true, sessionId: 4 }, 'chat-b').active).toBe(true);
    expect(parseWebViewChallengeState({ active: false, conversation_id: 'chat-a' }, 'chat-a').active).toBe(false);
  });

  it('extracts display host cleanly', () => {
    expect(displayHost('https://sub.example.com/login?next=1')).toBe('sub.example.com');
    expect(displayHost('not a url')).toBe('not a url');
    expect(displayHost('')).toBe('');
  });

  it('scales client coordinates accurately with letterboxing', () => {
    // 4:3 viewport (1024x768) inside a wide 800x300 box -> fitted image is 400x300 at x=[200..600]
    const wide = { left: 0, top: 0, width: 800, height: 300 };
    expect(scaleClientPoint(400, 150, wide, 1024, 768)).toEqual({ x: 512, y: 384 });
    expect(scaleClientPoint(200, 0, wide, 1024, 768)).toEqual({ x: 0, y: 0 });
    expect(scaleClientPoint(600, 300, wide, 1024, 768)).toEqual({ x: 1024, y: 768 });
    // Taps inside the left letterbox clamp to x=0
    expect(scaleClientPoint(50, 150, wide, 1024, 768)).toEqual({ x: 0, y: 384 });

    // 4:3 viewport inside a tall phone box 360x640 -> fitted image is 360x270 at y=[185..455]
    const tall = { left: 10, top: 20, width: 360, height: 640 };
    expect(scaleClientPoint(10 + 180, 20 + 185 + 135, tall, 1024, 768)).toEqual({ x: 512, y: 384 });
  });

  it('scales wheel deltas proportionally to viewport size', () => {
    const rect = { left: 0, top: 0, width: 512, height: 384 };
    expect(scaleWheelDelta(10, 50, rect, 1024, 768)).toEqual({ deltaX: 20, deltaY: 100 });
  });

  it('builds special key payloads with virtual key codes', () => {
    expect(keyInputPayload('Enter')).toEqual({
      type: 'keyDown',
      key: 'Enter',
      code: 'Enter',
      windowsVirtualKeyCode: 13,
    });
    expect(keyInputPayload('Backspace', 'keyUp')).toEqual({
      type: 'keyUp',
      key: 'Backspace',
      code: 'Backspace',
      windowsVirtualKeyCode: 8,
    });
  });
  it('sizes the browser to fill inline, fullscreen, and portrait displays', () => {
    expect(browserViewportForDisplay(1280, 720)).toEqual({ width: 1280, height: 720 });
    expect(browserViewportForDisplay(800, 400)).toEqual({ width: 1280, height: 640 });
    expect(browserViewportForDisplay(1920, 900)).toEqual({ width: 1920, height: 900 });
    expect(browserViewportForDisplay(400, 800)).toEqual({ width: 640, height: 1280 });
    expect(browserViewportForDisplay(0, 720)).toBeNull();
    expect(browserViewportForDisplay(NaN, 720)).toBeNull();

    for (const [w, h] of [[920, 518], [1600, 300], [390, 700], [3840, 2160]]) {
      const size = browserViewportForDisplay(w, h)!;
      expect(size.width).toBeGreaterThanOrEqual(200);
      expect(size.width).toBeLessThanOrEqual(2560);
      expect(size.height).toBeGreaterThanOrEqual(100);
      expect(size.height).toBeLessThanOrEqual(4096);
      expect(size.width / size.height).toBeCloseTo(w / h, 1);
      const rect = { left: 24, top: 40, width: w, height: h };
      const point = scaleClientPoint(24 + w / 4, 40 + h * 0.75, rect, size.width, size.height);
      expect(point.x).toBeCloseTo(size.width / 4, 0);
      expect(point.y).toBeCloseTo(size.height * 0.75, 0);
    }
  });

  it('forwards horizontal and diagonal wheel scrolling in both directions', () => {
    expect(wheelEventDelta(-40, 0, false)).toEqual({ deltaX: -40, deltaY: 0 });
    expect(wheelEventDelta(40, 0, false)).toEqual({ deltaX: 40, deltaY: 0 });
    expect(wheelEventDelta(-12, 30, false)).toEqual({ deltaX: -12, deltaY: 30 });
    expect(wheelEventDelta(0, 100, false)).toEqual({ deltaX: 0, deltaY: 100 });
    expect(wheelEventDelta(0, 100, true)).toEqual({ deltaX: 100, deltaY: 0 });
    expect(wheelEventDelta(0, -100, true)).toEqual({ deltaX: -100, deltaY: 0 });
    // Browsers that already convert Shift+wheel must not convert it twice.
    expect(wheelEventDelta(60, 0, true)).toEqual({ deltaX: 60, deltaY: 0 });

    const rect = { left: 0, top: 0, width: 640, height: 360 };
    expect(scaleWheelDelta(-30, 0, rect, 1280, 720)).toEqual({ deltaX: -60, deltaY: 0 });
    expect(scaleWheelDelta(30, -20, rect, 1280, 720)).toEqual({ deltaX: 60, deltaY: -40 });
  });
});
