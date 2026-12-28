<script lang="ts">
  import { onMount } from 'svelte';
  import { errorText } from '../../lib/api';
  import { t } from '../../lib/text';
  import { savedPlans } from '../../stores/savedPlans.svelte';

  let confirming = $state<string | null>(null);
  let busy = $state(false);
  let error = $state('');

  onMount(() => {
    savedPlans.refresh().catch((e) => (error = errorText(e)));
  });

  function users(name: string): string[] {
    return Object.entries(savedPlans.data.models)
      .filter(([, plan]) => plan === name)
      .map(([model]) => model);
  }

  const base = (path: string) => path.slice(Math.max(path.lastIndexOf('/'), path.lastIndexOf(String.fromCharCode(92))) + 1);

  async function remove(name: string) {
    busy = true;
    error = '';
    try {
      await savedPlans.remove(name);
      confirming = null;
    } catch (e) {
      error = errorText(e);
      confirming = null;
      await savedPlans.refresh().catch(() => {});
    } finally {
      busy = false;
    }
  }
</script>

<section class="card saved-plans" aria-labelledby="saved-plans-title">
  <h2 id="saved-plans-title">{t('savedPlan.list')}</h2>
  {#if error}<p class="err" role="alert">{error}</p>{/if}
  {#if savedPlans.data.plans.length === 0}
    <p class="muted">{t('savedPlan.empty')}</p>
  {:else}
    <ul>
      {#each savedPlans.data.plans as name (name)}
        {@const models = users(name)}
        <li>
          <div class="details">
            <strong>{name}</strong>
            {#if models.length}
              <span class="muted">
                {t('savedPlan.usedBy')}
                {#each models as model, i (model)}<span title={model}>{base(model)}</span>{i < models.length - 1 ? ', ' : ''}{/each}
              </span>
            {:else}
              <span class="muted">{t('savedPlan.unused')}</span>
            {/if}
          </div>
          <div class="buttons">
            {#if confirming === name}
              <span>{t('savedPlan.deleteQuestion')}</span>
              <button type="button" disabled={busy} onclick={() => remove(name)}>{t('savedPlan.confirmDelete')}</button>
              <button type="button" disabled={busy} onclick={() => (confirming = null)}>{t('action.cancel')}</button>
            {:else}
              <button type="button" disabled={busy} aria-label={t('savedPlan.deleteNamed', { name })} onclick={() => (confirming = name)}>{t('action.delete')}</button>
            {/if}
          </div>
        </li>
      {/each}
    </ul>
  {/if}
</section>

<style>
  .saved-plans {
    margin-top: var(--s5);
    padding: var(--s3) var(--s4);
  }
  h2 {
    margin: 0 0 var(--s2);
    font-size: var(--fs-lg);
  }
  p {
    margin: 0;
  }
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
  }
  li {
    display: flex;
    align-items: center;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: var(--s2) var(--s4);
    padding: var(--s3) 0;
  }
  li + li {
    border-top: var(--edge) solid var(--line);
  }
  .details {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    flex: 1 1 16rem;
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .details .muted {
    font-size: var(--fs-sm);
  }
  .buttons {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: var(--s2);
  }
  .err {
    color: var(--err);
    margin-bottom: var(--s2);
  }
</style>
