import { describe, expect, it } from 'vitest';
import type { Item } from './agent';
import { turns } from './conversationExport';
import { renderConversationPdf } from './conversationPdf';

function toLatin1(bytes: Uint8Array): string {
  let s = '';
  for (let i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
  return s;
}

function verifyXref(bytes: Uint8Array): { text: string; objectCount: number } {
  const text = toLatin1(bytes);
  expect(text.startsWith('%PDF-1.4\n')).toBe(true);
  expect(text.trimEnd().endsWith('%%EOF')).toBe(true);

  const startXrefMatch = /startxref\n(\d+)\n%%EOF\s*$/.exec(text);
  expect(startXrefMatch).not.toBeNull();
  const xrefPos = Number(startXrefMatch![1]);
  expect(text.slice(xrefPos, xrefPos + 5)).toBe('xref\n');

  const headerMatch = /^xref\n0 (\d+)\n/.exec(text.slice(xrefPos));
  expect(headerMatch).not.toBeNull();
  const count = Number(headerMatch![1]);

  let cursor = xrefPos + headerMatch![0].length;
  for (let i = 0; i < count; i++) {
    const entry = text.slice(cursor, cursor + 20);
    expect(entry).toMatch(/^\d{10} \d{5} [fn] \n$/);
    const offset = Number(entry.slice(0, 10));
    const kind = entry[17];
    if (i === 0) {
      expect(kind).toBe('f');
    } else {
      expect(kind).toBe('n');
      expect(text.slice(offset, offset + `${i} 0 obj\n`.length)).toBe(`${i} 0 obj\n`);
    }
    cursor += 20;
  }

  return { text, objectCount: count - 1 };
}

describe('renderConversationPdf', () => {
  it('renders an empty conversation with (No messages) and valid xref', () => {
    const bytes = renderConversationPdf('Empty Chat', [], 'Dec 22, 2026, 6:41 PM');
    const { text } = verifyXref(bytes);
    expect(text).toContain('/MediaBox [0 0 612 792]');
    expect(text).toContain('/Count 1');
    expect(text).toContain('(Empty Chat)');
    expect(text).toContain('(Exported Dec 22, 2026, 6:41 PM)');
    expect(text).toContain('(\\(No messages\\))');
    expect(text).toContain('(Page 1)');
  });

  it('escapes PDF special characters and maps WinAnsi punctuation with ? fallback', () => {
    const items: Item[] = [
      {
        id: '1',
        kind: 'user',
        text: 'Check (parens) and back\\slash — “smart” quotes… plus emoji 😀',
      },
    ];
    const bytes = renderConversationPdf('Alex · Punctuation', turns('Alex · Punctuation', items), 'Dec 22, 2026');
    const { text } = verifyXref(bytes);
    expect(text).toContain('\\(parens\\)');
    expect(text).toContain('back\\\\slash');
    // Em dash (0x97), left/right double quotes (0x93/0x94), ellipsis (0x85), emoji -> '?'
    expect(text).toContain('\x97');
    expect(text).toContain('\x93smart\x94');
    expect(text).toContain('\x85');
    expect(text).toContain('emoji ?');
    expect(text).not.toContain('😀');
  });

  it('produces multiple non-empty pages for a long multi-turn conversation with code blocks', () => {
    const items: Item[] = [];
    for (let i = 1; i <= 10; i++) {
      items.push({
        id: `u-${i}`,
        kind: 'user',
        text: `Turn ${i}: please explain **step ${i}** and show an example using \`fn_${i}()\`.`,
      });
      items.push({
        id: `a-${i}`,
        kind: 'assistant',
        text: [
          `## Section ${i}`,
          '',
          `Here is a detailed explanation for turn ${i}. `.repeat(10),
          '',
          `- First bullet with *emphasis* and \`inline_${i}\``,
          `- Second bullet with extra detail for wrapping across lines. `.repeat(2),
          '',
          '```ts',
          `export function example${i}(input: string): string {`,
          `  const note = "line ${i}";`,
          '  return `${note}: ${input.trim()}`;',
          '}',
          '```',
        ].join('\n'),
      });
    }

    const bytes = renderConversationPdf(
      'Alex · Long Technical Discussion',
      turns('Alex · Long Technical Discussion', items),
      'Dec 22, 2026, 6:41 PM',
    );
    const { text } = verifyXref(bytes);

    const countMatch = /\/Count (\d+)/.exec(text);
    expect(countMatch).not.toBeNull();
    const pageCount = Number(countMatch![1]);
    expect(pageCount).toBeGreaterThan(1);

    // Every page has a non-empty content stream and a Page N footer.
    const streamMatches = [...text.matchAll(/<< \/Length (\d+) >>\nstream\n([\s\S]*?)endstream/g)];
    expect(streamMatches.length).toBe(pageCount);
    for (let i = 0; i < streamMatches.length; i++) {
      const declaredLen = Number(streamMatches[i][1]);
      const body = streamMatches[i][2];
      expect(declaredLen).toBe(body.length);
      expect(declaredLen).toBeGreaterThan(0);
      expect(body).toContain(`(Page ${i + 1})`);
    }
    // Uses shaded code blocks (Courier /F5) and accent bars.
    expect(text).toContain('/F5 ');
    expect(text).toContain('0.95 0.95 0.95 rg');
  });
});
