<script lang="ts">
  // About & Help: app purpose, companion links/credits, verified BigMoe engine specs,
  // and collapsible help guides matching the exact controls in this repository.
  import Icon from '../components/Icon.svelte';
  import { copier } from '../lib/clipboard';
  import { t } from '../lib/text';
  import UpdateCheck from '../components/settings/UpdateCheck.svelte';
  import { DESKTOP_RELEASE } from '../lib/updateCheck';
  import { desktopState } from '../stores/desktop.svelte';
  import { server } from '../stores/server.svelte';

  const ENGINE_VERSION = '0.59.0';
  let engineVersion = $derived(server.info?.version || ENGINE_VERSION);

  const LINKS = [
    {
      nameKey: 'about.links.remote.name',
      descKey: 'about.links.remote.desc',
      url: 'https://github.com/11sm11/Vocal-MOE-Remote',
    },
    {
      nameKey: 'about.links.neuvoiceWindows.name',
      descKey: 'about.links.neuvoiceWindows.desc',
      url: 'https://github.com/11sm11/NeuVoice-Windows',
    },
    {
      nameKey: 'about.links.neuvoiceAndroid.name',
      descKey: 'about.links.neuvoiceAndroid.desc',
      url: 'https://github.com/11sm11/NeuVoice-Android',
    },
    {
      nameKey: 'about.links.repo.name',
      descKey: 'about.links.repo.desc',
      url: 'https://github.com/11sm11/Vocal-MOE',
    },
    {
      nameKey: 'about.links.sherpa.name',
      descKey: 'about.links.sherpa.desc',
      url: 'https://github.com/k2-fsa/sherpa-onnx',
    },
    {
      nameKey: 'about.links.sherpaTts.name',
      descKey: 'about.links.sherpaTts.desc',
      url: 'https://github.com/woheller69/ttsEngine',
    },
    {
      nameKey: 'about.links.whisper.name',
      descKey: 'about.links.whisper.desc',
      url: 'https://github.com/woheller69/whisperIME',
    },
    {
      nameKey: 'about.links.voxnexus.name',
      descKey: 'about.links.voxnexus.desc',
      url: 'https://huggingface.co/voxnexusai/VoxNexus-ASR-en-24M-v1',
    },
    {
      nameKey: 'about.links.atdNano.name',
      descKey: 'about.links.atdNano.desc',
      url: 'https://huggingface.co/anandh8x/ATD-Nano',
    },
  ] as const;

  const SPECS = [
    { labelKey: 'about.specs.format.label', valueKey: 'about.specs.format.value' },
    { labelKey: 'about.specs.backends.label', valueKey: 'about.specs.backends.value' },
    { labelKey: 'about.specs.api.label', valueKey: 'about.specs.api.value' },
    { labelKey: 'about.specs.auth.label', valueKey: 'about.specs.auth.value' },
    { labelKey: 'about.specs.rag.label', valueKey: 'about.specs.rag.value' },
    { labelKey: 'about.specs.tools.label', valueKey: 'about.specs.tools.value' },
  ] as const;

  const TOOL_FIELDS = [
    'about.help.tools.field.name',
    'about.help.tools.field.description',
    'about.help.tools.field.parameters',
    'about.help.tools.field.hosts',
    'about.help.tools.field.code',
    'about.help.tools.field.meta',
  ] as const;

  const CUSTOM_TOOL_EXAMPLE = JSON.stringify(
    {
      name: 'example_lookup',
      description: 'Fetch a JSON record by id from api.example.com and return its summary.',
      parameters: {
        type: 'object',
        properties: {
          id: {
            type: 'string',
            description: 'Record identifier to look up',
          },
        },
        required: ['id'],
      },
      hosts: ['api.example.com'],
      code:
        "function run(args) {\n" +
        "  var id = String(args.id || '').trim();\n" +
        "  if (!id) return 'Error: id is required';\n" +
        "  var res = http.get('https://api.example.com/v1/items/' + encodeURIComponent(id));\n" +
        "  if (!res.ok) return 'Error: HTTP ' + res.status;\n" +
        "  return JSON.parse(res.body);\n" +
        "}\n",
      version: 1,
      enabled: true,
    },
    null,
    2,
  );

  let copyState = $state<'idle' | 'ok' | 'failed'>('idle');
  const copy = copier((_key, state) => {
    copyState = state;
  });
</script>

<div class="page-col about">
  <div class="page-head">
    <h1>{t('nav.about')}</h1>
    <p>{t('about.lead')}</p>
  </div>

  <section class="card section" aria-label={t('nav.about')}>
    <div class="meta-row top">
      <span class="badge figure">{t('about.purpose.engineVersion', { version: engineVersion })}</span>
      <span class="badge figure">
        {#if desktopState.info}
          {t('about.purpose.appVersion', { version: DESKTOP_RELEASE, target: desktopState.info.target })}
        {:else}
          {t('about.purpose.appVersionOnly', { version: DESKTOP_RELEASE })}
        {/if}
      </span>
    </div>
    <UpdateCheck />
  </section>

  <section class="card section" aria-labelledby="about-purpose">
    <h2 id="about-purpose">{t('about.purpose.title')}</h2>
    <p>{t('about.purpose.body')}</p>
    <p class="muted small">{t('about.purpose.license')}</p>
  </section>

  <section class="section" aria-labelledby="about-links">
    <h2 id="about-links">{t('about.links.title')}</h2>
    <ul class="sheet links">
      {#each LINKS as link (link.url)}
        <li class="link-row">
          <div class="link-copy">
            <a class="link-title" href={link.url} target="_blank" rel="noopener noreferrer">
              <span>{t(link.nameKey)}</span>
              <Icon name="external" size={14} />
            </a>
            <p class="muted small">{t(link.descKey)}</p>
          </div>
          <a class="small muted link-url mono" href={link.url} target="_blank" rel="noopener noreferrer">{link.url}</a>
        </li>
      {/each}
    </ul>
    <p class="muted small note">{t('about.links.desktopVoiceNote')}</p>
  </section>

  <section class="section" aria-labelledby="about-specs">
    <h2 id="about-specs">{t('about.specs.title')}</h2>
    <p class="muted small">{t('about.specs.lead')}</p>
    <dl class="sheet specs">
      {#each SPECS as spec (spec.labelKey)}
        <div class="spec-row">
          <dt>{t(spec.labelKey)}</dt>
          <dd>{t(spec.valueKey)}</dd>
        </div>
      {/each}
    </dl>
  </section>

  <section class="section" aria-labelledby="about-help">
    <h2 id="about-help">{t('about.help.title')}</h2>
    <p class="muted small">{t('about.help.lead')}</p>

    <div class="sheet help-list">
      <details class="help-item" open>
        <summary>{t('about.help.setup.summary')}</summary>
        <div class="help-body">
          <p>{t('about.help.setup.model')}</p>
          <p>{t('about.help.setup.network')}</p>
          <p>{t('about.help.setup.password')}</p>
          <p>{t('about.help.setup.connect')}</p>
        </div>
      </details>

      <details class="help-item">
        <summary>{t('about.help.general.summary')}</summary>
        <div class="help-body">
          <p>{t('about.help.general.chats')}</p>
          <p>{t('about.help.general.profiles')}</p>
          <p>{t('about.help.general.voice')}</p>
          <p>{t('about.help.general.system')}</p>
          <p>{t('about.help.general.workspaces')}</p>
        </div>
      </details>

      <details class="help-item">
        <summary>{t('about.help.skillsTasks.summary')}</summary>
        <div class="help-body">
          <h3>{t('about.help.skillsTasks.skillsTitle')}</h3>
          <p>{t('about.help.skillsTasks.skillsBody')}</p>
          <h3>{t('about.help.skillsTasks.tasksTitle')}</h3>
          <p>{t('about.help.skillsTasks.tasksBody')}</p>
        </div>
      </details>

      <details class="help-item">
        <summary>{t('about.help.tools.summary')}</summary>
        <div class="help-body">
          <p>{t('about.help.tools.intro')}</p>

          <h3>{t('about.help.tools.fieldsTitle')}</h3>
          <ul class="bullet-list">
            {#each TOOL_FIELDS as key (key)}
              <li>{t(key)}</li>
            {/each}
          </ul>

          <div class="example-head">
            <h3>{t('about.help.tools.exampleTitle')}</h3>
            <button type="button" class="small" onclick={() => copy(CUSTOM_TOOL_EXAMPLE, 'tool-json')}>
              <Icon name={copyState === 'ok' ? 'check' : 'copy'} size={14} />
              {copyState === 'ok' ? t('action.copied') : t('action.copy')}
            </button>
          </div>
          {#if copyState === 'failed'}
            <p class="err-text small" role="status">{t('action.copyFailed')}</p>
          {/if}
          <pre class="code-box"><code>{CUSTOM_TOOL_EXAMPLE}</code></pre>

          <h3>{t('about.help.tools.importTitle')}</h3>
          <p>{t('about.help.tools.importBody')}</p>

          <h3>{t('about.help.tools.callTitle')}</h3>
          <p>{t('about.help.tools.callBody')}</p>
        </div>
      </details>
    </div>
  </section>
</div>

<style>
  .about .section {
    margin-bottom: var(--s6);
  }
  .meta-row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s2);
    margin: var(--s3) 0 var(--s2);
  }
  .meta-row.top {
    margin: 0;
  }
  .sheet {
    margin: var(--s2) 0 0;
    padding: 0;
    background: var(--surface);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    list-style: none;
  }
  .link-row {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    padding: var(--s3) var(--s4);
  }
  .link-row + .link-row {
    border-top: var(--edge) solid var(--line);
  }
  .link-copy p {
    margin: var(--s1) 0 0;
  }
  .link-title {
    display: inline-flex;
    align-items: center;
    gap: var(--s1);
    font-weight: 600;
  }
  .link-url {
    overflow-wrap: anywhere;
    text-decoration: none;
  }
  .link-url:hover {
    text-decoration: underline;
  }
  .note {
    margin-top: var(--s2);
  }
  .spec-row {
    display: grid;
    grid-template-columns: minmax(9rem, 13rem) minmax(0, 1fr);
    gap: var(--s1) var(--s4);
    padding: var(--s3) var(--s4);
  }
  .spec-row + .spec-row {
    border-top: var(--edge) solid var(--line);
  }
  .spec-row dt {
    font-weight: 600;
    font-size: var(--fs-md);
  }
  .spec-row dd {
    margin: 0;
    color: var(--muted);
    font-size: var(--fs-md);
  }
  .help-item + .help-item {
    border-top: var(--edge) solid var(--line);
  }
  .help-item > summary {
    padding: var(--s3) var(--s4);
    font-weight: 600;
    font-size: var(--fs-base);
    justify-content: space-between;
  }
  .help-item > summary:hover {
    background: var(--hover);
  }
  .help-body {
    padding: 0 var(--s4) var(--s4);
    display: flex;
    flex-direction: column;
    gap: var(--s2);
  }
  .help-body p {
    margin: 0;
    font-size: var(--fs-md);
  }
  .help-body h3 {
    margin: var(--s2) 0 0;
    font-size: var(--fs-md);
  }
  .bullet-list {
    margin: 0;
    padding-left: var(--s5);
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    font-size: var(--fs-md);
  }
  .example-head {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    margin-top: var(--s2);
  }
  .example-head h3 {
    margin: 0;
  }
  .code-box {
    margin: 0;
    max-width: 100%;
    overflow-x: auto;
    font-size: var(--fs-sm);
  }
  .mono {
    font-family: var(--mono);
  }
  @media (max-width: 640px) {
    .spec-row {
      grid-template-columns: minmax(0, 1fr);
    }
    .help-item > summary,
    .help-body,
    .spec-row,
    .link-row {
      padding-left: var(--s3);
      padding-right: var(--s3);
    }
  }
</style>
