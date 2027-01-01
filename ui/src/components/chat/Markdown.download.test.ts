// @vitest-environment jsdom
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { renderMarkdown } from '../../lib/markdown';
import { addCodeBlockBars } from '../../lib/codeBlocks';

// The Download button beside Copy on every code block: what it saves and under which name.

afterEach(() => {
  document.body.innerHTML = '';
  vi.restoreAllMocks();
});

function render(markdown: string): HTMLElement {
  const host = document.createElement('div');
  host.innerHTML = renderMarkdown(markdown);
  document.body.appendChild(host);
  addCodeBlockBars(host, () => {});
  return host;
}

function captureDownloads(): { names: string[]; blobs: Blob[] } {
  const names: string[] = [];
  const blobs: Blob[] = [];
  URL.createObjectURL = vi.fn((b: Blob) => {
    blobs.push(b);
    return 'blob:test';
  }) as typeof URL.createObjectURL;
  URL.revokeObjectURL = vi.fn();
  vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(function (this: HTMLAnchorElement) {
    names.push(this.download);
  });
  return { names, blobs };
}

describe('code block Download button', () => {
  it('sits beside Copy on every code block', () => {
    const host = render('\u0060\u0060\u0060python\nprint(1)\n\u0060\u0060\u0060\n\ntext\n\n\u0060\u0060\u0060\nplain\n\u0060\u0060\u0060\n');
    const blocks = host.querySelectorAll('.code-block');
    expect(blocks.length).toBe(2);
    for (const b of blocks) {
      const labels = [...b.querySelectorAll('.code-buttons button')].map((x) => x.textContent?.trim());
      expect(labels.indexOf('Copy')).toBeGreaterThanOrEqual(0);
      expect(labels.indexOf('Download')).toBe(labels.indexOf('Copy') + 1);
    }
    const dl = blocks[0].querySelector('button[aria-label="Download"]');
    expect(dl).not.toBeNull();
    expect(dl?.getAttribute('title')).toBe('Download');
    // Adding the bars again (a streamed update) does not add a second Download.
    addCodeBlockBars(host, () => {});
    expect(host.querySelectorAll('button[aria-label="Download"]').length).toBe(2);
  });

  it('keeps Run in Preview on an HTML block, before Copy and Download', () => {
    const host = render('\u0060\u0060\u0060html\n<p>hi</p>\n\u0060\u0060\u0060\n');
    const buttons = [...host.querySelectorAll('.code-buttons button')];
    expect(buttons.length).toBe(3);
    expect(buttons[0].classList.contains('code-run')).toBe(true);
    expect(buttons[1].textContent?.trim()).toBe('Copy');
    expect(buttons[2].textContent?.trim()).toBe('Download');
  });

  it('downloads the raw code under the name for its language', async () => {
    const got = captureDownloads();
    const host = render('\u0060\u0060\u0060html\n<p>hi</p>\n\u0060\u0060\u0060\n\n\u0060\u0060\u0060python\nprint(1)\n\u0060\u0060\u0060\n');
    for (const dl of host.querySelectorAll<HTMLButtonElement>('button[aria-label="Download"]')) dl.click();
    expect(got.names).toEqual(['index.html', 'code.py']);
    expect(await got.blobs[0].text()).toBe('<p>hi</p>');
    expect(await got.blobs[1].text()).toBe('print(1)');
  });
});

describe('/remote code block Download button', () => {
  const remote = readFileSync(resolve(__dirname, '../../../../server/remote.html'), 'utf8');

  it('offers Copy and Download on a code block and downloads it under the name for its language', async () => {
    expect(remote).toContain('data-download-code="');
    const start = remote.indexOf('var CODE_FILE_NAMES');
    const end = remote.indexOf('function copyText(text)');
    expect(start).toBeGreaterThan(0);
    expect(end).toBeGreaterThan(start);
    const api = new Function(
      remote.slice(start, end) + '\nreturn { codeFileName: codeFileName, downloadText: downloadText };',
    )() as { codeFileName: (l: string) => string; downloadText: (n: string, t: string) => void };
    expect(api.codeFileName('python')).toBe('code.py');
    expect(api.codeFileName('HTML')).toBe('index.html');
    expect(api.codeFileName('powershell')).toBe('script.ps1');
    expect(api.codeFileName('')).toBe('snippet.txt');
    const got = captureDownloads();
    api.downloadText(api.codeFileName('sh'), 'echo hi\n');
    expect(got.names).toEqual(['script.sh']);
    expect(await got.blobs[0].text()).toBe('echo hi\n');
  });

  it('puts Download right after Copy in the code block header', () => {
    const header = remote.slice(remote.indexOf('<div class="code-header">'), remote.indexOf('<div class="code-header">') + 700);
    expect(header.indexOf('data-copy-code')).toBeGreaterThan(0);
    expect(header.indexOf('data-download-code')).toBeGreaterThan(header.indexOf('data-copy-code'));
    expect(remote).toContain('querySelectorAll("[data-download-code]")');
  });
});
