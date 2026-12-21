<script lang="ts">
  // The conversation's system prompt (#625): the person's own, which they write here, plus
  // host-shared saved prompt presets and an optional default system prompt for new conversations.
  import { untrack } from 'svelte';
  import Dialog from '../Dialog.svelte';
  import Icon from '../Icon.svelte';
  import { agentApi, type SystemPrompt } from '../../lib/agentApi';
  import { agent } from '../../stores/agent.svelte';
  import { t, tp } from '../../lib/text';
  import { errorText } from '../../lib/api';

  let { open = $bindable(false) }: { open?: boolean } = $props();

  let prompt = $state<SystemPrompt | null>(null);
  let own = $state('');
  let presetName = $state('');
  let useAsDefault = $state(false);
  let error = $state('');
  let saving = $state(false);

  // What the server would send, read again after a save: only an existing conversation has one.
  async function load() {
    prompt = null;
    error = '';
    presetName = '';
    own = agent.system;
    void agent.refreshSystemPrompts();
    useAsDefault = Boolean(agent.defaultSystemPrompt) && own === agent.defaultSystemPrompt;
    if (!agent.currentId) return;
    try {
      prompt = await agentApi.systemPrompt(agent.currentId);
      own = prompt.own;
      useAsDefault = Boolean(agent.defaultSystemPrompt) && own === agent.defaultSystemPrompt;
    } catch (err) {
      error = errorText(err);
    }
  }
  $effect(() => {
    if (open) {
      untrack(() => {
        void load();
      });
    }
  });

  async function save() {
    saving = true;
    error = '';
    const ok = await agent.setSystem(own);
    if (!ok) {
      saving = false;
      error = agent.actionError;
      return;
    }
    const desiredDefault = useAsDefault ? own : agent.defaultSystemPrompt === agent.system ? '' : agent.defaultSystemPrompt;
    if (desiredDefault !== agent.defaultSystemPrompt) {
      const defOk = await agent.setDefaultSystemPrompt(desiredDefault);
      if (!defOk) {
        saving = false;
        error = agent.actionError;
        return;
      }
    }
    saving = false;
    if (agent.currentId) await load();
    else open = false;
  }

  async function savePreset() {
    const name = presetName.trim();
    if (!name || !own.trim()) return;
    saving = true;
    error = '';
    const ok = await agent.saveSystemPreset(name, own);
    saving = false;
    if (!ok) {
      error = agent.actionError;
      return;
    }
    presetName = '';
  }

  async function deletePreset(id: string) {
    saving = true;
    error = '';
    const ok = await agent.deleteSystemPreset(id);
    saving = false;
    if (!ok) error = agent.actionError;
  }

  function applyPreset(text: string) {
    own = text;
    useAsDefault = Boolean(agent.defaultSystemPrompt) && text === agent.defaultSystemPrompt;
  }

  // The agent's lines are what the server adds before the person's text: shown only where there are some.
  const added = $derived(prompt && prompt.text !== prompt.own ? prompt.text : '');
  const isCurrentDefault = $derived(Boolean(agent.defaultSystemPrompt) && own === agent.defaultSystemPrompt);
  const changed = $derived(own !== agent.system || useAsDefault !== isCurrentDefault);
</script>

<Dialog bind:open wide title={t('system.title')}>
  {#if prompt?.external}
    <p>{t('system.external')}</p>
  {:else}
    {#if agent.savedSystemPrompts.presets.length > 0}
      <div class="presets">
        <span class="muted small">{t('system.saved')}</span>
        <div class="preset-chips">
          {#each agent.savedSystemPrompts.presets as p (p.id)}
            <span class="preset-chip">
              <button
                type="button"
                class="ghost small preset-pick"
                disabled={saving}
                onclick={() => applyPreset(p.text)}
              >{p.name}</button>
              <button
                type="button"
                class="ghost icon preset-del"
                disabled={saving}
                title={t('system.deletePreset', { name: p.name })}
                aria-label={t('system.deletePreset', { name: p.name })}
                onclick={() => deletePreset(p.id)}
              ><Icon name="close" size={12} /></button>
            </span>
          {/each}
        </div>
      </div>
    {/if}

    <label for="system-own" class="muted small">{t('system.lead')}</label>
    <textarea id="system-own" rows="6" bind:value={own} placeholder={t('system.placeholder')} disabled={saving}></textarea>

    <div class="preset-save">
      <label class="visually-hidden" for="system-preset-name">{t('system.presetName')}</label>
      <input
        id="system-preset-name"
        type="text"
        maxlength="80"
        placeholder={t('system.presetPlaceholder')}
        bind:value={presetName}
        disabled={saving}
        onkeydown={(e) => {
          if (e.key === 'Enter') {
            e.preventDefault();
            savePreset();
          }
        }}
      />
      <button
        type="button"
        class="small"
        disabled={saving || !presetName.trim() || !own.trim()}
        onclick={savePreset}
      >{t('system.savePreset')}</button>
    </div>

    <label class="default-check small">
      <input type="checkbox" bind:checked={useAsDefault} disabled={saving} />
      <span>{t('system.useDefault')}</span>
    </label>

    {#if error}<p class="err small" role="alert">{t('system.failed')} {error}</p>{/if}
    {#if added}
      <details>
        <summary class="small">{t('system.sent')}</summary>
        <pre class="mono">{added}</pre>
      </details>
    {/if}
    {#if prompt && prompt.tokens !== null}<p class="muted small figure">{tp('system.tokens', prompt.tokens)}</p>{/if}
  {/if}
  {#snippet actions()}
    {#if !prompt?.external}
      <button type="button" class="primary" disabled={!changed || saving} onclick={save}>{t('action.save')}</button>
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
  .presets {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
  }
  .preset-chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s1);
  }
  .preset-chip {
    display: inline-flex;
    align-items: center;
    border: var(--edge) solid var(--line-strong);
    border-radius: var(--pill);
    background: var(--surface-2);
    overflow: hidden;
  }
  .preset-pick {
    min-height: 1.75rem;
    padding: 0 var(--s2);
    border-radius: 0;
  }
  .preset-del {
    width: 1.5rem;
    min-height: 1.75rem;
    padding: 0;
    border-radius: 0;
    color: var(--muted);
  }
  .preset-save {
    display: flex;
    gap: var(--s2);
    align-items: center;
  }
  .preset-save input {
    flex: 1;
    min-width: 0;
  }
  .default-check {
    display: inline-flex;
    align-items: center;
    gap: var(--s2);
    cursor: pointer;
    user-select: none;
  }
  pre {
    white-space: pre-wrap;
    overflow-wrap: anywhere;
    max-height: 50vh;
    overflow: auto;
    margin: 0;
    padding: var(--s3);
    background: var(--hover);
    border-radius: var(--radius);
  }
  .err {
    color: var(--err);
  }
</style>
