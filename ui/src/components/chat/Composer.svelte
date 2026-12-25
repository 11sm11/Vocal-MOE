<script lang="ts">
  // Where a message is written (docs/screens.md, "Conversation"): the text, and the chips that say
  // where the agent works (a folder), what it may do there (a mode), and which model answers (the
  // local one or a saved provider). What changes one message rather than the conversation (reason
  // first, attach an image, pick from options) sits behind one "+" menu, so the bar stays three
  // choices and Send. Enter sends, Shift+Enter starts a new line. The composer names one engine
  // parameter, `think`, which the chat itself needs (docs/screens.md).
  import { modelTitle } from '../../lib/modelName';
  import Icon from '../Icon.svelte';
  import Menu, { type MenuItem } from '../Menu.svelte';
  import AgentChip from './AgentChip.svelte';
  import ImageAttachments from './ImageAttachments.svelte';
  import FileAttachments from './FileAttachments.svelte';
  import { formatAttachedDocumentsPrompt, type AttachedDocument } from '../../lib/documentFiles';
  import { createDictationController, type DictationController } from '../../lib/voice';
  import { voice } from '../../stores/voice.svelte';
  import WorkspaceChip from './WorkspaceChip.svelte';
  import WorkspacePath from './WorkspacePath.svelte';
  import { BUILTIN_AGENT, MODES, type Mode } from '../../lib/agent';
  import { autosize } from '../../lib/actions/autosize';
  import { agent } from '../../stores/agent.svelte';
  import { rag } from '../../stores/rag.svelte';
  import { server } from '../../stores/server.svelte';
  import { t } from '../../lib/text';
  import { href } from '../../lib/route';
  import { TOUCH_OR_NARROW } from '../../lib/media';
  import { decisions } from '../../stores/decisions.svelte';
  import { editPrompt, imageGenAvailable, imaginePrompt, type ImageReference } from '../../lib/imageGen';
  import { imageChat } from '../../stores/imageChat.svelte';

  let text = $state('');
  let options = $state('');
  // Images attached to the next message, as data URLs: shown as thumbnails until sent.
  let images = $state<string[]>([]);
  let attachments: ImageAttachments | undefined = $state();
  let docs = $state<AttachedDocument[]>([]);
  let fileAttachments: FileAttachments | undefined = $state();
  let dictation: DictationController | null = null;
  let listening = $state(false);
  let dictationBase = '';
  let choose = $state(false);
  let think = $state<boolean | null>(null);
  let area: HTMLTextAreaElement | undefined = $state();
  let pathOpen = $state(false);
  let docPickerOpen = $state(false);
  let docPickerWrap: HTMLDivElement | undefined = $state();

  $effect(() => {
    void rag.init();
  });

  $effect(() => {
    if (!docPickerOpen) return;
    const onPointer = (e: PointerEvent) => {
      if (docPickerWrap && !docPickerWrap.contains(e.target as Node)) docPickerOpen = false;
    };
    const onEsc = (e: KeyboardEvent) => {
      if (e.key === 'Escape') docPickerOpen = false;
    };
    window.addEventListener('pointerdown', onPointer);
    window.addEventListener('keydown', onEsc);
    return () => {
      window.removeEventListener('pointerdown', onPointer);
      window.removeEventListener('keydown', onEsc);
    };
  });

  // Who does the work (GET /api/agent; AgentChip): the built-in agent, or another that needs a folder.
  let chosen = $derived(agent.caps.agents.find((a) => a.id === agent.agentId) ?? null);
  let external = $derived(agent.agentId !== BUILTIN_AGENT);
  let agentLabel = $derived(chosen ? (chosen.id === BUILTIN_AGENT ? t('agent.builtin') : chosen.name) : t('agent.builtin'));
  let needsFolder = $derived(external && !agent.workspace);

  let local = $derived(agent.route === 'local');
  let model = $derived(server.info?.model ?? null);
  let canThink = $derived(local && !!model && model.think_ctl !== 'none');
  // The model reads images: a projector is loaded beside it (GET /api/info, model.vision). A saved
  // provider is asked as text only here.
  let canImage = $derived(local && !!model && !!model.vision && !choose);
  let thinkDefault = $derived(server.config?.values?.think === false ? false : true);
  let thinking = $derived(think ?? thinkDefault);
  let localReady = $derived(server.ready);
  // Why not, in one line under the button's title: the same three reasons the phone apps give.
  let imageWhyNot = $derived(
    !model || !localReady ? t('composer.image.noModel') : !model.vision ? t('composer.image.noVision') : choose ? t('composer.image.choose') : '',
  );
  let blocked = $derived(!external && local && !localReady);
  // The extras of one message, as switches and an action in the "+" menu.
  let extras = $derived<MenuItem[]>([
    ...(canThink ? [{ value: 'think', label: t('composer.think'), description: t('composer.think.hint'), on: thinking }] : []),
    ...(local
      ? [{ value: 'image', label: t('composer.image.add'), description: canImage ? t('composer.image.hint') : imageWhyNot, disabled: !canImage }]
      : []),
    ...(!choose
      ? [
          { value: 'file', label: t('composer.file.add'), description: t('composer.file.hint') },
          {
            value: 'docs',
            label: t('composer.docs.include'),
            description: rag.hasDocuments ? `${t('composer.docs.hint')} (${rag.selectionSummary})` : t('composer.docs.noneIndexed'),
            on: rag.includeDocuments,
            disabled: !rag.hasDocuments,
          },
        ]
      : []),
    ...(local && localReady ? [{ value: 'choose', label: t('choose.toggle'), description: t('choose.hint'), on: choose }] : []),
  ]);
  function extra(v: string): void {
    if (v === 'think') think = !thinking;
    else if (v === 'image') attachments?.pick();
    else if (v === 'file') fileAttachments?.pick();
    else if (v === 'docs') {
      rag.toggleIncludeDocuments();
      if (!rag.includeDocuments) docPickerOpen = false;
    } else if (v === 'choose') choose = !choose;
  }
  // A finger has no Enter key to learn about: the placeholder says so only where there is a keyboard.
  let coarse = $state(false);
  $effect(() => {
    const q = matchMedia(TOUCH_OR_NARROW);
    coarse = q.matches;
    const on = () => (coarse = q.matches);
    q.addEventListener('change', on);
    return () => q.removeEventListener('change', on);
  });
  let canSend = $derived(
    !blocked &&
      !needsFolder &&
      !agent.sending &&
      !agent.running &&
      (text.trim() !== '' || ((images.length > 0 || docs.length > 0) && !choose)) &&
      (!choose || options.trim() !== ''),
  );

  function onPaste(e: ClipboardEvent) {
    if (!canImage || !e.clipboardData) return;
    const files = Array.from(e.clipboardData.items)
      .filter((i) => i.kind === 'file' && i.type.startsWith('image/'))
      .map((i) => i.getAsFile())
      .filter((f): f is File => !!f);
    if (files.length) {
      e.preventDefault();
      attachments?.add(files);
    }
  }

  let modeItems = $derived<MenuItem[]>(
    MODES.map((m) => ({ value: m, label: t(`mode.${m}`), description: t(`mode.${m}.desc`), tone: m === 'full' ? ('warn' as const) : ('' as const) })),
  );
  let routeItems = $derived<MenuItem[]>([
    { value: 'local', label: model ? modelTitle(model.name) : t('route.local'), description: model ? t('route.local.desc') : t('route.local.none') },
    ...agent.providers.flatMap((p) => p.models.map((m) => ({ value: `${p.id}/${m}`, label: m, description: t('route.provider.desc', { name: p.name }) }))),
  ]);
  // The chip says the model's name without the file's extension: the part a person tells models by.
  let routeLabel = $derived((routeItems.find((r) => r.value === agent.route)?.label ?? agent.route).replace(/\.gguf$/i, ''));

  async function send() {
    if (!canSend) return;
    const msg = text;
    // /imagine <description>: drawn on this computer, without asking the model.
    const imagine = imageGenAvailable() ? imaginePrompt(msg) : null;
    if (imagine !== null && !choose) {
      text = '';
      if (!(await imageChat.imagine(imagine))) text = msg;
      area?.focus();
      return;
    }
    // /edit <instructions>: edits the attached image, or else the latest image made in this chat.
    const edit = imageGenAvailable() ? editPrompt(msg) : null;
    if (edit !== null && !choose) {
      if (!edit) {
        imageChat.fail(t('imagegen.edit.noPrompt'));
        area?.focus();
        return;
      }
      let reference: ImageReference | undefined;
      if (images.length) reference = { referenceImage: images[0] };
      else {
        const file = await imageChat.latest(agent.currentId);
        if (file) reference = { referenceFile: file };
      }
      if (!reference) {
        imageChat.fail(t('imagegen.edit.noImage'));
        area?.focus();
        return;
      }
      const attached = [...images];
      text = '';
      images = [];
      if (!(await imageChat.imagine(edit, reference))) {
        text = msg;
        images = attached;
      }
      area?.focus();
      return;
    }
    if (choose) {
      text = '';
      await decisions.decide(msg.trim(), options);
      return;
    }
    if (listening) stopDictation();
    text = '';
    const attachedImages = [...images];
    const attachedDocs = [...docs];
    images = [];
    docs = [];
    const pdfImages = attachedDocs.flatMap((d) => (d.kind === 'images' ? d.images : []));
    const allImages = [...attachedImages, ...pdfImages];
    const finalMsg = formatAttachedDocumentsPrompt(attachedDocs, msg);
    const ok = await agent.send(finalMsg, canThink ? thinking : undefined, allImages.length ? allImages : undefined);
    if (!ok) {
      text = msg;
      images = attachedImages;
      docs = attachedDocs;
    }
    area?.focus();
  }

  function stopDictation() {
    dictation?.stop();
    dictation = null;
    listening = false;
    voice.listening = false;
  }

  function toggleDictation() {
    if (!voice.sttAvailable) return;
    if (listening) {
      stopDictation();
      return;
    }
    dictationBase = text.trim() ? text.trimEnd() + ' ' : '';
    dictation = createDictationController({
      onTranscript(finalText, interimText) {
        if (finalText) dictationBase = (dictationBase + finalText).trimStart();
        const combined = (dictationBase + (interimText ? (dictationBase && !dictationBase.endsWith(' ') ? ' ' : '') + interimText : '')).trimStart();
        text = combined;
      },
      onError() {
        stopDictation();
      },
      onEnd() {
        listening = false;
        voice.listening = false;
        dictation = null;
      },
    });
    if (dictation.start()) {
      listening = true;
      voice.listening = true;
    }
  }

  $effect(() => () => stopDictation());

  function onKey(e: KeyboardEvent) {
    if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
      e.preventDefault();
      send();
    }
  }
</script>

<form
  class="composer"
  onsubmit={(e) => {
    e.preventDefault();
    send();
  }}
>
  {#if agent.mode === 'full' && agent.workspace}
    <p class="full-warning"><Icon name="alert" size={15} />{t('mode.full.warning')}</p>
  {/if}
  <div class="box" class:disabled={blocked}>
    <label class="visually-hidden" for="composer-text">{choose ? t('choose.question') : t('composer.label')}</label>
    <textarea
      id="composer-text"
      rows="1"
      bind:this={area}
      use:autosize={text}
      placeholder={blocked
        ? t('composer.placeholder.noModel')
        : choose
          ? t('choose.question.placeholder')
          : t('composer.placeholder')}
      title={coarse || blocked || choose ? undefined : t('composer.keys')}
      bind:value={text}
      onkeydown={onKey}
      onpaste={onPaste}
    ></textarea>
    <ImageAttachments bind:this={attachments} bind:images limits={agent.caps.image_limits} />
    <FileAttachments bind:this={fileAttachments} bind:docs canVision={canImage} />
    {#if choose}
      <label class="visually-hidden" for="composer-options">{t('choose.options')}</label>
      <textarea id="composer-options" class="options" rows="3" placeholder={t('choose.options.placeholder')} bind:value={options}></textarea>
    {/if}
    <div class="bar">
      <AgentChip label={agentLabel} />
      {#if agent.caps.tools}
      <WorkspaceChip ontype={() => (pathOpen = true)} />
      <Menu items={modeItems} value={agent.mode} label={t('mode.label')} onselect={(v) => agent.setMode(v as Mode)}>
        {#snippet trigger()}
          <Icon name={agent.mode === 'full' ? 'alert' : agent.mode === 'read_only' ? 'eye' : 'shield'} size={15} /><span class="chip-text squeeze">{t(`mode.${agent.mode}`)}</span>
        {/snippet}
      </Menu>
      {/if}
      {#if !external}
        <span class="route"><Menu items={routeItems} value={agent.route} label={t('route.label')} onselect={(v) => agent.setRoute(v)}>
          {#snippet trigger()}
            <Icon name="chip" size={15} /><span class="chip-text">{routeLabel}</span>
          {/snippet}
        </Menu></span>
      {/if}
      {#if extras.length}
        <!-- Image is listed whenever the local model is the route, disabled with the reason while it
             reads no images: the feature is found before it can be used, as on the phones. -->
        <!-- On a phone the "+" goes first, at the left end of the bar, so its menu opens rightward
             from the left edge and stays on the screen. -->
        <span class="more"><Menu items={extras} label={t('composer.more')} onselect={extra} switches chevron={false}>
          {#snippet trigger()}
            <Icon name="plus" size={16} /><span class="visually-hidden">{t('composer.more')}</span>
          {/snippet}
        </Menu></span>
        {#if choose}<span class="state">{t('choose.on')}</span>{/if}
        {#if rag.composerBadge}
          <div class="docs-pill-wrap" bind:this={docPickerWrap}>
            <button
              type="button"
              class="docs-pill"
              aria-expanded={docPickerOpen}
              aria-label={t('composer.docs.pickerLabel')}
              onclick={() => (docPickerOpen = !docPickerOpen)}
            >
              <Icon name="file" size={13} />
              <span>{rag.composerBadge}</span>
              <Icon name="chevronDown" size={12} />
            </button>
            {#if docPickerOpen}
              <div class="docs-popover" role="dialog" aria-label={t('composer.docs.pickerLabel')}>
                <div class="docs-popover-head">
                  <div class="docs-popover-actions">
                    <button type="button" class="ghost small" onclick={() => rag.selectAllDocuments()}>
                      {t('settings.documents.selectAll')}
                    </button>
                    <button type="button" class="ghost small" onclick={() => rag.selectNoDocuments()}>
                      {t('settings.documents.selectNone')}
                    </button>
                  </div>
                  <button
                    type="button"
                    class="ghost small"
                    onclick={() => {
                      rag.setIncludeDocuments(false);
                      docPickerOpen = false;
                    }}
                  >
                    {t('composer.docs.turnOff')}
                  </button>
                </div>
                <ul class="docs-popover-list">
                  {#each rag.documents as d (d.id)}
                    <li>
                      <label class="docs-popover-item">
                        <input
                          type="checkbox"
                          checked={rag.selectedDocIds.has(d.id)}
                          onchange={() => rag.toggleDocument(d.id)}
                        />
                        <span class="docs-popover-name" title={d.fileName}>{d.fileName}</span>
                      </label>
                    </li>
                  {/each}
                </ul>
              </div>
            {/if}
          </div>
        {/if}
        <!-- Said only when this message departs from the setting: a default is not news. -->
        {#if canThink && think !== null && think !== thinkDefault}<span class="state">{thinking ? t('composer.think') : t('composer.think.off')}</span>{/if}
      {/if}
      <span class="spacer"></span>
      <button
        type="button"
        class="ghost icon mic"
        class:listening
        disabled={!voice.sttAvailable || blocked}
        aria-pressed={listening}
        aria-label={listening ? t('composer.voice.stop') : voice.sttAvailable ? t('composer.voice.start') : t('composer.voice.unavailable')}
        title={listening ? t('composer.voice.stop') : voice.sttAvailable ? t('composer.voice.start') : t('composer.voice.unavailable')}
        onclick={toggleDictation}
      >
        <Icon name="mic" size={16} />
      </button>
      {#if agent.running}
        <button type="button" class="stop" onclick={() => agent.stop()} title={t('composer.stop')}><Icon name="stop" size={16} /><span class="stop-text">{t('composer.stop')}</span></button>
      {:else}
        <button type="submit" class="primary send icon" disabled={!canSend} aria-label={choose ? t('choose.send') : t('composer.send')} title={choose ? t('choose.send') : t('composer.send.hint')}>
          <Icon name="send" size={18} />
        </button>
      {/if}
    </div>
  </div>
  {#if blocked}
    {#if server.info?.state === 'loading' || server.info?.state === 'planning'}
      <p class="hint muted small">{t('composer.loading')}</p>
    {:else}
      <p class="hint muted small">{t('composer.noModel')} <a href={href('models')}>{t('nav.models')}</a></p>
    {/if}
  {/if}
  {#if needsFolder}
    <p class="hint muted small">{t('agent.needsFolder', { name: agentLabel })}</p>
  {/if}
</form>

<WorkspacePath bind:open={pathOpen} />

<style>
  /* A per-message extra that is on: said in words beside the "+", so it is not forgotten. */
  .state {
    font-size: var(--fs-sm);
    color: var(--accent-ink);
    font-weight: 550;
  }
  .docs-pill-wrap {
    position: relative;
    display: inline-flex;
    align-items: center;
  }
  .docs-pill {
    display: inline-flex;
    align-items: center;
    gap: 0.35rem;
    padding: 0.25rem 0.6rem;
    min-height: 1.85rem;
    font-size: var(--fs-sm);
    font-weight: 550;
    color: var(--accent-ink);
    background: var(--accent-soft, rgba(59, 130, 246, 0.12));
    border: var(--edge) solid var(--accent-ink);
    border-radius: 999px;
  }
  .docs-popover {
    position: absolute;
    left: 0;
    bottom: calc(100% + 0.4rem);
    z-index: 40;
    width: min(20rem, 85vw);
    background: var(--surface);
    border: var(--edge) solid var(--line-strong);
    border-radius: var(--radius-sm);
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.18);
    padding: var(--s2);
    display: flex;
    flex-direction: column;
    gap: var(--s2);
  }
  .docs-popover-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--s1);
    border-bottom: var(--edge) solid var(--line);
    padding-bottom: var(--s1);
  }
  .docs-popover-actions {
    display: flex;
    gap: var(--s1);
  }
  .docs-popover-list {
    list-style: none;
    margin: 0;
    padding: 0;
    max-height: 14rem;
    overflow-y: auto;
    display: flex;
    flex-direction: column;
    gap: 0.25rem;
  }
  .docs-popover-item {
    display: flex;
    align-items: center;
    gap: var(--s2);
    padding: 0.25rem 0.35rem;
    border-radius: var(--radius-sm);
    cursor: pointer;
    font-size: var(--fs-sm);
  }
  .docs-popover-item:hover {
    background: var(--surface-hover, rgba(0, 0, 0, 0.04));
  }
  .docs-popover-name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .composer {
    display: flex;
    flex-direction: column;
    gap: var(--s1);
  }
  /* The composer: a white sheet, a fine ink edge, its corners the app's large radius. */
  .box {
    border: var(--edge) solid var(--line-strong);
    border-radius: calc(var(--radius) + 4px);
    background: var(--surface);
    padding: var(--s2) var(--s2) var(--s2) var(--s2);
    display: flex;
    flex-direction: column;
    gap: var(--s2);
  }
  .box:focus-within {
    border-color: var(--focus);
  }
  textarea {
    border: none;
    background: transparent;
    resize: none;
    width: 100%;
    min-height: 2.5rem;
    padding: var(--s1) var(--s2);
    outline: none;
  }
  /* The box's ring shows focus (.box:focus-within); the field's own edge is the line under what is
     written, in the field-edge ink, so it reads as a field at rest too. */
  textarea {
    border-bottom: var(--edge) solid var(--line-strong);
    border-radius: 0;
  }
  textarea:focus-visible {
    outline: none;
    border-bottom-color: var(--focus);
  }
  .options {
    border-top: var(--edge) solid var(--line);
    border-radius: 0;
  }
  .bar {
    display: flex;
    align-items: center;
    gap: var(--s1);
    flex-wrap: wrap;
  }
  /* Send is the bar's ink key: filled when there is something to send, outlined in ink when there
     is not, never a faded grey. */
  .send {
    width: 2.5rem;
    min-height: 2.5rem;
    padding: 0;
  }
  .mic {
    width: 2.25rem;
    min-height: 2.25rem;
    padding: 0;
  }
  .mic.listening {
    color: var(--danger);
    border-color: var(--danger);
  }
  .send:disabled {
    opacity: 1;
    background: transparent;
    color: var(--text);
    border-color: var(--text);
  }
  @media (pointer: coarse), (max-width: 640px) {
    .send,
    .stop {
      min-height: 44px;
      min-width: 44px;
    }
  }
  /* A phone's width: one row, the model's chip taking what the icons leave, Send always last. */
  .more {
    display: inline-flex;
  }
  @media (max-width: 640px) {
    .bar {
      flex-wrap: nowrap;
    }
    .more {
      order: -1;
    }
    .more :global(.pop) {
      min-width: min(16rem, calc(100vw - 2rem));
      max-width: calc(100vw - 2rem);
    }
    .route {
      flex: 1 1 auto;
      min-width: 0;
      display: flex;
    }
    .route :global(.menu-root),
    .route :global(.chip) {
      min-width: 0;
      max-width: 100%;
    }
    /* The model's chip grows instead of the gap; without it (another agent) the gap pushes Send. */
    .route ~ .spacer {
      flex: 0 0 0;
    }
    .state {
      display: none;
    }
    /* Stop keeps its place, last and 44 px, as an icon; its word stays for a screen reader. */
    .stop {
      padding: 0;
      flex: none;
    }
    .stop-text {
      position: absolute;
      width: 1px;
      height: 1px;
      overflow: hidden;
      clip: rect(0 0 0 0);
      white-space: nowrap;
    }
  }
  .stop {
    border-radius: var(--pill);
  }
  .full-warning {
    display: flex;
    align-items: center;
    gap: var(--s2);
    margin: 0;
    padding: var(--s1) var(--s3);
    font-size: var(--fs-sm);
    color: var(--warn);
    background: var(--warn-tint);
    border-radius: var(--radius);
  }
  .hint {
    margin: 0;
    padding: 0 var(--s2);
  }
</style>
