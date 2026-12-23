import { describe, expect, it } from 'vitest';
import type { Item } from './agent';
import {
  ASSISTANT_LABEL,
  NOTE_LABEL,
  blocks,
  fileName,
  inline,
  turns,
  userLabel,
} from './conversationExport';

describe('conversationExport fileName', () => {
  it('sanitizes titles and appends local ISO date', () => {
    const d = new Date(2026, 11, 22, 9, 30); // Dec 22, 2026 local
    expect(fileName('My Chat: Plan / Notes?', d)).toBe('My-Chat-Plan-Notes-2026-12-22.pdf');
    expect(fileName('a\\b/c:d*e?f"g<h>i|j\u0007k', d)).toBe('a-b-c-d-e-f-g-h-i-j-k-2026-12-22.pdf');
    expect(fileName('  --..Hello   ---  World..--  ', d)).toBe('Hello-World-2026-12-22.pdf');
  });

  it('caps sanitized base length at 60 characters and trims trailing separators', () => {
    const d = new Date(2026, 0, 5);
    const long = `${'word-'.repeat(20)}end`;
    const result = fileName(long, d);
    const suffix = '-2026-01-05.pdf';
    expect(result.endsWith(suffix)).toBe(true);
    const base = result.slice(0, -suffix.length);
    expect(base.length).toBeLessThanOrEqual(60);
    expect(/[-. ]$/.test(base)).toBe(false);
  });

  it('falls back to Conversation when empty or punctuation-only', () => {
    const d = new Date(2026, 5, 1);
    expect(fileName('', d)).toBe('Conversation-2026-06-01.pdf');
    expect(fileName('   ***///...   ', d)).toBe('Conversation-2026-06-01.pdf');
  });
});

describe('conversationExport speaker labels and turns', () => {
  it('extracts profile name from tagged title or defaults to You', () => {
    expect(userLabel('Alex · Weekend trip')).toBe('Alex');
    expect(userLabel('Plain untagged chat')).toBe('You');
    expect(userLabel('')).toBe('You');
  });

  it('keeps user, assistant, and notice items while skipping tool and empty items', () => {
    const items: Item[] = [
      { id: '1', kind: 'user', text: '  Hello there  ' },
      { id: '2', kind: 'tool', tool: 'read_file', title: 'Read notes.md', state: 'done' },
      { id: '3', kind: 'assistant', text: '   ' },
      { id: '4', kind: 'assistant', text: 'Hi! How can I help?' },
      { id: '5', kind: 'notice', text: 'Model switched', level: 'info' },
      { id: '6', kind: 'user', text: '   ' },
      { id: '7', kind: 'notice', text: '' , level: 'warn' },
    ];
    expect(turns('Alex · Greeting', items)).toEqual([
      { speaker: 'Alex', text: 'Hello there', user: true },
      { speaker: ASSISTANT_LABEL, text: 'Hi! How can I help?' },
      { speaker: NOTE_LABEL, text: 'Model switched', note: true },
    ]);
  });

  it('appends image counts for user items with images', () => {
    const items: Item[] = [
      { id: '1', kind: 'user', text: 'Describe this', images: ['data:image/png;base64,a'] },
      { id: '2', kind: 'user', text: 'Compare', images: ['a', 'b'] },
      { id: '3', kind: 'user', text: '', images: ['a'] },
    ];
    expect(turns('Photo chat', items)).toEqual([
      { speaker: 'You', text: 'Describe this\n[1 image]', user: true },
      { speaker: 'You', text: 'Compare\n[2 images]', user: true },
      { speaker: 'You', text: '[1 image]', user: true },
    ]);
  });
});

describe('conversationExport blocks', () => {
  it('parses headings, paragraphs, lists, checkboxes, blockquotes, rules, and fenced code', () => {
    const md = [
      '# Main Heading #',
      '### Subhead',
      '',
      'First line',
      'second line',
      '',
      '---',
      '',
      '> Quoted text',
      '',
      '- item one',
      '  continued line',
      '  - nested item',
      '1. first numbered',
      '2) second numbered',
      '- [ ] todo item',
      '- [x] done item',
      '',
      '```ts',
      'const x = 1;',
      '  return x;',
      '```',
      '~~~',
      'tilde block',
      '~~~',
    ].join('\n');

    expect(blocks(md)).toEqual([
      { kind: 'heading', text: 'Main Heading', level: 1, marker: '' },
      { kind: 'heading', text: 'Subhead', level: 3, marker: '' },
      { kind: 'paragraph', text: 'First line\nsecond line', level: 0, marker: '' },
      { kind: 'paragraph', text: 'Quoted text', level: 0, marker: '' },
      { kind: 'bullet', text: 'item one\ncontinued line', level: 0, marker: '•' },
      { kind: 'bullet', text: 'nested item', level: 1, marker: '•' },
      { kind: 'bullet', text: 'first numbered', level: 0, marker: '1.' },
      { kind: 'bullet', text: 'second numbered', level: 0, marker: '2)' },
      { kind: 'bullet', text: '☐ todo item', level: 0, marker: '•' },
      { kind: 'bullet', text: '☑ done item', level: 0, marker: '•' },
      { kind: 'code', text: 'const x = 1;\n  return x;', level: 0, marker: '' },
      { kind: 'code', text: 'tilde block', level: 0, marker: '' },
    ]);
  });
});

describe('conversationExport inline', () => {
  it('parses bold, italic, inline code, links, escapes, and mid-word underscores', () => {
    expect(inline('Hello **bold** and *italic* and `code`!')).toEqual([
      { text: 'Hello ', bold: false, italic: false, code: false },
      { text: 'bold', bold: true, italic: false, code: false },
      { text: ' and ', bold: false, italic: false, code: false },
      { text: 'italic', bold: false, italic: true, code: false },
      { text: ' and ', bold: false, italic: false, code: false },
      { text: 'code', bold: false, italic: false, code: true },
      { text: '!', bold: false, italic: false, code: false },
    ]);

    expect(inline('See [Docs](https://example.com "tip") and \\*literal\\* and foo__bar__baz')).toEqual([
      { text: 'See Docs and *literal* and foo__bar__baz', bold: false, italic: false, code: false },
    ]);
  });
});
