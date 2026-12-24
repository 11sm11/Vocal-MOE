<script lang="ts">
  // About > Check for updates (Windows app): asks GitHub for the newest release with a
  // Windows installer and compares it with this build (lib/updateCheck). Nothing checks in the background.
  import {
    DESKTOP_RELEASE,
    fetchReleases,
    isNewer,
    latestWindowsRelease,
    updateCheckAvailable,
    type WindowsRelease,
  } from '../../lib/updateCheck';
  import { t } from '../../lib/text';

  const available = updateCheckAvailable();
  let checking = $state(false);
  let checked = $state(false);
  let latest = $state<WindowsRelease | null>(null);
  let error = $state('');

  async function check() {
    checking = true;
    error = '';
    try {
      latest = latestWindowsRelease(await fetchReleases());
      if (!latest) error = t('updates.none');
      checked = true;
    } catch (e) {
      checked = false;
      latest = null;
      const why = e instanceof Error ? e.message : String(e ?? '');
      error = why ? t('updates.failed') + ' ' + why : t('updates.failed');
    } finally {
      checking = false;
    }
  }

  let newer = $derived(!!latest && isNewer(latest.tag));
</script>

{#if available}
  <div class="updates">
    <div class="setting">
      <div class="what">
        <span class="label">{t('updates.current', { version: DESKTOP_RELEASE })}</span>
        <span class="muted small">{t('updates.check.help')}</span>
      </div>
      <button type="button" disabled={checking} onclick={check}>{checking ? t('updates.checking') : t('updates.check')}</button>
    </div>
    {#if checked && latest}
      {#if newer}
        <p class="small" role="status">
          {t('updates.available', { version: latest.tag })}
          <a href={latest.url} target="_blank" rel="noopener noreferrer">{t('updates.open')}</a>
        </p>
      {:else}
        <p class="muted small" role="status">{t('updates.latest', { version: DESKTOP_RELEASE })}</p>
      {/if}
    {/if}
    {#if error}<p class="err small" role="alert">{error}</p>{/if}
  </div>
{/if}

<style>
  /* Inside the About version card: no heading or card of its own, and no rule above the first row. */
  .updates .setting {
    border-top: none;
    padding-bottom: 0;
  }
  .err {
    color: var(--err);
  }
</style>
