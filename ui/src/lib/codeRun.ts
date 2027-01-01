// Code block Run (desktop): an HTML or SVG block opens rendered in a full new browser tab, with no
// slide-out preview and no sandbox; a Python block runs on the computer hosting Vocal MOE through
// POST /api/code/run, and its output shows under the block. Nothing runs without the click.
import { auth } from './auth';
import { saveBlob } from './save';
import { desktop, desktopHas } from './desktop';

/**
 * A page to run is kept on the server (POST /api/code/page) and served at /run-page/<token>/<name>
 * as a normal page: a blob: URL would carry the UI's own Content-Security-Policy, which allows no
 * inline script, and the Windows app opens no new windows, so there it goes to the system browser.
 */
async function pageUrl(body: Record<string, string>): Promise<string> {
  const res = await fetch('api/code/page', {
    method: 'POST',
    headers: { ...auth.headers(), 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
  const data = (await res.json().catch(() => ({}))) as { url?: string };
  if (!res.ok || !data.url) throw new Error('Could not prepare this page to run.');
  return data.url;
}

function inDesktopApp(): boolean {
  return desktopHas('openExternal');
}

/** Shows `url` in a tab opened earlier (browser), a new tab, or the system browser (Windows app). */
function showPage(url: string, tab: Window | null): void {
  const abs = new URL(url, location.href).href;
  if (inDesktopApp()) {
    tab?.close();
    void desktop.openExternal(abs);
    return;
  }
  if (tab) tab.location.href = abs;
  else {
    const w = window.open(abs, '_blank');
    if (w) w.opener = null;
    else {
      const a = document.createElement('a');
      a.href = abs;
      a.target = '_blank';
      a.rel = 'noopener';
      document.body.appendChild(a);
      a.click();
      a.remove();
    }
  }
}

/** A tab opened during the click itself, so the browser does not block it after the request. */
function blankTab(): Window | null {
  if (inDesktopApp()) return null;
  const tab = window.open('', '_blank');
  if (tab) tab.opener = null;
  return tab;
}

/** Opens an HTML or SVG code block rendered in a full new browser tab. */
export function openInNewTab(code: string, lang: string): void {
  const tab = blankTab();
  const svg =
    lang.trim().toLowerCase() === 'svg' ||
    (/^\s*(<\?xml[^>]*>\s*)?(<!--[\s\S]*?-->\s*)*<svg[\s>]/i.test(code) && !/<html[\s>]/i.test(code));
  pageUrl({ code, language: svg ? 'svg' : 'html' }).then(
    (url) => showPage(url, tab),
    () => tab?.close(),
  );
}

/** A workspace HTML or SVG file of a conversation, opened rendered in a full new browser tab. */
export async function openWorkspaceFileInNewTab(conversation: string, path: string): Promise<void> {
  const tab = blankTab();
  try {
    showPage(await pageUrl({ conversation_id: conversation, path }), tab);
  } catch (e) {
    tab?.close();
    throw e;
  }
}

export function isHtmlPath(path: string): boolean {
  return /\.(html?|svg)$/i.test(path);
}

export function isPythonBlock(lang: string): boolean {
  const l = lang.trim().toLowerCase();
  return l === 'python' || l === 'py' || l === 'python3';
}

export interface CodeRunResult {
  stdout: string;
  stderr: string;
  exit_code: number;
  timed_out: boolean;
  stopped: boolean;
  truncated: boolean;
}

async function postJson(path: string, body: unknown): Promise<Response> {
  return fetch(path, {
    method: 'POST',
    headers: { ...auth.headers(), 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
}

export function newRunId(): string {
  return 'r' + Date.now().toString(36) + Math.random().toString(36).slice(2, 10);
}

/** Runs a Python block on the host; answers when it ends, is stopped, or times out. */
export async function runPython(code: string, conversationId: string, runId: string): Promise<CodeRunResult> {
  const res = await postJson('api/code/run', {
    language: 'python',
    code,
    conversation_id: conversationId,
    run_id: runId,
  });
  const data = (await res.json().catch(() => ({}))) as Partial<CodeRunResult> & { error?: string };
  if (!res.ok) throw new Error(data.error || 'Could not run this code (' + res.status + ').');
  return {
    stdout: data.stdout ?? '',
    stderr: data.stderr ?? '',
    exit_code: data.exit_code ?? -1,
    timed_out: !!data.timed_out,
    stopped: !!data.stopped,
    truncated: !!data.truncated,
  };
}

export async function stopPython(runId: string): Promise<void> {
  await postJson('api/code/stop', { run_id: runId }).catch(() => undefined);
}

function button(label: string, cls = ''): HTMLButtonElement {
  const b = document.createElement('button');
  b.type = 'button';
  b.className = ('ghost small ' + cls).trim();
  b.textContent = label;
  return b;
}

/** The output panel under a Python block: Running with Stop, then stdout, stderr, exit code, and Clear. */
export function runPythonBlock(wrap: HTMLElement, run: HTMLButtonElement, code: string, conversationId: string): void {
  wrap.querySelector(':scope > .code-output')?.remove();
  const panel = document.createElement('div');
  panel.className = 'code-output';
  const head = document.createElement('div');
  head.className = 'code-output-head';
  const status = document.createElement('span');
  status.className = 'code-output-status';
  status.textContent = 'Running…';
  const stop = button('Stop', 'code-stop');
  const clear = button('Clear', 'code-clear');
  clear.hidden = true;
  head.append(status, stop, clear);
  const out = document.createElement('pre');
  out.className = 'code-output-stdout';
  const err = document.createElement('pre');
  err.className = 'code-output-stderr';
  out.hidden = true;
  err.hidden = true;
  panel.append(head, out, err);
  wrap.appendChild(panel);

  const runId = newRunId();
  run.disabled = true;
  let stopping = false;
  stop.addEventListener('click', () => {
    stopping = true;
    stop.disabled = true;
    status.textContent = 'Stopping…';
    void stopPython(runId);
  });
  clear.addEventListener('click', () => {
    panel.remove();
  });
  const finish = () => {
    run.disabled = false;
    stop.hidden = true;
    clear.hidden = false;
  };
  runPython(code, conversationId, runId).then(
    (r) => {
      if (r.stdout) {
        out.textContent = r.stdout;
        out.hidden = false;
      }
      if (r.stderr) {
        err.textContent = r.stderr;
        err.hidden = false;
      }
      let s = r.stopped || stopping ? 'Stopped' : r.timed_out ? 'Timed out after 60 s' : 'Exit code ' + r.exit_code;
      if (!r.stdout && !r.stderr) s += ' · no output';
      if (r.truncated) s += ' · output cut';
      status.textContent = s;
      finish();
    },
    (e: unknown) => {
      err.textContent = e instanceof Error ? e.message : String(e);
      err.hidden = false;
      status.textContent = 'Could not run';
      finish();
    },
  );
}

/** Downloads a workspace file with its own name, fetched with the key. */
export async function downloadWorkspaceFile(conversation: string, path: string): Promise<void> {
  const res = await fetch(
    `api/conversations/${encodeURIComponent(conversation)}/workspace/download?path=${encodeURIComponent(path)}`,
    { headers: auth.headers() },
  );
  if (!res.ok) throw new Error('Could not download ' + path);
  saveBlob(path.split('/').pop() || path, await res.blob());
}

export interface WorkspaceFileEntry {
  path: string;
  size: number;
  mtime: number;
}

export async function listWorkspaceFiles(conversation: string): Promise<{ files: WorkspaceFileEntry[]; truncated: boolean }> {
  const res = await fetch(`api/conversations/${encodeURIComponent(conversation)}/workspace/files`, {
    headers: auth.headers(),
  });
  if (!res.ok) throw new Error('Could not list the workspace files.');
  const data = (await res.json()) as { files?: WorkspaceFileEntry[]; truncated?: boolean };
  return { files: data.files ?? [], truncated: !!data.truncated };
}
