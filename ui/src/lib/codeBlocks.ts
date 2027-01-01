// The bar on every code block of rendered Markdown: the language, Copy, Download, and Run for an
// HTML (or SVG) block, which opens in a full new browser tab, or a Python block, which runs on the
// host with its output under the block. Added after the sanitiser ran, so the model's text can carry none.

import { copier } from './clipboard';
import { codeFileName } from './codeDownload';
import { saveText } from './save';
import { t } from './text';
import { isRunnableBlock } from './previewAuto';
import { isPythonBlock, openInNewTab, runPythonBlock } from './codeRun';

const LABEL = { idle: 'action.copy', ok: 'action.copied', failed: 'action.copyFailed' } as const;

const RUN_ICON =
  '<svg viewBox="0 0 24 24" width="14" height="14" aria-hidden="true"><path d="M8 5.5v13l10.5-6.5z" fill="currentColor"/></svg>';

function runButton(title: string): HTMLButtonElement {
  const run = document.createElement('button');
  run.type = 'button';
  run.className = 'ghost small code-run';
  run.title = title;
  run.setAttribute('aria-label', title);
  run.innerHTML = RUN_ICON + '<span>Run</span>';
  return run;
}

/** Wraps each plain <pre> under `node` in a code block with its bar. Already wrapped blocks are left alone. */
export function addCodeBlockBars(node: HTMLElement, conversationId: () => string = () => ''): void {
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
    // An HTML (or SVG) block runs in a full new browser tab.
    if (isRunnableBlock(lang, pre.textContent ?? '')) {
      const run = runButton(t('code.run.page'));
      run.addEventListener('click', () => openInNewTab(pre.textContent ?? '', lang || 'html'));
      buttons.prepend(run);
    } else if (isPythonBlock(lang)) {
      // A Python block runs on the host; its output shows under the block.
      const run = runButton(t('code.run.python'));
      run.classList.add('code-run-python');
      run.addEventListener('click', () => runPythonBlock(wrap, run, pre.textContent ?? '', conversationId()));
      buttons.prepend(run);
    }
    bar.append(name, buttons);
    wrap.prepend(bar);
  }
}
