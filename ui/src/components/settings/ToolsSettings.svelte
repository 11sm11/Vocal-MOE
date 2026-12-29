<script lang="ts">
  import { t } from '../../lib/text';
  // Settings > Tools, the Android app's (ToolsSettings.kt): what the model may use, MCP servers
  // from mcp.json, how web search runs, and the tools it made or installed, with Import tool and
  // inline code editing. The Windows app keeps the settings and serves the tools
  // (desktop/tools_server.h): its window reaches them through the desktop bridge, and a browser
  // (on the network too) through the server's /api/tools/*.
  import { onMount } from 'svelte';
  import { api, errorText } from '../../lib/api';
  import { desktop, desktopHas } from '../../lib/desktop';
  import {
    addedDate,
    emptyMcpDraft,
    mayReach,
    mcpDraftToPayload,
    mcpDraftToRaw,
    mcpServerToDraft,
    mcpSummary,
    readToolsState,
    restoreMcpBackup,
    syncDraftFromJson,
    TOOL_PROVIDERS,
    type McpActionResult,
    type McpFormDraft,
    type McpServerInfo,
    type ToolsPatch,
    type ToolsState,
  } from '../../lib/tools';

  let s = $state<ToolsState | null>(null);
  let message = $state('');
  let openTool = $state<string | null>(null);
  let confirmDelete = $state<string | null>(null);
  let fileInput: HTMLInputElement | undefined = $state();

  // Inline custom JS tool code drafts & per-tool status messages.
  let toolCodeDrafts = $state<Record<string, string>>({});
  let toolCodeMsg = $state<Record<string, { ok: boolean; text: string }>>({});

  // MCP manager state.
  let openMcp = $state<string | null>(null);
  let confirmDeleteMcp = $state<string | null>(null);
  let mcpDrafts = $state<Record<string, McpFormDraft>>({});
  let mcpMsg = $state<Record<string, { ok: boolean; text: string }>>({});
  let addingMcp = $state(false);
  let newMcpDraft = $state<McpFormDraft>(emptyMcpDraft());
  let newMcpMsg = $state<{ ok: boolean; text: string } | null>(null);
  let mcpUploadInput: HTMLInputElement | undefined = $state();
  let mcpUploadTarget = $state<string | null>(null); // '__new__' or server name

  // Consistent top "needs reload" banner state for MCP edits.
  let mcpReloadNeeded = $state(false);
  let reloadingMcp = $state(false);
  let mcpReloadError = $state('');
  let restoringMcp = $state(false);
  let mcpRestoreError = $state('');

  // The window's bridge when there is one; otherwise the server, which answers null when it has no tools.
  const bridged = desktopHas('toolsState');

  async function remote<T>(call: () => Promise<T>): Promise<T | null> {
    try {
      return await call();
    } catch {
      return null;
    }
  }

  const calls = {
    state: (): Promise<unknown> => (bridged ? desktop.toolsState() : remote(() => api.toolsState())),
    set: (patch: ToolsPatch): Promise<unknown> => (bridged ? desktop.toolsSet(patch) : remote(() => api.toolsSet(patch))),
    import: (text: string): Promise<{ ok: boolean; message: string } | null> =>
      bridged ? desktop.toolsImport(text) : remote(() => api.toolsImport(text)),
    enable: (name: string, on: boolean): Promise<unknown> =>
      bridged ? desktop.toolsEnable(name, on) : remote(() => api.toolsEnable(name, on)),
    remove: (name: string): Promise<unknown> => (bridged ? desktop.toolsDelete(name) : remote(() => api.toolsDelete(name))),
    updateCode: (name: string, code: string): Promise<McpActionResult | null> =>
      bridged && desktopHas('toolsUpdateCode')
        ? desktop.toolsUpdateCode(name, code)
        : remote(() => api.toolsUpdateCode(name, code)),
    mcpSave: (payload: Record<string, unknown>): Promise<McpActionResult | null> =>
      bridged && desktopHas('mcpSave') ? desktop.mcpSave(payload) : remote(() => api.mcpSave(payload)),
    mcpEnable: (name: string, on: boolean): Promise<McpActionResult | null> =>
      bridged && desktopHas('mcpEnable') ? desktop.mcpEnable(name, on) : remote(() => api.mcpEnable(name, on)),
    mcpDelete: (name: string): Promise<McpActionResult | null> =>
      bridged && desktopHas('mcpDelete') ? desktop.mcpDelete(name) : remote(() => api.mcpDelete(name)),
    mcpUploadScript: (filename: string, content: string): Promise<McpActionResult | null> =>
      bridged && desktopHas('mcpUploadScript')
        ? desktop.mcpUploadScript(filename, content)
        : remote(() => api.mcpUploadScript(filename, content)),
    mcpOpenScript: (path: string): Promise<McpActionResult | null> =>
      bridged && desktopHas('mcpOpenScript') ? desktop.mcpOpenScript(path) : remote(() => api.mcpOpenScript(path)),
  };

  async function refresh() {
    s = readToolsState(await calls.state());
  }

  async function change(patch: ToolsPatch) {
    const next = readToolsState(await calls.set(patch));
    if (next) s = next;
    else await refresh();
  }

  async function importFile(e: Event) {
    const input = e.currentTarget as HTMLInputElement;
    const f = input.files?.[0];
    input.value = '';
    if (!f) return;
    const r = await calls.import(await f.text());
    message = r?.message ?? t('tools.import.noAnswer');
    await refresh();
  }

  async function setEnabled(name: string, on: boolean) {
    const next = readToolsState(await calls.enable(name, on));
    if (next) s = next;
  }

  async function remove(name: string) {
    confirmDelete = null;
    if (openTool === name) openTool = null;
    const next = readToolsState(await calls.remove(name));
    if (next) s = next;
  }

  function toggleTool(name: string, code: string) {
    if (openTool === name) {
      openTool = null;
      return;
    }
    openTool = name;
    toolCodeDrafts = { ...toolCodeDrafts, [name]: code };
    const { [name]: _, ...rest } = toolCodeMsg;
    toolCodeMsg = rest;
  }

  async function saveToolCode(name: string) {
    const code = toolCodeDrafts[name] ?? '';
    const r = await calls.updateCode(name, code);
    if (!r) {
      toolCodeMsg = { ...toolCodeMsg, [name]: { ok: false, text: t('tools.code.failed') } };
      return;
    }
    if (r.state) {
      const next = readToolsState(r.state);
      if (next) s = next;
    } else if (r.ok) {
      await refresh();
    }
    toolCodeMsg = {
      ...toolCodeMsg,
      [name]: { ok: r.ok, text: r.message ?? (r.ok ? t('tools.code.saved', { name }) : t('tools.code.failed')) },
    };
  }

  function toggleMcpCard(srv: McpServerInfo) {
    if (openMcp === srv.name) {
      openMcp = null;
      confirmDeleteMcp = null;
      return;
    }
    openMcp = srv.name;
    confirmDeleteMcp = null;
    mcpDrafts = { ...mcpDrafts, [srv.name]: mcpServerToDraft(srv) };
    const { [srv.name]: _, ...rest } = mcpMsg;
    mcpMsg = rest;
  }

  function setDraftMode(target: string, toJson: boolean) {
    const draft = target === '__new__' ? newMcpDraft : mcpDrafts[target];
    if (!draft || draft.jsonMode === toJson) return;
    if (toJson) {
      const next: McpFormDraft = { ...draft, jsonMode: true, jsonText: JSON.stringify(mcpDraftToRaw(draft), null, 2) };
      if (target === '__new__') newMcpDraft = next;
      else mcpDrafts = { ...mcpDrafts, [target]: next };
      return;
    }
    const synced = syncDraftFromJson(draft);
    if (!synced.ok) {
      const msg = { ok: false, text: synced.error };
      if (target === '__new__') newMcpMsg = msg;
      else mcpMsg = { ...mcpMsg, [target]: msg };
      return;
    }
    if (target === '__new__') {
      newMcpDraft = synced.draft;
      newMcpMsg = null;
    } else {
      mcpDrafts = { ...mcpDrafts, [target]: synced.draft };
      const { [target]: _, ...rest } = mcpMsg;
      mcpMsg = rest;
    }
  }

  function triggerUploadScript(target: string) {
    mcpUploadTarget = target;
    mcpUploadInput?.click();
  }

  async function onUploadScript(e: Event) {
    const input = e.currentTarget as HTMLInputElement;
    const f = input.files?.[0];
    input.value = '';
    const target = mcpUploadTarget;
    mcpUploadTarget = null;
    if (!f || !target) return;
    const content = await f.text();
    const r = await calls.mcpUploadScript(f.name, content);
    if (!r || !r.ok || !r.path) {
      const msg = { ok: false, text: r?.message ?? t('tools.mcp.noAnswer') };
      if (target === '__new__') newMcpMsg = msg;
      else mcpMsg = { ...mcpMsg, [target]: msg };
      return;
    }
    const draft = target === '__new__' ? newMcpDraft : mcpDrafts[target];
    if (!draft) return;
    const next: McpFormDraft = { ...draft, scriptPath: r.path };
    if (next.jsonMode) next.jsonText = JSON.stringify(mcpDraftToRaw(next), null, 2);
    const okMsg = { ok: true, text: r.message ?? r.path };
    if (target === '__new__') {
      newMcpDraft = next;
      newMcpMsg = okMsg;
    } else {
      mcpDrafts = { ...mcpDrafts, [target]: next };
      mcpMsg = { ...mcpMsg, [target]: okMsg };
    }
  }

  async function openScriptExternally(target: string, scriptPath: string) {
    const r = await calls.mcpOpenScript(scriptPath);
    const msg = { ok: Boolean(r?.ok), text: r?.message ?? t('tools.mcp.noAnswer') };
    if (target === '__new__') newMcpMsg = msg;
    else mcpMsg = { ...mcpMsg, [target]: msg };
  }

  async function saveMcp(target: string) {
    const draft = target === '__new__' ? newMcpDraft : mcpDrafts[target];
    if (!draft) return;
    const built = mcpDraftToPayload(draft);
    if (!built.ok) {
      const msg = { ok: false, text: built.error };
      if (target === '__new__') newMcpMsg = msg;
      else mcpMsg = { ...mcpMsg, [target]: msg };
      return;
    }
    const r = await calls.mcpSave(built.payload);
    if (!r) {
      const msg = { ok: false, text: t('tools.mcp.noAnswer') };
      if (target === '__new__') newMcpMsg = msg;
      else mcpMsg = { ...mcpMsg, [target]: msg };
      return;
    }
    if (r.state) {
      const next = readToolsState(r.state);
      if (next) s = next;
    } else if (r.ok) {
      await refresh();
    }
    if (!r.ok) {
      const msg = { ok: false, text: r.message ?? t('tools.mcp.noAnswer') };
      if (target === '__new__') newMcpMsg = msg;
      else mcpMsg = { ...mcpMsg, [target]: msg };
      return;
    }
    mcpReloadNeeded = true;
    mcpReloadError = '';
    const savedName = draft.name.trim();
    if (target === '__new__') {
      addingMcp = false;
      newMcpDraft = emptyMcpDraft();
      newMcpMsg = null;
      openMcp = savedName;
      const savedSrv = s?.mcpServers.find((m) => m.name === savedName);
      if (savedSrv) mcpDrafts = { ...mcpDrafts, [savedName]: mcpServerToDraft(savedSrv) };
      mcpMsg = { ...mcpMsg, [savedName]: { ok: true, text: r.message ?? 'Saved.' } };
    } else {
      openMcp = savedName;
      const savedSrv = s?.mcpServers.find((m) => m.name === savedName);
      if (savedSrv) mcpDrafts = { ...mcpDrafts, [savedName]: mcpServerToDraft(savedSrv) };
      mcpMsg = { ...mcpMsg, [savedName]: { ok: true, text: r.message ?? 'Saved.' } };
    }
  }

  async function toggleMcpEnabled(name: string, on: boolean) {
    const r = await calls.mcpEnable(name, on);
    if (r?.state) {
      const next = readToolsState(r.state);
      if (next) s = next;
    } else {
      await refresh();
    }
    if (r?.ok) {
      mcpReloadNeeded = true;
      mcpReloadError = '';
      if (mcpDrafts[name]) {
        const updated = s?.mcpServers.find((m) => m.name === name);
        if (updated) mcpDrafts = { ...mcpDrafts, [name]: mcpServerToDraft(updated) };
      }
    } else if (r?.message) {
      mcpMsg = { ...mcpMsg, [name]: { ok: false, text: r.message } };
    }
  }

  async function removeMcp(name: string) {
    confirmDeleteMcp = null;
    if (openMcp === name) openMcp = null;
    const r = await calls.mcpDelete(name);
    if (r?.state) {
      const next = readToolsState(r.state);
      if (next) s = next;
    } else {
      await refresh();
    }
    if (r?.ok) {
      mcpReloadNeeded = true;
      mcpReloadError = '';
    }
  }

  async function restoreMcp() {
    if (!s || restoringMcp) return;
    restoringMcp = true;
    mcpRestoreError = '';
    try {
      const r = await restoreMcpBackup(
        s,
        () => (bridged && desktopHas('mcpRestore') ? desktop.mcpRestore() : remote(() => api.mcpRestore())),
        () => (bridged && desktopHas('mcpList') ? desktop.mcpList() : remote(() => api.mcpList())),
      );
      s = r.state;
      if (r.ok) {
        openMcp = null;
        confirmDeleteMcp = null;
        mcpDrafts = {};
        mcpMsg = {};
        mcpReloadNeeded = true;
        mcpReloadError = '';
      } else {
        mcpRestoreError = r.message || t('tools.mcp.noAnswer');
      }
    } finally {
      restoringMcp = false;
    }
  }

  function startAddMcp() {
    addingMcp = true;
    newMcpDraft = emptyMcpDraft();
    newMcpMsg = null;
  }

  async function reloadMcp() {
    reloadingMcp = true;
    mcpReloadError = '';
    try {
      const r = await api.mcpReload();
      if (!r.ok) {
        mcpReloadError = r.error ?? 'Unknown error';
      } else {
        mcpReloadNeeded = false;
      }
    } catch (e) {
      mcpReloadError = errorText(e);
    } finally {
      reloadingMcp = false;
    }
  }

  onMount(() => {
    void refresh();
    const again = () => void refresh();
    window.addEventListener('bmoe-tools-changed', again);
    return () => window.removeEventListener('bmoe-tools-changed', again);
  });
</script>

{#snippet mcpEditor(draft: McpFormDraft, target: string, isNew: boolean, status: { ok: boolean; text: string } | null)}
  <div class="mcp-body">
    <div class="row mcp-modes">
      <button type="button" class:primary={!draft.jsonMode} onclick={() => setDraftMode(target, false)}>{t('tools.mcp.mode.form')}</button>
      <button type="button" class:primary={draft.jsonMode} onclick={() => setDraftMode(target, true)}>{t('tools.mcp.mode.json')}</button>
      <button type="button" class="primary" onclick={() => saveMcp(target)}>{t('tools.mcp.save')}</button>
    </div>

    <label class="field">
      <span>{t('tools.mcp.name')}</span>
      <input type="text" spellcheck="false" bind:value={draft.name} placeholder={t('tools.mcp.name.placeholder')} />
    </label>

    {#if draft.jsonMode}
      <label class="field">
        <span>{t('tools.mcp.mode.json')}</span>
        <textarea class="code code-edit" spellcheck="false" bind:value={draft.jsonText}></textarea>
      </label>
    {:else}
      <label class="field">
        <span>{t('tools.mcp.command')}</span>
        <input type="text" spellcheck="false" bind:value={draft.command} placeholder={t('tools.mcp.command.placeholder')} />
      </label>

      <div class="field">
        <span>{t('tools.mcp.script')}</span>
        <div class="path-row">
          <input
            type="text"
            spellcheck="false"
            bind:value={draft.scriptPath}
            placeholder={t('tools.mcp.script.placeholder')}
          />
          <button type="button" onclick={() => triggerUploadScript(target)}>{t('tools.mcp.upload')}</button>
        </div>
      </div>

      <label class="field">
        <span>{t('tools.mcp.extraArgs')}</span>
        <input type="text" spellcheck="false" bind:value={draft.extraArgs} />
      </label>

      <label class="field">
        <span>{t('tools.mcp.env')}</span>
        <textarea class="code env-edit" spellcheck="false" bind:value={draft.envText}></textarea>
      </label>

      <div class="setting">
        <label class="what" for="mcp-trust-{target}">
          <span class="label">{t('tools.mcp.trust')}</span>
        </label>
        <select id="mcp-trust-{target}" bind:value={draft.trust}>
          <option value="read">{t('tools.mcp.trust.read')}</option>
          <option value="">{t('tools.mcp.trust.default')}</option>
        </select>
      </div>

      <div class="setting">
        <label class="what" for="mcp-prefix-{target}">
          <span class="label">{t('tools.mcp.prefix')}</span>
        </label>
        <input id="mcp-prefix-{target}" type="checkbox" class="switch" role="switch" bind:checked={draft.prefix} />
      </div>

      <div class="mcp-grid">
        <label class="field">
          <span>{t('tools.mcp.timeout')}</span>
          <input type="number" min="1000" step="1000" bind:value={draft.timeoutMs} placeholder="30000" />
        </label>
        <label class="field">
          <span>{t('tools.mcp.cwd')}</span>
          <input type="text" spellcheck="false" bind:value={draft.cwd} />
        </label>
      </div>

      <label class="field">
        <span>{t('tools.mcp.url')}</span>
        <input type="url" spellcheck="false" bind:value={draft.url} placeholder={t('tools.mcp.url.placeholder')} />
      </label>
    {/if}

    <div class="row">
      <button type="button" class="primary" onclick={() => saveMcp(target)}>{t('tools.mcp.save')}</button>
      {#if draft.scriptPath.trim()}
        <button type="button" onclick={() => openScriptExternally(target, draft.scriptPath)}>{t('tools.mcp.editScript')}</button>
      {/if}
      {#if isNew}
        <button type="button" onclick={() => { addingMcp = false; newMcpMsg = null; }}>{t('tools.mcp.cancel')}</button>
      {:else if confirmDeleteMcp === target}
        <span class="small">{t('tools.mcp.delete.confirm', { name: target })}</span>
        <button type="button" class="danger" onclick={() => removeMcp(target)}>{t('tools.delete')}</button>
        <button type="button" onclick={() => (confirmDeleteMcp = null)}>{t('tools.keep')}</button>
      {:else}
        <button type="button" class="danger" onclick={() => (confirmDeleteMcp = target)}>{t('tools.delete')}</button>
      {/if}
    </div>
    {#if status}
      <p class="small" class:error={!status.ok} class:muted={status.ok} role="status">{status.text}</p>
    {/if}
  </div>
{/snippet}

{#if s}
  <section class="section" aria-labelledby="tools-title">
    {#if mcpReloadNeeded}
      <div class="banner warn">
        <span>{t('tools.mcp.reloadNeeded')}</span>
        <button type="button" class="primary" onclick={reloadMcp} disabled={reloadingMcp}>
          {reloadingMcp ? t('tools.mcp.reloading') : t('tools.mcp.reload')}
        </button>
      </div>
    {/if}
    {#if mcpReloadError}
      <p class="banner error" role="alert">{t('tools.mcp.reloadFailed')} {mcpReloadError}</p>
    {/if}

    <h2 id="tools-title">{t('tools.title')}</h2>
    <p class="muted small">{t('tools.help')}</p>
    <div class="setting">
      <label class="what" for="tools-master">
        <span class="label">{t('tools.master')}</span>
        <span class="muted small">{t('tools.master.help')}</span>
      </label>
      <input id="tools-master" type="checkbox" class="switch" role="switch" checked={s.master} onchange={(e) => change({ master: e.currentTarget.checked })} />
    </div>

    {#if s.master}
      <div class="mcp-head">
        <h3>{t('tools.mcp')}</h3>
        {#if s.hasBackup && !s.mcpWarning}
          <button type="button" class="mcp-restore-secondary small" onclick={restoreMcp} disabled={restoringMcp}>{t('tools.mcp.restore')}</button>
        {/if}
      </div>
      <p class="muted small">{t('tools.mcp.help')}</p>
      {#if s.mcpWarning}
        <div class="banner error" role="alert">
          <span>{s.mcpWarning}</span>
          {#if s.hasBackup}
            <button type="button" class="primary" onclick={restoreMcp} disabled={restoringMcp}>{t('tools.mcp.restore')}</button>
          {/if}
        </div>
      {/if}
      {#if mcpRestoreError}
        <p class="banner error" role="alert">{mcpRestoreError}</p>
      {/if}
      {#if s.mcpServers.length === 0 && !addingMcp}
        <p class="muted small">{t('tools.mcp.none')}</p>
      {/if}
      {#each s.mcpServers as srv (srv.name)}
        <div class="tool">
          <div class="tool-head">
            <button type="button" class="tool-open" aria-expanded={openMcp === srv.name} onclick={() => toggleMcpCard(srv)}>
              <span class="tool-name">{srv.name}</span>
              <span class="muted small" class:clamp={openMcp !== srv.name}>{mcpSummary(srv)}</span>
            </button>
            <input
              type="checkbox"
              class="switch"
              role="switch"
              aria-label={srv.name}
              checked={srv.enabled}
              onchange={(e) => toggleMcpEnabled(srv.name, e.currentTarget.checked)}
            />
          </div>
          {#if openMcp === srv.name && mcpDrafts[srv.name]}
            {@render mcpEditor(mcpDrafts[srv.name], srv.name, false, mcpMsg[srv.name] ?? null)}
          {/if}
        </div>
      {/each}

      {#if addingMcp}
        <div class="tool">
          {@render mcpEditor(newMcpDraft, '__new__', true, newMcpMsg)}
        </div>
      {:else}
        <div class="row">
          <button type="button" onclick={startAddMcp}>{t('tools.mcp.add')}</button>
        </div>
      {/if}
      <input
        bind:this={mcpUploadInput}
        type="file"
        accept=".py,.js,.ts,.mjs,.cjs,.ps1,.bat,.cmd,.sh"
        hidden
        onchange={onUploadScript}
      />

      <h3>{t('tools.web')}</h3>
      <div class="setting">
        <label class="what" for="tools-web">
          <span class="label">{t('tools.web.switch')}</span>
          <span class="muted small">{t('tools.web.help')}</span>
        </label>
        <input id="tools-web" type="checkbox" class="switch" role="switch" checked={s.web} onchange={(e) => change({ web: e.currentTarget.checked })} />
      </div>
      {#if s.web}
        <div class="setting">
          <label class="what" for="tools-provider"><span class="label">{t('tools.provider')}</span></label>
          <select id="tools-provider" value={s.provider} onchange={(e) => change({ provider: e.currentTarget.value })}>
            {#each TOOL_PROVIDERS as p (p.id)}<option value={p.id}>{p.label}</option>{/each}
          </select>
        </div>
        {#if s.provider === 'brave'}
          <label class="field">
            <span>{t('tools.brave')}</span>
            <input type="password" autocomplete="off" value={s.braveKey} onchange={(e) => change({ braveKey: e.currentTarget.value })} />
            <span class="muted small">{t('tools.brave.help')}</span>
          </label>
        {:else if s.provider === 'tavily'}
          <label class="field">
            <span>{t('tools.tavily')}</span>
            <input type="password" autocomplete="off" value={s.tavilyKey} onchange={(e) => change({ tavilyKey: e.currentTarget.value })} />
            <span class="muted small">{t('tools.tavily.help')}</span>
          </label>
        {:else if s.provider === 'searxng'}
          <label class="field">
            <span>{t('tools.searx')}</span>
            <input type="url" value={s.searxUrl} onchange={(e) => change({ searxUrl: e.currentTarget.value })} />
            <span class="muted small">{t('tools.searx.help')}</span>
          </label>
        {:else}
          <p class="muted small">{t('tools.ddg.help')}</p>
        {/if}
      {/if}

      <h3>{t('tools.computer')}</h3>
      <p class="muted small">{t('tools.computer.help')}</p>
      <div class="setting">
        <label class="what" for="tools-device">
          <span class="label">{t('tools.device')}</span>
          <span class="muted small">{t('tools.device.help')}</span>
        </label>
        <input id="tools-device" type="checkbox" class="switch" role="switch" checked={s.device} onchange={(e) => change({ device: e.currentTarget.checked })} />
      </div>
      <div class="setting">
        <label class="what" for="tools-location">
          <span class="label">{t('tools.location')}</span>
          <span class="muted small">{t('tools.location.help')}</span>
        </label>
        <input id="tools-location" type="checkbox" class="switch" role="switch" checked={s.location} onchange={(e) => change({ location: e.currentTarget.checked })} />
      </div>
      <div class="setting">
        <label class="what" for="tools-calendar">
          <span class="label">{t('tools.calendar')}</span>
          <span class="muted small">{t('tools.calendar.help')}</span>
        </label>
        <input id="tools-calendar" type="checkbox" class="switch" role="switch" checked={s.calendar} onchange={(e) => change({ calendar: e.currentTarget.checked })} />
      </div>
      <div class="setting">
        <label class="what" for="tools-clipboard">
          <span class="label">{t('tools.clipboard')}</span>
          <span class="muted small">{t('tools.clipboard.help')}</span>
        </label>
        <input id="tools-clipboard" type="checkbox" class="switch" role="switch" checked={s.clipboard} onchange={(e) => change({ clipboard: e.currentTarget.checked })} />
      </div>
      <p class="muted small">{t('tools.photos')}</p>

      <h3>{t('tools.added')}</h3>
      <div class="setting">
        <label class="what" for="tools-custom">
          <span class="label">{t('tools.custom')}</span>
          <span class="muted small">{t('tools.custom.help')}</span>
        </label>
        <input id="tools-custom" type="checkbox" class="switch" role="switch" checked={s.custom} onchange={(e) => change({ custom: e.currentTarget.checked })} />
      </div>
      {#if s.tools.length === 0}
        <p class="muted small">{t('tools.none')}</p>
      {/if}
      {#each s.tools as tool (tool.name)}
        <div class="tool">
          <div class="tool-head">
            <button type="button" class="tool-open" aria-expanded={openTool === tool.name} onclick={() => toggleTool(tool.name, tool.code)}>
              <span class="tool-name">{tool.name}</span>
              <span class="muted small" class:clamp={openTool !== tool.name}>{tool.description}</span>
            </button>
            <input type="checkbox" class="switch" role="switch" aria-label={tool.name} checked={tool.enabled} onchange={(e) => setEnabled(tool.name, e.currentTarget.checked)} />
          </div>
          {#if openTool === tool.name}
            <p class="muted small">{t('tools.version', { version: tool.version })}{#if addedDate(tool.added)}{t('tools.addedOn', { date: addedDate(tool.added) })}{/if}{#if tool.source} · {tool.source}{/if}</p>
            <p class="muted small">{mayReach(tool, false)}</p>
            <textarea class="code code-edit" spellcheck="false" bind:value={toolCodeDrafts[tool.name]}></textarea>
            {#if confirmDelete === tool.name}
              <p class="small">{t('tools.delete.confirm', { name: tool.name })}</p>
              <div class="row">
                <button type="button" class="danger" onclick={() => remove(tool.name)}>{t('tools.delete')}</button>
                <button type="button" onclick={() => (confirmDelete = null)}>{t('tools.keep')}</button>
              </div>
            {:else}
              <div class="row">
                <button type="button" class="primary" onclick={() => saveToolCode(tool.name)}>{t('tools.code.save')}</button>
                <button type="button" class="danger" onclick={() => (confirmDelete = tool.name)}>{t('tools.delete')}</button>
              </div>
            {/if}
            {#if toolCodeMsg[tool.name]}
              <p class="small" class:error={!toolCodeMsg[tool.name].ok} class:muted={toolCodeMsg[tool.name].ok} role="status">{toolCodeMsg[tool.name].text}</p>
            {/if}
          {/if}
        </div>
      {/each}
      <div class="row">
        <button type="button" onclick={() => fileInput?.click()}>{t('tools.import')}</button>
        <input bind:this={fileInput} type="file" accept="application/json,.json" hidden onchange={importFile} />
      </div>
      {#if message}<p class="muted small" role="status">{message}</p>{/if}
    {/if}
  </section>
{/if}

<style>
  .section {
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .section :global(.setting .what) {
    flex: 1 1 16rem;
    min-width: 0;
    white-space: normal;
    overflow-wrap: anywhere;
  }
  .section :global(.switch) {
    flex-shrink: 0;
  }
  .section select,
  .field input,
  .field textarea {
    max-width: 100%;
    min-width: 0;
  }
  .banner {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    padding: var(--s2) var(--s3);
    margin: 0 0 var(--s3);
    border-radius: var(--radius);
    border: var(--edge) solid var(--line);
  }
  .banner.warn {
    background: var(--warn-bg, var(--surface));
    border-color: var(--warn, var(--line));
  }
  .banner.error {
    color: var(--err);
    border-color: var(--err);
  }
  h3 {
    margin: var(--s3) 0 0;
    font-size: 0.95rem;
  }
  .field {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    padding: var(--s1) 0;
    min-width: 0;
  }
  .path-row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s2);
    align-items: center;
    min-width: 0;
  }
  .path-row input {
    flex: 1 1 14rem;
    min-width: 0;
  }
  .mcp-head {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    margin: var(--s3) 0 0;
  }
  .mcp-head h3 {
    margin: 0;
  }
  .mcp-restore-secondary {
    background: none;
    border-color: transparent;
    color: inherit;
    opacity: 0.8;
  }
  .mcp-restore-secondary:hover,
  .mcp-restore-secondary:focus-visible {
    opacity: 1;
  }
  .mcp-body {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    padding-top: var(--s1);
    min-width: 0;
  }
  .mcp-modes {
    margin-bottom: var(--s1);
  }
  .mcp-grid {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(11rem, 1fr));
    gap: var(--s2);
  }
  .tool {
    display: flex;
    flex-direction: column;
    min-width: 0;
    max-width: 100%;
    overflow-wrap: anywhere;
    gap: var(--s1);
    padding: var(--s2);
    margin: var(--s2) 0;
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    background: var(--surface);
  }
  .tool-head {
    display: flex;
    align-items: center;
    gap: var(--s2);
    min-width: 0;
  }
  .tool-head .switch {
    flex-shrink: 0;
  }
  .tool-open {
    flex: 1 1 auto;
    min-width: 0;
    white-space: normal;
    overflow-wrap: anywhere;
    display: flex;
    flex-direction: column;
    align-items: stretch;
    gap: 2px;
    text-align: left;
    background: none;
    border: 0;
    padding: 0;
    color: inherit;
    cursor: pointer;
  }
  .tool-name {
    font-family: var(--mono, monospace);
    font-weight: 600;
  }
  .clamp {
    display: -webkit-box;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    -webkit-box-orient: vertical;
    overflow: hidden;
  }
  .code {
    max-height: 260px;
    overflow: auto;
    font-family: var(--mono, monospace);
    font-size: 0.75rem;
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }
  .code-edit {
    width: 100%;
    min-height: 160px;
    max-height: 360px;
    resize: vertical;
    box-sizing: border-box;
  }
  .env-edit {
    width: 100%;
    min-height: 64px;
    max-height: 180px;
    resize: vertical;
    box-sizing: border-box;
  }
  .danger {
    color: var(--err);
    align-self: flex-start;
  }
  .error {
    color: var(--err);
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s2);
    align-items: center;
  }
</style>
