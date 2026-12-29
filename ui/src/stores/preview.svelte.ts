// The preview pane (docs/screens.md, "Layout"): which workspace file of which conversation it
// shows, and how. Opened from a tool card or the conversation's header; one file at a time. It also
// runs an HTML code block from a chat message (showHtml), which needs no workspace.
export const BROWSER_DOCK_MIN_WIDTH = 1100;

class PreviewStore {
  conversation = $state('');
  path = $state('');
  /** A title open_preview gave the file; '' shows the file name. */
  title = $state('');
  /** An HTML code block run from a chat message; '' when the pane shows a workspace file. */
  html = $state('');
  open = $state(false);
  fullscreen = $state(false);
  /** The live browser shares this right pane with file previews; the most recently opened one shows. */
  browserDocked = $state(false);
  browserMinimized = $state(false);
  browserTarget = $state.raw<HTMLElement | undefined>(undefined);
  /** Bumped by Refresh: the pane reads the file again. */
  revision = $state(0);

  show(conversation: string, path: string, title = ''): void {
    this.conversation = conversation;
    this.path = path;
    this.title = title;
    this.html = '';
    this.browserDocked = false;
    this.open = true;
    this.revision++;
  }
  showHtml(conversation: string, html: string, title = ''): void {
    this.conversation = conversation;
    this.path = '';
    this.title = title;
    this.html = html;
    this.browserDocked = false;
    this.open = true;
    this.revision++;
  }
  refresh(): void {
    this.revision++;
  }
  close(): void {
    this.open = false;
    this.fullscreen = false;
  }
}

export const preview = new PreviewStore();
