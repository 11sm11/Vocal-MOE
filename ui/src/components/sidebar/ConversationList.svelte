<script lang="ts">
  // The sidebar's conversations, pinned first (per chatter), then by workspace and by date
  // (lib/items' groupConversations). Each row is a link with its state, pinned/unpinned, renamed
  // in place, exported as PDF, and deleted on a second press. When searching, queries the server's
  // full-text search endpoint (/api/conversations/search) so message contents are matched too.
  import Icon from '../Icon.svelte';
  import { timeMs, type ConversationSummary } from '../../lib/agent';
  import { agentApi } from '../../lib/agentApi';
  import { fileName, turns } from '../../lib/conversationExport';
  import { renderConversationPdf } from '../../lib/conversationPdf';
  import { groupConversations } from '../../lib/items';
  import { matchesProfileFilter, type ProfileFilter } from '../../lib/profile';
  import { conversationHref } from '../../lib/route';
  import { saveBlob } from '../../lib/save';
  import { agent } from '../../stores/agent.svelte';
  import { prefs } from '../../stores/prefs.svelte';
  import { LOCALE, t } from '../../lib/text';
  import { router } from '../../stores/router.svelte';
  import { clock } from '../../stores/clock.svelte';

  // page: shown on the Conversations screen instead of in the sidebar.
  let { query, onNavigate, page = false }: { query: string; onNavigate: () => void; page?: boolean } = $props();

  let renaming = $state('');
  let renameText = $state('');
  let confirmDelete = $state('');
  let downloading = $state('');
  let exportError = $state('');

  // Per-chatter pinned conversation ids loaded from /api/conversations/pins.
  let pinnedIds = $state<Set<string>>(new Set());
  let pinSeq = 0;

  $effect(() => {
    const chatter = prefs.profileName;
    const seq = ++pinSeq;
    agentApi
      .conversationPins(chatter)
      .then((res) => {
        if (seq !== pinSeq) return;
        pinnedIds = new Set(res.pinned);
      })
      .catch(() => {
        if (seq !== pinSeq) return;
        pinnedIds = new Set();
      });
  });

  // Server-side full-text search results (debounced ~200 ms) when query is non-empty.
  let searchResults = $state<ConversationSummary[] | null>(null);
  let searchSeq = 0;

  $effect(() => {
    const trimmed = query.trim();
    const chatter = prefs.profileName;
    if (!trimmed) {
      searchSeq++;
      searchResults = null;
      return;
    }
    const seq = ++searchSeq;
    const timer = setTimeout(() => {
      agentApi
        .searchConversations(trimmed, chatter)
        .then((list) => {
          if (seq !== searchSeq) return;
          searchResults = list;
        })
        .catch(() => {
          if (seq !== searchSeq) return;
          // Fall back to client-side title filtering if an older server lacks /search.
          searchResults = null;
        });
    }, 200);
    return () => clearTimeout(timer);
  });

  // Once a minute is enough for the day groups and the times beside each entry.
  let now = $derived(clock.minute);
  let effectiveFilter = $derived<ProfileFilter>(prefs.effectiveProfileFilter);
  let sourceList = $derived(query.trim() && searchResults !== null ? searchResults : agent.conversations);
  let filtered = $derived(
    sourceList.filter((c) => matchesProfileFilter(c, effectiveFilter, prefs.profileName)),
  );
  // When showing server full-text results, pass empty query so body-only matches aren't filtered out by title.
  let groups = $derived(
    groupConversations(filtered, agent.workspaces, now, searchResults !== null ? '' : query, pinnedIds),
  );
  let filterLabel = $derived(
    effectiveFilter === 'mine' ? prefs.profileName : effectiveFilter === 'all' ? '' : effectiveFilter,
  );

  function startRename(c: ConversationSummary) {
    renaming = c.id;
    renameText = c.title;
  }
  async function commitRename(id: string) {
    const title = renameText.trim();
    renaming = '';
    if (title) await agent.rename(id, title);
  }
  async function togglePin(e: MouseEvent, id: string) {
    e.preventDefault();
    e.stopPropagation();
    const nextPinned = !pinnedIds.has(id);
    const optimistic = new Set(pinnedIds);
    if (nextPinned) optimistic.add(id);
    else optimistic.delete(id);
    pinnedIds = optimistic;
    try {
      const res = await agentApi.setConversationPinned(id, prefs.profileName, nextPinned);
      pinnedIds = new Set(res.pinned_ids);
    } catch {
      const reverted = new Set(pinnedIds);
      if (nextPinned) reverted.delete(id);
      else reverted.add(id);
      pinnedIds = reverted;
    }
  }
  async function remove(id: string) {
    if (confirmDelete !== id) {
      confirmDelete = id;
      return;
    }
    confirmDelete = '';
    await agent.remove(id);
    if (pinnedIds.has(id)) {
      const next = new Set(pinnedIds);
      next.delete(id);
      pinnedIds = next;
    }
  }
  async function downloadPdf(e: MouseEvent, c: ConversationSummary) {
    e.preventDefault();
    e.stopPropagation();
    if (downloading === c.id) return;
    downloading = c.id;
    exportError = '';
    try {
      const full = await agentApi.conversation(c.id);
      const title = full.title || c.title || '';
      const when = new Date();
      const exportedAt = new Intl.DateTimeFormat(LOCALE, { dateStyle: 'medium', timeStyle: 'short' }).format(when);
      const bytes = renderConversationPdf(title, turns(title, full.items), exportedAt);
      saveBlob(fileName(title, when), new Blob([bytes.slice()], { type: 'application/pdf' }));
    } catch (err) {
      exportError = `${t('conversation.downloadPdfFailed')} ${err instanceof Error ? err.message : String(err)}`;
    } finally {
      downloading = '';
    }
  }

  const isOpen = (id: string) => router.route === 'chat' && agent.currentId === id;
  const stamp = (c: ConversationSummary) => {
    const ms = timeMs(c.updated);
    if (Number.isNaN(ms)) return '';
    const d = new Date(ms);
    const sameDay = new Date(now).toDateString() === d.toDateString();
    return new Intl.DateTimeFormat(LOCALE, sameDay ? { hour: '2-digit', minute: '2-digit' } : { day: 'numeric', month: 'short' }).format(d);
  };
</script>

<div class="list" class:page role="list" aria-label={t('conversation.list')}>
  {#if exportError}<p class="note small err" role="alert">{exportError}</p>{/if}
  {#if agent.listState === 'loading'}
    {#each [0, 1, 2, 3] as i (i)}<span class="skeleton row-skel"></span>{/each}
  {:else if agent.listState === 'unavailable'}
    <p class="note muted small">{t('conversation.unavailable')}</p>
  {:else if agent.listState === 'error'}
    <p class="note small err">{t('conversation.listFailed')} <button type="button" class="link" onclick={() => agent.refreshList()}>{t('action.retry')}</button></p>
  {:else if groups.length === 0}
    {#if !query && filterLabel && agent.conversations.length > 0}
      <p class="note muted small">
        {t('profile.emptyFor', { name: filterLabel })}
        <button type="button" class="link" onclick={() => (prefs.profileFilter = 'all')}>{t('profile.showAll')}</button>
      </p>
    {:else}
      <p class="note muted small">{query ? t('conversation.noMatch') : t('conversation.none')}</p>
    {/if}
  {/if}
  {#each groups as g (g.key)}
    <div class="group" role="presentation">
      <h2 class="group-title" title={g.workspace?.path}>
        {#if g.pinned}<Icon name="pin" size={13} />{t('date.pinned')}{:else if g.workspace}<Icon name="folder" size={14} />{g.workspace.name}{:else}{t(`date.${g.bucket}`)}{/if}
      </h2>
      {#each g.items as c (c.id)}
        {@const isPinned = pinnedIds.has(c.id)}
        <div class="conv" role="listitem" class:open={isOpen(c.id)} class:pinned={isPinned}>
          {#if renaming === c.id}
            <form
              class="rename"
              onsubmit={(e) => {
                e.preventDefault();
                commitRename(c.id);
              }}
            >
              <label class="visually-hidden" for="rename-{c.id}">{t('conversation.rename')}</label>
              <!-- svelte-ignore a11y_autofocus -->
              <input id="rename-{c.id}" type="text" bind:value={renameText} autofocus onblur={() => commitRename(c.id)} onkeydown={(e) => e.key === 'Escape' && (renaming = '')} />
            </form>
          {:else}
            <a class="entry" href={conversationHref(c.id)} onclick={onNavigate} aria-current={isOpen(c.id) ? 'page' : undefined}>
              <span class="entry-main">
                <span class="title-line">
                  {#if isPinned}<span class="pin-mark" aria-hidden="true"><Icon name="pin" size={12} /></span>{/if}
                  <span class="title">{c.title || t('conversation.untitled')}</span>
                </span>
                {#if c.match_snippet}
                  <span class="snippet muted">{c.match_snippet}</span>
                {/if}
              </span>
              {#if c.state === 'running'}
                <span class="writing" title={t('state.running')}></span><span class="visually-hidden">{t('state.running')}</span>
              {:else if c.state === 'waiting'}
                <span class="badge warn">{t('state.waiting')}</span>
              {:else if c.state === 'error'}
                <span class="dot err" title={t('state.error')}></span><span class="visually-hidden">{t('state.error')}</span>
              {:else}
                <span class="when muted figure">{stamp(c)}</span>
              {/if}
            </a>
            <span class="row-actions">
              {#if confirmDelete === c.id}
                <button type="button" class="small danger" onclick={() => remove(c.id)}>{t('action.delete')}</button>
                <button type="button" class="small" onclick={() => (confirmDelete = '')}>{t('action.keep')}</button>
              {:else}
                <button
                  type="button"
                  class="ghost icon tiny"
                  class:active-pin={isPinned}
                  title={isPinned ? t('conversation.unpin') : t('conversation.pin')}
                  aria-label="{isPinned ? t('conversation.unpin') : t('conversation.pin')}: {c.title}"
                  aria-pressed={isPinned}
                  onclick={(e) => togglePin(e, c.id)}
                ><Icon name="pin" size={15} /></button>
                <button type="button" class="ghost icon tiny" title={t('conversation.rename')} aria-label="{t('conversation.rename')}: {c.title}" onclick={() => startRename(c)}><Icon name="edit" size={15} /></button>
                <button type="button" class="ghost icon tiny" title={t('conversation.downloadPdf')} aria-label="{t('conversation.downloadPdf')}: {c.title}" disabled={downloading === c.id} onclick={(e) => downloadPdf(e, c)}><Icon name="download" size={15} /></button>
                <button type="button" class="ghost icon tiny" title={t('action.delete')} aria-label="{t('action.delete')}: {c.title}" onclick={() => remove(c.id)}><Icon name="trash" size={15} /></button>
              {/if}
            </span>
          {/if}
        </div>
      {/each}
    </div>
  {/each}
</div>

<style>
  .list {
    flex: 1;
    min-height: 0;
    overflow-y: auto;
    display: flex;
    flex-direction: column;
    gap: 2px;
    margin: 0 calc(-1 * var(--s1));
    padding: 0 var(--s1);
  }
  /* On the Conversations screen the page itself scrolls, and the rows are roomier. */
  .list.page {
    overflow: visible;
    margin: 0;
    padding: 0;
    gap: var(--s2);
  }
  .list.page .conv {
    border: var(--edge) solid var(--line);
    background: var(--surface);
  }
  .list.page .entry {
    min-height: 2.75rem;
    padding: var(--s1) var(--s3);
  }
  .list.page .row-actions {
    padding-right: var(--s2);
  }
  .group {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .group-title {
    overflow-wrap: break-word;
    min-width: 0;
    display: flex;
    align-items: center;
    gap: var(--s1);
    margin: var(--s3) var(--s2) var(--s1);
    font-size: var(--fs-xs);
    font-weight: 600;
    color: var(--muted);
    letter-spacing: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .conv {
    position: relative;
    display: flex;
    align-items: center;
    border-radius: var(--radius);
  }
  .conv:hover,
  .conv:focus-within {
    background: var(--hover);
  }
  .conv.open {
    background: var(--shell-hi);
  }
  .entry {
    display: flex;
    align-items: center;
    gap: var(--s2);
    flex: 1;
    min-width: 0;
    min-height: 2.25rem;
    padding: 0.25rem var(--s2);
    border-radius: var(--radius);
    color: var(--text);
    text-decoration: none;
    font-size: var(--fs-md);
  }
  .entry-main {
    display: flex;
    flex-direction: column;
    flex: 1;
    min-width: 0;
    gap: 1px;
  }
  .title-line {
    display: flex;
    align-items: center;
    gap: 4px;
    min-width: 0;
  }
  .pin-mark {
    flex: none;
    display: inline-flex;
    color: var(--accent);
    opacity: 0.85;
  }
  .title {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .snippet {
    font-size: var(--fs-xs);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  /* A conversation being written carries the mark the answer's end does: the compute colour. */
  .writing {
    flex: none;
    width: 0.4375rem;
    height: 0.875rem;
    border-radius: 1px;
    background: var(--series-3);
    animation: tick 1s steps(2, jump-none) infinite;
  }
  .when {
    font-size: var(--fs-xs);
    flex: none;
  }
  .row-actions {
    display: none;
    gap: 2px;
    padding-right: var(--s1);
  }
  .conv:hover .row-actions,
  .conv:focus-within .row-actions {
    display: flex;
  }
  .conv:hover .when,
  .conv:focus-within .when {
    display: none;
  }
  button.tiny {
    width: 1.75rem;
    min-height: 1.75rem;
  }
  button.active-pin {
    color: var(--accent);
  }
  .rename {
    flex: 1;
    padding: 2px;
  }
  .rename input {
    width: 100%;
  }
  .note {
    padding: var(--s2);
    margin: 0;
  }
  .err {
    color: var(--err);
  }
  .row-skel {
    height: 1.75rem;
    margin: 2px var(--s2);
  }
  @media (pointer: coarse) {
    .entry {
      min-height: 2.75rem;
    }
    .row-actions {
      display: flex;
    }
    .when {
      display: none;
    }
  }
</style>
