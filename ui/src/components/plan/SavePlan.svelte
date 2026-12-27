<script lang="ts">
  import { t } from '../../lib/text';
  import { onMount } from 'svelte';
  import { errorText } from '../../lib/api';
  import { savedPlans, selectedSavedPlan } from '../../stores/savedPlans.svelte';
  import { settings } from '../../stores/settings.svelte';

  let { model, open = $bindable(false) }: { model: string; open?: boolean } = $props();

  let name = $state('');
  let busy = $state(false);
  let error = $state('');
  let saved = $state('');
  let confirmDelete = $state(false);

  const trimmed = $derived(name.trim());
  const exists = $derived(savedPlans.data.plans.includes(trimmed));

  onMount(() => {
    savedPlans
      .refresh()
      .then(() => {
        const current = selectedSavedPlan(savedPlans.data, model);
        name = current || (model.split(/[\\/]/).pop() ?? '').replace(/\.gguf$/i, '');
      })
      .catch((e) => (error = errorText(e)));
  });

  async function save() {
    if (!trimmed) return;
    busy = true;
    error = '';
    try {
      await settings.flush();
      await savedPlans.save(trimmed, model, exists);
      saved = trimmed;
    } catch (e) {
      error = errorText(e);
    } finally {
      busy = false;
    }
  }

  async function remove() {
    if (!confirmDelete) {
      confirmDelete = true;
      return;
    }
    busy = true;
    error = '';
    try {
      await savedPlans.remove(trimmed);
      open = false;
    } catch (e) {
      error = errorText(e);
    } finally {
      busy = false;
      confirmDelete = false;
    }
  }
</script>

<div class="card save-plan">
  {#if saved}
    <div class="line" role="status">
      <span>{t('savedPlan.title')} <strong>{saved}</strong>{t('savedPlan.savedHelp')}</span>
      <button type="button" onclick={() => (open = false)}>{t('action.close')}</button>
    </div>
  {:else}
    <form
      class="line"
      onsubmit={(e) => {
        e.preventDefault();
        void save();
      }}
    >
      <label for="saved-plan-name">{t('savedPlan.name')}</label>
      <input
        id="saved-plan-name"
        type="text"
        list="saved-plan-names"
        bind:value={name}
        oninput={() => (confirmDelete = false)}
        disabled={busy}
      />
      <datalist id="saved-plan-names">
        {#each savedPlans.data.plans as p (p)}<option value={p}></option>{/each}
      </datalist>
      <button type="submit" class="primary" disabled={busy || !trimmed}>{exists ? t('savedPlan.overwrite') : t('savedPlan.save')}</button>
      {#if exists}
        <button type="button" disabled={busy} onclick={remove}>{confirmDelete ? t('savedPlan.confirmDelete') : t('savedPlan.delete')}</button>
      {/if}
      <button type="button" disabled={busy} onclick={() => (open = false)}>{t('action.cancel')}</button>
    </form>
  {/if}
  {#if error}<p class="err" role="alert">{error}</p>{/if}
</div>

<style>
  .save-plan {
    margin: 0 0 var(--s4);
    padding: var(--s3) var(--s4);
  }
  .line {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: var(--s2);
  }
  input {
    flex: 1 1 12rem;
    min-width: 0;
  }
  .err {
    color: var(--err);
    margin: var(--s2) 0 0;
  }
</style>
