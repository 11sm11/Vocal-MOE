import { describe, expect, it, vi } from 'vitest';
import { readFileSync } from 'node:fs';
import {
  approvalTitle,
  emptyMcpDraft,
  envToLines,
  joinScriptAndArgs,
  linesToEnv,
  mayReach,
  mcpDraftToPayload,
  mcpDraftToRaw,
  mcpServerToDraft,
  mcpSummary,
  readToolsState,
  restoreMcpBackup,
  splitScriptAndArgs,
  syncDraftFromJson,
  TOOL_PROVIDERS,
} from './tools';

const state = {
  master: true, web: true, device: true, location: false, calendar: false, clipboard: false, custom: true,
  provider: 'brave', braveKey: 'k', tavilyKey: '', searxUrl: '', running: true,
  tools: [{ name: 'gold_price', description: 'Gold', hosts: ['api.example.com'], code: 'return 1', version: 2, source: 'written by the model', enabled: false, added: 1700000000000 }],
  mcpServers: [{
    name: 'roku',
    enabled: true,
    command: 'python',
    args: ['C:\\Scripts\\roku_mcp.py', '--port', '8060'],
    env: { ROKU_IP: '192.168.1.83' },
    cwd: '',
    timeout_ms: 30000,
    trust: 'read',
    prefix: false,
    url: '',
    headers: {},
    scriptPath: 'C:\\Scripts\\roku_mcp.py',
    raw: { command: 'python', args: ['C:\\Scripts\\roku_mcp.py', '--port', '8060'], trust: 'read', prefix: false },
  }],
  mcpWarning: '',
  approval: { id: 3, tool: { name: 'gold_price', description: 'Gold', hosts: [], code: 'x', version: 1 }, origin: 'written by the model', replaces: 2 },
};

describe('tools state from the Windows app', () => {
  it('reads the settings, saved tools, MCP servers and the waiting approval', () => {
    const s = readToolsState(state)!;
    expect(s.provider).toBe('brave');
    expect(s.tools[0]).toMatchObject({ name: 'gold_price', enabled: false, hosts: ['api.example.com'] });
    expect(s.mcpServers).toHaveLength(1);
    expect(s.mcpServers[0]).toMatchObject({ name: 'roku', enabled: true, command: 'python', prefix: false, trust: 'read' });
    expect(s.approval).toMatchObject({ id: 3, replaces: 2, origin: 'written by the model' });
    expect(approvalTitle(s.approval!)).toBe('Update the tool gold_price?');
  });
  it('is null when the app has no tools', () => {
    expect(readToolsState(null)).toBeNull();
    expect(readToolsState({})).toBeNull();
  });
  it('fills defaults and rejects an unknown provider', () => {
    const s = readToolsState({ master: false, provider: 'other' })!;
    expect(s.provider).toBe('duckduckgo');
    expect(s.web).toBe(true);
    expect(s.location).toBe(false);
    expect(s.mcpServers).toEqual([]);
    expect(s.mcpWarning).toBe('');
    expect(s.approval).toBeNull();
  });
  it('words a new tool and its sites as Android does', () => {
    const a = { id: 1, tool: { name: 'w', description: '', hosts: [], code: '', version: 1, source: '', enabled: true, added: 0 }, origin: 'o', replaces: null };
    expect(approvalTitle(a)).toBe('Add the tool w?');
    expect(mayReach(a.tool, true)).toBe('May reach: no website (works offline)');
  });
  it('offers the free search sites and the keyed services', () => {
    expect(TOOL_PROVIDERS.map((p) => p.id)).toEqual(['duckduckgo', 'bing', 'yahoo', 'startpage', 'brave_web', 'google', 'brave', 'tavily', 'searxng']);
  });
});

describe('MCP form and JSON helpers', () => {
  it('converts env records to KEY=VALUE lines and back', () => {
    const text = envToLines({ A: '1', B: 'two=three' });
    expect(text).toBe('A=1\nB=two=three');
    expect(linesToEnv('A=1\n\n  B=two=three  \ninvalid')).toEqual({ A: '1', B: 'two=three' });
  });
  it('splits and rejoins script path and extra args', () => {
    const split = splitScriptAndArgs(['C:\\a\\b.py', '--flag', 'hello world'], 'C:\\a\\b.py');
    expect(split).toEqual({ script: 'C:\\a\\b.py', extraArgs: '--flag "hello world"' });
    expect(joinScriptAndArgs(split.script, split.extraArgs)).toEqual(['C:\\a\\b.py', '--flag', 'hello world']);
  });
  it('round-trips a server draft through Form and JSON modes', () => {
    const s = readToolsState(state)!.mcpServers[0];
    expect(mcpSummary(s)).toBe('C:\\Scripts\\roku_mcp.py');
    const draft = mcpServerToDraft(s);
    const raw = mcpDraftToRaw(draft);
    expect(raw).toMatchObject({ command: 'python', trust: 'read', prefix: false, env: { ROKU_IP: '192.168.1.83' } });
    const synced = syncDraftFromJson({ ...draft, jsonMode: true, jsonText: JSON.stringify({ command: 'node', args: ['srv.js', '--fast'], disabled: true }) });
    expect(synced.ok).toBe(true);
    if (synced.ok) {
      expect(synced.draft.command).toBe('node');
      expect(synced.draft.scriptPath).toBe('srv.js');
      expect(synced.draft.extraArgs).toBe('--fast');
      expect(synced.draft.enabled).toBe(false);
    }
  });
  it('validates payloads in both Form and JSON mode', () => {
    const blank = emptyMcpDraft();
    expect(mcpDraftToPayload(blank).ok).toBe(false);
    const formPayload = mcpDraftToPayload({ ...blank, name: 'my_mcp', scriptPath: 'C:\\m.py' });
    expect(formPayload.ok).toBe(true);
    if (formPayload.ok) {
      expect(formPayload.payload).toMatchObject({ name: 'my_mcp', command: 'python', args: ['C:\\m.py'], trust: 'read', prefix: false });
    }
    const badJson = mcpDraftToPayload({ ...blank, name: 'my_mcp', jsonMode: true, jsonText: '{bad' });
    expect(badJson.ok).toBe(false);
  });
});

describe('MCP backup restore', () => {
  it('reads hasBackup and defaults to false', () => {
    expect(readToolsState({ ...state, hasBackup: true })!.hasBackup).toBe(true);
    expect(readToolsState({ ...state, hasBackup: false })!.hasBackup).toBe(false);
    expect(readToolsState(state)!.hasBackup).toBe(false);
  });
  it('restores the backup and reloads the MCP list, clearing the warning', async () => {
    const current = readToolsState({ ...state, mcpServers: [], mcpWarning: 'mcp.json is not valid JSON', hasBackup: true })!;
    const restore = vi.fn(async () => ({ ok: true, state: { ...state, hasBackup: true } }));
    const list = vi.fn(async () => ({ servers: state.mcpServers, warning: '', hasBackup: true }));
    const r = await restoreMcpBackup(current, restore, list);
    expect(restore).toHaveBeenCalledOnce();
    expect(list).toHaveBeenCalledOnce();
    expect(r.ok).toBe(true);
    expect(r.state.mcpWarning).toBe('');
    expect(r.state.mcpServers.map((m) => m.name)).toEqual(['roku']);
    expect(r.state.hasBackup).toBe(true);
  });
  it('keeps the current state and warning when restoring fails', async () => {
    const current = readToolsState({ ...state, mcpWarning: 'mcp.json is not valid JSON', hasBackup: true })!;
    const list = vi.fn(async () => null);
    const r = await restoreMcpBackup(current, async () => ({ ok: false, message: 'failed' }), list);
    expect(r.ok).toBe(false);
    expect(r.message).toBe('failed');
    expect(r.state).toBe(current);
    expect(list).not.toHaveBeenCalled();
  });
});

describe('MCP editor Save button', () => {
  // The MCP editor is one snippet for the Form and JSON views, used for a saved server and a new one:
  // its Save button sits after both views' fields, outside the JSON-only branch, and saves through saveMcp.
  const src = readFileSync(new URL('../components/settings/ToolsSettings.svelte', import.meta.url), 'utf8');
  const start = src.indexOf('{#snippet mcpEditor(');
  const editor = src.slice(start, src.indexOf('{/snippet}', start));

  it('shows Save in the Form view as in the JSON view, for existing and new servers', () => {
    const branch = editor.indexOf('{#if draft.jsonMode}');
    const branchEnd = editor.indexOf('{/if}', editor.indexOf('{:else}', branch));
    const top = editor.indexOf('<div class="row mcp-modes">');
    const topEnd = editor.indexOf('</div>', top);
    expect(editor.slice(top, topEnd)).toContain('<button type="button" class="primary" onclick={() => saveMcp(target)}>');
    const save = editor.lastIndexOf('onclick={() => saveMcp(target)}');
    expect(start).toBeGreaterThan(-1);
    expect(branch).toBeGreaterThan(-1);
    expect(save).toBeGreaterThan(branchEnd);
    expect(editor.slice(save, editor.indexOf('</button>', save))).toContain("t('tools.mcp.save')");
    expect(editor.match(/saveMcp\(target\)/g)).toHaveLength(2);
    expect(src).toContain('{@render mcpEditor(mcpDrafts[srv.name], srv.name, false,');
    expect(src).toContain("{@render mcpEditor(newMcpDraft, '__new__', true,");
  });

  it('builds a form payload that save sends, and reports a form error', () => {
    const draft = { ...emptyMcpDraft(), name: 'edited', command: 'python', scriptPath: 'C:\\m.py' };
    expect(draft.jsonMode).toBe(false);
    const built = mcpDraftToPayload(draft);
    expect(built.ok).toBe(true);
    expect(mcpDraftToPayload({ ...draft, name: '  ' }).ok).toBe(false);
  });

  it('saves numeric, string and empty MCP timeout values', () => {
    const draft = { ...emptyMcpDraft(), name: 'edited', command: 'python', scriptPath: 'C:\\m.py' };
    for (const timeoutMs of [60000 as unknown as string, '60000']) {
      const built = mcpDraftToPayload({ ...draft, timeoutMs });
      expect(built.ok).toBe(true);
      if (built.ok) expect(built.payload.timeout_ms).toBe(60000);
      expect(mcpDraftToRaw({ ...draft, timeoutMs }).timeout_ms).toBe(60000);
    }
    const empty = mcpDraftToPayload({ ...draft, timeoutMs: '' });
    expect(empty.ok).toBe(true);
    if (empty.ok) expect(empty.payload).not.toHaveProperty('timeout_ms');
    expect(mcpDraftToRaw({ ...draft, timeoutMs: '' })).not.toHaveProperty('timeout_ms');
  });
});
