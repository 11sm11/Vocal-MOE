<script lang="ts">
  // Serve on the network (docs/screens.md, "Settings"): the app's server listens on every address
  // behind a key, so another computer or a phone uses this engine as an OpenAI-compatible server.
  // The same card as the phones'; the app restarts its server on every change.
  import { desktopState } from '../../stores/desktop.svelte';
  import { desktopHas } from '../../lib/desktop';
  import { copier } from '../../lib/clipboard';
  import { t } from '../../lib/text';

  let { showPort = false }: { showPort?: boolean } = $props();

  let open = $state(false);
  let showKey = $state(false);
  let busy = $state(false);
  let chatDraft = $state<string | null>(null);
  let chatSupported = $derived(desktopHas('setChatPassword'));
  let chatSaved = $derived(desktopState.info?.network?.chatPassword ?? '');
  let chatValue = $derived(chatDraft ?? chatSaved);
  let copied = $state('');

  let on = $derived(desktopState.prefs.serveOnNetwork === true);
  let addresses = $derived(desktopState.info?.network?.addresses ?? []);
  let key = $derived(desktopState.info?.network?.key ?? '');
  let blocks = $derived((showKey ? key : '•'.repeat(key.length || 24)).match(/.{1,4}/gu) ?? []);
  let status = $derived(!on ? t('network.off') : addresses.length ? t('network.on', { address: addresses[0] }) : t('network.noNetwork'));

  async function toggle(next: boolean) {
    busy = true;
    try {
      await desktopState.setServeOnNetwork(next);
    } finally {
      busy = false;
    }
  }

  async function newKey() {
    busy = true;
    try {
      await desktopState.newNetworkKey();
    } finally {
      busy = false;
    }
  }

  async function saveChat(value: string) {
    busy = true;
    try {
      await desktopState.setChatPassword(value.trim());
      chatDraft = null;
    } finally {
      busy = false;
    }
  }

  let port = $state(String(desktopState.prefs.port ?? ''));
  let portError = $state('');
  let portSaved = $state(false);

  async function savePort() {
    const n = Number(port);
    if (!Number.isInteger(n) || n < 1024 || n > 65535) {
      portError = t('app.port.invalid');
      return;
    }
    portError = '';
    await desktopState.setPrefs({ port: n });
    portSaved = true;
  }

  // The text stays selectable on the page if a copy fails.
  const copy = copier((text, state) => (copied = state === 'ok' ? text : ''));
</script>

<details class="section network" class:with-port={showPort} bind:open>
  <summary>
    <span class="title">{t('network.title')}</span>
    <span class="status" class:warn={on && addresses.length === 0} class:on={on && addresses.length > 0}>{status}</span>
  </summary>
  <div class="setting">
    <label class="what" for="serve-network">
      <span class="label">{t('network.title')}</span>
      <span class="muted small">{t('network.help')}</span>
    </label>
    <input id="serve-network" type="checkbox" class="switch" role="switch" checked={on} disabled={busy} onchange={(e) => toggle(e.currentTarget.checked)} />
  </div>
  {#if on}
    {#if addresses.length === 0}
      <p class="banner warn">{t('network.noNetwork.help')}</p>
    {:else}
      <h3>{t('network.address')}</h3>
      {#each addresses as a (a)}
        <div class="row">
          <code class="big">{a}</code>
          <button type="button" onclick={() => copy(a)}>{copied === a ? t('network.copied') : t('network.copy')}</button>
        </div>
      {/each}
    {/if}
    <h3>{t('network.key')}</h3>
    <!-- On its own full-width line, wrapping if it must, so no part of it is ever cut off. Blocks
         of four to read it off, spaced by a margin rather than a character: a selection copies the
         raw key, as Copy does. -->
    <code class="big key">{#each blocks as b, i (i)}<span>{b}</span>{/each}</code>
    <div class="row">
      <button type="button" onclick={() => (showKey = !showKey)}>{showKey ? t('network.hide') : t('network.show')}</button>
      <button type="button" onclick={() => copy(key)} disabled={!key}>{copied === key && key ? t('network.copied') : t('network.copy')}</button>
      <button type="button" onclick={newKey} disabled={busy}>{t('network.newKey')}</button>
    </div>
    {#if chatSupported}
      <h3>{t('network.chatPassword')}</h3>
      <div class="row">
        <input
          type="text"
          class="big"
          autocomplete="off"
          spellcheck="false"
          aria-label={t('network.chatPassword')}
          placeholder={t('network.chatPassword.placeholder')}
          value={chatValue}
          disabled={busy}
          oninput={(e) => (chatDraft = e.currentTarget.value)}
        />
        <button type="button" onclick={() => saveChat(chatValue)} disabled={busy || chatValue.trim() === chatSaved}>{t('network.save')}</button>
        <button type="button" onclick={() => saveChat('')} disabled={busy || !chatSaved}>{t('network.clear')}</button>
      </div>
      <p class="muted small">{t('network.chatPassword.help')}</p>
    {/if}
    {#if addresses.length}<p class="muted small">{t('network.client', { url: `${addresses[0]}/v1` })}</p>{/if}
    <p class="warn-text small">{t('network.unencrypted')}</p>
  {/if}
</details>

{#if showPort}
  <section class="section network-port">
    <div class="setting">
      <label class="what" for="port">
        <span class="label">{t('app.port')}</span>
        <span class="muted small">{t('app.port.help')}</span>
      </label>
      <form
        class="row port-form"
        onsubmit={(e) => {
          e.preventDefault();
          savePort();
        }}
      >
        <input id="port" type="number" min="1024" max="65535" class="port figure" bind:value={port} />
        <button type="submit">{t('action.apply')}</button>
      </form>
    </div>
    {#if portError}<p class="err small" role="alert">{portError}</p>{/if}
    {#if portSaved}<p class="muted small" role="status">{t('app.port.saved')}</p>{/if}
  </section>
{/if}

<style>
  .network {
    border-bottom: var(--edge) solid var(--line);
    padding-bottom: var(--s3);
  }
  .network.with-port {
    border-bottom: none;
    padding-bottom: 0;
    margin-bottom: 0;
  }
  .network-port {
    border-bottom: var(--edge) solid var(--line);
    padding-bottom: var(--s3);
  }
  .network-port .setting {
    border-top: none;
  }
  .port-form {
    flex-wrap: nowrap;
    margin-bottom: 0;
  }
  .port {
    width: 7rem;
  }
  .err {
    color: var(--err);
  }
  summary {
    cursor: pointer;
    padding: var(--s2) 0;
    display: flex;
    flex-wrap: wrap;
    align-items: baseline;
    gap: var(--s1) var(--s3);
  }
  .title {
    font-size: 1.375rem;
    font-weight: 650;
  }
  .status {
    color: var(--muted);
    font-size: var(--fs-md);
  }
  .status.on {
    color: var(--ok);
  }
  .status.warn,
  .warn-text {
    color: var(--warn);
  }
  h3 {
    margin: var(--s4) 0 var(--s2);
    font-size: var(--fs-body);
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--s2);
    margin-bottom: var(--s2);
  }
  .big {
    flex: 1 1 16rem;
    min-width: 0;
    overflow-wrap: anywhere;
    font-size: var(--fs-body);
  }
  .key {
    display: block;
    margin-bottom: var(--s2);
  }
  .key span + span {
    margin-left: 0.5ch;
  }
</style>
