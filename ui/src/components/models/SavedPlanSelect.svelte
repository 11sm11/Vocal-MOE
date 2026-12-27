<script lang="ts">
  import { t } from '../../lib/text';
  import { errorText } from '../../lib/api';
  import { savedPlans, selectedSavedPlan } from '../../stores/savedPlans.svelte';

  let { model }: { model: string } = $props();
  let error = $state('');
  let busy = $state(false);
  const selected = $derived(selectedSavedPlan(savedPlans.data, model));

  async function pick(select: HTMLSelectElement) {
    error = '';
    busy = true;
    try {
      await savedPlans.select(model, select.value);
    } catch (e) {
      error = errorText(e);
      select.value = selected;
    } finally {
      busy = false;
    }
  }
</script>

<label class="saved-plan">
  <span>{t('savedPlan.title')}</span>
  <select value={selected} disabled={busy} onchange={(e) => pick(e.currentTarget)}>
    <option value="" selected={selected === ''}>{t('savedPlan.none')}</option>
    {#each savedPlans.data.plans as name (name)}
      <option value={name} selected={name === selected}>{name}</option>
    {/each}
  </select>
</label>
{#if error}<p class="err" role="alert">{error}</p>{/if}

<style>
  .saved-plan {
    display: flex;
    align-items: center;
    gap: var(--s2);
    margin: var(--s2) 0 0;
    font-size: var(--fs-sm);
  }
  select {
    max-width: 100%;
  }
  .err {
    color: var(--err);
    margin: 0;
  }
</style>
