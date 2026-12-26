<script lang="ts">
  // Memories: the active chatter's own notes and the household (family) facts, kept on the host.
  // Edit the text and save, like the system prompt editor.
  import { untrack } from 'svelte';
  import Dialog from '../Dialog.svelte';
  import { agentApi } from '../../lib/agentApi';
  import { chatterMemory, MEMORY_MAX_CHARS, type MemoriesUpdate } from '../../lib/memories';
  import { normalizeProfileName } from '../../lib/profile';
  import { prefs } from '../../stores/prefs.svelte';
  import { t } from '../../lib/text';
  import { errorText } from '../../lib/api';

  let { open = $bindable(false) }: { open?: boolean } = $props();

  let name = $derived(normalizeProfileName(prefs.profileName));
  let mine = $state('');
  let household = $state('');
  let loadedMine = $state('');
  let loadedHousehold = $state('');
  let loaded = $state(false);
  let error = $state('');
  let saving = $state(false);

  async function load() {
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
  $effect(() => {
    if (open) {
      untrack(() => {
        void load();
      });
    }
  });

  const changed = $derived(loaded && (household !== loadedHousehold || (Boolean(name) && mine !== loadedMine)));

  async function save() {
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

  {#if error}<p class="err small" role="alert">{error}</p>{/if}
  {#snippet actions()}
    <button type="button" class="primary" disabled={!changed || saving} onclick={save}>{t('action.save')}</button>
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
  .err {
    color: var(--err);
  }
</style>
