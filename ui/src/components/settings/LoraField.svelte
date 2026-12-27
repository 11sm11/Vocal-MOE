<script lang="ts">
  import { t } from '../../lib/text';
  import { configuredLoras, loraName, loraUpdate, LORA_MIN, LORA_MAX, type LoraEntry } from '../../lib/loras';
  import { desktop, desktopHas } from '../../lib/desktop';
  import { errorText } from '../../lib/api';
  import { server } from '../../stores/server.svelte';
  import { settings } from '../../stores/settings.svelte';

  let { readOnly = false, place = '' }: { readOnly?: boolean; place?: string } = $props();

  const id = $derived('param-' + place + 'lora');
  const entries = $derived(configuredLoras(server.config?.values ?? {}));
  const choices = $derived(server.params?.find((p) => p.key === 'lora')?.choices ?? []);
  const loaded = $derived(server.info?.model?.loras ?? []);
  const needsReload = $derived(
    (server.config?.reload_keys ?? []).some((k) => k === 'lora' || k === 'lora-scale' || k === 'lora-scaled'),
  );
  const rejected = $derived(
    settings.rejected['lora-scaled'] || settings.rejected['lora'] || settings.rejected['lora-scale'] || '',
  );

  let error = $state('');
  let typed = $state('');
  let typing = $state(false);

  async function save(next: LoraEntry[]) {
    error = '';
    await settings.setMany(loraUpdate(next).values);
  }

  async function add(path: string) {
    const p = path.trim();
    if (!p) return;
    if (entries.some((e) => e.path === p)) {
      error = t('loras.duplicate');
      return;
    }
    await save([...entries, { path: p, scale: 1 }]);
    typed = '';
    typing = false;
  }

  async function browse() {
    try {
      const path = await desktop.pickFile();
      if (path) await add(path);
    } catch (e) {
      error = errorText(e);
    }
  }

  function setScale(i: number, input: HTMLInputElement) {
    const v = input.value.trim() === '' ? NaN : Number(input.value);
    if (!Number.isFinite(v) || v < LORA_MIN || v > LORA_MAX) {
      error = t('loras.range', { min: LORA_MIN, max: LORA_MAX });
      input.value = String(entries[i].scale);
      return;
    }
    if (v !== entries[i].scale) void save(entries.map((e, j) => (j === i ? { ...e, scale: v } : e)));
    else error = '';
  }
</script>

<div class="loras" {id}>
  <div class="head">
    <strong>{t('loras.title')}</strong>
    {#if needsReload}<span class="badge warn">{t('loras.reload')}</span>{/if}
  </div>

  {#if entries.length === 0}
    <p class="muted">{t('savedPlan.none')}</p>
  {:else}
    <ul>
      {#each entries as e, i (i + ':' + e.path)}
        <li>
          <span class="file" title={e.path}>{loraName(e.path)}</span>
          <input
            type="range"
            aria-label={t('loras.strength', { file: loraName(e.path) })}
            min={Math.min(-2, e.scale)}
            max={Math.max(4, e.scale)}
            step="0.1"
            value={e.scale}
            disabled={readOnly}
            onchange={(ev) => setScale(i, ev.currentTarget)}
          />
          <input
            class="number"
            type="number"
            aria-label={t('loras.strengthValue', { file: loraName(e.path) })}
            min={LORA_MIN}
            max={LORA_MAX}
            step="0.1"
            value={e.scale}
            disabled={readOnly}
            onchange={(ev) => setScale(i, ev.currentTarget)}
          />
          {#if !readOnly}
            <button type="button" onclick={() => save(entries.filter((_, j) => j !== i))} aria-label={t('loras.removeFile', { file: loraName(e.path) })}>{t('loras.remove')}</button>
          {/if}
        </li>
      {/each}
    </ul>
  {/if}

  {#if !readOnly}
    <div class="add">
      {#if choices.length}
        <select
          aria-label="{t('loras.addFoundLabel')}"
          value=""
          onchange={(ev) => {
            const v = ev.currentTarget.value;
            ev.currentTarget.value = '';
            if (v) void add(v);
          }}
        >
          <option value="">{t('loras.addFound')}</option>
          {#each choices.filter((c) => !entries.some((e) => e.path === c.value)) as c (c.value)}
            <option value={c.value}>{c.label}</option>
          {/each}
        </select>
      {/if}
      {#if desktopHas('pickFile')}
        <button type="button" onclick={browse}>{t('loras.choose')}</button>
      {:else if typing}
        <input
          class="path"
          type="text"
          aria-label="{t('loras.pathLabel')}"
          placeholder="{t('loras.pathHint')}"
          bind:value={typed}
          onkeydown={(ev) => {
            if (ev.key === 'Enter') void add(typed);
          }}
        />
        <button type="button" disabled={!typed.trim()} onclick={() => add(typed)}>{t('loras.add')}</button>
        <button type="button" onclick={() => { typing = false; typed = ''; }}>{t('action.cancel')}</button>
      {:else}
        <button type="button" onclick={() => (typing = true)}>{t('loras.addFile')}</button>
      {/if}
    </div>
  {/if}

  {#if server.info?.model}
    <p class="muted">
      {t('loras.loaded')}
      {#if loaded.length}
        {loaded.map((e) => loraName(e.path) + ' (' + e.scale + ')').join(', ')}
      {:else}
        {t('loras.loadedNone')}
      {/if}
    </p>
  {/if}
  {#if error || rejected}<p class="err" role="alert">{error || rejected}</p>{/if}
</div>

<style>
  .loras {
    display: grid;
    gap: var(--s2);
    padding: var(--s4) 0;
    border-bottom: var(--edge) solid var(--line);
  }
  .head,
  .add,
  li {
    display: flex;
    align-items: center;
    flex-wrap: wrap;
    gap: var(--s2);
  }
  ul {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
    gap: var(--s2);
  }
  .file {
    flex: 1 1 12rem;
    min-width: 0;
    overflow-wrap: anywhere;
  }
  li input[type='range'] {
    flex: 1 1 8rem;
  }
  .number {
    width: 5rem;
  }
  .path {
    flex: 1 1 16rem;
  }
  p {
    margin: 0;
  }
  .err {
    color: var(--err);
  }
</style>
