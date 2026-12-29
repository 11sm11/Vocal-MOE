// Helpers for remote interactive WebView2 challenge clearing in chat.

export interface WebViewChallengeState {
  active: boolean;
  sessionId: number;
  url: string;
  title: string;
  reason: string;
  viewportWidth: number;
  viewportHeight: number;
  frameSeq: number;
}

export type PointerMode = 'tap' | 'scroll';

export interface WebViewInputPayload {
  type: 'mouseMoved' | 'mousePressed' | 'mouseReleased' | 'mouseWheel' | 'insertText' | 'keyDown' | 'keyUp';
  x?: number;
  y?: number;
  button?: 'left' | 'right' | 'middle' | 'none';
  clickCount?: number;
  deltaX?: number;
  deltaY?: number;
  text?: string;
  key?: string;
  code?: string;
  windowsVirtualKeyCode?: number;
}

export interface RectLike {
  left: number;
  top: number;
  width: number;
  height: number;
}

export function inactiveChallengeState(): WebViewChallengeState {
  return {
    active: false,
    sessionId: 0,
    url: '',
    title: '',
    reason: '',
    viewportWidth: 0,
    viewportHeight: 0,
    frameSeq: 0,
  };
}

export function parseWebViewChallengeState(v: unknown): WebViewChallengeState {
  if (!v || typeof v !== 'object') return inactiveChallengeState();
  const o = v as Record<string, unknown>;
  const active = o.active === true;
  if (!active) return inactiveChallengeState();
  return {
    active: true,
    sessionId: typeof o.sessionId === 'number' && Number.isFinite(o.sessionId) ? o.sessionId : 0,
    url: typeof o.url === 'string' ? o.url : '',
    title: typeof o.title === 'string' ? o.title : '',
    reason: typeof o.reason === 'string' ? o.reason : 'challenge',
    viewportWidth: typeof o.viewportWidth === 'number' && o.viewportWidth > 0 ? o.viewportWidth : 1024,
    viewportHeight: typeof o.viewportHeight === 'number' && o.viewportHeight > 0 ? o.viewportHeight : 768,
    frameSeq: typeof o.frameSeq === 'number' && Number.isFinite(o.frameSeq) ? o.frameSeq : 0,
  };
}

export function displayHost(url: string): string {
  if (!url) return '';
  try {
    return new URL(url).host || url;
  } catch {
    return url;
  }
}

// Compute the rendered image sub-rect inside an object-fit: contain box and map a client point
// into WebView2 CDP viewport coordinates.
export function scaleClientPoint(
  clientX: number,
  clientY: number,
  rect: RectLike,
  viewportWidth: number,
  viewportHeight: number,
): { x: number; y: number } {
  const vw = viewportWidth > 0 ? viewportWidth : 1024;
  const vh = viewportHeight > 0 ? viewportHeight : 768;
  if (rect.width <= 0 || rect.height <= 0) return { x: 0, y: 0 };

  const vpAspect = vw / vh;
  const boxAspect = rect.width / rect.height;
  let fitW = rect.width;
  let fitH = rect.height;
  let offsetX = 0;
  let offsetY = 0;

  if (boxAspect > vpAspect) {
    fitH = rect.height;
    fitW = fitH * vpAspect;
    offsetX = (rect.width - fitW) / 2;
  } else {
    fitW = rect.width;
    fitH = fitW / vpAspect;
    offsetY = (rect.height - fitH) / 2;
  }

  const relX = (clientX - rect.left - offsetX) / fitW;
  const relY = (clientY - rect.top - offsetY) / fitH;
  const clampedX = Math.max(0, Math.min(1, relX));
  const clampedY = Math.max(0, Math.min(1, relY));
  return {
    x: Math.round(clampedX * vw * 10) / 10,
    y: Math.round(clampedY * vh * 10) / 10,
  };
}

export function scaleWheelDelta(
  deltaX: number,
  deltaY: number,
  rect: RectLike,
  viewportWidth: number,
  viewportHeight: number,
): { deltaX: number; deltaY: number } {
  const vw = viewportWidth > 0 ? viewportWidth : 1024;
  const vh = viewportHeight > 0 ? viewportHeight : 768;
  const scaleX = rect.width > 0 ? vw / rect.width : 1;
  const scaleY = rect.height > 0 ? vh / rect.height : 1;
  const scale = Math.max(scaleX, scaleY, 1);
  return {
    deltaX: Math.round(deltaX * scale),
    deltaY: Math.round(deltaY * scale),
  };
}

const SPECIAL_KEYS: Record<string, { code: string; vk: number }> = {
  Enter: { code: 'Enter', vk: 13 },
  Backspace: { code: 'Backspace', vk: 8 },
  Tab: { code: 'Tab', vk: 9 },
  Escape: { code: 'Escape', vk: 27 },
  ArrowUp: { code: 'ArrowUp', vk: 38 },
  ArrowDown: { code: 'ArrowDown', vk: 40 },
  ArrowLeft: { code: 'ArrowLeft', vk: 37 },
  ArrowRight: { code: 'ArrowRight', vk: 39 },
};

export function keyInputPayload(
  key: string,
  type: 'keyDown' | 'keyUp' = 'keyDown',
): WebViewInputPayload {
  const spec = SPECIAL_KEYS[key];
  return {
    type,
    key,
    code: spec?.code ?? key,
    windowsVirtualKeyCode: spec?.vk ?? 0,
  };
}
