import { describe, expect, it } from 'vitest';
import {
  displayHost,
  keyInputPayload,
  parseWebViewChallengeState,
  scaleClientPoint,
  scaleWheelDelta,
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
});
