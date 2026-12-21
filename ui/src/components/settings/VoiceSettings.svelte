<script lang="ts">
  // Settings -> Voice: Web Speech API text-to-speech spoken replies, voice selector,
  // speech rate (in tenths), and stop-speaking control.
  import Icon from '../Icon.svelte';
  import Segmented from './Segmented.svelte';
  import {
    VOICE_RATE_MAX,
    VOICE_RATE_MIN,
    VOICE_RATE_STEP,
    formatSpeechRate,
    voice,
  } from '../../stores/voice.svelte';
  import { t } from '../../lib/text';

  let toggleOptions = $derived([
    { value: 'off', label: t('settings.voice.off') },
    { value: 'on', label: t('settings.voice.on') },
  ]);

  function stepRate(delta: number) {
    voice.setRate(voice.rate + delta);
  }
</script>

<section class="section" aria-labelledby="voice-title">
  <h2 id="voice-title">{t('settings.voice')}</h2>

  {#if !voice.ttsAvailable}
    <p class="muted small">{t('settings.voice.unavailable')}</p>
  {:else}
    <div class="setting">
      <div class="what">
        <span class="label">{t('settings.voice.spokenReplies')}</span>
        <span class="muted small">{t('settings.voice.spokenReplies.help')}</span>
      </div>
      <Segmented
        label={t('settings.voice.spokenReplies')}
        value={voice.ttsEnabled ? 'on' : 'off'}
        options={toggleOptions}
        onchange={(v: string) => voice.setTtsEnabled(v === 'on')}
      />
    </div>

    <div class="setting">
      <div class="what">
        <span class="label" id="voice-select-label">{t('settings.voice.voice')}</span>
        <span class="muted small">{t('settings.voice.voice.help')}</span>
      </div>
      <select
        aria-labelledby="voice-select-label"
        value={voice.voiceURI}
        onchange={(e) => voice.setVoiceURI((e.currentTarget as HTMLSelectElement).value)}
      >
        <option value="">{t('settings.voice.systemDefault')}</option>
        {#each voice.voices as opt (opt.voiceURI)}
          <option value={opt.voiceURI}>{opt.name} ({opt.lang})</option>
        {/each}
      </select>
    </div>

    <div class="setting">
      <div class="what">
        <label class="label" for="voice-rate-range">{t('settings.voice.rate')}</label>
        <span class="muted small">{t('settings.voice.rate.help')}</span>
      </div>
      <div class="rate-ctl">
        <button
          type="button"
          class="ghost small step"
          aria-label={t('settings.voice.rate.slower')}
          disabled={voice.rate <= VOICE_RATE_MIN}
          onclick={() => stepRate(-VOICE_RATE_STEP)}
        >−</button>
        <input
          id="voice-rate-range"
          type="range"
          min={VOICE_RATE_MIN}
          max={VOICE_RATE_MAX}
          step={VOICE_RATE_STEP}
          value={voice.rate}
          oninput={(e) => voice.setRate(Number((e.currentTarget as HTMLInputElement).value))}
        />
        <button
          type="button"
          class="ghost small step"
          aria-label={t('settings.voice.rate.faster')}
          disabled={voice.rate >= VOICE_RATE_MAX}
          onclick={() => stepRate(VOICE_RATE_STEP)}
        >+</button>
        <span class="figure rate-val">{formatSpeechRate(voice.rate)}</span>
      </div>
    </div>

    {#if voice.speaking}
      <div class="setting">
        <div class="what">
          <span class="label">{t('settings.voice.speaking')}</span>
        </div>
        <button type="button" onclick={() => voice.stopSpeaking()}>
          <Icon name="stop" size={14} />{t('settings.voice.stop')}
        </button>
      </div>
    {/if}
  {/if}
</section>

<style>
  h2 {
    overflow-wrap: break-word;
    min-width: 0;
  }
  select {
    max-width: 18rem;
  }
  .rate-ctl {
    display: flex;
    align-items: center;
    gap: var(--s2);
  }
  .rate-ctl input[type='range'] {
    width: 10rem;
    accent-color: var(--accent);
    cursor: pointer;
  }
  .rate-ctl .step {
    min-width: 2rem;
    padding: 0 var(--s2);
    font-weight: 600;
  }
  .rate-val {
    min-width: 3rem;
    text-align: right;
    font-weight: 600;
  }
</style>
