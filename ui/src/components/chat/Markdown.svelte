<script lang="ts">
  // Model output as sanitised Markdown (lib/markdown), with a copy button and a download button on
  // every code block. The buttons are this UI's own, added after the sanitiser ran: the model's text
  // can carry none.
  import { renderMarkdown } from '../../lib/markdown';
  import { markdownImages } from '../../lib/markdownImages';
  import { copier } from '../../lib/clipboard';
  import { codeFileName } from '../../lib/codeDownload';
  import { saveText } from '../../lib/save';
  import { t } from '../../lib/text';
  import { isRunnableBlock } from '../../lib/previewAuto';
  import { preview } from '../../stores/preview.svelte';
  import { agent } from '../../stores/agent.svelte';

  let { text }: { text: string } = $props();
  let html = $derived(renderMarkdown(text));

  const LABEL = { idle: 'action.copy', ok: 'action.copied', failed: 'action.copyFailed' } as const;

  function copyButtons(node: HTMLElement, _html: string) {
    const add = () => {
      for (const pre of node.querySelectorAll('pre')) {
        if (pre.parentElement?.classList.contains('code-block')) continue;
        const wrap = document.createElement('div');
        wrap.className = 'code-block';
        pre.replaceWith(wrap);
        wrap.appendChild(pre);
        const lang = pre.querySelector('code')?.className.match(/language-([\w+#.-]+)/)?.[1] ?? '';
        const bar = document.createElement('div');
        bar.className = 'code-bar';
        const name = document.createElement('span');
        name.textContent = lang;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'ghost small';
        btn.textContent = t('action.copy');
        const copy = copier((_, state) => (btn.textContent = t(LABEL[state])), { failureStays: false });
        btn.addEventListener('click', () => copy(pre.textContent ?? ''));
        const dl = document.createElement('button');
        dl.type = 'button';
        dl.className = 'ghost small';
        dl.textContent = t('action.download');
        dl.addEventListener('click', () => saveText(codeFileName(lang), pre.textContent ?? ''));
        const buttons = document.createElement('span');
        buttons.className = 'code-buttons';
        buttons.append(btn, dl);
        // An HTML (or SVG) block can be run in the Preview drawer, with no workspace needed.
        if (isRunnableBlock(lang, pre.textContent ?? '')) {
          const run = document.createElement('button');
          run.type = 'button';
          run.className = 'ghost small code-run';
          run.title = t('preview.run');
          run.setAttribute('aria-label', t('preview.run'));
          run.innerHTML =
            '<svg viewBox="0 0 24 24" width="14" height="14" aria-hidden="true"><path d="M8 5.5v13l10.5-6.5z" fill="currentColor"/></svg>';
          run.addEventListener('click', () => preview.showHtml(agent.currentId, pre.textContent ?? '', lang || 'html'));
          buttons.prepend(run);
        }
        bar.append(name, buttons);
        wrap.prepend(bar);
      }
    };
    add();
    return { update: () => queueMicrotask(add) };
  }
</script>

<div class="md" use:copyButtons={html} use:markdownImages={html}>{@html html}</div>

<style>
  .md {
    overflow-wrap: anywhere;
    line-height: 1.6;
  }
  .md :global(p:first-child) {
    margin-top: 0;
  }
  .md :global(p:last-child) {
    margin-bottom: 0;
  }
  .md :global(p) {
    margin: 0 0 var(--s3);
  }
  /* Prose at a reading measure; code, tables and images keep the column's full width. */
  .md :global(:is(p, ul, ol, blockquote, h1, h2, h3)) {
    max-width: 70ch;
  }
  .md :global(ul),
  .md :global(ol) {
    padding-left: 1.4rem;
    margin: 0 0 var(--s3);
  }
  .md :global(li) {
    margin: var(--s1) 0;
  }
  .md :global(h1),
  .md :global(h2),
  .md :global(h3) {
    font-size: var(--fs-lg);
    margin: var(--s4) 0 var(--s2);
  }
  .md :global(blockquote) {
    margin: 0 0 var(--s3);
    padding-left: var(--s3);
    border-left: 2px solid var(--line-strong);
    color: var(--muted);
  }
  .md :global(table) {
    display: block;
    overflow-x: auto;
    margin: 0 0 var(--s3);
    font-size: var(--fs-md);
  }
  .md :global(.code-block) {
    margin: 0 0 var(--s3);
    border: var(--edge) solid var(--line);
    border-radius: var(--radius);
    background: var(--code-bg);
    /* Not hidden: an ancestor that clips would keep the bar from sticking to the chat's scroll. */
  }
  .md :global(.code-block pre) {
    margin: 0;
    border: none;
    border-radius: 0;
    white-space: pre;
  }
  /* The bar (language, Copy, Download) stays at the top of the chat while a long block scrolls by. */
  .md :global(.code-bar) {
    position: sticky;
    top: 0;
    z-index: 1;
    background: var(--code-bg);
    border-radius: var(--radius) var(--radius) 0 0;
    display: flex;
    align-items: center;
    justify-content: space-between;
    padding: 2px var(--s1) 2px var(--s3);
    border-bottom: var(--edge) solid var(--line);
    font-size: var(--fs-xs);
    color: var(--muted);
    font-family: var(--mono);
  }
  .md :global(.code-block pre) {
    border-radius: 0 0 var(--radius) var(--radius);
  }
  .md :global(.code-buttons) {
    display: flex;
    align-items: center;
    gap: var(--s1);
  }
  .md :global(.code-bar button) {
    font-family: var(--ui);
  }
  .md :global(.code-run) {
    display: inline-flex;
    align-items: center;
  }
  .md :global(img) {
    max-width: 100%;
  }
</style>
