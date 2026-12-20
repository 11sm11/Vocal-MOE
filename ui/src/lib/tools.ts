// The Windows app's tools (desktop/tools_server.h), the Android app's: what Settings > Tools shows
// and the approval of a tool the model wants to add. The app keeps the settings; the page reads
// and changes them through the desktop bridge (lib/desktop).

export interface CustomToolInfo {
  name: string;
  description: string;
  parameters?: unknown;
  hosts: string[];
  code: string;
  version: number;
  source: string;
  enabled: boolean;
  added: number;
}

export interface ToolApproval {
  id: number;
  tool: CustomToolInfo;
  origin: string;
  replaces: number | null;
}

export interface ToolsState {
  master: boolean;
  web: boolean;
  device: boolean;
  location: boolean;
  calendar: boolean;
  clipboard: boolean;
  custom: boolean;
  provider: string;
  braveKey: string;
  tavilyKey: string;
  searxUrl: string;
  tools: CustomToolInfo[];
  approval: ToolApproval | null;
  running: boolean;
}

export type ToolsPatch = Partial<
  Pick<ToolsState, 'master' | 'web' | 'device' | 'location' | 'calendar' | 'clipboard' | 'custom' | 'provider' | 'braveKey' | 'tavilyKey' | 'searxUrl'>
>;

/** The search services, as Android lists them. */
export const TOOL_PROVIDERS: { id: string; label: string }[] = [
  { id: 'duckduckgo', label: 'DuckDuckGo (free)' },
  { id: 'bing', label: 'Bing (free)' },
  { id: 'yahoo', label: 'Yahoo (free)' },
  { id: 'startpage', label: 'Startpage (free)' },
  { id: 'brave_web', label: 'Brave Web (free)' },
  { id: 'google', label: 'Google (free)' },
  { id: 'brave', label: 'Brave Search (API key)' },
  { id: 'tavily', label: 'Tavily (API key)' },
  { id: 'searxng', label: 'SearXNG (self-hosted)' },
];

const bool = (v: unknown, d: boolean) => (typeof v === 'boolean' ? v : d);
const str = (v: unknown, d = '') => (typeof v === 'string' ? v : d);

function tool(v: unknown): CustomToolInfo | null {
  if (typeof v !== 'object' || v === null) return null;
  const o = v as Record<string, unknown>;
  if (typeof o.name !== 'string' || !o.name) return null;
  return {
    name: o.name,
    description: str(o.description),
    parameters: o.parameters,
    hosts: Array.isArray(o.hosts) ? o.hosts.filter((h): h is string => typeof h === 'string') : [],
    code: str(o.code),
    version: typeof o.version === 'number' ? o.version : 1,
    source: str(o.source),
    enabled: bool(o.enabled, true),
    added: typeof o.added === 'number' ? o.added : 0,
  };
}

/** The app's answer as a ToolsState; null when the app has no tools (an older app, or not Windows). */
export function readToolsState(v: unknown): ToolsState | null {
  if (typeof v !== 'object' || v === null) return null;
  const o = v as Record<string, unknown>;
  if (typeof o.master !== 'boolean') return null;
  let approval: ToolApproval | null = null;
  if (typeof o.approval === 'object' && o.approval !== null) {
    const a = o.approval as Record<string, unknown>;
    const t = tool(a.tool);
    if (t && typeof a.id === 'number') approval = { id: a.id, tool: t, origin: str(a.origin), replaces: typeof a.replaces === 'number' ? a.replaces : null };
  }
  return {
    master: o.master,
    web: bool(o.web, true),
    device: bool(o.device, true),
    location: bool(o.location, false),
    calendar: bool(o.calendar, false),
    clipboard: bool(o.clipboard, false),
    custom: bool(o.custom, true),
    provider: TOOL_PROVIDERS.some((p) => p.id === o.provider) ? (o.provider as string) : 'duckduckgo',
    braveKey: str(o.braveKey),
    tavilyKey: str(o.tavilyKey),
    searxUrl: str(o.searxUrl),
    tools: Array.isArray(o.tools) ? o.tools.map(tool).filter((t): t is CustomToolInfo => t !== null) : [],
    approval,
    running: bool(o.running, false),
  };
}

/** The approval dialog's title, as Android words it. */
export const approvalTitle = (a: ToolApproval): string =>
  a.replaces !== null ? 'Update the tool ' + a.tool.name + '?' : 'Add the tool ' + a.tool.name + '?';

/** "May reach: ..." for a tool, as Android words it. */
export const mayReach = (t: CustomToolInfo, offline: boolean): string =>
  'May reach: ' + (t.hosts.length ? t.hosts.join(', ') : offline ? 'no website (works offline)' : 'no website');

/** When a tool was added, as a date; '' when unknown. */
export const addedDate = (ms: number): string => (ms > 0 ? new Date(ms).toLocaleDateString() : '');
