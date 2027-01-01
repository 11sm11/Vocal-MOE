<script lang="ts">
  // The Files button of a conversation with a workspace: a small popover listing the workspace's
  // files, newest edits first, each with a Download that saves the real file off disk.
  import Icon from '../Icon.svelte';
  import { downloadWorkspaceFile, listWorkspaceFiles, type WorkspaceFileEntry } from '../../lib/codeRun';
  import { formatBytes } from '../../lib/format';
  import { t } from '../../lib/text';

  let { conversation }: { conversation: string } = $props();
  let open = $state(false);
  let loading = $state(false);
  let error = $state('');
  let files = $state<WorkspaceFileEntry[]>([]);
  let truncated = $state(false);
  let box: HTMLElement | undefined = $state();

  async function load() {
    if (!conversation) return;
    loading = true;
    error = '';
    try {
      const r = await listWorkspaceFiles(conversation);
      files = r.files;
      truncated = r.truncated;
    } catch {
      error = t('workspace.files.failed');
    } finally {
      loading = false;
    }
  }
  function toggle() {
    open = !open;
    if (open) void load();
  }
  function onWindow(e: MouseEvent) {
    if (open && box && !box.contains(e.target as Node)) open = false;
  }
  function onKey(e: KeyboardEvent) {
    if (open && e.key === 'Escape') open = false;
  }
  $effect(() => {
    void conversation;
    open = false;
  });
  async function download(path: string) {
    try {
      await downloadWorkspaceFile(conversation, path);
    } catch {
      error = 'Could not download ' + path;
    }
  }
  function when(mtime: number): string {
    return mtime > 0 ? new Date(mtime * 1000).toLocaleString() : '';
  }
</script>

<svelte:window onclick={onWindow} onkeydown={onKey} />

<span class="ws-files" bind:this={box}>
  <button type="button" class="ghost small" aria-expanded={open} title={t('workspace.files.title')} onclick={toggle}>
    <Icon name="folder" size={15} />{t('workspace.files')}
  </button>
  {#if open}
    <div class="popover" role="dialog" aria-label={t('workspace.files.title')}>
      <div class="pop-head">
        <span>{t('workspace.files.title')}</span>
        <button type="button" class="ghost small" onclick={() => load()} disabled={loading}>{t('workspace.files.refresh')}</button>
      </div>
      {#if error}<p class="note err">{error}</p>{/if}
      {#if !loading && !error && files.length === 0}<p class="note">{t('workspace.files.empty')}</p>{/if}
      <ul>
        {#each files as f (f.path)}
          <li>
            <span class="path" title={f.path + (f.mtime ? ' · ' + when(f.mtime) : '')}>{f.path}</span>
            <span class="size">{formatBytes(f.size)}</span>
            <button type="button" class="ghost small" onclick={() => download(f.path)}>{t('action.download')}</button>
          </li>
        {/each}
      </ul>
      {#if truncated}<p class="note">{t('workspace.files.truncated', { count: files.length })}</p>{/if}
    </div>
  {/if}
</span>

<style>
  .ws-files {
    position: relative;
    display: inline-flex;
  }
  .popover {
    position: absolute;
    top: calc(100% + 4px);
    right: 0;
    z-index: 20;
    width: min(28rem, 90vw);
    max-height: 60vh;
    overflow: auto;
    background: var(--surface);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    box-shadow: 0 6px 20px rgb(0 0 0 / 0.25);
    padding: var(--s2);
    font-size: var(--fs-sm);
  }
  .pop-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    color: var(--muted);
    padding: 0 var(--s1) var(--s1);
  }
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
  }
  li {
    display: flex;
    align-items: center;
    gap: var(--s2);
    padding: 2px var(--s1);
  }
  .path {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-family: var(--mono);
  }
  .size {
    color: var(--muted);
    font-size: var(--fs-xs);
  }
  .note {
    margin: var(--s1);
    color: var(--muted);
  }
  .note.err {
    color: var(--err);
  }
</style>
