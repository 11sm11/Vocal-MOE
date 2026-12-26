// Settings > Check for updates (Windows app): the newest GitHub release of 11sm11/Vocal-MOE that
// carries a Windows installer, compared with the release this desktop build is. The page cannot
// reach GitHub itself (the server's Content-Security-Policy allows its own origin only), so the
// app fetches the list (desktop bridge checkReleases, desktop/main.cpp).

/** The release this Windows desktop build is. Bump it with each Windows desktop release. */
export const DESKTOP_RELEASE = 'beta-1.41';

export const RELEASES_PAGE = 'https://github.com/11sm11/Vocal-MOE/releases';

export interface WindowsRelease {
  tag: string;
  url: string;
  installer: string;
}

/** beta-1.30 -> [1, 30]; null for a tag that is not a beta release. */
export function betaNumbers(tag: string): number[] | null {
  const m = /^beta-(\d+(?:\.\d+)*)$/.exec(tag.trim());
  return m ? m[1].split('.').map(Number) : null;
}

/** Negative when a < b, positive when a > b, 0 when equal (1.9 < 1.10). */
export function compareBeta(a: number[], b: number[]): number {
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    const d = (a[i] ?? 0) - (b[i] ?? 0);
    if (d) return d;
  }
  return 0;
}

/** The newest release in GitHub's list that is not a draft and has a Windows setup .exe. */
export function latestWindowsRelease(list: unknown): WindowsRelease | null {
  if (!Array.isArray(list)) return null;
  let best: WindowsRelease | null = null;
  let bestN: number[] | null = null;
  for (const r of list) {
    if (!r || typeof r !== 'object') continue;
    const o = r as Record<string, unknown>;
    if (o.draft === true || typeof o.tag_name !== 'string') continue;
    const n = betaNumbers(o.tag_name);
    if (!n) continue;
    const assets = Array.isArray(o.assets) ? o.assets : [];
    const exe = assets.find(
      (a) => typeof a === 'string' && /^Vocal-MOE-.*windows.*setup\.exe$/i.test(a),
    ) as string | undefined;
    if (!exe) continue;
    if (!bestN || compareBeta(n, bestN) > 0) {
      bestN = n;
      const url = typeof o.html_url === 'string' && o.html_url.startsWith('https://github.com/') ? o.html_url : RELEASES_PAGE;
      best = { tag: o.tag_name, url, installer: exe };
    }
  }
  return best;
}

/** Whether `latest` is newer than the release this build is. */
export function isNewer(latest: string, current: string = DESKTOP_RELEASE): boolean {
  const a = betaNumbers(latest);
  const b = betaNumbers(current);
  return !!a && !!b && compareBeta(a, b) > 0;
}

/** Whether the app can check: the Windows app with the checkReleases call. */
export function updateCheckAvailable(scope: unknown = globalThis): boolean {
  const b = (scope as { bmoeDesktop?: Record<string, unknown> } | null)?.bmoeDesktop;
  return !!b && typeof b.checkReleases === 'function';
}

/** The releases list from the app; throws with the reason when the check failed. */
export async function fetchReleases(scope: unknown = globalThis): Promise<unknown> {
  const b = (scope as { bmoeDesktop?: { checkReleases?: () => unknown } } | null)?.bmoeDesktop;
  if (!b || typeof b.checkReleases !== 'function') throw new Error('This app cannot check for updates.');
  return b.checkReleases();
}
