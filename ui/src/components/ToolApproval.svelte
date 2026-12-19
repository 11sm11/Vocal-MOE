<script lang="ts">
  import { t } from '../lib/text';
  // The model asks to add a tool; shown over any screen until answered, as on Android
  // (ToolApprovalDialog): what it does, where it came from, every site it may reach, and the code.
  import { onMount } from 'svelte';
  import Dialog from './Dialog.svelte';
  import { desktop, desktopHas } from '../lib/desktop';
  import { approvalTitle, mayReach, readToolsState, type ToolApproval } from '../lib/tools';

  let ask = $state<ToolApproval | null>(null);
  let open = $state(false);

  async function refresh() {
    const s = readToolsState(await desktop.toolsState());
    ask = s?.approval ?? null;
    open = ask !== null;
  }

  async function answer(yes: boolean) {
    const a = ask;
    open = false;
    if (a) await desktop.toolsAnswer(a.id, yes);
    await refresh();
  }

  onMount(() => {
    if (!desktopHas('toolsState')) return;
    void refresh();
    const again = () => void refresh();
    window.addEventListener('bmoe-tools-changed', again);
    // A request made while the window was not listening is still waiting: look again now and then.
    const timer = setInterval(again, 3000);
    return () => {
      window.removeEventListener('bmoe-tools-changed', again);
      clearInterval(timer);
    };
  });
</script>

{#if ask}
  {@const a = ask}
  <Dialog bind:open title={approvalTitle(a)} onclose={() => answer(false)}>
    <div class="ask">
      <p>{a.tool.description}</p>
      <p class="muted small">{t('tools.approval.from', { origin: a.origin })}</p>
      <p class="reach">{mayReach(a.tool, true)}</p>
      {#if a.replaces !== null}<p class="muted small">{t('tools.approval.replaces', { version: a.replaces })}</p>{/if}
      <p class="muted small">{t('tools.approval.sandbox')}</p>
      <pre class="code">{a.tool.code}</pre>
    </div>
    {#snippet actions()}
      <button type="button" onclick={() => answer(false)}>{t('tools.approval.decline')}</button>
      <button type="button" class="primary" onclick={() => answer(true)}>{t('tools.approval.allow')}</button>
    {/snippet}
  </Dialog>
{/if}

<style>
  .ask {
    display: flex;
    flex-direction: column;
    gap: var(--s2);
  }
  .ask p {
    margin: 0;
  }
  .reach {
    font-weight: 600;
  }
  .code {
    max-height: 260px;
    overflow: auto;
    font-size: 0.75rem;
    white-space: pre;
  }
</style>
