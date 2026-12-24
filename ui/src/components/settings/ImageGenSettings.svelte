<script lang="ts">
  // Settings > Image generation (Windows app): local images through stable-diffusion.cpp's sd-cli,
  // with a preset per model so models are switched by choosing one (desktop/image_gen.h).
  import { onMount } from 'svelte';
  import { IMAGE_PRESETS, imageGen, imageGenAvailable, type ImageGenPatch, type ImageGenState, type ImageProfile } from '../../lib/imageGen';
  import { t } from '../../lib/text';

  let s = $state<ImageGenState | null>(null);
  let error = $state('');
  const available = imageGenAvailable();

  let profile = $derived(s ? s.profiles[s.preset] : null);

  async function change(patch: ImageGenPatch) {
    error = '';
    try {
      s = await imageGen.set(patch);
    } catch (e) {
      error = e instanceof Error ? e.message : String(e);
      try {
        s = await imageGen.state();
      } catch {
        // keep what is shown
      }
    }
  }

  function changeProfile(patch: Partial<ImageProfile>) {
    if (!s) return;
    return change({ profiles: { [s.preset]: patch } });
  }

  function num(e: Event): number {
    return Number((e.currentTarget as HTMLInputElement).value);
  }

  onMount(() => {
    if (!available) return;
    imageGen.state().then(
      (v) => (s = v),
      () => (s = null),
    );
  });
</script>

{#if available && s && profile}
  <section class="section" aria-labelledby="imagegen-title">
    <h2 id="imagegen-title">{t('imagegen.title')}</h2>
    <p class="muted small">{t('imagegen.help')}</p>
    <div class="setting">
      <label class="what" for="imagegen-enabled">
        <span class="label">{t('imagegen.enabled')}</span>
        <span class="muted small">{t('imagegen.enabled.help')}</span>
      </label>
      <input id="imagegen-enabled" type="checkbox" class="switch" role="switch" checked={s.enabled} onchange={(e) => change({ enabled: e.currentTarget.checked })} />
    </div>

    {#if s.enabled}
      <label class="field">
        <span>{t('imagegen.sdcli')}</span>
        <input type="text" spellcheck="false" value={s.sdCli} onchange={(e) => change({ sdCli: e.currentTarget.value })} />
        <span class="muted small">{t('imagegen.sdcli.help')}</span>
      </label>

      <div class="setting">
        <label class="what" for="imagegen-preset"><span class="label">{t('imagegen.preset')}</span></label>
        <select id="imagegen-preset" value={s.preset} onchange={(e) => change({ preset: e.currentTarget.value as ImageGenState['preset'] })}>
          {#each IMAGE_PRESETS as p (p.id)}<option value={p.id}>{p.label}</option>{/each}
        </select>
      </div>

      <label class="field">
        <span>{t('imagegen.diffusion')}</span>
        <input type="text" spellcheck="false" value={profile.diffusion} onchange={(e) => changeProfile({ diffusion: e.currentTarget.value })} />
      </label>
      <label class="field">
        <span>{t('imagegen.vae')}</span>
        <input type="text" spellcheck="false" value={profile.vae} onchange={(e) => changeProfile({ vae: e.currentTarget.value })} />
        {#if s.preset === 'custom'}<span class="muted small">{t('imagegen.custom.help')}</span>{/if}
      </label>
      <label class="field">
        <span>{t('imagegen.encoder')}</span>
        <input type="text" spellcheck="false" value={profile.textEncoder} onchange={(e) => changeProfile({ textEncoder: e.currentTarget.value })} />
      </label>

      <div class="numbers">
        <label class="field">
          <span>{t('imagegen.steps')}</span>
          <input type="number" min="1" max="150" step="1" value={profile.steps} onchange={(e) => changeProfile({ steps: num(e) })} />
        </label>
        <label class="field">
          <span>{t('imagegen.cfg')}</span>
          <input type="number" min="0" max="30" step="0.1" value={profile.cfg} onchange={(e) => changeProfile({ cfg: num(e) })} />
        </label>
        <label class="field">
          <span>{t('imagegen.width')}</span>
          <input type="number" min="64" max="2048" step="16" value={profile.width} onchange={(e) => changeProfile({ width: num(e) })} />
        </label>
        <label class="field">
          <span>{t('imagegen.height')}</span>
          <input type="number" min="64" max="2048" step="16" value={profile.height} onchange={(e) => changeProfile({ height: num(e) })} />
        </label>
      </div>

      <div class="setting">
        <label class="what" for="imagegen-offload">
          <span class="label">{t('imagegen.offload')}</span>
          <span class="muted small">{t('imagegen.offload.help')}</span>
        </label>
        <input id="imagegen-offload" type="checkbox" class="switch" role="switch" checked={profile.offload} onchange={(e) => changeProfile({ offload: e.currentTarget.checked })} />
      </div>

      <p class="muted small">{t('imagegen.output', { dir: s.outputDir })}</p>
      <p class="muted small">{t('imagegen.imagine.help')}</p>
      <p class="muted small">{t('imagegen.edit.help')}</p>
    {/if}
    {#if error}<p class="error small" role="alert">{error}</p>{/if}
  </section>
{/if}

<style>
  /* Label over its full-width field. Without this the label's words, the input and the help text
     sat inline and wrapped against each other. */
  .field {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    min-width: 0;
    padding: var(--s2) 0;
  }
  .field > span:first-child {
    font-weight: 550;
  }
  .field input {
    width: 100%;
    min-width: 0;
  }
  .numbers {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(7rem, 1fr));
    gap: var(--s2);
  }
</style>
