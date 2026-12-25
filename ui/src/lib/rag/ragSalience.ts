// Clean-room Stage 1 ambient noise gate + structural anchor extraction for the
// Vocal MOE Document Library. Written from scratch (no third-party code).
//
// - Noise gate: flags chunks that are mostly high-entropy / incompressible junk
//   (lockfile hashes, base64 blobs, hex dumps, minified JS/CSS bundles) so they are
//   not embedded or retrieved. Conservative by design: normal prose, Markdown, PDF
//   text, tables and clean source code are never flagged.
// - Structural anchors: concise headings, code definitions and labeled values that
//   are attached as heading context to the chunks they cover, so retrieval can find
//   exact definitions and section headings even when a chunk boundary splits them.

import type { ChunkDraft } from './ragChunker';

/** Marker line that introduces attached anchor context at the top of a chunk. */
export const ANCHOR_CONTEXT_PREFIX = 'Context: ';

/** Chunks shorter than this are never treated as noise (short notes always index). */
const MIN_NOISE_CHECK_CHARS = 200;

const MAX_ANCHORS = 40;
const MAX_ANCHOR_CHARS = 160;
const MAX_ANCHORS_PER_CHUNK = 3;
const MAX_ANCHOR_CONTEXT_CHARS = 240;

// ---------------------------------------------------------------------------
// Noise gate
// ---------------------------------------------------------------------------

/** Shannon entropy (bits per character) of a string. */
export function shannonEntropy(text: string): number {
  if (!text) return 0;
  const counts = new Map<string, number>();
  for (const ch of text) counts.set(ch, (counts.get(ch) ?? 0) + 1);
  let h = 0;
  for (const c of counts.values()) {
    const p = c / text.length;
    h -= p * Math.log2(p);
  }
  return h;
}

interface TokenStats {
  nonSpace: number;
  longTokenChars: number;
  randomTokenChars: number;
  hexTokenChars: number;
  wordChars: number;
}

function looksReadable(body: string): boolean {
  const parts = body.split(/[_\-]+/).filter(Boolean);
  if (parts.length >= 2 && parts.every((p) => /^[A-Za-z]*\d{0,3}$/.test(p) || /^\d+$/.test(p))) {
    const words = parts.filter((p) => /^[A-Za-z]{3,}$/.test(p) && /[aeiouy]/i.test(p));
    if (words.length >= 1 && words.length >= parts.length - 1) return true;
  }
  // camelCase / PascalCase made of pronounceable words, with few digits.
  const digits = (body.match(/\d/g) ?? []).length;
  if (/^[A-Za-z]+\d{0,3}$/.test(body) && digits / body.length < 0.1) {
    const words = body.match(/[A-Z]?[a-z]{2,}/g) ?? [];
    if (words.length >= 2 && words.join('').length >= body.length * 0.8) return true;
  }
  return false;
}

const HASH_PREFIX = /^(?:sha(?:1|256|384|512)|md5|blake2b?|integrity)[-:=]/i;

function classifyTokens(text: string): TokenStats {
  const s: TokenStats = { nonSpace: 0, longTokenChars: 0, randomTokenChars: 0, hexTokenChars: 0, wordChars: 0 };
  for (const raw of text.split(/\s+/)) {
    if (!raw) continue;
    // Strip surrounding quotes/brackets/commas typical of JSON lockfiles and arrays.
    const tok = raw.replace(/^["'[({<]+/, '').replace(/["'\])}>.,;]+$/, '');
    if (!tok) continue;
    s.nonSpace += tok.length;
    if (/^[A-Za-z][A-Za-z'-]*$/.test(tok) && tok.length <= 24) s.wordChars += tok.length;
    if (tok.length < 24) continue;
    s.longTokenChars += tok.length;
    const body = tok.replace(HASH_PREFIX, '');
    if (body.length >= 16 && /^[0-9a-fA-F]+$/.test(body)) {
      s.hexTokenChars += tok.length;
      s.randomTokenChars += tok.length;
      continue;
    }
    // Random-looking: letters+digits mixed, or base64 punctuation, and no readable word runs.
    const hasDigit = /\d/.test(body);
    const hasLetter = /[A-Za-z]/.test(body);
    const base64ish = /^[A-Za-z0-9+/=_-]+$/.test(body);
    // Readable identifiers are words joined by "_", or camelCase words; random base64 is
    // mixed-case letters and digits with no word structure.
    if (base64ish && hasDigit && hasLetter && !looksReadable(body)) s.randomTokenChars += tok.length;
    else if (base64ish && HASH_PREFIX.test(tok) && body.length >= 16) s.randomTokenChars += tok.length;
  }
  return s;
}

/**
 * True when a chunk is mostly high-entropy junk: sustained random/base64/hex/hash runs,
 * or a minified single-line JS/CSS bundle.
 */
export function isNoisyChunk(text: string): boolean {
  const t = text.trim();
  if (t.length < MIN_NOISE_CHECK_CHARS) return false;

  const lines = t.split('\n');
  let longest = 0;
  for (const l of lines) longest = Math.max(longest, l.trim().length);
  let ws = 0;
  let symbols = 0;
  for (const ch of t) {
    if (/\s/.test(ch)) ws++;
    else if (!/[A-Za-z0-9]/.test(ch)) symbols++;
  }
  const wsRatio = ws / t.length;
  const symbolRatio = symbols / t.length;

  // Minified bundle: one (or a few) very long lines, almost no whitespace, many symbols.
  if (longest >= 300 && wsRatio < 0.05 && symbolRatio >= 0.1 && t.length / lines.length >= 250) {
    return true;
  }

  const st = classifyTokens(t);
  if (st.nonSpace === 0) return false;
  const randomRatio = st.randomTokenChars / st.nonSpace;
  const longRatio = st.longTokenChars / st.nonSpace;
  const wordRatio = st.wordChars / st.nonSpace;
  const entropy = shannonEntropy(t.replace(/\s+/g, ''));

  // Hex dump: rows of short hex byte groups ("4f 2a 9c ...") possibly with offsets / ASCII gutter.
  const toks = t.split(/\s+/).filter(Boolean);

  // Lockfiles: several checksum / integrity hashes (npm "integrity": "sha512-...", Cargo
  // "checksum = \"<hex>\"") that make up a large share of the chunk.
  let hashTokens = 0;
  let hashChars = 0;
  for (const raw of toks) {
    const tok = raw.replace(/^["'[({<]+/, '').replace(/["'\])}>.,;]+$/, '');
    if (HASH_PREFIX.test(tok) && tok.length >= 24) {
      hashTokens++;
      hashChars += tok.length;
    }
  }
  const checksumValues = (t.match(/\bchecksum\s*=\s*"[0-9a-fA-F]{32,}"/g) ?? []).length;
  if ((hashTokens >= 3 && hashChars / st.nonSpace >= 0.3) || (checksumValues >= 3 && wordRatio < 0.3)) return true;

  const hexByteToks = toks.filter((x) => /^(?:0x)?[0-9a-fA-F]{2,8}:?$/.test(x)).length;
  if (toks.length >= 40 && hexByteToks / toks.length >= 0.7 && wordRatio < 0.15) return true;

  // Sustained random / base64 / hex / lockfile hash runs.
  if (randomRatio >= 0.5 && longRatio >= 0.5 && wordRatio < 0.3) {
    // Hex-only runs have lower entropy (16-symbol alphabet); base64 runs are higher.
    const hexShare = st.hexTokenChars / Math.max(1, st.randomTokenChars);
    if (hexShare >= 0.5 ? entropy >= 3.3 : entropy >= 4.5) return true;
  }
  return false;
}

/**
 * Drops noisy chunks, preserving order. If every chunk would be dropped, returns the
 * original chunks unchanged so unusual documents still index.
 */
export function filterNoisyChunks<T extends { text: string }>(chunks: readonly T[]): T[] {
  if (chunks.length === 0) return [];
  const kept = chunks.filter((c) => !isNoisyChunk(c.text));
  return kept.length === 0 ? [...chunks] : kept;
}

// ---------------------------------------------------------------------------
// Structural anchors
// ---------------------------------------------------------------------------

export type AnchorKind = 'heading' | 'definition' | 'label';

export interface StructuralAnchor {
  kind: AnchorKind;
  /** 1-based line number in the (normalized) source text. */
  line: number;
  text: string;
}

const CODE_DEF_PATTERNS: RegExp[] = [
  // JS/TS
  /^\s*(?:export\s+)?(?:default\s+)?(?:async\s+)?function\s*\*?\s*[A-Za-z_$][\w$]*/,
  /^\s*(?:export\s+)?(?:default\s+)?(?:abstract\s+)?class\s+[A-Za-z_$][\w$]*/,
  /^\s*(?:export\s+)?(?:declare\s+)?(?:interface|type|enum|namespace)\s+[A-Za-z_$][\w$]*/,
  /^(?:export\s+)?(?:const|let|var)\s+[A-Za-z_$][\w$]*\s*(?::[^=]+)?=/,
  /^\s*(?:export\s+)?const\s+[A-Z][A-Z0-9_]{2,}\s*(?::[^=]+)?=/,
  // Python
  /^\s*(?:async\s+)?def\s+[A-Za-z_]\w*\s*\(/,
  /^\s*class\s+[A-Za-z_]\w*\s*[:(]/,
  /^[A-Z][A-Z0-9_]{2,}\s*(?::[^=]+)?=[^=]/,
  // Rust / Go
  /^\s*(?:pub(?:\([^)]*\))?\s+)?(?:async\s+)?(?:unsafe\s+)?fn\s+[A-Za-z_]\w*/,
  /^\s*(?:pub(?:\([^)]*\))?\s+)?(?:struct|enum|trait|impl|mod)\b\s*[A-Za-z_]?/,
  /^\s*(?:pub(?:\([^)]*\))?\s+)?(?:const|static)\s+[A-Za-z_]\w*\s*:/,
  /^func\s+(?:\([^)]*\)\s*)?[A-Za-z_]\w*\s*\(/,
  /^type\s+[A-Za-z_]\w*\s+(?:struct|interface)\b/,
  // C / C++
  /^\s*(?:template\s*<[^>]*>\s*)?(?:class|struct|enum(?:\s+class)?)\s+[A-Za-z_]\w*/,
  /^\s*#\s*define\s+[A-Za-z_]\w*/,
  /^\s*(?:[A-Za-z_][\w:<>,*&\s]*\s+)?[*&]?[A-Za-z_][\w:]*\s*\([^;]*\)\s*(?:const\s*)?(?:noexcept\s*)?\{\s*$/,
];

const MD_HEADING = /^\s{0,3}(#{1,6})\s+(\S.*?)\s*#*\s*$/;
const LABEL_VALUE = /^\s*([A-Z][A-Za-z][A-Za-z /_-]{1,40}?)\s*:\s+(\S.{0,120})$/;
const CONTROL_WORDS = /^(?:if|for|while|switch|return|else|catch|sizeof)\b/;

function clip(s: string): string {
  const one = s.replace(/\s+/g, ' ').trim();
  return one.length > MAX_ANCHOR_CHARS ? one.slice(0, MAX_ANCHOR_CHARS - 1).trimEnd() + '…' : one;
}

/** Extracts bounded structural anchors (headings, code definitions, labeled values) with line numbers. */
export function extractStructuralAnchors(text: string): StructuralAnchor[] {
  const lines = text.replace(/\r\n?/g, '\n').split('\n');
  const out: StructuralAnchor[] = [];
  const seen = new Set<string>();
  const push = (kind: AnchorKind, line: number, value: string) => {
    const t = clip(value);
    if (!t || seen.has(t)) return;
    seen.add(t);
    out.push({ kind, line, text: t });
  };

  for (let i = 0; i < lines.length && out.length < MAX_ANCHORS; i++) {
    const line = lines[i];
    if (!line.trim() || line.length > 400) continue;

    const md = MD_HEADING.exec(line);
    if (md) {
      push('heading', i + 1, md[2]);
      continue;
    }
    // Setext heading (underlined with === or ---), common in Markdown and plain text.
    const next = lines[i + 1] ?? '';
    if (/^\s{0,3}(?:=+|-{3,})\s*$/.test(next) && /[A-Za-z]/.test(line) && !/^\s*[-*+]\s/.test(line)) {
      push('heading', i + 1, line);
      continue;
    }

    if (!CONTROL_WORDS.test(line.trim()) && CODE_DEF_PATTERNS.some((re) => re.test(line))) {
      push('definition', i + 1, line);
      continue;
    }

    const lv = LABEL_VALUE.exec(line);
    if (lv && !/https?$/.test(lv[1])) {
      push('label', i + 1, `${lv[1].trim()}: ${lv[2].trim()}`);
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// Chunk integration
// ---------------------------------------------------------------------------

function anchorContextFor(
  chunkText: string,
  start: number,
  end: number,
  anchors: readonly StructuralAnchor[],
): string[] {
  const picked: StructuralAnchor[] = [];

  // Nearest preceding heading gives the chunk its section context.
  let heading: StructuralAnchor | null = null;
  for (const a of anchors) {
    if (a.kind === 'heading' && a.line <= end) heading = a;
    if (a.line > end) break;
  }
  if (heading) picked.push(heading);

  // Definitions / labels / headings inside the chunk's line range that the chunk
  // does not contain in full (split by a chunk boundary).
  for (const a of anchors) {
    if (a.line < start || a.line > end || a === heading) continue;
    if (picked.length >= MAX_ANCHORS_PER_CHUNK) break;
    picked.push(a);
  }

  const ctx: string[] = [];
  let used = 0;
  for (const a of picked) {
    const full = a.text.replace(/…$/, '');
    if (chunkText.includes(full)) continue;
    if (used + a.text.length > MAX_ANCHOR_CONTEXT_CHARS) break;
    ctx.push(a.text);
    used += a.text.length;
  }
  return ctx;
}

/**
 * Applies the Stage 1 noise gate and attaches structural anchor context to plain-text
 * chunks. Keeps chunk order; renumbers chunkIndex contiguously. Never drops every chunk.
 */
export function refineTextChunks(content: string, chunks: ChunkDraft[]): ChunkDraft[] {
  if (chunks.length === 0) return chunks;
  const kept = filterNoisyChunks(chunks);
  const anchors = extractStructuralAnchors(content);
  return kept.map((c, i) => {
    const ctx =
      anchors.length && c.startLine !== null && c.endLine !== null
        ? anchorContextFor(c.text, c.startLine, c.endLine, anchors)
        : [];
    const text = ctx.length ? `${ANCHOR_CONTEXT_PREFIX}${ctx.join(' | ')}\n${c.text}` : c.text;
    return { ...c, chunkIndex: i, text };
  });
}

function lineNumberAt(lineStarts: number[], offset: number): number {
  let lo = 0;
  let hi = lineStarts.length - 1;
  while (lo <= hi) {
    const mid = (lo + hi) >> 1;
    if (lineStarts[mid] <= offset) lo = mid + 1;
    else hi = mid - 1;
  }
  return Math.max(1, hi + 1);
}

/**
 * Noise gate + anchor context for PDF chunks. PDF chunks carry no line numbers, so each
 * chunk is located within its page text to find the lines it covers. Citations stay
 * page-based. Never drops every chunk.
 */
export function refinePdfChunks(pages: readonly { pageNumber: number; text: string }[], chunks: ChunkDraft[]): ChunkDraft[] {
  if (chunks.length === 0) return chunks;
  const kept = filterNoisyChunks(chunks);
  const pageInfo = new Map<number, { text: string; lineStarts: number[]; anchors: StructuralAnchor[] }>();
  for (const p of pages) {
    const text = p.text.trim();
    const lineStarts: number[] = [0];
    for (let i = 0; i < text.length; i++) if (text.charCodeAt(i) === 10) lineStarts.push(i + 1);
    pageInfo.set(p.pageNumber, { text, lineStarts, anchors: extractStructuralAnchors(text) });
  }
  const cursor = new Map<number, number>();
  return kept.map((c, i) => {
    let text = c.text;
    const info = c.pageNumber !== null ? pageInfo.get(c.pageNumber) : undefined;
    if (info && info.anchors.length > 0 && c.pageNumber !== null) {
      const from = cursor.get(c.pageNumber) ?? 0;
      let at = info.text.indexOf(c.text, from);
      if (at < 0) at = info.text.indexOf(c.text);
      if (at >= 0) {
        cursor.set(c.pageNumber, at + 1);
        const start = lineNumberAt(info.lineStarts, at);
        const end = lineNumberAt(info.lineStarts, at + Math.max(0, c.text.length - 1));
        const ctx = anchorContextFor(c.text, start, end, info.anchors);
        if (ctx.length) text = `${ANCHOR_CONTEXT_PREFIX}${ctx.join(' | ')}\n${c.text}`;
      }
    }
    return { ...c, chunkIndex: i, text };
  });
}

/** Removes a leading "Context: ..." line that the chunker attached, if present. */
export function splitAnchorContext(text: string): { context: string[]; body: string } {
  if (!text.startsWith(ANCHOR_CONTEXT_PREFIX)) return { context: [], body: text };
  const nl = text.indexOf('\n');
  if (nl < 0) return { context: [], body: text };
  const context = text
    .slice(ANCHOR_CONTEXT_PREFIX.length, nl)
    .split(' | ')
    .map((s) => s.trim())
    .filter(Boolean);
  return { context, body: text.slice(nl + 1) };
}
