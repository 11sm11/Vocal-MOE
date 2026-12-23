// Zero-dependency PDF 1.4 writer for exporting a conversation, matching the Android layout:
// US Letter pages (612 x 792 pt), standard base-14 fonts with WinAnsiEncoding, title and export
// time at the top of page 1, bold speaker labels with coloured accent bars, Markdown blocks and
// inline styles, shaded fenced code blocks, and centered page numbers.
import { blocks, inline, type Block, type ExportTurn } from './conversationExport';

const PAGE_W = 612;
const PAGE_H = 792;
const MARGIN = 54;
const FOOTER_H = 30;
const CONTENT_W = PAGE_W - 2 * MARGIN;
const BOTTOM = PAGE_H - MARGIN - FOOTER_H;
const BAR_W = 3;
const INDENT = 12;

type RGB = readonly [number, number, number];
const INK: RGB = rgb(0x1a1a1a);
const MUTED: RGB = rgb(0x6b6b6b);
const LINE: RGB = rgb(0xd0d0d0);
const USER_ACCENT: RGB = rgb(0x2f6fd6);
const ASSISTANT_ACCENT: RGB = rgb(0x3c8c5a);
const NOTE_ACCENT: RGB = rgb(0xb07a1e);
const CODE_BG: RGB = rgb(0xf1f1f1);

function rgb(hex: number): RGB {
  return [((hex >> 16) & 0xff) / 255, ((hex >> 8) & 0xff) / 255, (hex & 0xff) / 255];
}

function fmt(n: number): string {
  const s = n.toFixed(2);
  return s.endsWith('.00') ? s.slice(0, -3) : s.replace(/0+$/, '').replace(/\.$/, '');
}

function fmtColor(c: RGB): string {
  return `${fmt(c[0])} ${fmt(c[1])} ${fmt(c[2])}`;
}

type FontId = 'F1' | 'F2' | 'F3' | 'F4' | 'F5';

// Standard Adobe AFM glyph widths (per 1000 em) for printable ASCII 0x20..0x7E.
const HELVETICA_WIDTHS: readonly number[] = [
  278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
  556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
  1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
  667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
  333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
  556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584,
];

const HELVETICA_BOLD_WIDTHS: readonly number[] = [
  278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278,
  556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611,
  975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778,
  667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556,
  333, 556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611,
  611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584,
];

// Unicode code points mapped into WinAnsiEncoding byte values (0x80..0x9F).
const WINANSI_MAP: ReadonlyMap<number, number> = new Map([
  [0x20ac, 0x80], // €
  [0x201a, 0x82], // ‚
  [0x0192, 0x83], // ƒ
  [0x201e, 0x84], // „
  [0x2026, 0x85], // …
  [0x2020, 0x86], // †
  [0x2021, 0x87], // ‡
  [0x02c6, 0x88], // ˆ
  [0x2030, 0x89], // ‰
  [0x0160, 0x8a], // Š
  [0x2039, 0x8b], // ‹
  [0x0152, 0x8c], // Œ
  [0x017d, 0x8e], // Ž
  [0x2018, 0x91], // ‘
  [0x2019, 0x92], // ’
  [0x201c, 0x93], // “
  [0x201d, 0x94], // ”
  [0x2022, 0x95], // •
  [0x2013, 0x96], // –
  [0x2014, 0x97], // —
  [0x02dc, 0x98], // ˜
  [0x2122, 0x99], // ™
  [0x0161, 0x9a], // š
  [0x203a, 0x9b], // ›
  [0x0153, 0x9c], // œ
  [0x017e, 0x9e], // ž
  [0x0178, 0x9f], // Ÿ
]);

const WINANSI_WIDTH_REG: ReadonlyMap<number, number> = new Map([
  [0x80, 556],
  [0x82, 222],
  [0x84, 333],
  [0x85, 1000],
  [0x86, 556],
  [0x87, 556],
  [0x89, 1000],
  [0x8b, 333],
  [0x91, 222],
  [0x92, 222],
  [0x93, 333],
  [0x94, 333],
  [0x95, 350],
  [0x96, 556],
  [0x97, 1000],
  [0x99, 1000],
  [0x9b, 333],
]);

const WINANSI_WIDTH_BOLD: ReadonlyMap<number, number> = new Map([
  [0x85, 1000],
  [0x91, 278],
  [0x92, 278],
  [0x93, 500],
  [0x94, 500],
  [0x95, 350],
  [0x96, 556],
  [0x97, 1000],
  [0x99, 1000],
]);

/** Encodes a JS string into single-byte WinAnsi codes; unsupported characters become '?'. */
function toWinAnsi(text: string): string {
  // Replace checkbox symbols from Markdown task lists with readable ASCII equivalents.
  const normalized = text.replace(/☐/g, '[ ]').replace(/☑/g, '[x]').replace(/\t/g, '  ');
  let out = '';
  for (const ch of normalized) {
    const cp = ch.codePointAt(0)!;
    if ((cp >= 0x20 && cp <= 0x7e) || (cp >= 0xa0 && cp <= 0xff)) {
      out += String.fromCharCode(cp);
    } else {
      const mapped = WINANSI_MAP.get(cp);
      out += mapped !== undefined ? String.fromCharCode(mapped) : '?';
    }
  }
  return out;
}

/** Escapes PDF literal string delimiters inside an already WinAnsi-encoded string. */
function pdfLiteral(winAnsi: string): string {
  return `(${winAnsi.replace(/\\/g, '\\\\').replace(/\(/g, '\\(').replace(/\)/g, '\\)')})`;
}

function charWidth(code: number, font: FontId): number {
  if (font === 'F5') return 600;
  const bold = font === 'F2' || font === 'F4';
  if (code >= 0x20 && code <= 0x7e) {
    return (bold ? HELVETICA_BOLD_WIDTHS : HELVETICA_WIDTHS)[code - 0x20];
  }
  const extra = bold ? WINANSI_WIDTH_BOLD.get(code) : WINANSI_WIDTH_REG.get(code);
  return extra ?? 556;
}

function measureWinAnsi(winAnsi: string, font: FontId, fontSize: number): number {
  let total = 0;
  for (let i = 0; i < winAnsi.length; i++) {
    total += charWidth(winAnsi.charCodeAt(i), font);
  }
  return (total / 1000) * fontSize;
}

function fontFor(bold: boolean, italic: boolean, code: boolean): FontId {
  if (code) return 'F5';
  if (bold && italic) return 'F4';
  if (bold) return 'F2';
  if (italic) return 'F3';
  return 'F1';
}

function lineHeightFor(fontSize: number): number {
  return fontSize * 1.2 + 1.5;
}

interface Segment {
  text: string; // WinAnsi-encoded
  font: FontId;
  fontSize: number;
  code: boolean;
  width: number;
}

interface WrappedLine {
  segments: Segment[];
  height: number;
  fontSize: number;
}

interface StyledChunk {
  text: string;
  font: FontId;
  fontSize: number;
  code: boolean;
  isSpace: boolean;
}

function splitLongWord(word: string, font: FontId, fontSize: number, maxWidth: number): string[] {
  const parts: string[] = [];
  let cur = '';
  let curW = 0;
  for (let i = 0; i < word.length; i++) {
    const ch = word[i];
    const w = (charWidth(word.charCodeAt(i), font) / 1000) * fontSize;
    if (cur.length > 0 && curW + w > maxWidth) {
      parts.push(cur);
      cur = ch;
      curW = w;
    } else {
      cur += ch;
      curW += w;
    }
  }
  if (cur.length > 0) parts.push(cur);
  return parts;
}

function wrapStyledText(
  runs: readonly { text: string; bold: boolean; italic: boolean; code: boolean }[],
  baseSize: number,
  maxWidth: number,
  boldAll = false,
): WrappedLine[] {
  const width = Math.max(20, maxWidth);
  const lineH = lineHeightFor(baseSize);
  const lines: WrappedLine[] = [];
  let current: Segment[] = [];
  let curX = 0;

  const pushSegment = (text: string, font: FontId, fontSize: number, code: boolean) => {
    const w = measureWinAnsi(text, font, fontSize);
    const prev = current[current.length - 1];
    if (prev && prev.font === font && prev.fontSize === fontSize && prev.code === code) {
      prev.text += text;
      prev.width += w;
    } else {
      current.push({ text, font, fontSize, code, width: w });
    }
    curX += w;
  };

  const trimTrailingSpaces = (segs: Segment[]) => {
    while (segs.length > 0) {
      const last = segs[segs.length - 1];
      const trimmed = last.text.replace(/ +$/, '');
      if (trimmed.length === 0) {
        segs.pop();
      } else if (trimmed.length !== last.text.length) {
        last.text = trimmed;
        last.width = measureWinAnsi(trimmed, last.font, last.fontSize);
        break;
      } else {
        break;
      }
    }
  };

  const commitLine = () => {
    trimTrailingSpaces(current);
    lines.push({ segments: current, height: lineH, fontSize: baseSize });
    current = [];
    curX = 0;
  };

  for (const run of runs) {
    const font = fontFor(run.bold || boldAll, run.italic, run.code);
    const fontSize = run.code ? Math.max(8, baseSize - 0.8) : baseSize;
    const rawLines = run.text.split('\n');
    for (let li = 0; li < rawLines.length; li++) {
      if (li > 0) commitLine();
      const encoded = toWinAnsi(rawLines[li]);
      const pieces = encoded.match(/ +|[^ ]+/g) ?? [];
      for (const piece of pieces) {
        const chunk: StyledChunk = {
          text: piece,
          font,
          fontSize,
          code: run.code,
          isSpace: piece[0] === ' ',
        };
        if (chunk.isSpace) {
          if (current.length === 0) continue;
          const sw = measureWinAnsi(chunk.text, chunk.font, chunk.fontSize);
          if (curX + sw <= width) {
            pushSegment(chunk.text, chunk.font, chunk.fontSize, chunk.code);
          } else {
            commitLine();
          }
          continue;
        }
        const ww = measureWinAnsi(chunk.text, chunk.font, chunk.fontSize);
        if (curX + ww <= width) {
          pushSegment(chunk.text, chunk.font, chunk.fontSize, chunk.code);
        } else if (current.length > 0 && ww <= width) {
          commitLine();
          pushSegment(chunk.text, chunk.font, chunk.fontSize, chunk.code);
        } else {
          if (current.length > 0) commitLine();
          for (const part of splitLongWord(chunk.text, chunk.font, chunk.fontSize, width)) {
            if (current.length > 0) commitLine();
            pushSegment(part, chunk.font, chunk.fontSize, chunk.code);
          }
        }
      }
    }
  }

  if (current.length > 0 || lines.length === 0) commitLine();
  return lines;
}

function wrapPlainText(text: string, font: FontId, fontSize: number, maxWidth: number): WrappedLine[] {
  const width = Math.max(20, maxWidth);
  const lineH = lineHeightFor(fontSize);
  const rawLines = (text || ' ').split('\n');
  const lines: WrappedLine[] = [];

  for (const raw of rawLines) {
    const encoded = toWinAnsi(raw);
    if (encoded.length === 0) {
      lines.push({ segments: [], height: lineH, fontSize });
      continue;
    }
    const totalW = measureWinAnsi(encoded, font, fontSize);
    if (totalW <= width) {
      lines.push({ segments: [{ text: encoded, font, fontSize, code: false, width: totalW }], height: lineH, fontSize });
      continue;
    }
    // Wrap code/plain lines by character boundary (preferring spaces when possible).
    let pos = 0;
    while (pos < encoded.length) {
      let end = pos;
      let w = 0;
      let lastSpace = -1;
      while (end < encoded.length) {
        const cw = (charWidth(encoded.charCodeAt(end), font) / 1000) * fontSize;
        if (end > pos && w + cw > width) break;
        w += cw;
        if (encoded[end] === ' ') lastSpace = end;
        end++;
      }
      if (end < encoded.length && lastSpace > pos) {
        const slice = encoded.slice(pos, lastSpace);
        lines.push({
          segments: [{ text: slice, font, fontSize, code: false, width: measureWinAnsi(slice, font, fontSize) }],
          height: lineH,
          fontSize,
        });
        pos = lastSpace + 1;
      } else {
        const slice = encoded.slice(pos, end);
        lines.push({
          segments: [{ text: slice, font, fontSize, code: false, width: measureWinAnsi(slice, font, fontSize) }],
          height: lineH,
          fontSize,
        });
        pos = end;
      }
    }
  }
  return lines;
}

class PdfPages {
  readonly streams: string[] = [];
  private stream = '';
  private y = 0;
  private pageNum = 0;
  private activeAccent: RGB | null = null;
  private activeBarTop = 0;
  private readonly title: string;
  private readonly exportedAt: string;

  constructor(title: string, exportedAt: string) {
    this.title = title;
    this.exportedAt = exportedAt;
  }

  private drawRect(x: number, topY: number, w: number, h: number, color: RGB): void {
    this.stream += `q ${fmtColor(color)} rg ${fmt(x)} ${fmt(PAGE_H - topY - h)} ${fmt(w)} ${fmt(h)} re f Q\n`;
  }

  private drawHLine(x1: number, x2: number, topY: number, strokeWidth: number, color: RGB): void {
    const py = PAGE_H - topY;
    this.stream += `q ${fmtColor(color)} RG ${fmt(strokeWidth)} w ${fmt(x1)} ${fmt(py)} m ${fmt(x2)} ${fmt(py)} l S Q\n`;
  }

  private drawTextAt(x: number, baselineTopY: number, winAnsi: string, font: FontId, fontSize: number, color: RGB): void {
    this.stream += `BT /${font} ${fmt(fontSize)} Tf ${fmtColor(color)} rg ${fmt(x)} ${fmt(PAGE_H - baselineTopY)} Td ${pdfLiteral(winAnsi)} Tj ET\n`;
  }

  private flushAccentBar(endY: number): void {
    if (!this.activeAccent || this.pageNum === 0) return;
    const top = this.activeBarTop;
    const bottom = Math.min(endY, BOTTOM);
    if (bottom > top) {
      this.drawRect(MARGIN, top, BAR_W, bottom - top, this.activeAccent);
    }
  }

  private drawFooter(): void {
    const label = `Page ${this.pageNum}`;
    const w = measureWinAnsi(label, 'F1', 9);
    this.drawTextAt((PAGE_W - w) / 2, PAGE_H - MARGIN + 6, label, 'F1', 9, MUTED);
  }

  newPage(): void {
    if (this.pageNum > 0) {
      this.flushAccentBar(this.y);
      this.drawFooter();
      this.streams.push(this.stream);
    }
    this.pageNum++;
    this.stream = '';
    this.y = MARGIN;
    if (this.pageNum === 1) {
      this.drawHeader();
    }
    if (this.activeAccent) {
      this.activeBarTop = this.y;
    }
  }

  private drawHeader(): void {
    const titleLines = wrapPlainText(this.title, 'F2', 18, CONTENT_W);
    for (const line of titleLines) {
      this.drawLine(line, MARGIN, INK);
      this.y += line.height;
    }
    this.y += 4;
    const exp = toWinAnsi(`Exported ${this.exportedAt}`);
    this.drawTextAt(MARGIN, this.y + 9.5, exp, 'F1', 9.5, MUTED);
    this.y += lineHeightFor(9.5) + 8;
    this.drawHLine(MARGIN, PAGE_W - MARGIN, this.y, 0.8, LINE);
    this.y += 14;
  }

  finish(): void {
    if (this.pageNum === 0) this.newPage();
    this.drawFooter();
    this.streams.push(this.stream);
  }

  private ensure(h: number): void {
    if (this.pageNum === 0) this.newPage();
    if (this.y + h > BOTTOM && this.y > MARGIN + 1) this.newPage();
  }

  private drawLine(line: WrappedLine, startX: number, color: RGB): void {
    let x = startX;
    const baseline = this.y + line.fontSize * 0.92;
    for (const seg of line.segments) {
      if (seg.code) {
        this.drawRect(x - 1, this.y + 0.5, seg.width + 2, line.height - 1.5, CODE_BG);
      }
      this.drawTextAt(x, baseline, seg.text, seg.font, seg.fontSize, color);
      x += seg.width;
    }
  }

  private placeLines(
    lines: readonly WrappedLine[],
    x: number,
    color: RGB,
    opts?: {
      marker?: string;
      markerX?: number;
      pad?: number;
      background?: RGB;
      bgLeft?: number;
      bgRight?: number;
    },
  ): void {
    if (this.pageNum === 0) this.newPage();
    const pad = opts?.pad ?? 0;
    this.y += pad;
    let i = 0;
    while (i < lines.length) {
      const lineH = lines[i].height;
      if (this.y + lineH + pad > BOTTOM && this.y > MARGIN + 1) {
        this.newPage();
        continue;
      }
      let end = i;
      let segH = 0;
      while (end < lines.length && this.y + segH + lines[end].height + pad <= BOTTOM) {
        segH += lines[end].height;
        end++;
      }
      if (end === i) {
        segH = lines[i].height;
        end = i + 1;
      }
      if (opts?.background && opts.bgLeft !== undefined && opts.bgRight !== undefined) {
        this.drawRect(opts.bgLeft, this.y - pad, opts.bgRight - opts.bgLeft, segH + pad * 2, opts.background);
      }
      if (opts?.marker !== undefined && opts.markerX !== undefined && i === 0) {
        const markerBaseline = this.y + lines[0].fontSize * 0.92;
        this.drawTextAt(opts.markerX, markerBaseline, toWinAnsi(opts.marker), 'F1', lines[0].fontSize, color);
      }
      for (let k = i; k < end; k++) {
        this.drawLine(lines[k], x, color);
        this.y += lines[k].height;
      }
      i = end;
      if (i < lines.length) this.newPage();
    }
    this.y += pad;
  }

  drawEmpty(): void {
    const lines = wrapPlainText('(No messages)', 'F1', 10.5, CONTENT_W);
    this.placeLines(lines, MARGIN, MUTED);
  }

  private layoutBlock(b: Block): {
    lines: WrappedLine[];
    x: number;
    marker?: string;
    markerX?: number;
    pad: number;
    bg: boolean;
    spaceBefore: number;
    spaceAfter: number;
  } {
    switch (b.kind) {
      case 'paragraph':
        return {
          lines: wrapStyledText(inline(b.text), 10.5, CONTENT_W - INDENT, false),
          x: MARGIN + INDENT,
          pad: 0,
          bg: false,
          spaceBefore: 0,
          spaceAfter: 6,
        };
      case 'heading': {
        const size = b.level === 1 ? 14 : b.level === 2 ? 13 : b.level === 3 ? 12 : 11;
        return {
          lines: wrapStyledText(inline(b.text), size, CONTENT_W - INDENT, true),
          x: MARGIN + INDENT,
          pad: 0,
          bg: false,
          spaceBefore: 3,
          spaceAfter: 4,
        };
      }
      case 'bullet': {
        const left = INDENT + 10 + b.level * 14;
        return {
          lines: wrapStyledText(inline(b.text), 10.5, CONTENT_W - left - 14, false),
          x: MARGIN + left + 14,
          marker: b.marker,
          markerX: MARGIN + left,
          pad: 0,
          bg: false,
          spaceBefore: 0,
          spaceAfter: 2,
        };
      }
      case 'code':
        return {
          lines: wrapPlainText(b.text || ' ', 'F5', 9, CONTENT_W - INDENT - 16),
          x: MARGIN + INDENT + 8,
          pad: 6,
          bg: true,
          spaceBefore: 2,
          spaceAfter: 8,
        };
    }
  }

  drawTurn(turn: ExportTurn, first: boolean): void {
    if (this.pageNum === 0) this.newPage();
    if (!first) {
      // Never leave a divider alone at the bottom of a page.
      if (this.y + 60 > BOTTOM) {
        this.newPage();
      } else {
        this.y += 8;
        this.drawHLine(MARGIN, PAGE_W - MARGIN, this.y, 0.6, LINE);
        this.y += 10;
      }
    }

    const accent = turn.note ? NOTE_ACCENT : turn.user ? USER_ACCENT : ASSISTANT_ACCENT;
    const labelLines = wrapPlainText(turn.speaker, 'F2', 11.5, CONTENT_W - INDENT);
    const labelH = labelLines.reduce((sum, l) => sum + l.height, 0);
    const laidOut = blocks(turn.text).map((b) => this.layoutBlock(b));
    const firstH = laidOut[0] ? laidOut[0].lines.reduce((s, l) => s + l.height, 0) + laidOut[0].pad * 2 : 0;

    // Keep the speaker label with the start of its first block.
    this.ensure(labelH + 4 + Math.min(firstH, 40));

    this.activeAccent = accent;
    this.activeBarTop = this.y;

    this.placeLines(labelLines, MARGIN + INDENT, INK);
    this.y += 3;

    for (const item of laidOut) {
      this.y += item.spaceBefore;
      this.placeLines(item.lines, item.x, INK, {
        marker: item.marker,
        markerX: item.markerX,
        pad: item.pad,
        background: item.bg ? CODE_BG : undefined,
        bgLeft: item.bg ? MARGIN + INDENT : undefined,
        bgRight: item.bg ? PAGE_W - MARGIN : undefined,
      });
      this.y += item.spaceAfter;
    }

    this.flushAccentBar(Math.max(this.activeBarTop + labelH, this.y));
    this.activeAccent = null;
  }
}

function buildPdfBytes(pageStreams: readonly string[]): Uint8Array {
  const objects: string[] = [];
  const addObj = (body: string): number => {
    objects.push(body);
    return objects.length; // 1-indexed object number
  };

  // Reserve slots 1 (Catalog) and 2 (Pages) so font numbers are stable.
  const catalogId = addObj('');
  const pagesId = addObj('');

  const fonts: { id: number; name: FontId; base: string }[] = [
    { id: addObj('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>'), name: 'F1', base: 'Helvetica' },
    { id: addObj('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>'), name: 'F2', base: 'Helvetica-Bold' },
    { id: addObj('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Oblique /Encoding /WinAnsiEncoding >>'), name: 'F3', base: 'Helvetica-Oblique' },
    { id: addObj('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-BoldOblique /Encoding /WinAnsiEncoding >>'), name: 'F4', base: 'Helvetica-BoldOblique' },
    { id: addObj('<< /Type /Font /Subtype /Type1 /BaseFont /Courier /Encoding /WinAnsiEncoding >>'), name: 'F5', base: 'Courier' },
  ];
  const fontDict = fonts.map((f) => `/${f.name} ${f.id} 0 R`).join(' ');

  const pageIds: number[] = [];
  for (const content of pageStreams) {
    const contentId = addObj(`<< /Length ${content.length} >>\nstream\n${content}endstream`);
    const pageId = addObj(
      `<< /Type /Page /Parent ${pagesId} 0 R /MediaBox [0 0 ${PAGE_W} ${PAGE_H}] /Resources << /Font << ${fontDict} >> >> /Contents ${contentId} 0 R >>`,
    );
    pageIds.push(pageId);
  }

  objects[catalogId - 1] = `<< /Type /Catalog /Pages ${pagesId} 0 R >>`;
  objects[pagesId - 1] = `<< /Type /Pages /Kids [${pageIds.map((id) => `${id} 0 R`).join(' ')}] /Count ${pageIds.length} >>`;

  // Header includes the standard 4-byte binary marker comment (0xE2 0xE3 0xCF 0xD3).
  let pdf = '%PDF-1.4\n%\xe2\xe3\xcf\xd3\n';
  const offsets: number[] = [0];
  for (let i = 0; i < objects.length; i++) {
    offsets.push(pdf.length);
    pdf += `${i + 1} 0 obj\n${objects[i]}\nendobj\n`;
  }

  const xrefOffset = pdf.length;
  pdf += `xref\n0 ${objects.length + 1}\n`;
  pdf += '0000000000 65535 f \n';
  for (let i = 1; i <= objects.length; i++) {
    pdf += `${String(offsets[i]).padStart(10, '0')} 00000 n \n`;
  }
  pdf += `trailer\n<< /Size ${objects.length + 1} /Root ${catalogId} 0 R >>\nstartxref\n${xrefOffset}\n%%EOF\n`;

  const bytes = new Uint8Array(pdf.length);
  for (let i = 0; i < pdf.length; i++) {
    bytes[i] = pdf.charCodeAt(i) & 0xff;
  }
  return bytes;
}

/** Renders a conversation as a PDF 1.4 byte array. */
export function renderConversationPdf(
  title: string,
  conversationTurns: readonly ExportTurn[],
  exportedAt: string,
): Uint8Array {
  const pages = new PdfPages(title || 'Untitled conversation', exportedAt);
  conversationTurns.forEach((turn, i) => pages.drawTurn(turn, i === 0));
  if (conversationTurns.length === 0) pages.drawEmpty();
  pages.finish();
  return buildPdfBytes(pages.streams);
}
