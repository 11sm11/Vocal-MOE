// Live metric math over `token` events. All inputs are the raw per-token fields.

/** Instantaneous tokens per second from one token's wall time; 0 when unmeasured. */
export function tokPerSec(wallMs: number): number {
  return wallMs > 0 ? 1000 / wallMs : 0;
}

/**
 * Instantaneous tokens per second for one token event. With MTP speculative decoding one pass can
 * confirm several tokens: the first carries the pass's whole wall time and mtp_batch tokens, and the
 * others carry wall_ms 0. So the pass's rate is mtp_batch * 1000 / wall_ms; a single-token step
 * (mtp_batch 1 or absent) is 1000 / wall_ms. 0 when unmeasured.
 */
export function passTokPerSec(wallMs: number, mtpBatch: number | undefined): number {
  if (!(wallMs > 0)) return 0;
  const n = typeof mtpBatch === 'number' && mtpBatch >= 1 ? mtpBatch : 1;
  return (n * 1000) / wallMs;
}

/** Flash read rate in MiB/s for one token. */
export function mibPerSec(readMib: number, wallMs: number): number {
  return wallMs > 0 ? (readMib * 1000) / wallMs : 0;
}

/** Share of the token's wall time a wall-additive term took (the flash wait), clamped to [0, 1]. */
export function wallShare(termMs: number, wallMs: number): number {
  if (wallMs <= 0) return 0;
  return Math.min(1, Math.max(0, termMs / wallMs));
}

/**
 * Exponential moving average. `prev` null starts the series at the first sample, so the first
 * reading is not dragged toward zero.
 */
export function ema(prev: number | null, sample: number, alpha = 0.2): number {
  if (prev === null || !Number.isFinite(prev)) return sample;
  return prev + alpha * (sample - prev);
}

/** Appends to a bounded history, dropping the oldest samples. Returns a new array. */
export function pushSample(history: readonly number[], sample: number, max: number): number[] {
  const next = history.length >= max ? history.slice(history.length - max + 1) : history.slice();
  next.push(sample);
  return next;
}

/** SVG polyline points for a sparkline of `values` in a `width` x `height` box. */
export function sparklinePoints(values: readonly number[], width: number, height: number): string {
  if (values.length === 0) return '';
  const max = Math.max(...values);
  const min = Math.min(0, ...values);
  const span = max - min || 1;
  const step = values.length > 1 ? width / (values.length - 1) : 0;
  return values
    .map((v, i) => {
      const x = values.length > 1 ? i * step : width;
      const y = height - ((v - min) / span) * height;
      return `${round(x)},${round(y)}`;
    })
    .join(' ');
}

function round(n: number): number {
  return Math.round(n * 10) / 10;
}

/**
 * Rate shown beside the sidebar mini tok/s sparkline: live EMA while generating, or the finished
 * response's average tok/s once done (null only before any response has been measured on this load).
 */
export function sidebarTokRate(
  generating: boolean,
  liveTokS: number | null,
  lastDoneTokS: number | null,
): number | null {
  if (generating) return liveTokS !== null && Number.isFinite(liveTokS) ? liveTokS : null;
  if (lastDoneTokS !== null && Number.isFinite(lastDoneTokS) && lastDoneTokS > 0) return lastDoneTokS;
  return null;
}
