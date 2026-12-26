<script lang="ts">
  // The desktop app's own preferences (docs/desktop-app.md), shown only inside the app.
  import { desktopState } from '../../stores/desktop.svelte';
  import { t } from '../../lib/text';
  import Segmented from './Segmented.svelte';
  import { onMount } from 'svelte';
  import { library } from '../../stores/library.svelte';
  import { isCompanion } from '../../lib/roles';

  const SCALES = [0.9, 1, 1.1, 1.25, 1.5];
  // The local models that can be loaded (not projectors or draft heads), by path.
  let modelChoices = $derived(
    (library.data?.local ?? [])
      .filter((m) => m.complete && !isCompanion(m.role))
      .map((m) => ({ path: m.path, label: m.name })),
  );
  let defaultModel = $derived(desktopState.prefs.defaultModel ?? '');
  let defaultMissing = $derived(defaultModel !== '' && !modelChoices.some((m) => m.path === defaultModel));

  onMount(() => {
    void library.refresh();
  });

</script>

<section class="section" aria-labelledby="app-title">
  <h2 id="app-title">{t('settings.app')}</h2>
  <div class="setting">
    <label class="what" for="default-model">
      <span class="label">{t('app.defaultModel')}</span>
      <span class="muted small">{t('app.defaultModel.help')}</span>
    </label>
    <select id="default-model" value={defaultModel} onchange={(e) => desktopState.setPrefs({ defaultModel: e.currentTarget.value })}>
      <option value="">{t('app.defaultModel.none')}</option>
      {#if defaultMissing}
        <option value={defaultModel}>{t('app.defaultModel.missing', { model: defaultModel })}</option>
      {/if}
      {#each modelChoices as m (m.path)}
        <option value={m.path}>{m.label}</option>
      {/each}
    </select>
  </div>
  <div class="setting">
    <label class="what" for="load-on-start">
      <span class="label">{t('app.loadOnStart')}</span>
      <span class="muted small">{t('app.loadOnStart.help')}</span>
    </label>
    <input
      id="load-on-start"
      type="checkbox"
      class="switch"
      role="switch"
      disabled={defaultModel === ''}
      checked={desktopState.prefs.loadDefaultModelOnStart === true}
      onchange={(e) => desktopState.setPrefs({ loadDefaultModelOnStart: e.currentTarget.checked })}
    />
  </div>
  <div class="setting">
    <label class="what" for="tray">
      <span class="label">{t('app.tray')}</span>
      <span class="muted small">{t('app.tray.help')}</span>
    </label>
    <input id="tray" type="checkbox" class="switch" role="switch" checked={desktopState.prefs.closeToTray === true} onchange={(e) => desktopState.setPrefs({ closeToTray: e.currentTarget.checked })} />
  </div>
  <div class="setting">
    <label class="what" for="start-minimized">
      <span class="label">{t('app.startMinimized')}</span>
      <span class="muted small">{t('app.startMinimized.help')}</span>
    </label>
    <input id="start-minimized" type="checkbox" class="switch" role="switch" checked={desktopState.prefs.startMinimizedToTray === true} onchange={(e) => desktopState.setPrefs({ startMinimizedToTray: e.currentTarget.checked })} />
  </div>
  <div class="setting">
    <label class="what" for="notify">
      <span class="label">{t('app.notifications')}</span>
      <span class="muted small">{t('app.notifications.help')}</span>
    </label>
    <input id="notify" type="checkbox" class="switch" role="switch" checked={desktopState.prefs.notifications !== false} onchange={(e) => desktopState.setPrefs({ notifications: e.currentTarget.checked })} />
  </div>
  <div class="setting">
    <div class="what">
      <span class="label">{t('app.scale')}</span>
      <span class="muted small">{t('app.scale.help')}</span>
    </div>
    <Segmented label={t('app.scale')} value={desktopState.prefs.uiScale ?? 1} options={SCALES.map((v) => ({ value: v, label: `${Math.round(v * 100)}%` }))} onchange={(v: number) => desktopState.setPrefs({ uiScale: v })} />
  </div>
</section>

<style>
  select {
    max-width: 18rem;
  }
</style>
