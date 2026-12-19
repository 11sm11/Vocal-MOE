// The vision file (projector) picked for each model on the Models screen, as in the Android app
// (data/VisionChoice.kt): kept per model path in this browser's storage so it survives restarts.
// "" is Automatic (the server pairs the projector by name), "none" loads the model text-only,
// anything else is the path of the projector to use. Sent with every load of that model
// (POST /api/session/load, "mmproj").

import { readKey, removeKey, writeKey, type KeyStore } from './storage';

export const VISION_AUTO = '';
export const VISION_NONE = 'none';

const KEY = 'vocalmoe.visionFiles';

type Choices = Record<string, string>;

function readAll(store?: KeyStore): Choices {
  const raw = readKey(KEY, store);
  if (!raw) return {};
  try {
    const v: unknown = JSON.parse(raw);
    if (!v || typeof v !== 'object' || Array.isArray(v)) return {};
    const out: Choices = {};
    for (const [k, c] of Object.entries(v as Record<string, unknown>)) if (typeof c === 'string' && c !== VISION_AUTO) out[k] = c;
    return out;
  } catch {
    return {};
  }
}

/** The saved choice for a model: Automatic, None, or a projector path. */
export function visionChoice(modelPath: string, store?: KeyStore): string {
  return readAll(store)[modelPath] ?? VISION_AUTO;
}

/** Saves a model's choice; Automatic forgets it. */
export function setVisionChoice(modelPath: string, choice: string, store?: KeyStore): void {
  const all = readAll(store);
  if (choice === VISION_AUTO) delete all[modelPath];
  else all[modelPath] = choice;
  if (Object.keys(all).length === 0) removeKey(KEY, store);
  else writeKey(KEY, JSON.stringify(all), store);
}

/** The body of POST /api/session/load: the model, and its saved vision file when one is picked. */
export function loadBody(model?: string, store?: KeyStore): { model?: string; mmproj?: string } {
  if (!model) return {};
  const choice = visionChoice(model, store);
  return choice === VISION_AUTO ? { model } : { model, mmproj: choice };
}

export interface VisionOption {
  value: string;
  label: string;
}

/**
 * The dropdown's options for a model: Automatic, None, then the projectors by file name. A saved
 * projector no longer on this computer stays listed, so the row still shows what is picked.
 */
export function visionOptions(
  modelPath: string,
  projectors: readonly { path: string; name: string; role?: string }[],
  _rev = 0,
  store?: KeyStore,
): VisionOption[] {
  const list = projectors.filter((p) => p.role === 'projector');
  const choice = visionChoice(modelPath, store);
  const out: VisionOption[] = [
    { value: VISION_AUTO, label: 'Automatic' },
    { value: VISION_NONE, label: 'None' },
    ...list.map((p) => ({ value: p.path, label: p.name })),
  ];
  if (choice !== VISION_AUTO && choice !== VISION_NONE && !list.some((p) => p.path === choice)) {
    out.push({ value: choice, label: choice.split(/[\/]/).pop() || choice });
  }
  return out;
}
