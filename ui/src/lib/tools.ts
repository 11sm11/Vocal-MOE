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

export interface McpServerInfo {
  name: string;
  enabled: boolean;
  command: string;
  args: string[];
  env: Record<string, string>;
  cwd: string;
  timeout_ms: number;
  trust: string;
  prefix: boolean;
  url: string;
  headers: Record<string, string>;
  scriptPath: string;
  raw: Record<string, unknown>;
}

export interface McpActionResult {
  ok: boolean;
  message?: string;
  path?: string;
  state?: unknown;
}

export interface McpList {
  servers: McpServerInfo[];
  warning: string;
  hasBackup: boolean;
}

export interface McpFormDraft {
  oldName: string;
  name: string;
  enabled: boolean;
  command: string;
  scriptPath: string;
  extraArgs: string;
  envText: string;
  cwd: string;
  timeoutMs: string;
  trust: string;
  prefix: boolean;
  url: string;
  jsonMode: boolean;
  jsonText: string;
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
  mcpServers: McpServerInfo[];
  mcpWarning: string;
  hasBackup: boolean;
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

function strRecord(v: unknown): Record<string, string> {
  if (typeof v !== 'object' || v === null || Array.isArray(v)) return {};
  const out: Record<string, string> = {};
  for (const [k, val] of Object.entries(v as Record<string, unknown>)) {
    if (typeof val === 'string') out[k] = val;
  }
  return out;
}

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

export function readMcpServer(v: unknown): McpServerInfo | null {
  if (typeof v !== 'object' || v === null) return null;
  const o = v as Record<string, unknown>;
  if (typeof o.name !== 'string' || !o.name) return null;
  const raw = typeof o.raw === 'object' && o.raw !== null && !Array.isArray(o.raw) ? (o.raw as Record<string, unknown>) : {};
  return {
    name: o.name,
    enabled: bool(o.enabled, true),
    command: str(o.command),
    args: Array.isArray(o.args) ? o.args.filter((a): a is string => typeof a === 'string') : [],
    env: strRecord(o.env),
    cwd: str(o.cwd),
    timeout_ms: typeof o.timeout_ms === 'number' && o.timeout_ms > 0 ? o.timeout_ms : 0,
    trust: str(o.trust),
    prefix: bool(o.prefix, true),
    url: str(o.url),
    headers: strRecord(o.headers),
    scriptPath: str(o.scriptPath),
    raw,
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
    mcpServers: Array.isArray(o.mcpServers) ? o.mcpServers.map(readMcpServer).filter((m): m is McpServerInfo => m !== null) : [],
    mcpWarning: str(o.mcpWarning),
    hasBackup: bool(o.hasBackup, false),
    approval,
    running: bool(o.running, false),
  };
}

/** Restores mcp.json from its backup, then reads the MCP list again. */
export async function restoreMcpBackup(
  current: ToolsState,
  restore: () => Promise<McpActionResult | null>,
  list: () => Promise<unknown>,
): Promise<{ ok: boolean; message: string; state: ToolsState }> {
  const r = await restore();
  let next = readToolsState(r?.state) ?? current;
  if (r?.ok) {
    const l = await list();
    if (typeof l === 'object' && l !== null) {
      const o = l as Record<string, unknown>;
      if (Array.isArray(o.servers)) {
        next = {
          ...next,
          mcpServers: o.servers.map(readMcpServer).filter((m): m is McpServerInfo => m !== null),
          mcpWarning: str(o.warning),
          hasBackup: bool(o.hasBackup, false),
        };
      }
    }
  }
  return { ok: Boolean(r?.ok), message: r?.message ?? '', state: next };
}

export function envToLines(env: Record<string, string>): string {
  return Object.entries(env)
    .map(([k, v]) => `${k}=${v}`)
    .join('\n');
}

export function linesToEnv(text: string): Record<string, string> {
  const out: Record<string, string> = {};
  for (const rawLine of text.split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line) continue;
    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    const key = line.slice(0, eq).trim();
    const val = line.slice(eq + 1);
    if (key) out[key] = val;
  }
  return out;
}

export function parseExtraArgs(text: string): string[] {
  const trimmed = text.trim();
  if (!trimmed) return [];
  if (trimmed.includes('\n')) {
    return trimmed
      .split(/\r?\n/)
      .map((s) => s.trim())
      .filter(Boolean);
  }
  const out: string[] = [];
  let cur = '';
  let quote: '"' | "'" | null = null;
  for (let i = 0; i < trimmed.length; i++) {
    const ch = trimmed[i];
    if (quote) {
      if (ch === quote) quote = null;
      else cur += ch;
    } else if (ch === '"' || ch === "'") {
      quote = ch;
    } else if (/\s/.test(ch)) {
      if (cur) {
        out.push(cur);
        cur = '';
      }
    } else {
      cur += ch;
    }
  }
  if (cur) out.push(cur);
  return out;
}

export function formatExtraArgs(args: string[]): string {
  return args.map((a) => (/\s/.test(a) ? `"${a}"` : a)).join(' ');
}

export function splitScriptAndArgs(args: string[], scriptPath: string): { script: string; extraArgs: string } {
  if (!scriptPath) return { script: '', extraArgs: formatExtraArgs(args) };
  const idx = args.indexOf(scriptPath);
  if (idx === -1) return { script: scriptPath, extraArgs: formatExtraArgs(args) };
  const rest = [...args.slice(0, idx), ...args.slice(idx + 1)];
  return { script: scriptPath, extraArgs: formatExtraArgs(rest) };
}

export function joinScriptAndArgs(scriptPath: string, extraArgsText: string): string[] {
  const s = scriptPath.trim();
  const extra = parseExtraArgs(extraArgsText);
  return s ? [s, ...extra] : extra;
}

export function mcpDraftToRaw(d: McpFormDraft): Record<string, unknown> {
  const out: Record<string, unknown> = {};
  const cmd = d.command.trim();
  const url = d.url.trim();
  if (cmd) {
    out.command = cmd;
    const args = joinScriptAndArgs(d.scriptPath, d.extraArgs);
    if (args.length) out.args = args;
    const env = linesToEnv(d.envText);
    if (Object.keys(env).length) out.env = env;
    if (d.cwd.trim()) out.cwd = d.cwd.trim();
  } else if (url) {
    out.url = url;
  }
  const timeoutRaw = String(d.timeoutMs ?? '').trim();
  const timeout = Number(timeoutRaw);
  if (Number.isInteger(timeout) && timeout > 0) out.timeout_ms = timeout;
  if (d.trust.trim()) out.trust = d.trust.trim();
  out.prefix = d.prefix;
  if (!d.enabled) out.disabled = true;
  return out;
}

export function mcpServerToDraft(s: McpServerInfo): McpFormDraft {
  const { script, extraArgs } = splitScriptAndArgs(s.args, s.scriptPath);
  const raw = Object.keys(s.raw).length ? s.raw : mcpDraftToRaw({
    oldName: s.name,
    name: s.name,
    enabled: s.enabled,
    command: s.command,
    scriptPath: script,
    extraArgs,
    envText: envToLines(s.env),
    cwd: s.cwd,
    timeoutMs: s.timeout_ms > 0 ? String(s.timeout_ms) : '',
    trust: s.trust,
    prefix: s.prefix,
    url: s.url,
    jsonMode: false,
    jsonText: '',
  });
  return {
    oldName: s.name,
    name: s.name,
    enabled: s.enabled,
    command: s.command,
    scriptPath: script,
    extraArgs,
    envText: envToLines(s.env),
    cwd: s.cwd,
    timeoutMs: s.timeout_ms > 0 ? String(s.timeout_ms) : '',
    trust: s.trust,
    prefix: s.prefix,
    url: s.url,
    jsonMode: false,
    jsonText: JSON.stringify(raw, null, 2),
  };
}

export function emptyMcpDraft(): McpFormDraft {
  const d: McpFormDraft = {
    oldName: '',
    name: '',
    enabled: true,
    command: 'python',
    scriptPath: '',
    extraArgs: '',
    envText: '',
    cwd: '',
    timeoutMs: '',
    trust: 'read',
    prefix: false,
    url: '',
    jsonMode: false,
    jsonText: '',
  };
  d.jsonText = JSON.stringify(mcpDraftToRaw(d), null, 2);
  return d;
}

export function syncDraftFromJson(d: McpFormDraft): { ok: true; draft: McpFormDraft } | { ok: false; error: string } {
  let parsed: unknown;
  try {
    parsed = JSON.parse(d.jsonText);
  } catch (e) {
    return { ok: false, error: e instanceof Error ? e.message : 'Invalid JSON' };
  }
  if (typeof parsed !== 'object' || parsed === null || Array.isArray(parsed)) {
    return { ok: false, error: 'MCP server config must be a JSON object.' };
  }
  const o = parsed as Record<string, unknown>;
  const args = Array.isArray(o.args) ? o.args.filter((a): a is string => typeof a === 'string') : [];
  const scriptGuess = args.find((a) => /\.(py|js|ts|mjs|cjs|ps1|bat|cmd|sh)$/i.test(a)) ?? '';
  const { script, extraArgs } = splitScriptAndArgs(args, scriptGuess);
  const enabled = !(typeof o.disabled === 'boolean' && o.disabled);
  return {
    ok: true,
    draft: {
      ...d,
      enabled,
      command: str(o.command),
      scriptPath: script,
      extraArgs,
      envText: envToLines(strRecord(o.env)),
      cwd: str(o.cwd),
      timeoutMs: typeof o.timeout_ms === 'number' && o.timeout_ms > 0 ? String(o.timeout_ms) : '',
      trust: str(o.trust),
      prefix: bool(o.prefix, true),
      url: str(o.url),
      jsonMode: false,
    },
  };
}

export function mcpDraftToPayload(d: McpFormDraft): { ok: true; payload: Record<string, unknown> } | { ok: false; error: string } {
  const name = d.name.trim();
  if (!name) return { ok: false, error: 'Enter a name for this MCP server.' };
  if (d.jsonMode) {
    let parsed: unknown;
    try {
      parsed = JSON.parse(d.jsonText);
    } catch (e) {
      return { ok: false, error: e instanceof Error ? e.message : 'Invalid JSON.' };
    }
    if (typeof parsed !== 'object' || parsed === null || Array.isArray(parsed)) {
      return { ok: false, error: 'MCP server config must be a JSON object.' };
    }
    const payload: Record<string, unknown> = { name, raw: parsed };
    if (d.oldName) payload.oldName = d.oldName;
    return { ok: true, payload };
  }
  const payload: Record<string, unknown> = {
    name,
    enabled: d.enabled,
    command: d.command.trim(),
    args: joinScriptAndArgs(d.scriptPath, d.extraArgs),
    env: linesToEnv(d.envText),
    cwd: d.cwd.trim(),
    trust: d.trust.trim(),
    prefix: d.prefix,
    url: d.url.trim(),
  };
  const timeoutRaw = String(d.timeoutMs ?? '').trim();
  const timeout = Number(timeoutRaw);
  if (Number.isInteger(timeout) && timeout > 0) payload.timeout_ms = timeout;
  if (d.oldName) payload.oldName = d.oldName;
  return { ok: true, payload };
}

export function mcpSummary(s: McpServerInfo): string {
  if (s.scriptPath) return s.scriptPath;
  if (s.url) return s.url;
  return [s.command, ...s.args].filter(Boolean).join(' ');
}

/** The approval dialog's title, as Android words it. */
export const approvalTitle = (a: ToolApproval): string =>
  a.replaces !== null ? 'Update the tool ' + a.tool.name + '?' : 'Add the tool ' + a.tool.name + '?';

/** "May reach: ..." for a tool, as Android words it. */
export const mayReach = (t: CustomToolInfo, offline: boolean): string =>
  'May reach: ' + (t.hosts.length ? t.hosts.join(', ') : offline ? 'no website (works offline)' : 'no website');

/** When a tool was added, as a date; '' when unknown. */
export const addedDate = (ms: number): string => (ms > 0 ? new Date(ms).toLocaleDateString() : '');
