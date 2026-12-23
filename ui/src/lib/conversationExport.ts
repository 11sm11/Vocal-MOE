// Turning a conversation into the pieces of a formatted PDF (conversationPdf.ts draws them):
// the speaker of each turn, the Markdown blocks of a message, the inline bold/italic/code spans,
// and the file name. Mirrors the Android export logic in plain TypeScript.
import type { Item } from './agent';
import { extractProfileFromTitle } from './profile';

export const ASSISTANT_LABEL = 'Assistant';
export const NOTE_LABEL = 'Note';

/** One turn of the exported conversation: who said it, and its Markdown text. */
export interface ExportTurn {
  speaker: string;
  text: string;
  user?: boolean;
  note?: boolean;
}

/** The label of the person's turns: the name the title is tagged with ("Name · ..."), else "You". */
export function userLabel(title: string): string {
  return extractProfileFromTitle(title) ?? 'You';
}

/**
 * The turns to export, in order: the person's messages, the assistant's answers, and the server's
 * notices. Tool items and empty items are left out, matching the Android export.
 */
export function turns(title: string, items: readonly Item[]): ExportTurn[] {
  const user = userLabel(title);
  const out: ExportTurn[] = [];
  for (const item of items) {
    if (item.kind === 'user') {
      const text = item.text.trim();
      const imageCount = item.images?.length ?? 0;
      const images =
        imageCount === 0
          ? ''
          : `${text ? '\n' : ''}${imageCount === 1 ? '[1 image]' : `[${imageCount} images]`}`;
      if (text || images) out.push({ speaker: user, text: text + images, user: true });
    } else if (item.kind === 'assistant') {
      const text = item.text.trim();
      if (text) out.push({ speaker: ASSISTANT_LABEL, text });
    } else if (item.kind === 'notice') {
      const text = item.text.trim();
      if (text) out.push({ speaker: NOTE_LABEL, text, note: true });
    }
  }
  return out;
}

export type BlockKind = 'paragraph' | 'heading' | 'bullet' | 'code';

/** A block of a message: a paragraph, a heading (level 1-6), a list item, or a code block. */
export interface Block {
  kind: BlockKind;
  text: string;
  level: number;
  marker: string;
}

const FENCE_RE = /^\s{0,3}(```|~~~).*$/;
const HEADING_RE = /^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$/;
const BULLET_RE = /^(\s*)([-*+]|\d{1,3}[.)])\s+(.*)$/;
const RULE_RE = /^\s{0,3}([-*_])(\s*\1){2,}\s*$/;
const QUOTE_RE = /^\s{0,3}>\s?(.*)$/;
const UNCHECKED_RE = /^\[ \]\s*/;
const CHECKED_RE = /^\[[xX]\]\s*/;

/** Splits a message's Markdown into blocks. Code inside a fence is kept as written. */
export function blocks(markdown: string): Block[] {
  const out: Block[] = [];
  const para: string[] = [];
  const flush = () => {
    if (para.length > 0) {
      out.push({ kind: 'paragraph', text: para.join('\n'), level: 0, marker: '' });
      para.length = 0;
    }
  };

  const lines = markdown.replace(/\r\n/g, '\n').replace(/\r/g, '\n').split('\n');
  let i = 0;
  while (i < lines.length) {
    const line = lines[i];
    const fence = FENCE_RE.exec(line);
    if (fence) {
      flush();
      const mark = fence[1];
      const code: string[] = [];
      i++;
      while (i < lines.length && !lines[i].trimStart().startsWith(mark)) {
        code.push(lines[i]);
        i++;
      }
      i++; // past the closing fence, if there is one
      out.push({
        kind: 'code',
        text: code.join('\n').replace(/\n+$/, ''),
        level: 0,
        marker: '',
      });
      continue;
    }
    if (line.trim() === '') {
      flush();
      i++;
      continue;
    }
    if (RULE_RE.test(line)) {
      flush();
      i++;
      continue;
    }
    const heading = HEADING_RE.exec(line);
    if (heading) {
      flush();
      out.push({ kind: 'heading', text: heading[2], level: heading[1].length, marker: '' });
      i++;
      continue;
    }
    const bullet = BULLET_RE.exec(line);
    if (bullet) {
      flush();
      const depth = Math.floor(bullet[1].replace(/\t/g, '  ').length / 2);
      const m = bullet[2];
      const marker = m[0] >= '0' && m[0] <= '9' ? m : '•';
      const text = bullet[3].replace(UNCHECKED_RE, '☐ ').replace(CHECKED_RE, '☑ ');
      out.push({ kind: 'bullet', text, level: Math.min(depth, 4), marker });
      i++;
      while (
        i < lines.length &&
        lines[i].trim() !== '' &&
        lines[i].startsWith('  ') &&
        !BULLET_RE.test(lines[i]) &&
        !FENCE_RE.test(lines[i])
      ) {
        const last = out[out.length - 1];
        last.text = `${last.text}\n${lines[i].trim()}`;
        i++;
      }
      continue;
    }
    const quote = QUOTE_RE.exec(line);
    para.push(quote ? quote[1] : line.trim());
    i++;
  }
  flush();
  return out;
}

/** A run of inline text with its style. */
export interface Span {
  text: string;
  bold: boolean;
  italic: boolean;
  code: boolean;
}

const LINK_RE = /!?\[([^\]]*)]\(([^)\s]+)(?:\s+"[^"]*")?\)/g;

function isLetterOrDigit(ch: string): boolean {
  return /[A-Za-z0-9]/.test(ch);
}

/** Splits inline Markdown into styled runs: **bold**, *italic*, `code`, and [text](url) as its text. */
export function inline(text: string): Span[] {
  const plain = text.replace(LINK_RE, (_m, label: string, url: string) => label || url);
  const out: Span[] = [];
  let buf = '';
  let bold = false;
  let italic = false;

  const flush = () => {
    if (buf.length > 0) {
      out.push({ text: buf, bold, italic, code: false });
      buf = '';
    }
  };

  let i = 0;
  while (i < plain.length) {
    const c = plain[i];
    if (c === '`') {
      const end = plain.indexOf('`', i + 1);
      if (end > i + 1) {
        flush();
        out.push({ text: plain.slice(i + 1, end), bold, italic, code: true });
        i = end + 1;
        continue;
      }
    }
    if (c === '\\' && i + 1 < plain.length && !isLetterOrDigit(plain[i + 1])) {
      buf += plain[i + 1];
      i += 2;
      continue;
    }
    if ((c === '*' || c === '_') && i + 1 < plain.length && plain[i + 1] === c) {
      const wordInside = c === '_' && i > 0 && isLetterOrDigit(plain[i - 1]) && !bold;
      if (!wordInside) {
        flush();
        bold = !bold;
        i += 2;
        continue;
      }
    }
    if (
      c === '*' &&
      !(i > 0 && plain[i - 1] === ' ' && (i + 1 >= plain.length || plain[i + 1] === ' '))
    ) {
      const closes = italic && i > 0 && plain[i - 1] !== ' ';
      const opens = !italic && i + 1 < plain.length && plain[i + 1] !== ' ' && plain[i + 1] !== '*';
      if (closes || opens) {
        flush();
        italic = !italic;
        i++;
        continue;
      }
    }
    buf += c;
    i++;
  }
  flush();
  return out;
}

function trimEdgeChars(s: string): string {
  return s.replace(/^[-. ]+|[-. ]+$/g, '');
}

/** Local YYYY-MM-DD date string. */
export function localIsoDate(date: Date = new Date()): string {
  const y = String(date.getFullYear()).padStart(4, '0');
  const m = String(date.getMonth() + 1).padStart(2, '0');
  const d = String(date.getDate()).padStart(2, '0');
  return `${y}-${m}-${d}`;
}

/** "My-Chat-2026-12-22.pdf": the title made safe for a file name, then the local date. */
export function fileName(title: string, date: Date = new Date()): string {
  // eslint-disable-next-line no-control-regex
  let base = title
    .replace(/[\\/:*?"<>|\u0000-\u001f\u007f]/g, ' ')
    .replace(/\s+/g, '-')
    .replace(/-{2,}/g, '-');
  base = trimEdgeChars(base);
  if (base.length > 60) base = trimEdgeChars(base.slice(0, 60));
  if (!base) base = 'Conversation';
  return `${base}-${localIsoDate(date)}.pdf`;
}
