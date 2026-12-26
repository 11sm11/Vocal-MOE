// Local image generation in the Windows desktop app (desktop/image_gen.h): its settings and model
// presets, the chat's /imagine command, and the images it keeps with a conversation.
import { desktopBridge, desktopHas } from './desktop';
import { request } from './api';

export type ImagePresetId = 'flux2-klein-4b' | 'z-image-turbo' | 'custom';

export const IMAGE_PRESETS: { id: ImagePresetId; label: string }[] = [
  { id: 'flux2-klein-4b', label: 'FLUX.2 [klein] 4B (4 steps, CFG 1.0)' },
  { id: 'z-image-turbo', label: 'Z-Image-Turbo (8 steps, CFG 1.0)' },
  { id: 'custom', label: 'Custom' },
];

export interface ImageProfile {
  diffusion: string;
  vae: string;
  textEncoder: string;
  steps: number;
  cfg: number;
  width: number;
  height: number;
  offload: boolean;
}

export interface ImageGenState {
  enabled: boolean;
  sdCli: string;
  preset: ImagePresetId;
  profiles: Record<ImagePresetId, ImageProfile>;
  outputDir: string;
}

export interface ImageGenPatch {
  enabled?: boolean;
  sdCli?: string;
  preset?: ImagePresetId;
  profiles?: Partial<Record<ImagePresetId, Partial<ImageProfile>>>;
}

/** The image /edit works from: a saved image's bare file name, or an attached image as a data URL. */
export interface ImageReference {
  referenceFile?: string;
  referenceImage?: string;
}

export interface ImageResult {
  ok: boolean;
  message?: string;
  file?: string;
  seconds?: number;
  /** The image as a data URL. */
  image?: string;
  id?: string;
  after?: string;
}

/** An /imagine image kept with a conversation, after the item it follows ('' at the start). */
export interface ChatImage {
  id: string;
  file: string;
  prompt: string;
  after: string;
}

/** Whether this page runs in an app that has local image generation (the Windows app). */
export const imageGenAvailable = (scope: unknown = globalThis): boolean => desktopHas('imageState', scope);

/** A browser on the network: chat images come from the server's authenticated API. */
export const webChatImages = (scope: unknown = globalThis): boolean => {
  if (desktopBridge(scope)) return false;
  const s = scope as { location?: { protocol?: string }; fetch?: unknown } | null;
  return !!s && (s.location?.protocol === 'http:' || s.location?.protocol === 'https:') && typeof s.fetch === 'function';
};

/** Chat images in the Windows app or in a browser served by it. Settings stay desktop-only. */
export const chatImagesAvailable = (scope: unknown = globalThis): boolean => imageGenAvailable(scope) || webChatImages(scope);

async function call<T>(name: string, args: unknown[], scope: unknown): Promise<T> {
  const b = desktopBridge(scope) as unknown as Record<string, unknown> | null;
  const fn = b?.[name];
  if (typeof fn !== 'function') throw new Error('This app has no local image generation.');
  return (await (fn as (...a: unknown[]) => unknown).apply(b, args)) as T;
}

export const imageGen = {
  state: (scope: unknown = globalThis) => call<ImageGenState>('imageState', [], scope),
  set: (patch: ImageGenPatch, scope: unknown = globalThis) => call<ImageGenState>('imageSet', [patch], scope),
  /** Generates an image and keeps it with the conversation, after the item it follows. With a
   *  [reference] ({referenceFile} or {referenceImage}), the image it names is edited instead (/edit). */
  remember: (prompt: string, conversation: string, after: string, reference?: ImageReference, scope: unknown = globalThis) =>
    webChatImages(scope)
      ? request<ImageResult>('POST', 'api/generated-images/imagine', { conversation, prompt, after, ...(reference ?? {}) })
      : reference
      ? call<ImageResult>('imageRemember', [prompt, conversation, after, reference], scope)
      : call<ImageResult>('imageRemember', [prompt, conversation, after], scope),
  read: (file: string, scope: unknown = globalThis) => call<string>('imageRead', [file], scope),
  chat: (conversation: string, scope: unknown = globalThis) =>
    webChatImages(scope)
      ? request<ChatImage[]>('GET', 'api/generated-images/chat/' + encodeURIComponent(conversation), undefined, (v): v is ChatImage[] => Array.isArray(v))
      : call<ChatImage[]>('imageChat', [conversation], scope),
};

/** The prompt of a chat message that is the /imagine command, or null when it is not one. */
export function imaginePrompt(text: string): string | null {
  const m = /^\/imagine(?:\s+([\s\S]*))?$/i.exec(text.trim());
  return m ? (m[1] ?? '').trim() : null;
}

/** The instructions of a chat message that is the /edit command, or null when it is not one. */
export function editPrompt(text: string): string | null {
  const m = /^\/edit(?:\s+([\s\S]*))?$/i.exec(text.trim());
  return m ? (m[1] ?? '').trim() : null;
}

/** The latest generated image of a conversation, by the transcript's order: the /imagine and /edit
 *  images kept with it, and the images of finished generate_image tool calls. '' when there is none. */
export function latestImage(
  items: readonly { id: string; kind: string; state?: string; result?: string }[],
  images: readonly ChatImage[],
): string {
  const known = new Set(items.map((i) => i.id));
  let latest = '';
  // Images whose item is gone or that came before any item go first, as the transcript shows them.
  for (const im of images) if (!im.after || !known.has(im.after)) latest = im.file;
  for (const it of items) {
    if (it.kind === 'tool' && it.state === 'done') {
      const made = toolImages(it.result);
      if (made.length) latest = made[made.length - 1];
    }
    for (const im of images) if (im.after && im.after === it.id) latest = im.file;
  }
  return latest;
}

const MARKER = /\[\[vocalmoe-image:([A-Za-z0-9._-]+\.png)\]\]/g;

/** The saved images a generate_image tool result names. */
export function toolImages(result: string | undefined): string[] {
  if (!result) return [];
  return [...result.matchAll(MARKER)].map((m) => m[1]);
}

/** A generate_image tool result without its image markers. */
export function withoutToolImages(result: string): string {
  return result.replace(MARKER, '').trimEnd();
}
