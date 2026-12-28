<script lang="ts">
  // Settings -> Documents: host-shared RAG embedding model import (model.onnx + vocab.txt),
  // PDF / plain-text document indexing & removal, and a collapsible dropdown checklist with
  // Select all / Select none and per-document checkboxes.
  import Icon from '../Icon.svelte';
  import { rag } from '../../stores/rag.svelte';
  import { t, tp } from '../../lib/text';

  let modelInput: HTMLInputElement | undefined = $state();
  let vocabInput: HTMLInputElement | undefined = $state();
  let docInput: HTMLInputElement | undefined = $state();
  let feedback = $state('');
  let feedbackIsError = $state(false);
  let dropdownOpen = $state(false);

  $effect(() => {
    void rag.init();
  });

  async function onModelPick(files: FileList | null): Promise<void> {
    const file = files?.[0];
    if (!file) return;
    feedback = '';
    feedbackIsError = false;
    const ok = await rag.importModelFile(file);
    if (ok) feedback = t('settings.documents.modelImported', { name: file.name });
    if (modelInput) modelInput.value = '';
  }

  async function onVocabPick(files: FileList | null): Promise<void> {
    const file = files?.[0];
    if (!file) return;
    feedback = '';
    feedbackIsError = false;
    const ok = await rag.importVocabFile(file);
    if (ok) feedback = t('settings.documents.vocabImported', { name: file.name });
    if (vocabInput) vocabInput.value = '';
  }

  async function onDocPick(files: FileList | null): Promise<void> {
    if (!files || files.length === 0) return;
    feedback = '';
    feedbackIsError = false;
    for (const file of Array.from(files)) {
      const res = await rag.ingestDocument(file);
      if (res.ok) {
        feedback = t('settings.documents.indexed', { name: file.name });
        feedbackIsError = false;
      } else {
        feedbackIsError = true;
        if (res.errorCode === 'unsupported_doc') feedback = t('composer.file.noDoc');
        else if (res.errorCode === 'unsupported_type') feedback = t('composer.file.unsupported');
        else if (res.errorCode === 'model_not_ready') feedback = t('settings.documents.needModel');
        else if (res.errorCode === 'empty') feedback = t('composer.file.empty');
        else feedback = t('settings.documents.indexFailed');
      }
    }
    if (docInput) docInput.value = '';
  }
</script>

<section class="section" aria-labelledby="documents-title">
  <h2 id="documents-title">{t('settings.documents')}</h2>
  <p class="muted small lead">
    {t('settings.documents.help')}
    {#if rag.serverSynced}
      <span class="sync-note"> · {t('settings.documents.synced')}</span>
    {/if}
  </p>

  <input
    bind:this={modelInput}
    type="file"
    class="visually-hidden"
    accept=".onnx,application/octet-stream"
    onchange={(e) => void onModelPick((e.currentTarget as HTMLInputElement).files)}
  />
  <input
    bind:this={vocabInput}
    type="file"
    class="visually-hidden"
    accept=".txt,text/plain"
    onchange={(e) => void onVocabPick((e.currentTarget as HTMLInputElement).files)}
  />
  <input
    bind:this={docInput}
    type="file"
    class="visually-hidden"
    accept=".pdf,.txt,.md,.markdown,.json,.csv,.log,.xml,.yaml,.yml,.html,.css,.js,.ts,.py,.kt,.java,.c,.cpp,.h,.rs,.go,.sh,.sql,text/*,application/pdf"
    multiple
    onchange={(e) => void onDocPick((e.currentTarget as HTMLInputElement).files)}
  />

  <div class="setting">
    <div class="what">
      <span class="label">{t('settings.documents.modelStatus')}</span>
      <span class="muted small">
        {#if rag.loadingModel}
          {t('settings.documents.loadingModel')}
        {:else if rag.modelReady}
          {t('settings.documents.ready')}
        {:else if !rag.modelFileName && !rag.vocabFileName}
          {t('settings.documents.missingBoth')}
        {:else if !rag.modelFileName}
          {t('settings.documents.missingModel')}
        {:else}
          {t('settings.documents.missingVocab')}
        {/if}
      </span>
    </div>
    <div class="actions">
      <button type="button" disabled={rag.loadingModel} onclick={() => modelInput?.click()}>
        <Icon name="upload" size={14} />{t('settings.documents.importModel')}
      </button>
      <button type="button" disabled={rag.loadingModel} onclick={() => vocabInput?.click()}>
        <Icon name="upload" size={14} />{t('settings.documents.importVocab')}
      </button>
    </div>
  </div>

  <div class="setting">
    <div class="what">
      <span class="label">{t('settings.documents.library')}</span>
      <span class="muted small">
        {#if rag.indexing}
          {t('settings.documents.indexing')}
        {:else}
          {tp('settings.documents.count', rag.documents.length)}
        {/if}
      </span>
    </div>
    <button type="button" class="primary" disabled={!rag.modelReady || rag.indexing} onclick={() => docInput?.click()}>
      <Icon name="plus" size={14} />{t('settings.documents.add')}
    </button>
  </div>

  {#if rag.documents.length > 0}
    <div class="setting">
      <label class="what" for="docs-include-switch">
        <span class="label">{t('settings.documents.includeInChat')}</span>
        <span class="muted small">{t('settings.documents.includeInChat.help')}</span>
      </label>
      <input
        id="docs-include-switch"
        type="checkbox"
        class="switch"
        role="switch"
        checked={rag.includeDocuments}
        onchange={(e) => rag.setIncludeDocuments(e.currentTarget.checked)}
      />
    </div>
  {/if}

  {#if feedback}
    <p class="small feedback" class:err={feedbackIsError} role={feedbackIsError ? 'alert' : 'status'}>{feedback}</p>
  {/if}
  {#if rag.errorMessage}
    <p class="small feedback err" role="alert">{rag.errorMessage}</p>
  {/if}

  {#if rag.documents.length > 0}
    <div class="doc-dropdown">
      <button
        type="button"
        class="doc-dropdown-trigger"
        aria-expanded={dropdownOpen}
        aria-controls="settings-doc-picker"
        onclick={() => (dropdownOpen = !dropdownOpen)}
      >
        <span class="trigger-left">
          <Icon name="file" size={15} />
          <span class="trigger-label">{t('settings.documents.selectDocs')}</span>
          <span class="trigger-summary">{rag.selectionSummary}</span>
        </span>
        <span class="chevron" class:open={dropdownOpen}><Icon name="chevronDown" size={15} /></span>
      </button>

      {#if dropdownOpen}
        <div id="settings-doc-picker" class="doc-dropdown-panel">
          <div class="doc-picker-bar">
            <div class="doc-picker-actions">
              <button type="button" class="ghost small" onclick={() => rag.selectAllDocuments()}>
                {t('settings.documents.selectAll')}
              </button>
              <button type="button" class="ghost small" onclick={() => rag.selectNoDocuments()}>
                {t('settings.documents.selectNone')}
              </button>
            </div>
            <span class="muted small">{rag.selectionSummary}</span>
          </div>

          <ul class="doc-list" aria-label={t('settings.documents.library')}>
            {#each rag.documents as doc (doc.id)}
              <li class="doc-row">
                <label class="doc-check">
                  <input
                    type="checkbox"
                    checked={rag.selectedDocIds.has(doc.id)}
                    onchange={() => rag.toggleDocument(doc.id)}
                  />
                  <div class="doc-meta">
                    <span class="doc-name" title={doc.fileName}>{doc.fileName}</span>
                    <span class="muted small">{tp('settings.documents.chunks', doc.chunkCount)}</span>
                  </div>
                </label>
                <button type="button" class="ghost small" onclick={() => void rag.removeDocument(doc.id)}>
                  <Icon name="trash" size={14} />{t('action.remove')}
                </button>
              </li>
            {/each}
          </ul>
        </div>
      {/if}
    </div>
  {/if}
</section>

<style>
  .section {
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .section :global(.setting .what) {
    min-width: 0;
    overflow-wrap: anywhere;
  }
  .section :global(.switch),
  .doc-row > button,
  .doc-check > input,
  .chevron {
    flex-shrink: 0;
  }
  h2 {
    overflow-wrap: break-word;
    min-width: 0;
  }
  .lead {
    margin: 0 0 var(--s3);
  }
  .sync-note {
    color: var(--accent-ink);
  }
  .actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s2);
  }
  .feedback {
    margin: var(--s2) 0 0;
    color: var(--accent-ink);
  }
  .feedback.err {
    color: var(--danger);
  }
  .doc-dropdown {
    margin-top: var(--s3);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius-sm);
    background: var(--surface);
    overflow: hidden;
  }
  .doc-dropdown-trigger {
    width: 100%;
    min-width: 0;
    white-space: normal;
    overflow-wrap: anywhere;
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    padding: var(--s2) var(--s3);
    border: none;
    border-radius: 0;
    background: transparent;
    text-align: left;
  }
  .doc-dropdown-trigger:hover {
    background: var(--surface-hover, rgba(0, 0, 0, 0.03));
  }
  .trigger-left {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--s2);
    min-width: 0;
    flex: 1 1 auto;
  }
  .trigger-label {
    font-weight: 500;
  }
  .trigger-summary {
    color: var(--accent-ink);
    font-size: var(--fs-sm);
    font-weight: 550;
  }
  .chevron {
    display: inline-flex;
    transition: transform 0.15s ease;
  }
  .chevron.open {
    transform: rotate(180deg);
  }
  .doc-dropdown-panel {
    border-top: var(--edge) solid var(--line);
    padding: var(--s2) var(--s3) var(--s3);
    display: flex;
    flex-direction: column;
    gap: var(--s2);
  }
  .doc-picker-bar {
    display: flex;
    align-items: center;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: var(--s2);
  }
  .doc-picker-actions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--s1);
  }
  .doc-list {
    list-style: none;
    margin: 0;
    padding: 0;
    display: flex;
    flex-direction: column;
    gap: var(--s1);
    max-height: 18rem;
    overflow-y: auto;
  }
  .doc-row {
    display: flex;
    align-items: center;
    gap: var(--s2);
    padding: var(--s1) var(--s2);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius-sm);
    background: var(--bg);
  }
  .doc-check {
    flex: 1 1 auto;
    min-width: 0;
    display: flex;
    align-items: center;
    gap: var(--s2);
    cursor: pointer;
  }
  .doc-meta {
    flex: 1 1 auto;
    min-width: 0;
    display: flex;
    flex-direction: column;
  }
  .doc-name {
    font-weight: 500;
    white-space: normal;
    overflow-wrap: anywhere;
  }
</style>
