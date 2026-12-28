<script lang="ts">
  import { t } from '../../lib/text';
  // Settings > Tools, the Android app's (ToolsSettings.kt): what the model may use, how web search
  // runs, and the tools it made or installed, with Import tool. The Windows app keeps the settings
  // and serves the tools (desktop/tools_server.h): its window reaches them through the desktop
  // bridge, and a browser (on the network too) through the server's /api/tools/*.
  import { onMount } from 'svelte';
  import { api } from '../../lib/api';
  import { desktop, desktopHas } from '../../lib/desktop';
  import { addedDate, mayReach, readToolsState, TOOL_PROVIDERS, type ToolsPatch, type ToolsState } from '../../lib/tools';

  let s = $state<ToolsState | null>(null);
  let message = $state('');
  let openTool = $state<string | null>(null);
  let confirmDelete = $state<string | null>(null);
  let fileInput: HTMLInputElement | undefined = $state();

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

  onMount(() => {
    void refresh();
    const again = () => void refresh();
    window.addEventListener('bmoe-tools-changed', again);
    return () => window.removeEventListener('bmoe-tools-changed', again);
  });
</script>

{#if s}
  <section class="section" aria-labelledby="tools-title">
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
            <button type="button" class="tool-open" aria-expanded={openTool === tool.name} onclick={() => (openTool = openTool === tool.name ? null : tool.name)}>
              <span class="tool-name">{tool.name}</span>
              <span class="muted small" class:clamp={openTool !== tool.name}>{tool.description}</span>
            </button>
            <input type="checkbox" class="switch" role="switch" aria-label={tool.name} checked={tool.enabled} onchange={(e) => setEnabled(tool.name, e.currentTarget.checked)} />
          </div>
          {#if openTool === tool.name}
            <p class="muted small">{t('tools.version', { version: tool.version })}{#if addedDate(tool.added)}{t('tools.addedOn', { date: addedDate(tool.added) })}{/if}{#if tool.source} · {tool.source}{/if}</p>
            <p class="muted small">{mayReach(tool, false)}</p>
            <pre class="code">{tool.code}</pre>
            {#if confirmDelete === tool.name}
              <p class="small">{t('tools.delete.confirm', { name: tool.name })}</p>
              <div class="row">
                <button type="button" class="danger" onclick={() => remove(tool.name)}>{t('tools.delete')}</button>
                <button type="button" onclick={() => (confirmDelete = null)}>{t('tools.keep')}</button>
              </div>
            {:else}
              <button type="button" class="danger" onclick={() => (confirmDelete = tool.name)}>{t('tools.delete')}</button>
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
  .field input {
    max-width: 100%;
    min-width: 0;
  }
  h3 {
    margin: var(--s3) 0 0;
    font-size: 0.95rem;
  }
  .field {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    padding: var(--s2) 0;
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
    font-size: 0.75rem;
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }
  .danger {
    color: var(--err);
    align-self: flex-start;
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s2);
    align-items: center;
  }
</style>
