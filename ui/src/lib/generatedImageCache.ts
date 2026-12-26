// Generated images over the network: the browser's own <img> requests carry no bearer key.
import { failed } from './api';
import { auth } from './auth';

export function safeImageName(file: string): boolean {
  return file.length >= 5 && file.length <= 120 && /^[A-Za-z0-9._-]+\.png$/.test(file) && !file.includes('..');
}

/** The bare file name of a relative generated-image URL, or null for anything else. */
export function generatedImageFile(url: string): string | null {
  const m = /^\/api\/generated-images\/file\/([^/?#]+)$/.exec(url);
  return m && safeImageName(m[1]) ? m[1] : null;
}

interface Entry {
  id: string;
  promise: Promise<string>;
  url: string;
  refs: number;
  released: boolean;
}

const cache = new Map<string, Entry>();

function dispose(e: Entry): void {
  if (e.refs > 0 || e.released) return;
  e.released = true;
  if (cache.get(e.id) === e) cache.delete(e.id);
  if (e.url) URL.revokeObjectURL(e.url);
  e.url = '';
}

/** A shared blob URL for a generated image. The last holder to release it revokes the URL. */
export function acquireGeneratedImage(file: string): { promise: Promise<string>; release: () => void } {
  if (!safeImageName(file)) return { promise: Promise.reject(new Error('no such image')), release: () => {} };
  const id = JSON.stringify([auth.key(), file]);
  let e = cache.get(id);
  if (!e) {
    const entry: Entry = { id, promise: Promise.resolve(''), url: '', refs: 0, released: false };
    entry.promise = (async () => {
      const res = await fetch('api/generated-images/file/' + encodeURIComponent(file), { headers: auth.headers() });
      if (!res.ok) throw await failed(res);
      const blob = await res.blob();
      if (!/^image\/(png|gif|jpeg|webp)(?:;|$)/i.test(blob.type)) throw new Error('the server did not return an image');
      if (entry.released) return '';
      entry.url = URL.createObjectURL(blob);
      return entry.url;
    })();
    entry.promise.catch(() => {
      if (cache.get(id) === entry) cache.delete(id);
    });
    cache.set(id, entry);
    e = entry;
  }
  const held = e;
  held.refs++;
  let done = false;
  return {
    promise: held.promise,
    release: () => {
      if (done) return;
      done = true;
      held.refs--;
      // A re-render may mount the same image again before this turn ends.
      if (held.refs === 0) queueMicrotask(() => dispose(held));
    },
  };
}
