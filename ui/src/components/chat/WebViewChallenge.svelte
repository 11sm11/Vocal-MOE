<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import { preview, BROWSER_DOCK_MIN_WIDTH } from '../../stores/preview.svelte';
  import { api, fetchWebViewFrame } from '../../lib/api';
  import { agent } from '../../stores/agent.svelte';
  import { t } from '../../lib/text';
  import {
    browserViewportForDisplay,
    displayHost,
    inactiveChallengeState,
    keyInputPayload,
    parseWebViewChallengeState,
    scaleClientPoint,
    scaleWheelDelta,
    wheelEventDelta,
    type PointerMode,
    type WebViewChallengeState,
    type WebViewInputPayload,
  } from '../../lib/webviewChallenge';

  let { conversationId = '' }: { conversationId?: string } = $props();

  let challenge = $state<WebViewChallengeState>(inactiveChallengeState());
  let boundConversationId = untrack(() => conversationId);
  let conversationGeneration = 0;
  let disposed = false;
  let fullscreen = $state(false);
  let windowWidth = $state(typeof window === 'undefined' ? 1280 : window.innerWidth);
  let canDock = $derived(windowWidth >= BROWSER_DOCK_MIN_WIDTH);
  let minimized = $derived(preview.browserMinimized);
  let docked = $derived(challenge.active && preview.browserDocked && !minimized && canDock);
  let dockTarget = $derived(docked ? preview.browserTarget : undefined);
  let showKeyboard = $state(false);
  let pointerMode = $state<PointerMode>('tap');
  let frameUrl = $state('');
  let textDraft = $state('');
  let closing = $state(false);
  let imgEl = $state<HTMLImageElement | undefined>(undefined);
  let stageEl = $state<HTMLDivElement | undefined>(undefined);
  let activeSession = $derived(challenge.active ? challenge.sessionId : 0);

  let dragging = false;
  let activePointerId: number | null = null;
  let lastClientX = 0;
  let lastClientY = 0;
  let lastMoveSentAt = 0;
  let streamAbort: AbortController | null = null;
  let streamSession = 0;

  let host = $derived(displayHost(challenge.url));
  let label = $derived(
    challenge.reason === 'browse'
      ? t('webview.title.browse')
      : challenge.reason === 'login'
        ? t('webview.title.login')
        : t('webview.title.challenge'),
  );

  function setFrameBlob(blob: Blob) {
    const next = URL.createObjectURL(blob);
    const prev = frameUrl;
    frameUrl = next;
    if (prev) URL.revokeObjectURL(prev);
  }

  function clearFrame() {
    if (frameUrl) {
      URL.revokeObjectURL(frameUrl);
      frameUrl = '';
    }
  }

  function stopStream() {
    streamAbort?.abort();
    streamAbort = null;
    streamSession = 0;
  }

  function resetView() {
    fullscreen = false;
    preview.browserMinimized = false;
    preview.browserDocked = false;
  }

  function placeBrowser(node: HTMLElement, initial: HTMLElement | undefined) {
    const anchor = document.createComment('');
    node.before(anchor);

    function move(target: HTMLElement | undefined) {
      if (target ? node.parentNode === target : anchor.nextSibling === node) return;
      const focused = node.contains(document.activeElement) ? (document.activeElement as HTMLElement) : null;
      if (target) target.appendChild(node);
      else anchor.after(node);
      focused?.focus({ preventScroll: true });
    }

    move(initial);
    return {
      update: move,
      destroy() {
        anchor.remove();
      },
    };
  }

  async function runStream(sessionId: number) {
    stopStream();
    const ac = new AbortController();
    streamAbort = ac;
    streamSession = sessionId;
    let seq = 0;

    while (!ac.signal.aborted) {
      try {
        const res = await fetchWebViewFrame(seq, 1500, ac.signal);
        if (ac.signal.aborted) break;
        if (res.status === 200) {
          seq = res.seq;
          setFrameBlob(res.blob);
          if (res.width > 0 && res.height > 0) {
            challenge = {
              ...challenge,
              viewportWidth: res.width,
              viewportHeight: res.height,
              frameSeq: res.seq,
            };
          }
        } else if (res.status === 404) {
          challenge = inactiveChallengeState();
          resetView();
          clearFrame();
          break;
        }
      } catch {
        if (ac.signal.aborted) break;
        await new Promise((r) => setTimeout(r, 400));
      }
    }
  }

  async function pollState() {
    const requested = conversationId;
    const generation = conversationGeneration;
    try {
      const next = parseWebViewChallengeState(await api.webviewState(requested), requested);
      if (disposed || generation !== conversationGeneration || requested !== conversationId) return;
      if (next.active) {
        const sessionChanged = !challenge.active || challenge.sessionId !== next.sessionId;
        challenge = next;
        closing = false;
        if (sessionChanged) resetView();
        if (!preview.browserMinimized && (sessionChanged || streamSession !== next.sessionId)) {
          void runStream(next.sessionId);
        }
      } else if (challenge.active) {
        stopStream();
        challenge = inactiveChallengeState();
        resetView();
        showKeyboard = false;
        closing = false;
        clearFrame();
      }
    } catch {
      // Transient network hiccup: keep current state until next poll.
    }
  }

  $effect.pre(() => {
    const id = conversationId;
    if (id === boundConversationId) return;
    boundConversationId = id;
    conversationGeneration++;
    untrack(() => {
      stopStream();
      challenge = inactiveChallengeState();
      resetView();
      showKeyboard = false;
      closing = false;
      textDraft = '';
      dragging = false;
      activePointerId = null;
      clearFrame();
      if (!disposed) void pollState();
    });
  });

  onMount(() => {
    void pollState();
    let timer: ReturnType<typeof setTimeout> | null = null;
    let alive = true;
    const schedule = () => {
      if (!alive) return;
      timer = setTimeout(async () => {
        await pollState();
        schedule();
      }, challenge.active ? 2000 : 1000);
    };
    schedule();
    return () => {
      alive = false;
      disposed = true;
      conversationGeneration++;
      if (timer) clearTimeout(timer);
      stopStream();
      clearFrame();
      preview.browserMinimized = false;
      preview.browserDocked = false;
    };
  });

  $effect(() => {
    const el = stageEl;
    if (!el || !activeSession || minimized) return;
    // Measure again after moving between the chat, the right pane, and fullscreen.
    void dockTarget;
    void fullscreen;
    let last = '';
    let timer: ReturnType<typeof setTimeout> | undefined;

    const update = () => {
      if (!el.isConnected || preview.browserMinimized) return;
      const rect = el.getBoundingClientRect();
      const size = browserViewportForDisplay(rect.width, rect.height);
      if (!size) return;
      const key = size.width + 'x' + size.height;
      if (key === last) return;
      last = key;
      sendInput({ type: 'resize', width: size.width, height: size.height });
    };

    const scheduleUpdate = () => {
      if (timer) clearTimeout(timer);
      timer = setTimeout(update, 150);
    };
    const initialFrame = requestAnimationFrame(update);
    const observer = typeof ResizeObserver !== 'undefined' ? new ResizeObserver(scheduleUpdate) : undefined;
    observer?.observe(el);
    window.addEventListener('resize', scheduleUpdate);
    return () => {
      cancelAnimationFrame(initialFrame);
      observer?.disconnect();
      window.removeEventListener('resize', scheduleUpdate);
      if (timer) clearTimeout(timer);
    };
  });

  function sendInput(payload: WebViewInputPayload) {
    void api.webviewInput(payload as unknown as Record<string, unknown>).catch(() => {});
  }

  function pointFor(ev: PointerEvent | WheelEvent): { x: number; y: number } | null {
    if (!imgEl) return null;
    const rect = imgEl.getBoundingClientRect();
    return scaleClientPoint(ev.clientX, ev.clientY, rect, challenge.viewportWidth, challenge.viewportHeight);
  }

  function onPointerDown(ev: PointerEvent) {
    if (!imgEl || activePointerId !== null) return;
    ev.preventDefault();
    activePointerId = ev.pointerId;
    dragging = true;
    lastClientX = ev.clientX;
    lastClientY = ev.clientY;
    imgEl.setPointerCapture?.(ev.pointerId);
    if (pointerMode === 'tap') {
      const pt = pointFor(ev);
      if (pt) {
        sendInput({ type: 'mouseMoved', x: pt.x, y: pt.y, button: 'none', clickCount: 0 });
        sendInput({ type: 'mousePressed', x: pt.x, y: pt.y, button: 'left', clickCount: 1 });
      }
    }
  }

  function onPointerMove(ev: PointerEvent) {
    if (!dragging || ev.pointerId !== activePointerId || !imgEl) return;
    ev.preventDefault();
    const now = performance.now();
    if (now - lastMoveSentAt < 40) return;
    lastMoveSentAt = now;

    if (pointerMode === 'scroll') {
      const dx = lastClientX - ev.clientX;
      const dy = lastClientY - ev.clientY;
      lastClientX = ev.clientX;
      lastClientY = ev.clientY;
      if (Math.abs(dx) < 1 && Math.abs(dy) < 1) return;
      const pt = pointFor(ev);
      const scaled = scaleWheelDelta(
        dx,
        dy,
        imgEl.getBoundingClientRect(),
        challenge.viewportWidth,
        challenge.viewportHeight,
      );
      if (pt) {
        sendInput({ type: 'mouseWheel', x: pt.x, y: pt.y, deltaX: scaled.deltaX, deltaY: scaled.deltaY });
      }
    } else {
      const pt = pointFor(ev);
      if (pt) {
        sendInput({ type: 'mouseMoved', x: pt.x, y: pt.y, button: 'left', clickCount: 0 });
      }
    }
  }

  function onPointerUp(ev: PointerEvent) {
    if (!dragging || ev.pointerId !== activePointerId) return;
    ev.preventDefault();
    dragging = false;
    activePointerId = null;
    if (pointerMode === 'tap') {
      const pt = pointFor(ev);
      if (pt) {
        sendInput({ type: 'mouseReleased', x: pt.x, y: pt.y, button: 'left', clickCount: 1 });
      }
    }
  }

  function onWheel(ev: WheelEvent) {
    ev.preventDefault();
    const pt = pointFor(ev);
    if (!pt || !imgEl) return;
    const delta = wheelEventDelta(ev.deltaX, ev.deltaY, ev.shiftKey);
    const scaled = scaleWheelDelta(
      delta.deltaX,
      delta.deltaY,
      imgEl.getBoundingClientRect(),
      challenge.viewportWidth,
      challenge.viewportHeight,
    );
    sendInput({ type: 'mouseWheel', x: pt.x, y: pt.y, deltaX: scaled.deltaX, deltaY: scaled.deltaY });
  }

  function sendText() {
    if (!textDraft) return;
    sendInput({ type: 'insertText', text: textDraft });
    textDraft = '';
  }

  function sendSpecialKey(key: string) {
    sendInput(keyInputPayload(key, 'keyDown'));
    sendInput(keyInputPayload(key, 'keyUp'));
  }

  function onTextKeyDown(ev: KeyboardEvent) {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      if (textDraft) {
        sendText();
      } else {
        sendSpecialKey('Enter');
      }
    }
  }

  function lookAtPage() {
    if (agent.sending || agent.running) return;
    fullscreen = false;
    void agent.send(t('webview.lookPrompt'));
  }

  function minimize() {
    fullscreen = false;
    preview.browserMinimized = true;
    stopStream();
  }

  function restore() {
    preview.browserMinimized = false;
    if (challenge.active) void runStream(challenge.sessionId);
  }

  function toggleDock() {
    if (!preview.browserDocked && !canDock) return;
    fullscreen = false;
    preview.browserDocked = !preview.browserDocked;
  }

  async function closeChallenge() {
    if (closing) return;
    closing = true;
    const generation = conversationGeneration;
    try {
      await api.webviewClose();
    } catch {
      // ignore
    }
    if (disposed || generation !== conversationGeneration) return;
    stopStream();
    challenge = inactiveChallengeState();
    resetView();
    showKeyboard = false;
    closing = false;
    clearFrame();
  }
</script>

<svelte:window bind:innerWidth={windowWidth} />

{#if challenge.active && (!challenge.conversationId || challenge.conversationId === conversationId)}
  <section
    class="wv-card"
    class:fullscreen
    class:docked
    class:minimized
    use:placeBrowser={dockTarget}
    aria-label={label}
    role={fullscreen ? 'dialog' : 'region'}
    aria-modal={fullscreen ? 'true' : undefined}
  >
    <header class="wv-head">
      <div class="wv-meta">
        <span class="wv-title">{label}</span>
        {#if minimized && (challenge.title || challenge.url)}
          <span class="wv-host muted small" title={challenge.url || challenge.title}>{challenge.title || challenge.url}</span>
        {:else if host}<span class="wv-host muted small" title={challenge.url}>{host}</span>{/if}
      </div>
      <div class="wv-actions">
        {#if minimized}
          <button type="button" class="ghost small" aria-expanded="false" onclick={restore}>
            {t('webview.restore')}
          </button>
        {:else}
        <button
          type="button"
          class="ghost small"
          class:active-mode={pointerMode === 'scroll'}
          onclick={() => (pointerMode = pointerMode === 'tap' ? 'scroll' : 'tap')}
        >
          {pointerMode === 'tap' ? t('webview.mode.tap') : t('webview.mode.scroll')}
        </button>
        {#if !fullscreen}
          <button
            type="button"
            class="ghost small"
            class:active-mode={showKeyboard}
            onclick={() => (showKeyboard = !showKeyboard)}
          >
            {t('webview.keys')}
          </button>
        {/if}
        <button
          type="button"
          class="ghost small"
          disabled={agent.sending || agent.running}
          onclick={lookAtPage}
        >
          {t('webview.look')}
        </button>
        <button
          type="button"
          class="ghost small"
          onclick={() => (fullscreen = !fullscreen)}
        >
          {fullscreen ? t('webview.exitFullscreen') : t('webview.fullscreen')}
        </button>
          <button type="button" class="ghost small" aria-expanded="true" onclick={minimize}>
            {t('webview.minimize')}
          </button>
          {#if canDock}
            <button type="button" class="ghost small" aria-pressed={docked} onclick={toggleDock}>
              {docked ? t('webview.undock') : t('webview.dockRight')}
            </button>
          {/if}
        {/if}
        <button
          type="button"
          class="primary small"
          disabled={closing}
          onclick={closeChallenge}
        >
          {t('webview.close')}
        </button>
      </div>
    </header>

    {#if !minimized}
    <div class="wv-stage" bind:this={stageEl} onwheel={onWheel}>
      {#if frameUrl}
        <img
          bind:this={imgEl}
          src={frameUrl}
          alt={label}
          draggable="false"
          onpointerdown={onPointerDown}
          onpointermove={onPointerMove}
          onpointerup={onPointerUp}
          onpointercancel={onPointerUp}
        />
      {:else}
        <div class="wv-loading muted small">{t('webview.loading')}</div>
      {/if}
    </div>

    {#if fullscreen || showKeyboard}
      <div class="wv-keys">
        <input
          type="text"
          bind:value={textDraft}
          placeholder={t('webview.typePlaceholder')}
          autocomplete="off"
          autocapitalize="off"
          onkeydown={onTextKeyDown}
        />
        <button type="button" class="small" onclick={sendText} disabled={!textDraft}>
          {t('webview.sendText')}
        </button>
        <button type="button" class="ghost small" onclick={() => sendSpecialKey('Enter')}>↵</button>
        <button type="button" class="ghost small" onclick={() => sendSpecialKey('Backspace')}>⌫</button>
        <button type="button" class="ghost small" onclick={() => sendSpecialKey('Tab')}>⇥</button>
      </div>
    {/if}
    {/if}
  </section>
{/if}

<style>
  .wv-card {
    display: flex;
    flex-direction: column;
    border: var(--edge) solid var(--line);
    border-radius: var(--r-md, 0.75rem);
    background: var(--surface, var(--bg));
    overflow: hidden;
  }
  .wv-card.docked {
    width: 100%;
    height: 100%;
    min-width: 0;
    border: none;
    border-left: var(--edge) solid var(--line);
    border-radius: 0;
  }
  .wv-card.fullscreen {
    position: fixed;
    inset: 0;
    z-index: 200;
    height: 100dvh;
    width: 100vw;
    border-radius: 0;
    border: none;
    background: var(--bg);
  }
  .wv-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--s2);
    padding: var(--s2) var(--s3);
    border-bottom: var(--edge) solid var(--line);
    flex-wrap: wrap;
  }
  .wv-meta {
    display: flex;
    align-items: baseline;
    gap: var(--s2);
    min-width: 0;
    flex: 1 1 auto;
  }
  .wv-title {
    font-weight: 600;
    font-size: var(--fs-small, 0.875rem);
    white-space: nowrap;
  }
  .wv-host {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    min-width: 0;
  }
  .wv-actions {
    display: flex;
    align-items: center;
    gap: var(--s1);
    flex-wrap: wrap;
  }
  .active-mode {
    background: var(--hover);
    font-weight: 600;
  }
  .wv-stage {
    position: relative;
    background: #111;
    display: flex;
    align-items: center;
    justify-content: center;
    width: 100%;
    height: auto;
    aspect-ratio: 16 / 9;
    max-height: min(60dvh, 520px);
    flex-shrink: 0;
    overflow: hidden;
    user-select: none;
    -webkit-user-select: none;
  }
  .wv-card.minimized .wv-head {
    flex-wrap: nowrap;
    padding-block: var(--s1);
    border-bottom: none;
  }
  .wv-card.minimized .wv-meta {
    flex: 1 1 0;
    overflow: hidden;
  }
  .wv-card.minimized .wv-title {
    flex: 0 1 auto;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .wv-card.minimized .wv-host {
    flex: 1 1 0;
  }
  .wv-card.minimized .wv-actions {
    flex: none;
    flex-wrap: nowrap;
  }
  .wv-card.fullscreen .wv-stage,
  .wv-card.docked .wv-stage {
    flex: 1 1 0;
    height: auto;
    aspect-ratio: auto;
    max-height: none;
    min-height: 0;
  }
  .wv-stage img {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    object-fit: contain;
    touch-action: none;
    cursor: pointer;
    display: block;
  }
  .wv-loading {
    padding: var(--s4);
    text-align: center;
  }
  .wv-keys {
    display: flex;
    align-items: center;
    gap: var(--s1);
    padding: var(--s2) var(--s3);
    border-top: var(--edge) solid var(--line);
    background: var(--surface, var(--bg));
  }
  .wv-keys input {
    flex: 1 1 auto;
    min-width: 0;
  }
</style>
