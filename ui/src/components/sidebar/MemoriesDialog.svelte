<script lang="ts">
  // Memories: when an agent-mem-compatible MCP server is connected (exposing memory_list and
  // memory_write), reads and updates its SQLite/FTS5 namespaces directly (active chatter,
  // household, and any other namespaces reported by memory_namespaces). Otherwise falls back
  // cleanly to Vocal MOE's built-in file memories (/api/memories).
  import { untrack } from 'svelte';
  import Dialog from '../Dialog.svelte';
  import Icon from '../Icon.svelte';
  import { agentApi } from '../../lib/agentApi';
  import {
    chatterMemory,
    MEMORY_MAX_CHARS,
    orderedMcpNamespaces,
    type McpMemoryEntry,
    type McpMemoryNamespace,
    type MemoriesUpdate,
  } from '../../lib/memories';
  import { normalizeProfileName } from '../../lib/profile';
  import { prefs } from '../../stores/prefs.svelte';
  import { t } from '../../lib/text';
  import { errorText } from '../../lib/api';

  let { open = $bindable(false) }: { open?: boolean } = $props();

  let name = $derived(normalizeProfileName(prefs.profileName));

  // Built-in fallback state (/api/memories)
  let mine = $state('');
  let household = $state('');
  let loadedMine = $state('');
  let loadedHousehold = $state('');
  let loaded = $state(false);
  let error = $state('');
  let saving = $state(false);

  // MCP mode state (/api/memories/mcp)
  let mcpMode = $state(false);
  let mcpServer = $state('');
  let mcpNamespaces = $state<McpMemoryNamespace[]>([]);
  let mcpEntries = $state<McpMemoryEntry[]>([]);
  let activeNs = $state('household');
  let loadingMcp = $state(false);

  // Add / Edit form state in MCP mode
  let editingId = $state<number | null>(null);
  let editingOriginalKey = $state<string | null>(null);
  let formOpen = $state(false);
  let formKey = $state('');
  let formContent = $state('');
  let formTags = $state('');

  let tabs = $derived(orderedMcpNamespaces(mcpNamespaces, name));
  let visibleEntries = $derived(
    mcpEntries.filter((e) => e.ns.trim().toLowerCase() === activeNs.trim().toLowerCase()),
  );

  async function loadFallback() {
    mcpMode = false;
    loaded = false;
    error = '';
    try {
      const m = await agentApi.memories();
      loadedMine = name ? chatterMemory(m, name) : '';
      loadedHousehold = m.household;
      mine = loadedMine;
      household = loadedHousehold;
      loaded = true;
    } catch (err) {
      error = `${t('memories.loadFailed')} ${errorText(err)}`;
    }
  }

  async function refreshMcp(preferredNs?: string) {
    loadingMcp = true;
    error = '';
    try {
      const res = await agentApi.mcpMemories();
      if (!res.available) {
        loadingMcp = false;
        await loadFallback();
        return;
      }
      mcpMode = true;
      mcpServer = res.server ?? 'agent-mem';
      mcpNamespaces = res.namespaces ?? [];
      mcpEntries = res.entries ?? [];
      const nextTabs = orderedMcpNamespaces(mcpNamespaces, name);
      if (preferredNs) {
        activeNs = preferredNs;
      } else if (!nextTabs.some((tab) => tab.ns === activeNs)) {
        activeNs = nextTabs[0]?.ns ?? 'household';
      }
      loaded = true;
    } catch {
      loadingMcp = false;
      await loadFallback();
      return;
    }
    loadingMcp = false;
  }

  async function load() {
    formOpen = false;
    editingId = null;
    editingOriginalKey = null;
    const initialNs = name ? name.toLowerCase() : 'household';
    await refreshMcp(initialNs);
  }

  $effect(() => {
    if (open) {
      untrack(() => {
        void load();
      });
    }
  });

  function openAdd() {
    editingId = null;
    editingOriginalKey = null;
    formKey = '';
    formContent = '';
    formTags = '';
    formOpen = true;
    error = '';
  }

  function openEdit(entry: McpMemoryEntry) {
    editingId = entry.id;
    editingOriginalKey = entry.key;
    formKey = entry.key ?? '';
    formContent = entry.content;
    formTags = (entry.tags ?? []).join(', ');
    formOpen = true;
    error = '';
  }

  function cancelForm() {
    formOpen = false;
    editingId = null;
    editingOriginalKey = null;
    error = '';
  }

  async function saveMcp() {
    const content = formContent.trim();
    if (!content) return;
    saving = true;
    error = '';
    const key = formKey.trim();
    const tags = formTags
      .split(',')
      .map((s) => s.trim())
      .filter(Boolean);
    try {
      await agentApi.writeMcpMemory({
        ns: activeNs,
        content,
        ...(key ? { key } : {}),
        ...(tags.length ? { tags } : {}),
        ...(editingId !== null && !key ? { replace_id: editingId } : {}),
      });
      // If an entry previously had a key and the user changed its key, forget the old key.
      if (editingOriginalKey && key && editingOriginalKey !== key) {
        await agentApi.forgetMcpMemory(activeNs, editingOriginalKey).catch(() => {});
      }
      formOpen = false;
      editingId = null;
      editingOriginalKey = null;
      await refreshMcp(activeNs);
    } catch (err) {
      error = `${t('memories.failed')} ${errorText(err)}`;
    }
    saving = false;
  }

  async function deleteEntry(entry: McpMemoryEntry) {
    saving = true;
    error = '';
    try {
      if (entry.key) {
        await agentApi.forgetMcpMemory(entry.ns, entry.key);
      } else {
        await agentApi.deleteMcpMemory(entry.id);
      }
      await refreshMcp(activeNs);
    } catch (err) {
      error = `${t('memories.deleteFailed')} ${errorText(err)}`;
    }
    saving = false;
  }

  // Fallback built-in save
  const changed = $derived(loaded && !mcpMode && (household !== loadedHousehold || (Boolean(name) && mine !== loadedMine)));

  async function saveFallback() {
    saving = true;
    error = '';
    // Only what changed is sent, so someone else editing the other box is not overwritten.
    const body: MemoriesUpdate = {};
    if (household !== loadedHousehold) body.household = household;
    if (name && mine !== loadedMine) {
      body.chatter = name;
      body.text = mine;
    }
    try {
      const m = await agentApi.saveMemories(body);
      loadedMine = name ? chatterMemory(m, name) : '';
      loadedHousehold = m.household;
      mine = loadedMine;
      household = loadedHousehold;
      open = false;
    } catch (err) {
      error = `${t('memories.failed')} ${errorText(err)}`;
    }
    saving = false;
  }
</script>

<Dialog bind:open wide title={t('memories.title')}>
  {#if mcpMode}
    <div class="mcp-head">
      <span class="badge small">{t('memories.mcpBadge', { server: mcpServer })}</span>
      <button type="button" class="small" disabled={saving || loadingMcp} onclick={openAdd}>
        <Icon name="plus" size={14} />{t('memories.add')}
      </button>
    </div>

    <div class="ns-tabs" role="tablist" aria-label={t('memories.title')}>
      {#each tabs as tab (tab.ns)}
        <button
          type="button"
          role="tab"
          class="ns-tab"
          class:active={activeNs === tab.ns}
          aria-selected={activeNs === tab.ns}
          onclick={() => {
            activeNs = tab.ns;
            cancelForm();
          }}
        >
          <span>{tab.ns}</span>
          {#if tab.active > 0}<span class="count figure">{tab.active}</span>{/if}
        </button>
      {/each}
    </div>

    {#if formOpen}
      <form
        class="mcp-form"
        onsubmit={(e) => {
          e.preventDefault();
          void saveMcp();
        }}
      >
        <div class="form-row">
          <label for="mcp-mem-key" class="muted small">{t('memories.key')}</label>
          <input id="mcp-mem-key" type="text" bind:value={formKey} placeholder={t('memories.keyPlaceholder')} disabled={saving} />
        </div>
        <div class="form-row">
          <label for="mcp-mem-content" class="muted small">{t('memories.content')}</label>
          <textarea
            id="mcp-mem-content"
            rows="3"
            maxlength={MEMORY_MAX_CHARS}
            bind:value={formContent}
            placeholder={t('memories.contentPlaceholder')}
            disabled={saving}
          ></textarea>
        </div>
        <div class="form-row">
          <label for="mcp-mem-tags" class="muted small">{t('memories.tags')}</label>
          <input id="mcp-mem-tags" type="text" bind:value={formTags} placeholder={t('memories.tagsPlaceholder')} disabled={saving} />
        </div>
        <div class="form-actions">
          <button type="submit" class="primary small" disabled={saving || !formContent.trim()}>{t('action.save')}</button>
          <button type="button" class="ghost small" disabled={saving} onclick={cancelForm}>{t('action.cancel')}</button>
        </div>
      </form>
    {/if}

    <div class="mcp-list" role="list">
      {#if loadingMcp}
        <p class="muted small">{t('memories.loading')}</p>
      {:else if visibleEntries.length === 0}
        <p class="muted small">{t('memories.emptyNamespace')}</p>
      {:else}
        {#each visibleEntries as entry (entry.id)}
          <div class="mem-row" role="listitem">
            <div class="mem-body">
              {#if entry.key}<span class="mem-key figure">{entry.key}</span>{/if}
              <p class="mem-text">{entry.content}</p>
              {#if entry.tags && entry.tags.length > 0}
                <div class="mem-tags">
                  {#each entry.tags as tag (tag)}<span class="tag">{tag}</span>{/each}
                </div>
              {/if}
            </div>
            <div class="mem-actions">
              <button
                type="button"
                class="ghost icon tiny"
                title={t('memories.edit')}
                aria-label={t('memories.edit')}
                disabled={saving}
                onclick={() => openEdit(entry)}
              ><Icon name="edit" size={14} /></button>
              <button
                type="button"
                class="ghost icon tiny"
                title={t('action.delete')}
                aria-label={t('action.delete')}
                disabled={saving}
                onclick={() => deleteEntry(entry)}
              ><Icon name="trash" size={14} /></button>
            </div>
          </div>
        {/each}
      {/if}
    </div>
  {:else}
    {#if name}
      <label for="memories-mine" class="muted small">{t('memories.chatter', { name })}</label>
      <textarea
        id="memories-mine"
        rows="6"
        maxlength={MEMORY_MAX_CHARS}
        bind:value={mine}
        placeholder={t('memories.chatterPlaceholder')}
        disabled={saving || !loaded}
      ></textarea>
    {:else}
      <p class="muted small">{t('memories.noName')}</p>
    {/if}

    <label for="memories-household" class="muted small">{t('memories.household')}</label>
    <textarea
      id="memories-household"
      rows="6"
      maxlength={MEMORY_MAX_CHARS}
      bind:value={household}
      placeholder={t('memories.householdPlaceholder')}
      disabled={saving || !loaded}
    ></textarea>
  {/if}

  {#if error}<p class="err small" role="alert">{error}</p>{/if}
  {#snippet actions()}
    {#if !mcpMode}
      <button type="button" class="primary" disabled={!changed || saving} onclick={saveFallback}>{t('action.save')}</button>
    {/if}
    <button type="button" class="ghost" onclick={() => (open = false)}>{t('action.close')}</button>
  {/snippet}
</Dialog>

<style>
  textarea {
    width: 100%;
    box-sizing: border-box;
    resize: vertical;
    font: inherit;
  }
  .mcp-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    margin-bottom: var(--s2);
  }
  .ns-tabs {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s1);
    margin-bottom: var(--s3);
  }
  .ns-tab {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    padding: 4px 10px;
    border: var(--edge) solid var(--line);
    border-radius: var(--pill);
    background: var(--surface);
    color: var(--muted);
    font-size: var(--fs-sm);
    min-height: 1.75rem;
  }
  .ns-tab.active {
    background: var(--shell-hi);
    border-color: var(--accent);
    color: var(--text);
    font-weight: 600;
  }
  .ns-tab .count {
    font-size: var(--fs-xs);
    opacity: 0.75;
  }
  .mcp-form {
    display: flex;
    flex-direction: column;
    gap: var(--s2);
    padding: var(--s3);
    margin-bottom: var(--s3);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    background: var(--surface);
  }
  .form-row {
    display: flex;
    flex-direction: column;
    gap: 4px;
  }
  .form-row input {
    width: 100%;
    box-sizing: border-box;
  }
  .form-actions {
    display: flex;
    gap: var(--s2);
    justify-content: flex-end;
  }
  .mcp-list {
    display: flex;
    flex-direction: column;
    gap: var(--s2);
    max-height: 22rem;
    overflow-y: auto;
  }
  .mem-row {
    display: flex;
    align-items: flex-start;
    justify-content: space-between;
    gap: var(--s2);
    padding: var(--s2) var(--s3);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    background: var(--surface);
  }
  .mem-body {
    flex: 1;
    min-width: 0;
    display: flex;
    flex-direction: column;
    gap: 4px;
  }
  .mem-key {
    font-size: var(--fs-xs);
    color: var(--accent);
    font-weight: 600;
  }
  .mem-text {
    margin: 0;
    font-size: var(--fs-sm);
    white-space: pre-wrap;
    overflow-wrap: break-word;
  }
  .mem-tags {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
  .tag {
    font-size: var(--fs-xs);
    padding: 1px 6px;
    border-radius: var(--pill);
    background: var(--surface-2);
    color: var(--muted);
  }
  .mem-actions {
    display: flex;
    gap: 2px;
    flex: none;
  }
  button.tiny {
    width: 1.75rem;
    min-height: 1.75rem;
  }
  .err {
    color: var(--err);
  }
</style>
