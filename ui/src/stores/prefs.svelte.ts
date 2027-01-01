// The UI's own preferences, kept in this browser: theme, text size, the sidebar folded, the preview
// pane's width. None is an engine parameter.

import { readKey, writeKey } from '../lib/storage';
import { normalizeProfileName, type ProfileFilter } from '../lib/profile';
import { readTheme, type Theme } from '../lib/theme';

export { THEMES, type Theme } from '../lib/theme';
/** The text sizes offered, as a scale of the 16 px base (docs/design.md, "Type"). */
export const TEXT_SCALES = [0.9, 1, 1.1, 1.25] as const;
export const PREVIEW_MIN = 320;
export const PREVIEW_MAX = 1100;


class Prefs {
  theme = $state<Theme>(readTheme(readKey('bmoe.theme')));
  textScale = $state<number>(((v) => (TEXT_SCALES.includes(v as never) ? v : 1))(Number(readKey('bmoe.textScale'))));
  sidebarCollapsed = $state(readKey('bmoe.sidebar') === 'collapsed');
  wideChat = $state(readKey('bmoe.wideChat') === 'wide');
  previewWidth = $state<number>(((v) => (v >= PREVIEW_MIN && v <= PREVIEW_MAX ? v : 520))(Number(readKey('bmoe.previewWidth'))));
  /** Per-device person name for shared family hosts; '' when unset. */
  profileName = $state<string>(normalizeProfileName(readKey('bmoe.profileName') ?? ''));
  /** The sidebar's conversation filter pill: 'mine', 'all', or a person's name. */
  profileFilter = $state<ProfileFilter>(this.profileName ? 'mine' : 'all');

  /** The filter in force: 'mine' means 'all' while this device has no name. */
  get effectiveProfileFilter(): ProfileFilter {
    return this.profileFilter === 'mine' && !this.profileName ? 'all' : this.profileFilter;
  }

  setTheme(v: Theme): void {
    this.theme = v;
    writeKey('bmoe.theme', v);
    this.apply();
  }
  setTextScale(v: number): void {
    this.textScale = v;
    writeKey('bmoe.textScale', String(v));
    this.apply();
  }
  setSidebarCollapsed(v: boolean): void {
    this.sidebarCollapsed = v;
    writeKey('bmoe.sidebar', v ? 'collapsed' : 'open');
  }
  setWideChat(v: boolean): void {
    this.wideChat = v;
    writeKey('bmoe.wideChat', v ? 'wide' : 'standard');
  }
  setPreviewWidth(v: number): void {
    this.previewWidth = Math.round(Math.min(PREVIEW_MAX, Math.max(PREVIEW_MIN, v)));
    writeKey('bmoe.previewWidth', String(this.previewWidth));
  }
  setProfileName(raw: string): void {
    this.profileName = normalizeProfileName(raw);
    writeKey('bmoe.profileName', this.profileName);
  }

  /** Puts the choices on <html>: the palette as `data-theme` (absent = the system's), the text size. */
  apply(): void {
    if (typeof document === 'undefined') return;
    const root = document.documentElement;
    if (this.theme === 'system') delete root.dataset.theme;
    else root.dataset.theme = this.theme;
    root.style.setProperty('--text-scale', String(this.textScale));
  }
}

export const prefs = new Prefs();

