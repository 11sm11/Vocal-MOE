import { describe, expect, it } from 'vitest';
import { chunkPdfPages, chunkPlainText } from './ragChunker';
import { spliceRagPrompt, type RetrievedChunk } from './ragPrompt';
import {
  ANCHOR_CONTEXT_PREFIX,
  extractStructuralAnchors,
  filterNoisyChunks,
  isNoisyChunk,
  splitAnchorContext,
} from './ragSalience';

function rnd(n: number, alphabet: string, seed = 7): string {
  let s = seed >>> 0;
  let out = '';
  for (let i = 0; i < n; i++) {
    s = (Math.imul(s, 1664525) + 1013904223) >>> 0;
    out += alphabet[(s >>> 16) % alphabet.length];
  }
  return out;
}
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
const HEX = '0123456789abcdef';

const lockfile = Array.from(
  { length: 6 },
  (_, i) =>
    `    "node_modules/pkg${i}": {\n      "version": "1.2.${i}",\n      "resolved": "https://registry.npmjs.org/pkg${i}/-/pkg${i}-1.2.${i}.tgz",\n      "integrity": "sha512-${rnd(86, B64, i + 1)}=="\n    },`,
).join('\n');
const cargoLock = Array.from(
  { length: 5 },
  (_, i) => `[[package]]\nname = "crate${i}"\nversion = "0.1.${i}"\nchecksum = "${rnd(64, HEX, i + 11)}"\n`,
).join('\n');
const base64Blob = rnd(600, B64).replace(/(.{64})/g, '$1\n');
const hexDump = Array.from(
  { length: 20 },
  (_, i) => `${(i * 16).toString(16).padStart(8, '0')}  ${rnd(16, HEX, i + 3).replace(/(..)(?=.)/g, '$1 ')}  |................|`,
).join('\n');
const hexBlob = rnd(600, HEX, 5);
const minifiedJs =
  '!function(e,t){"object"==typeof exports&&"undefined"!=typeof module?t(exports):"function"==typeof define&&define.amd?define(["exports"],t):t((e="undefined"!=typeof globalThis?globalThis:e||self).Lib={})}(this,function(e){"use strict";' +
  'var n=function(e,t){return e.map(function(n){return n*t})},r={a:1,b:[1,2,3],c:"str"};e.n=n,e.r=r,Object.defineProperty(e,"__esModule",{value:!0})});';
const minifiedCss = '.a{display:flex;align-items:center;justify-content:space-between;margin:0;padding:0}.b{color:#fff;background:#000;border:1px solid #ccc}'.repeat(6);

const prose =
  'The quick brown fox jumps over the lazy dog while the sun sets behind the hills. It was a quiet evening and the village lights came on one by one. '.repeat(
    5,
  );
const markdown =
  '# User Guide\n\nWelcome to the guide. This section explains how to get started.\n\n## Installation\n\n- Download the installer\n- Run it and follow the prompts\n\n| Option | Default |\n|---|---|\n| Threads | 4 |\n| Cache | on |\n'.repeat(
    3,
  );
const pdfText =
  'Section 2. Payment Terms. The Buyer shall pay the Seller within thirty (30) days of receipt of invoice. Late payments accrue interest at 1.5% per month. '.repeat(4);
const table = 'Name        Qty    Price\nApples      10     1.20\nOranges     5      0.80\nBananas     12     0.50\nPears       7      1.10\n'.repeat(5);
const tsCode = `import { foo } from './foo';

export interface Options {
  size: number;
  name: string;
}

export const API_KEY = '550e8400-e29b-41d4-a716-446655440000';

export function compute(opts: Options): number {
  const total = opts.size * 2;
  return total + opts.name.length;
}
`.repeat(2);
const jsCode = `const session_id = '3f2504e0-4f89-11d3-9a0c-0305e82c3301';

function loadUser(id) {
  return fetch('/api/users/' + id).then((r) => r.json());
}

module.exports = { loadUser, session_id };
`.repeat(3);
const pyCode = 'import os\n\nclass Loader:\n    def load(self, path):\n        with open(path) as f:\n            return f.read()\n\nMAX_RETRY_COUNT = 5\n'.repeat(3);
const cppCode = '#include <vector>\n\nstruct Point {\n    int x;\n    int y;\n};\n\nint add(int a, int b) {\n    return a + b;\n}\n'.repeat(4);
const rustCode = 'pub struct Config {\n    pub name: String,\n}\n\nimpl Config {\n    pub fn new(name: &str) -> Self {\n        Self { name: name.to_string() }\n    }\n}\n'.repeat(3);
const goCode = 'package main\n\ntype Server struct {\n\tAddr string\n}\n\nfunc (s *Server) Start() error {\n\treturn nil\n}\n'.repeat(3);
const jsonConfig = JSON.stringify(
  { name: 'app', version: '1.0.0', scripts: { build: 'vite build', test: 'vitest run' }, dependencies: { svelte: '^5.0.0', marked: '^18.0.0' } },
  null,
  2,
).repeat(2);

describe('noise gate', () => {
  it('drops lockfile hashes, base64 blobs, hex dumps and minified bundles', () => {
    expect(isNoisyChunk(lockfile)).toBe(true);
    expect(isNoisyChunk(cargoLock)).toBe(true);
    expect(isNoisyChunk(base64Blob)).toBe(true);
    expect(isNoisyChunk(hexDump)).toBe(true);
    expect(isNoisyChunk(hexBlob)).toBe(true);
    expect(isNoisyChunk(minifiedJs)).toBe(true);
    expect(isNoisyChunk(minifiedCss)).toBe(true);
  });

  it('keeps prose, Markdown, PDF text, tables, JSON configs and clean source code', () => {
    for (const clean of [prose, markdown, pdfText, table, jsonConfig, tsCode, jsCode, pyCode, cppCode, rustCode, goCode]) {
      expect(isNoisyChunk(clean)).toBe(false);
    }
  });

  it('does not drop code that contains a single UUID or API key constant', () => {
    const code = `export const SERVICE_TOKEN = 'ghp_${rnd(36, B64, 9)}';\n` + tsCode;
    expect(isNoisyChunk(code)).toBe(false);
    const chunks = chunkPlainText('keys.ts', code);
    expect(chunks.some((c) => c.text.includes('SERVICE_TOKEN'))).toBe(true);
    expect(chunks.some((c) => c.text.includes('550e8400-e29b-41d4-a716-446655440000'))).toBe(true);
  });

  it('never drops short notes', () => {
    expect(isNoisyChunk('Meet Sam at 5.')).toBe(false);
    expect(isNoisyChunk(rnd(120, B64))).toBe(false);
  });

  it('keeps order and falls back to the original chunks when everything is noisy', () => {
    const mixed = [{ text: prose }, { text: base64Blob }, { text: tsCode }, { text: hexDump }];
    expect(filterNoisyChunks(mixed).map((c) => c.text)).toEqual([prose, tsCode]);
    const allNoisy = [{ text: base64Blob }, { text: hexDump }];
    expect(filterNoisyChunks(allNoisy)).toEqual(allNoisy);
  });
});

describe('structural anchors', () => {
  it('extracts code definitions across TS/JS, Python, C++ and Rust', () => {
    const ts = extractStructuralAnchors(tsCode).map((a) => a.text);
    expect(ts).toContain('export interface Options {');
    expect(ts).toContain('export function compute(opts: Options): number {');
    expect(ts.some((a) => a.startsWith('export const API_KEY'))).toBe(true);
    expect(ts).not.toContain('const total = opts.size * 2;');

    const js = extractStructuralAnchors(jsCode).map((a) => a.text);
    expect(js).toContain('function loadUser(id) {');

    const py = extractStructuralAnchors(pyCode).map((a) => a.text);
    expect(py).toContain('class Loader:');
    expect(py).toContain('def load(self, path):');
    expect(py).toContain('MAX_RETRY_COUNT = 5');

    const cpp = extractStructuralAnchors(cppCode).map((a) => a.text);
    expect(cpp).toContain('struct Point {');
    expect(cpp).toContain('int add(int a, int b) {');

    const rust = extractStructuralAnchors(rustCode).map((a) => a.text);
    expect(rust).toContain('pub struct Config {');
    expect(rust).toContain('pub fn new(name: &str) -> Self {');
  });

  it('extracts Markdown headings, setext headings and labeled values from prose', () => {
    const doc = 'Release Notes\n=============\n\nVersion: 2.4.1\nAuthor: Jane Doe\n\n## Upgrade steps\n\nDo the thing.\n';
    const anchors = extractStructuralAnchors(doc);
    expect(anchors.map((a) => a.text)).toEqual(['Release Notes', 'Version: 2.4.1', 'Author: Jane Doe', 'Upgrade steps']);
    expect(anchors[0].line).toBe(1);
    expect(anchors[3].kind).toBe('heading');
  });

  it('bounds the number and length of anchors', () => {
    const many = Array.from({ length: 300 }, (_, i) => `## Heading number ${i} ${'x'.repeat(300)}`).join('\n\n');
    const anchors = extractStructuralAnchors(many);
    expect(anchors.length).toBeLessThanOrEqual(40);
    for (const a of anchors) expect(a.text.length).toBeLessThanOrEqual(160);
  });
});

describe('ragChunker integration', () => {
  it('drops noisy chunks from plain text and renumbers the kept chunks in order', () => {
    const doc = `# Report\n\n${prose}\n\n${base64Blob}\n${prose}\n\n## End\n\nClosing remarks for the report go here.\n`;
    const chunks = chunkPlainText('report.md', doc);
    expect(chunks.length).toBeGreaterThan(1);
    expect(chunks.some((c) => isNoisyChunk(splitAnchorContext(c.text).body))).toBe(false);
    expect(chunks.map((c) => c.chunkIndex)).toEqual(chunks.map((_, i) => i));
    expect(chunks.some((c) => c.text.includes('Closing remarks'))).toBe(true);
  });

  it('drops noisy PDF chunks while keeping page citations', () => {
    const chunks = chunkPdfPages('doc.pdf', [
      { pageNumber: 1, text: pdfText },
      { pageNumber: 2, text: `${rnd(1400, B64, 4).replace(/(.{76})/g, '$1\n')}` },
      { pageNumber: 3, text: 'Final summary on page three.' },
    ]);
    expect(chunks.some((c) => c.pageNumber === 2)).toBe(false);
    expect(chunks.some((c) => c.pageNumber === 1)).toBe(true);
    const p3 = chunks.filter((c) => c.pageNumber === 3);
    expect(p3).toHaveLength(1);
    expect(p3[0].citationAnchor).toBe('#page=3');
  });

  it('keeps a document whose chunks are all unusual high-entropy text', () => {
    const chunks = chunkPlainText('blob.txt', rnd(3000, B64, 21).replace(/(.{64})/g, '$1\n'));
    expect(chunks.length).toBeGreaterThan(0);
    const pdf = chunkPdfPages('blob.pdf', [{ pageNumber: 1, text: hexBlob + hexBlob }]);
    expect(pdf.length).toBeGreaterThan(0);
  });

  it('attaches heading context to later chunks that do not contain the heading', () => {
    const doc = `## Installation\n\n${prose}\n${prose}`;
    const chunks = chunkPlainText('guide.md', doc, 300, 60);
    const later = chunks.slice(1);
    expect(later.some((c) => c.text.startsWith(`${ANCHOR_CONTEXT_PREFIX}Installation\n`))).toBe(true);
    expect(chunks[0].text.startsWith(ANCHOR_CONTEXT_PREFIX)).toBe(false);
    for (const c of chunks) {
      const { context } = splitAnchorContext(c.text);
      expect(context.join('').length).toBeLessThanOrEqual(240);
    }
  });

  it('attaches a definition split across a chunk boundary', () => {
    const filler = 'Some explanatory text that goes on for a while before the definition appears here. ';
    const def = 'export function calculateMonthlyPaymentSchedule(principal: number, rate: number): number {';
    // Build a document where a chunk boundary falls inside the definition line.
    let found = false;
    for (let pad = 0; pad < 300 && !found; pad += 7) {
      const doc = `${filler.repeat(3)}${'z'.repeat(pad)}\n${def}\n  return principal * rate;\n}\n${filler.repeat(3)}`;
      const chunks = chunkPlainText('loan.ts', doc, 300, 40);
      const carriers = chunks.filter((c) => splitAnchorContext(c.text).context.includes(def));
      if (carriers.length > 0) {
        found = true;
        for (const c of carriers) expect(splitAnchorContext(c.text).body.includes(def)).toBe(false);
      }
    }
    expect(found).toBe(true);
  });

  it('leaves ordinary documents without anchors unchanged', () => {
    const lines = Array.from({ length: 20 }, (_, i) => `Line ${i + 1}: quick brown fox jumps over the lazy dog.`);
    const chunks = chunkPlainText('notes.txt', lines.join('\n'), 200, 50);
    for (const c of chunks) expect(c.text.startsWith(ANCHOR_CONTEXT_PREFIX)).toBe(false);
  });
});

describe('ragPrompt integration', () => {
  const mk = (id: string, text: string): RetrievedChunk => ({
    id,
    documentId: 'd1',
    text,
    sourceFileName: 'guide.md',
    sourceType: 'TEXT',
    pageNumber: null,
    startLine: 1,
    endLine: 5,
    citationAnchor: '#L1-5',
    score: 0.9,
  });

  it('deduplicates repeated anchor context across retrieved chunks', () => {
    const chunks = [
      mk('a', 'Context: Installation\nStep one is to download the installer.'),
      mk('b', 'Context: Installation\nStep two is to run the installer.'),
    ];
    const out = spliceRagPrompt('How do I install?', chunks);
    expect(out.match(/Context: Installation/g)).toHaveLength(1);
    expect(out).toContain('Step two is to run the installer.');
  });

  it('drops anchor context already present verbatim in another retrieved chunk', () => {
    const chunks = [
      mk('a', '## Installation\nDownload the installer first.'),
      mk('b', 'Context: Installation\nThen run the installer and follow the prompts.'),
    ];
    const out = spliceRagPrompt('How do I install?', chunks);
    expect(out).not.toContain('Context: Installation');
    expect(out).toContain('Then run the installer');
  });

  it('leaves prompts without anchor context byte-identical', () => {
    const chunks = [mk('a', 'Plain excerpt one.'), mk('b', 'Plain excerpt two.')];
    const out = spliceRagPrompt('Q?', chunks);
    expect(out).toBe(
      [
        'Use the following retrieved document excerpts to answer the question. Cite sources using [1], [2], etc.',
        '',
        '[1] guide.md (L1-5)\nPlain excerpt one.',
        '[2] guide.md (L1-5)\nPlain excerpt two.',
        '',
        'Question: Q?',
      ].join('\n'),
    );
  });
});
