<script lang="ts">
  // The runs this server made, newest first: the model, whether the plan set it up or the person
  // changed something, the speed it was expected at against the speed it wrote at, and Load again,
  // which opens the run as it was (its settings and its plan) without measuring anything.
  import { api, errorText, isStopped } from '../../lib/api';
  import { pace } from '../../lib/machine';
  import { rateText } from '../../lib/plan';
  import type { RunEntry } from '../../lib/types';
  import { server } from '../../stores/server.svelte';
  import { t } from '../../lib/text';

  let runs = $state<RunEntry[] | null>(null);
  let asked = $state('');
  let error = $state('');
  function refresh() {
    api.runs().then(
      (r) => (runs = r.runs),
      () => (runs ??= []),
    );
  }
  // Again whenever the engine's state changes: a load begins a run, and a turn adds to what it measured.
  let engineState = $derived(`${server.info?.state ?? ''}:${server.turnsDone}`);
  $effect(() => {
    void engineState;
    refresh();
  });
  let busy = $derived(asked !== '' || server.info?.state === 'planning' || server.info?.state === 'loading');
  async function loadAgain(r: RunEntry) {
    if (!r.id || busy) return;
    asked = r.id;
    error = '';
    try {
      await api.loadRun(r.id);
    } catch (e) {
      // A load the person stopped is said by the status bar, not as this action's error.
      if (!isStopped(e)) error = errorText(e);
    } finally {
      asked = '';
      refresh();
    }
  }
  const when = (s: number) => new Date(s * 1000).toLocaleString(undefined, { month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit' });
</script>

{#if runs === null}
  <div class="skeleton" style:height="4rem"></div>
{:else if runs.length === 0}
  <p class="muted">{t('machine.runs.none')}</p>
{:else}
  {#snippet action(r: RunEntry)}
    {#if r.current}
      <span class="badge ok">{t('machine.runs.current')}</span>
    {:else if r.id && r.loadable}
      <button type="button" class="button small" disabled={busy} onclick={() => loadAgain(r)}>
        {asked === r.id ? t('machine.runs.loading') : t('machine.runs.loadAgain')}
      </button>
    {:else if r.id}
      <span class="muted small">{t('machine.runs.gone')}</span>
    {/if}
  {/snippet}
  {#if error}<p class="banner error" role="alert">{error}</p>{/if}
  <div class="wrap">
  <table class="runs">
    <thead>
      <tr><th>{t('machine.runs.model')}</th><th>{t('machine.runs.setup')}</th><th class="r">{t('machine.runs.expected')}</th><th class="r">{t('machine.runs.measured')}</th><th class="act-col"><span class="visually-hidden">{t('machine.runs.loadAgain')}</span></th></tr>
    </thead>
    <tbody>
      {#each runs as r, i (i)}
        {@const p = pace(r.measured_tok_s, r.predicted_tok_s)}
        <tr>
          <td class="name">
            <strong>{r.model}</strong><br /><span class="muted small">{when(r.started)}</span>
            <!-- Narrow, the action goes under the name: the table's last column would leave the screen. -->
            <span class="act-inline">{@render action(r)}</span>
          </td>
          <td>
            {#if r.changed.length}
              <!-- The run's settings fold away, collapsed by default, so each run is a line or two. -->
              <details class="setup">
                <summary>
                  <span class="badge {r.auto ? 'ok' : ''}">{r.auto ? t('machine.runs.auto') : t('machine.runs.manual')}</span>
                  <span class="muted small">{t('machine.runs.setup')} ({r.changed.length})</span>
                </summary>
                <span class="chips">
                  {#each r.changed as c (c.key)}<span class="chip">{c.label}: {c.value_text}</span>{/each}
                </span>
              </details>
            {:else}
              <span class="badge {r.auto ? 'ok' : ''}">{r.auto ? t('machine.runs.auto') : t('machine.runs.manual')}</span>
            {/if}
          </td>
          <td class="r figure" data-label={t('machine.runs.expected')}>{r.predicted_tok_s ? rateText(r.predicted_tok_s) : '-'}</td>
          <td class="r figure" data-label={t('machine.runs.measured')}>
            {r.measured_tok_s > 0 ? rateText(r.measured_tok_s) : '-'}
            {#if p !== null}<span class="badge {p >= 1 ? 'ok' : 'warn'}">{p >= 1 ? '+' : ''}{Math.round((p - 1) * 100)}%</span>{/if}
          </td>
          <td class="r act-col">{@render action(r)}</td>
        </tr>
      {/each}
    </tbody>
  </table>
  </div>
  <p class="muted small">{t('machine.runs.note')}</p>
{/if}

<style>
  .wrap {
    container-type: inline-size;
  }
  .act-inline {
    display: none;
  }
  @container (max-width: 760px) {
    .runs,
    .runs tbody {
      display: block;
    }
    .runs thead {
      display: none;
    }
    .runs tr {
      display: grid;
      grid-template-columns: repeat(2, minmax(0, 1fr));
      border-bottom: var(--edge) solid var(--line);
      padding-bottom: var(--s2);
    }
    .runs td {
      border-bottom: 0;
      padding-bottom: 0;
    }
    .runs td:nth-child(1),
    .runs td:nth-child(2) {
      grid-column: 1 / -1;
    }
    .runs td:nth-child(2) {
      padding-top: 0;
    }
    .runs td.r {
      text-align: left;
    }
    .runs td.r::before {
      content: attr(data-label);
      display: block;
      color: var(--muted);
      font-size: var(--fs-sm);
      font-family: inherit;
    }
    .act-col {
      display: none;
    }
    .act-inline {
      display: block;
      margin-top: var(--s2);
    }
  }
  .runs {
    width: 100%;
    table-layout: fixed;
    border-collapse: collapse;
    font-size: var(--fs-md);
  }
  th {
    text-align: left;
    font-weight: 500;
    color: var(--muted);
    font-size: var(--fs-sm);
    padding: 0 var(--s2) var(--s2);
    border-bottom: var(--edge) solid var(--line);
  }
  td {
    padding: var(--s3) var(--s2);
    border-bottom: var(--edge) solid var(--line);
    vertical-align: top;
  }
  th:nth-child(1) {
    width: 32%;
  }
  th:nth-child(3) {
    width: 11%;
  }
  th:nth-child(4) {
    width: 14%;
  }
  th:nth-child(5) {
    width: 11%;
  }
  th,
  td {
    overflow-wrap: anywhere;
  }
  .r {
    text-align: right;
    white-space: normal;
  }
  .r .badge {
    max-width: 100%;
  }
  td button {
    max-width: 100%;
    white-space: normal;
  }
  .setup summary {
    cursor: pointer;
    display: flex;
    align-items: center;
    gap: var(--s1);
    flex-wrap: wrap;
  }
  .chips {
    display: block;
    margin-top: var(--s1);
  }
  .chip {
    display: inline-block;
    max-width: 100%;
    white-space: normal;
    overflow-wrap: anywhere;
    vertical-align: top;
    margin: 0.15rem 0.25rem 0 0;
    font-size: var(--fs-sm);
    padding: 0.05rem 0.45rem;
    border-radius: var(--pill);
    background: var(--accent-tint);
    color: var(--accent-ink);
  }
</style>
