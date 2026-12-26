// The chat's /imagine images (Windows app, desktop/image_gen.h): kept by the app with each
// conversation, and shown in it after the item each follows. Held here, not among the server's
// items, so the server's events never drop them.
import { imageGen, latestImage, webChatImages, type ChatImage, type ImageReference } from '../lib/imageGen';
import { agent } from './agent.svelte';

export interface ShownImage extends ChatImage {
  /** The image as a data URL, once read. */
  src?: string;
}

class ImageChatStore {
  conversation = $state('');
  images = $state<ShownImage[]>([]);
  working = $state(false);
  error = $state('');
  /** /edit is running, so the status says it is editing. */
  editing = $state(false);

  /** Loads the images kept with a conversation. */
  async load(conversation: string): Promise<void> {
    this.conversation = conversation;
    this.error = '';
    if (!conversation) {
      this.images = [];
      return;
    }
    try {
      const list = (await imageGen.chat(conversation)) ?? [];
      if (this.conversation !== conversation) return;
      this.images = list;
      for (const im of list) void this.read(im.id, im.file);
    } catch {
      this.images = [];
    }
  }

  private async read(id: string, file: string): Promise<void> {
    // In a browser, GeneratedImage loads and releases the authenticated blob itself.
    if (webChatImages()) return;
    try {
      const src = await imageGen.read(file);
      if (src) this.images = this.images.map((im) => (im.id === id ? { ...im, src } : im));
    } catch {
      // the file is gone: the prompt is still shown
    }
  }

  /** Shows a message in the chat where a failed /imagine or /edit would say what went wrong. */
  fail(message: string): void {
    this.error = message;
  }

  /** /imagine: draws the prompt and keeps the image with the open conversation. With a [reference],
   *  /edit: the image it names is edited instead. */
  async imagine(prompt: string, reference?: ImageReference): Promise<boolean> {
    if (this.working) return false;
    this.working = true;
    this.editing = !!reference;
    this.error = '';
    try {
      const id = await agent.ensureConversation(prompt);
      if (this.conversation !== id) await this.load(id);
      const last = agent.items[agent.items.length - 1];
      const r = await imageGen.remember(prompt, id, last?.id ?? '', reference);
      if (!r.ok || !r.file || !r.id) {
        this.error = r.message ?? '';
        return false;
      }
      if (this.conversation === id)
        this.images = [...this.images, { id: r.id, file: r.file, prompt, after: r.after ?? '', src: r.image }];
      return true;
    } catch (e) {
      this.error = e instanceof Error ? e.message : String(e);
      return false;
    } finally {
      this.working = false;
      this.editing = false;
    }
  }

  /** The latest generated image of the open conversation, '' when it has none. */
  async latest(conversation: string): Promise<string> {
    if (conversation && this.conversation !== conversation) await this.load(conversation);
    const images = conversation && this.conversation === conversation ? this.images : [];
    const items = conversation && agent.currentId && agent.currentId !== conversation ? [] : agent.items;
    return latestImage(
      items.map((i) => (i.kind === 'tool' ? { id: i.id, kind: i.kind, state: i.state, result: i.result } : { id: i.id, kind: i.kind })),
      images,
    );
  }

}

export const imageChat = new ImageChatStore();

export type ChatRow<T> = { kind: 'block'; block: T } | { kind: 'image'; image: ShownImage };

/** The transcript's blocks with the /imagine images put after the item each follows. */
export function withImages<T extends { kind: 'item'; item: { id: string } } | { kind: 'run'; items: { id: string }[] }>(
  blocks: readonly T[],
  images: readonly ShownImage[],
): ChatRow<T>[] {
  const rows: ChatRow<T>[] = [];
  const ids = (b: T) => (b.kind === 'run' ? b.items.map((i) => i.id) : [b.item.id]);
  const known = new Set(blocks.flatMap(ids));
  // Images whose item is gone (edited away) or that came before any item go first.
  for (const im of images) if (!im.after || !known.has(im.after)) rows.push({ kind: 'image', image: im });
  for (const b of blocks) {
    rows.push({ kind: 'block', block: b });
    const inBlock = ids(b);
    for (const im of images) if (im.after && inBlock.includes(im.after)) rows.push({ kind: 'image', image: im });
  }
  return rows;
}
