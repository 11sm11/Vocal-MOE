import { describe, expect, it } from 'vitest';
import { DESKTOP_RELEASE, compareBeta, betaNumbers, isNewer, latestWindowsRelease, updateCheckAvailable } from './updateCheck';

const rel = (tag: string, assets: string[], draft = false) => ({ tag_name: tag, html_url: 'https://github.com/11sm11/Vocal-MOE/releases/tag/' + tag, draft, assets });

describe('updateCheck', () => {
  it('reads beta tags and compares them by number', () => {
    expect(betaNumbers('beta-1.30')).toEqual([1, 30]);
    expect(betaNumbers('v0.56.0')).toBeNull();
    expect(compareBeta([1, 9], [1, 10])).toBeLessThan(0);
  });

  it('picks the newest release that has a Windows installer, skipping Android-only ones and drafts', () => {
    const list = [
      rel('beta-1.32', []),
      rel('beta-1.31', ['Vocal-MOE-beta-1.31-windows-x86_64-setup.exe'], true),
      rel('beta-1.30', ['bmoe-pack-cuda-beta-1.30-windows-x86_64.zip', 'Vocal-MOE-beta-1.30-windows-x86_64-setup.exe']),
      rel('beta-1.23', ['Vocal-MOE-beta-1.23-windows-x86_64-setup.exe']),
    ];
    expect(latestWindowsRelease(list)?.tag).toBe('beta-1.30');
    expect(latestWindowsRelease([rel('beta-1.29', ['vocal-moe-beta-1.29.apk'])])).toBeNull();
    expect(latestWindowsRelease({})).toBeNull();
  });

  it('says newer only for a later Windows release', () => {
    expect(DESKTOP_RELEASE).toBe('beta-1.40');
    expect(isNewer('beta-1.41')).toBe(true);
    expect(isNewer('beta-1.40')).toBe(false);
    expect(isNewer('beta-1.32')).toBe(false);
    expect(isNewer('beta-1.31')).toBe(false);
    expect(isNewer('beta-1.30')).toBe(false);
    expect(isNewer('beta-1.23')).toBe(false);
  });

  it('is offered only by an app with the checkReleases call', () => {
    expect(updateCheckAvailable({})).toBe(false);
    expect(updateCheckAvailable({ bmoeDesktop: { info: () => null } })).toBe(false);
    expect(updateCheckAvailable({ bmoeDesktop: { checkReleases: () => [] } })).toBe(true);
  });
});
