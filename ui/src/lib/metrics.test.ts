import { describe, expect, it } from 'vitest';
import { ema, mibPerSec, passTokPerSec, pushSample, sidebarTokRate, sparklinePoints, tokPerSec, wallShare } from './metrics';

describe('rates', () => {
  it('tok/s is 1000 / wall_ms', () => {
    expect(tokPerSec(200)).toBe(5);
    expect(tokPerSec(0)).toBe(0);
  });

  it('MiB/s scales read_mib by the token wall time', () => {
    expect(mibPerSec(50, 250)).toBe(200);
    expect(mibPerSec(10, 0)).toBe(0);
  });

  it('a share of the wall is clamped to [0, 1]', () => {
    expect(wallShare(50, 200)).toBe(0.25);
    expect(wallShare(300, 200)).toBe(1);
    expect(wallShare(5, 0)).toBe(0);
  });
});

describe('ema', () => {
  it('starts at the first sample', () => {
    expect(ema(null, 10)).toBe(10);
  });

  it('moves a fraction alpha toward the sample', () => {
    expect(ema(10, 20, 0.5)).toBe(15);
    expect(ema(10, 20, 0.2)).toBeCloseTo(12);
  });

  it('converges on a steady input', () => {
    let v: number | null = null;
    for (let i = 0; i < 200; i++) v = ema(v, i === 0 ? 0 : 4);
    expect(v).toBeCloseTo(4, 5);
  });
});

describe('pushSample', () => {
  it('keeps at most max samples, dropping the oldest', () => {
    let h: number[] = [];
    for (let i = 1; i <= 5; i++) h = pushSample(h, i, 3);
    expect(h).toEqual([3, 4, 5]);
  });

  it('does not mutate its input', () => {
    const h = [1, 2];
    pushSample(h, 3, 10);
    expect(h).toEqual([1, 2]);
  });
});

describe('sparklinePoints', () => {
  it('maps the maximum to the top and zero to the bottom', () => {
    expect(sparklinePoints([0, 10], 100, 20)).toBe('0,20 100,0');
  });

  it('handles empty and single-sample series', () => {
    expect(sparklinePoints([], 100, 20)).toBe('');
    expect(sparklinePoints([5], 100, 20)).toBe('100,0');
  });
});

describe('sidebarTokRate', () => {
  it('shows live tok/s while generating, holds finished average tok/s when done, and returns null before any response', () => {
    expect(sidebarTokRate(false, null, null)).toBeNull();
    expect(sidebarTokRate(true, null, 24.5)).toBeNull();
    expect(sidebarTokRate(true, 31.2, 24.5)).toBe(31.2);
    expect(sidebarTokRate(false, 31.2, 28.7)).toBe(28.7);
    expect(sidebarTokRate(false, null, 28.7)).toBe(28.7);
    expect(sidebarTokRate(false, null, 0)).toBeNull();
  });
});

describe('passTokPerSec (live MTP rate)', () => {
  it('a single-token step is 1000 / wall_ms', () => {
    expect(passTokPerSec(50, 1)).toBe(20);
    expect(passTokPerSec(50, undefined)).toBe(20);
    expect(passTokPerSec(50, 0)).toBe(20);
  });

  it('an MTP pass counts every token it confirmed', () => {
    expect(passTokPerSec(50, 3)).toBe(60);
  });

  it('is 0 when the token carries no time', () => {
    expect(passTokPerSec(0, 3)).toBe(0);
  });

  it('keeps the live rate steady across an MTP pass and its bonus tokens', () => {
    // One pass of 50 ms confirming 3 tokens, then the two bonus rows with wall_ms 0.
    const events = [
      { wall_ms: 50, mtp_batch: 3 },
      { wall_ms: 0, mtp_batch: 3 },
      { wall_ms: 0, mtp_batch: 3 },
      { wall_ms: 50, mtp_batch: 3 },
      { wall_ms: 0, mtp_batch: 3 },
      { wall_ms: 0, mtp_batch: 3 },
    ];
    let tokS: number | null = null;
    let history: number[] = [];
    for (const t of events) {
      if (!(t.wall_ms > 0)) continue; // bonus tokens are not samples (server store onToken)
      const tok = passTokPerSec(t.wall_ms, t.mtp_batch);
      tokS = ema(tokS, tok);
      history = pushSample(history, tok, 60);
    }
    expect(tokS).toBe(60);
    expect(history).toEqual([60, 60]);
  });
});
