// The bar on every code block of rendered Markdown: the language, Copy, Download, and for an HTML
// (or SVG) block, Run in Preview. Added after the sanitiser ran, so the model's text can carry none.

import { copier } from './clipboard';
import { codeFileName } from './codeDownload';
import { saveText } from './save';
import { t } from './text';
import { isRunnableBlock } from './previewAuto';

const LABEL = { idle: 'action.copy', ok: 'action.copied', failed: 'action.copyFailed' } as const;

/** Wraps each plain <pre> under `node` in a code block with its bar. Already wrapped blocks are left alone. */
export function addCodeBlockBars(node: HTMLElement, runInPreview: (code: string, lang: string) => void): void {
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
    dl.title = t('action.download');
    dl.setAttribute('aria-label', t('action.download'));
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
      run.addEventListener('click', () => runInPreview(pre.textContent ?? '', lang || 'html'));
      buttons.prepend(run);
    }
    bar.append(name, buttons);
    wrap.prepend(bar);
  }
}
