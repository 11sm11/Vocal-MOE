// The desktop app's bridge (docs/desktop-app.md): `window.bmoeDesktop`, present only inside the
// app's own window. Every use goes through here, so a browser (or a phone on the network) gets a
// plain "not here" instead of a TypeError, and a bridge call that throws is an answer, not a crash.
import type { McpActionResult, McpList, ToolsPatch, ToolsState } from './tools';

export interface DesktopPrefs {
  closeToTray?: boolean;
  /** Start with the main window hidden in the tray (off by default). */
  startMinimizedToTray?: boolean;
  port?: number;
  notifications?: boolean;
  uiScale?: number;
  serveOnNetwork?: boolean;
  /** The model loaded when the app starts, when loadDefaultModelOnStart is on; "" for none. */
  defaultModel?: string;
  loadDefaultModelOnStart?: boolean;
}

/** While the app's server serves the network: where other devices reach it, and the key they send. */
export interface DesktopNetwork {
  addresses: string[];
  key: string;
  /** The chat password for Vocal MOE Remote, "" when none is set (apps that have one). */
  chatPassword?: string;
}

export interface DesktopInfo {
  version: string;
  target: string;
  prefs: DesktopPrefs;
  network?: DesktopNetwork | null;
}

/** The calls the app adds; each may answer at once or with a promise. */
export interface DesktopBridge {
  info(): DesktopInfo | Promise<DesktopInfo>;
  pickFolder(): string | null | Promise<string | null>;
  pickFile(): string | null | Promise<string | null>;
  notify(title: string, body: string): unknown;
  openExternal(url: string): unknown;
  setPrefs(prefs: DesktopPrefs): unknown;
  restartServer(): unknown;
  newNetworkKey(): unknown;
  setChatPassword?(password: string): unknown;
  applyUpdate(path: string): unknown;
  // The Windows app's tools (lib/tools); an older app, or another system, has none of these.
  toolsState(): ToolsState | null | Promise<ToolsState | null>;
  toolsSet(patch: ToolsPatch): ToolsState | Promise<ToolsState>;
  toolsAnswer(id: number, yes: boolean): unknown;
  toolsImport(text: string): { ok: boolean; message: string } | Promise<{ ok: boolean; message: string }>;
  toolsEnable(name: string, on: boolean): ToolsState | Promise<ToolsState>;
  toolsDelete(name: string): ToolsState | Promise<ToolsState>;
  toolsUpdateCode?(name: string, code: string): McpActionResult | Promise<McpActionResult>;
  mcpSave?(payload: Record<string, unknown>): McpActionResult | Promise<McpActionResult>;
  mcpEnable?(name: string, on: boolean): McpActionResult | Promise<McpActionResult>;
  mcpDelete?(name: string): McpActionResult | Promise<McpActionResult>;
  mcpUploadScript?(filename: string, content: string): McpActionResult | Promise<McpActionResult>;
  mcpOpenScript?(path: string): McpActionResult | Promise<McpActionResult>;
  mcpList?(): McpList | Promise<McpList>;
  mcpRestore?(): McpActionResult | Promise<McpActionResult>;
  // The Windows app's local image generation (lib/imageGen); an older app, or another system, has none of these.
  imageState?(): unknown;
  imageSet?(patch: unknown): unknown;
  imageGenerate?(prompt: string, seed?: number): unknown;
  imageRead?(file: string): unknown;
  imageChat?(conversation: string): unknown;
  imageRemember?(prompt: string, conversation: string, after: string): unknown;
  // The Windows app's speech (SAPI 5) for spoken replies; an older app, or another system, has none of these.
  ttsVoices?(): unknown | Promise<unknown>;
  ttsSpeak?(text: string, voiceURI: string, rate: number): unknown | Promise<unknown>;
  ttsStop?(): unknown | Promise<unknown>;
  ttsStatus?(): unknown | Promise<unknown>;
}

const CALLS: (keyof DesktopBridge)[] = ['info', 'pickFolder', 'pickFile', 'notify', 'openExternal', 'setPrefs', 'restartServer', 'newNetworkKey', 'setChatPassword', 'applyUpdate', 'toolsState', 'toolsSet', 'toolsAnswer', 'toolsImport', 'toolsEnable', 'toolsDelete', 'toolsUpdateCode', 'mcpSave', 'mcpEnable', 'mcpDelete', 'mcpUploadScript', 'mcpOpenScript', 'mcpList', 'mcpRestore', 'imageState', 'imageSet', 'imageGenerate', 'imageRead', 'imageChat', 'imageRemember', 'ttsVoices', 'ttsSpeak', 'ttsStop', 'ttsStatus'];

/** Whether the app has this call: an older one may not. */
export const desktopHas = (name: keyof DesktopBridge, scope: unknown = globalThis): boolean =>
  typeof (desktopBridge(scope) as Record<string, unknown> | null)?.[name] === 'function';

/** The bridge when this page runs in the app, null in a browser. `scope` is for tests. */
export function desktopBridge(scope: unknown = globalThis): DesktopBridge | null {
  const b = (scope as { bmoeDesktop?: unknown } | null)?.bmoeDesktop;
  if (typeof b !== 'object' || b === null) return null;
  // A bridge missing a call is an older app: the calls it has still work, the others answer null.
  const has = (k: keyof DesktopBridge) => typeof (b as Record<string, unknown>)[k] === 'function';
  return CALLS.some(has) ? (b as DesktopBridge) : null;
}

export const isDesktop = (scope: unknown = globalThis): boolean => desktopBridge(scope) !== null;

async function call<T>(name: keyof DesktopBridge, args: unknown[], scope: unknown): Promise<T | null> {
  const b = desktopBridge(scope);
  const fn = b ? (b as unknown as Record<string, unknown>)[name] : undefined;
  if (typeof fn !== 'function') return null;
  try {
    const v = await (fn as (...a: unknown[]) => unknown).apply(b, args);
    return (v ?? null) as T | null;
  } catch {
    return null;
  }
}

export const desktop = {
  info: (scope: unknown = globalThis) => call<DesktopInfo>('info', [], scope),
  /** The chosen folder; null when the person cancelled or there is no app. */
  pickFolder: (scope: unknown = globalThis) => call<string>('pickFolder', [], scope),
  /** The chosen model file; null when the person cancelled or the app has no such call (desktopHas). */
  pickFile: (scope: unknown = globalThis) => call<string>('pickFile', [], scope),
  /** True when the app took the notification. */
  notify: async (title: string, body: string, scope: unknown = globalThis) => {
    if (!isDesktop(scope)) return false;
    await call('notify', [title, body], scope);
    return true;
  },
  /** Opens a link in the default browser; in a browser the link opens a tab by itself. */
  openExternal: (url: string, scope: unknown = globalThis) => call('openExternal', [url], scope),
  setPrefs: (prefs: DesktopPrefs, scope: unknown = globalThis) => call('setPrefs', [prefs], scope),
  /** True when the app restarts the server; false in a browser, where the person restarts it. */
  restartServer: async (scope: unknown = globalThis) => {
    if (!isDesktop(scope)) return false;
    await call('restartServer', [], scope);
    return true;
  },
  /** Sets the chat password (Vocal MOE Remote), "" to clear it; the app restarts its server with it. */
  setChatPassword: async (password: string, scope: unknown = globalThis) =>
    (await call<boolean>('setChatPassword', [password], scope)) === true,
  /** A new network key; the app restarts its server with it. False in a browser. */
  newNetworkKey: async (scope: unknown = globalThis) => (await call<boolean>('newNetworkKey', [], scope)) === true,
  applyUpdate: async (path: string, scope: unknown = globalThis) => {
    if (!isDesktop(scope)) return false;
    await call('applyUpdate', [path], scope);
    return true;
  },
  /** Settings > Tools: null outside the app or when it has no tools. */
  toolsState: (scope: unknown = globalThis) => call<ToolsState>('toolsState', [], scope),
  toolsSet: (patch: ToolsPatch, scope: unknown = globalThis) => call<ToolsState>('toolsSet', [patch], scope),
  toolsAnswer: (id: number, yes: boolean, scope: unknown = globalThis) => call('toolsAnswer', [id, yes], scope),
  toolsImport: (text: string, scope: unknown = globalThis) => call<{ ok: boolean; message: string }>('toolsImport', [text], scope),
  toolsEnable: (name: string, on: boolean, scope: unknown = globalThis) => call<ToolsState>('toolsEnable', [name, on], scope),
  toolsDelete: (name: string, scope: unknown = globalThis) => call<ToolsState>('toolsDelete', [name], scope),
  toolsUpdateCode: (name: string, code: string, scope: unknown = globalThis) => call<McpActionResult>('toolsUpdateCode', [name, code], scope),
  mcpSave: (payload: Record<string, unknown>, scope: unknown = globalThis) => call<McpActionResult>('mcpSave', [payload], scope),
  mcpEnable: (name: string, on: boolean, scope: unknown = globalThis) => call<McpActionResult>('mcpEnable', [name, on], scope),
  mcpDelete: (name: string, scope: unknown = globalThis) => call<McpActionResult>('mcpDelete', [name], scope),
  mcpUploadScript: (filename: string, content: string, scope: unknown = globalThis) => call<McpActionResult>('mcpUploadScript', [filename, content], scope),
  mcpOpenScript: (path: string, scope: unknown = globalThis) => call<McpActionResult>('mcpOpenScript', [path], scope),
  mcpList: (scope: unknown = globalThis) => call<McpList>('mcpList', [], scope),
  mcpRestore: (scope: unknown = globalThis) => call<McpActionResult>('mcpRestore', [], scope),
  /** Settings > Voice: Windows speech (SAPI 5); null outside the Windows app or in an older one. */
  ttsVoices: (scope: unknown = globalThis) => call<unknown>('ttsVoices', [], scope),
  ttsSpeak: (text: string, voiceURI: string, rate: number, scope: unknown = globalThis) =>
    call<unknown>('ttsSpeak', [text, voiceURI, rate], scope),
  ttsStop: (scope: unknown = globalThis) => call<unknown>('ttsStop', [], scope),
  ttsStatus: (scope: unknown = globalThis) => call<unknown>('ttsStatus', [], scope),
};
