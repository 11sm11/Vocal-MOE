// @vitest-environment jsdom
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { auth } from './auth';
import { acquireGeneratedImage, generatedImageFile } from './generatedImageCache';
import { chatImagesAvailable, imageGen, imageGenAvailable } from './imageGen';
import { renderMarkdown } from './markdown';
import { markdownImages } from './markdownImages';

const tick = async () => {
  for (let i = 0; i < 12; i++) await new Promise((r) => setTimeout(r, 0));
};

describe('generated images over the network', () => {
  let calls: { path: string; init: RequestInit }[];
  let created: string[];
  let revoked: string[];

  beforeEach(() => {
    calls = [];
    created = [];
    revoked = [];
    auth.set('test-chat-password');
    vi.stubGlobal('fetch', async (path: string, init: RequestInit = {}) => {
      calls.push({ path: String(path), init });
      if (String(path).includes('/file/')) {
        if (String(path).includes('missing')) return new Response('{}', { status: 404 });
        return new Response(new Blob(['png'], { type: 'image/png' }), { status: 200, headers: { 'Content-Type': 'image/png' } });
      }
      if (String(path).includes('/chat/')) return new Response(JSON.stringify([{ id: 'i1', file: 'a.png', prompt: 'cat', after: '' }]));
      return new Response(JSON.stringify({ ok: true, file: 'a.png', id: 'i1', after: '' }));
    });
    Object.defineProperty(URL, 'createObjectURL', {
      configurable: true,
      writable: true,
      value: vi.fn(() => {
        const url = 'blob:test-' + (created.length + 1);
        created.push(url);
        return url;
      }),
    });
    Object.defineProperty(URL, 'revokeObjectURL', {
      configurable: true,
      writable: true,
      value: vi.fn((url: string) => revoked.push(url)),
    });
  });

  afterEach(async () => {
    await tick();
    auth.set('');
    vi.unstubAllGlobals();
    document.body.innerHTML = '';
  });

  it('shares authenticated image requests and revokes the blob after the last user', async () => {
    const a = acquireGeneratedImage('a.png');
    const b = acquireGeneratedImage('a.png');
    expect(await a.promise).toBe('blob:test-1');
    expect(await b.promise).toBe('blob:test-1');
    expect(calls).toHaveLength(1);
    expect(calls[0].path).toBe('api/generated-images/file/a.png');
    expect(new Headers(calls[0].init.headers).get('Authorization')).toBe('Bearer test-chat-password');
    a.release();
    await tick();
    expect(revoked).toEqual([]);
    b.release();
    await tick();
    expect(revoked).toEqual(['blob:test-1']);
  });

  it('does not reuse an image cached under another key and retries failed loads', async () => {
    const a = acquireGeneratedImage('a.png');
    await a.promise;
    auth.set('test-network-key');
    const b = acquireGeneratedImage('a.png');
    await b.promise;
    expect(new Headers(calls[1].init.headers).get('Authorization')).toBe('Bearer test-network-key');
    a.release();
    b.release();

    const missing = acquireGeneratedImage('missing.png');
    await expect(missing.promise).rejects.toThrow();
    missing.release();
    const retry = acquireGeneratedImage('missing.png');
    await expect(retry.promise).rejects.toThrow();
    retry.release();
    expect(calls.filter((c) => c.path.includes('missing'))).toHaveLength(2);
  });

  it('loads generated Markdown images and links with authentication, leaving other images out', async () => {
    const host = document.createElement('div');
    const html = renderMarkdown(
      '![cat](/api/generated-images/file/a.png)\n\n[save](/api/generated-images/file/a.png)\n\n' +
        '![outside](https://evil.example/a.png) ![other](/api/plan) <img data-generated-image="b.png" src="https://evil.example/b.png">',
    );
    host.innerHTML = html;
    document.body.appendChild(host);
    expect(host.querySelector('img')?.getAttribute('src')).toBeNull();
    const action = markdownImages(host, html);
    await tick();
    expect(host.querySelectorAll('img')).toHaveLength(1);
    expect(host.querySelector('img')?.getAttribute('src')).toBe('blob:test-1');
    expect(host.querySelector('a')?.getAttribute('href')).toBe('blob:test-1');
    expect(calls).toHaveLength(1);
    action.destroy();
    await tick();
    expect(revoked).toEqual(['blob:test-1']);
    expect(generatedImageFile('/api/generated-images/file/../a.png')).toBeNull();
    expect(generatedImageFile('https://evil.example/api/generated-images/file/a.png')).toBeNull();
  });

  it('lists and generates chat images in a browser without enabling desktop settings', async () => {
    expect(chatImagesAvailable()).toBe(true);
    expect(imageGenAvailable()).toBe(false);
    expect(await imageGen.chat('c/1')).toHaveLength(1);
    expect(calls[0].path).toBe('api/generated-images/chat/c%2F1');
    await imageGen.remember('cat', 'c1', 'item1');
    expect(calls[1].path).toBe('api/generated-images/imagine');
    expect(calls[1].init.method).toBe('POST');
    expect(JSON.parse(String(calls[1].init.body))).toEqual({ conversation: 'c1', prompt: 'cat', after: 'item1' });
    expect(new Headers(calls[1].init.headers).get('Authorization')).toBe('Bearer test-chat-password');

    const desktop = { bmoeDesktop: { imageState: () => null, imageChat: () => [] } };
    expect(chatImagesAvailable(desktop)).toBe(true);
    expect(await imageGen.chat('c1', desktop)).toEqual([]);
    expect(calls).toHaveLength(2);
  });
});
