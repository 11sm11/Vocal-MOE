import { describe, expect, it } from 'vitest';
import type { Item } from './agent';
import { agentApi } from './agentApi';
import { PreviewAutoOpen, isHtmlWrite, isRunnableBlock, previewRequest } from './previewAuto';

const tool = (id: string, name: string, state: string, extra: Record<string, unknown> = {}): Item =>
  ({ id, kind: 'tool', tool: name, title: name, state, ...extra }) as unknown as Item;

describe('previewRequest', () => {
  it('reads a finished open_preview call', () => {
    const it = tool('t1', 'open_preview', 'done', {
      file: 'pages/app.html',
      args: { path: 'pages/app.html', title: 'My app' },
      result: JSON.stringify({ path: 'pages/app.html', kind: 'html', title: 'My app', message: 'Opened preview for pages/app.html (html)' }),
    });
    expect(previewRequest(it)).toEqual({ path: 'pages/app.html', title: 'My app' });
  });
  it('takes the title from the result, and drops one that is only the file name', () => {
    const fromResult = tool('t1', 'open_preview', 'done', { file: 'a.png', result: '{"path":"a.png","kind":"image","title":"Chart"}' });
    expect(previewRequest(fromResult)).toEqual({ path: 'a.png', title: 'Chart' });
    const plain = tool('t2', 'open_preview', 'done', { file: 'img/a.png', result: '{"title":"a.png"}' });
    expect(previewRequest(plain)).toEqual({ path: 'img/a.png', title: '' });
  });
  it('ignores other calls, unfinished or failed ones, and ones without a file', () => {
    expect(previewRequest(tool('t1', 'read_file', 'done', { file: 'a.html' }))).toBeNull();
    expect(previewRequest(tool('t2', 'open_preview', 'running', { file: 'a.html' }))).toBeNull();
    expect(previewRequest(tool('t3', 'open_preview', 'error'))).toBeNull();
    expect(previewRequest(tool('t4', 'open_preview', 'done'))).toBeNull();
  });
});

describe('isHtmlWrite', () => {
  it('is a finished write_file of an .html or .htm file', () => {
    expect(isHtmlWrite(tool('w1', 'write_file', 'done', { file: 'site/index.html' }))).toBe(true);
    expect(isHtmlWrite(tool('w2', 'write_file', 'done', { file: 'A.HTM' }))).toBe(true);
    expect(isHtmlWrite(tool('w3', 'write_file', 'done', { file: 'main.cpp' }))).toBe(false);
    expect(isHtmlWrite(tool('w4', 'write_file', 'waiting', { file: 'index.html' }))).toBe(false);
  });
});

describe('PreviewAutoOpen', () => {
  const done = tool('p1', 'open_preview', 'done', { file: 'a.html' });
  it('does not open history loaded with the conversation', () => {
    const a = new PreviewAutoOpen();
    expect(a.update('c1', true, [])).toBeNull();
    expect(a.update('c1', false, [done])).toBeNull();
    expect(a.update('c1', false, [done])).toBeNull();
  });
  it('opens a call that finishes while the conversation is open, once', () => {
    const a = new PreviewAutoOpen();
    a.update('c1', true, []);
    a.update('c1', false, []);
    const running = tool('p2', 'open_preview', 'running');
    expect(a.update('c1', false, [running])).toBeNull();
    expect(a.update('c1', false, [tool('p2', 'open_preview', 'done', { file: 'b.png' })])).toEqual({ path: 'b.png', title: '' });
    expect(a.update('c1', false, [tool('p2', 'open_preview', 'done', { file: 'b.png' })])).toBeNull();
  });
  it('does not open the history of a conversation switched to', () => {
    const a = new PreviewAutoOpen();
    a.update('c1', false, []);
    expect(a.update('c2', true, [])).toBeNull();
    expect(a.update('c2', false, [done])).toBeNull();
  });
});

describe('preview URL', () => {
  it('names the conversation and the path, encoded', () => {
    expect(agentApi.fileUrl('c 1', 'pages/my app.html')).toBe('api/conversations/c%201/file?path=pages%2Fmy%20app.html');
  });
});

describe('isRunnableBlock', () => {
  it('is an html, htm or svg block',
    () => {
      expect(isRunnableBlock('html', '<p>x</p>')).toBe(true);
      expect(isRunnableBlock('HTM', '')).toBe(true);
      expect(isRunnableBlock('svg', '<svg></svg>')).toBe(true);
    });
  it('is an unlabelled block that opens a page or an SVG', () => {
    expect(isRunnableBlock('', '<!DOCTYPE html>\n<html></html>')).toBe(true);
    expect(isRunnableBlock('', '  <html lang="en">')).toBe(true);
    expect(isRunnableBlock('', '<svg viewBox="0 0 1 1">')).toBe(true);
    expect(isRunnableBlock('', 'hello')).toBe(false);
  });
  it('is not a block in another language', () => {
    expect(isRunnableBlock('js', '<html>')).toBe(false);
    expect(isRunnableBlock('cpp', 'int main() {}')).toBe(false);
  });
});
