// The Preview drawer opening by itself: when an open_preview call finishes in the open conversation,
// the drawer shows that file. Only calls that finish while the conversation is open count: the calls
// already done when it was loaded (or when it was switched to) are history and never open it.
import type { Item, ToolItem } from './agent';

/** What the drawer shows for a finished open_preview call, or null when the item is not one. */
export function previewRequest(item: Item): { path: string; title: string } | null {
  if (item.kind !== 'tool') return null;
  const tool = item as ToolItem;
  if (tool.tool !== 'open_preview' || tool.state !== 'done' || !tool.file) return null;
  let title = typeof tool.args?.title === 'string' ? tool.args.title : '';
  if (!title && tool.result) {
    try {
      const r = JSON.parse(tool.result) as { title?: unknown };
      if (typeof r.title === 'string') title = r.title;
    } catch {
      // Not the tool's JSON (cut, or another shape): the drawer shows the file name.
    }
  }
  const name = tool.file.split('/').pop() ?? tool.file;
  return { path: tool.file, title: title === name ? '' : title };
}

export class PreviewAutoOpen {
  private conversation: string | null = null;
  private seen = new Set<string>();

  /**
   * Feed the open conversation's items. `loading` while they are being read from the server: those
   * are history. Returns the newest open_preview that finished since the last call, if any.
   */
  update(conversation: string, loading: boolean, items: Item[]): { path: string; title: string } | null {
    if (conversation !== this.conversation || loading || this.conversation === null) {
      this.conversation = conversation;
      this.seen = new Set(items.filter((i) => previewRequest(i)).map((i) => i.id));
      // Still loading: whatever arrives before the load ends is history too.
      if (loading) this.conversation = null;
      return null;
    }
    let found: { path: string; title: string } | null = null;
    for (const item of items) {
      const req = previewRequest(item);
      if (!req || this.seen.has(item.id)) continue;
      this.seen.add(item.id);
      found = req;
    }
    return found;
  }
}

/** A file write_file wrote that the Preview drawer can show: an HTML page. */
export function isHtmlWrite(item: Item): boolean {
  if (item.kind !== 'tool') return false;
  const tool = item as ToolItem;
  return tool.tool === 'write_file' && tool.state === 'done' && !!tool.file && /\.html?$/i.test(tool.file);
}

/** A code block the Preview drawer can run: html, htm or svg, or one whose content opens a page or an SVG. */
export function isRunnableBlock(lang: string, code: string): boolean {
  const l = lang.trim().toLowerCase();
  if (l === 'html' || l === 'htm' || l === 'svg') return true;
  if (l) return false;
  return /^\s*(<!doctype\s+html|<html[\s>]|<svg[\s>])/i.test(code);
}
