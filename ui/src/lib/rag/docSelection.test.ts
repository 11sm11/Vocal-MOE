import { describe, expect, it } from 'vitest';
import {
  effectiveSearchDocIds,
  formatComposerBadge,
  formatSelectionSummary,
  reconcileSelection,
  selectAllDocs,
  selectNoDocs,
  toggleDocSelection,
} from './docSelection';

describe('docSelection', () => {
  const docs = [{ id: 'd1' }, { id: 'd2' }, { id: 'd3' }];

  it('defaults newly discovered docs to selected while preserving unchecked known docs', () => {
    const first = reconcileSelection(docs.slice(0, 2), new Set(), new Set());
    expect([...first.selected]).toEqual(['d1', 'd2']);

    // Uncheck d2, then add d3
    const afterUncheck = toggleDocSelection(first.selected, 'd2');
    expect([...afterUncheck]).toEqual(['d1']);

    const next = reconcileSelection(docs, afterUncheck, first.known);
    expect([...next.selected]).toEqual(['d1', 'd3']);
    expect([...next.known]).toEqual(['d1', 'd2', 'd3']);
  });

  it('prunes deleted documents on reconcile', () => {
    const prev = new Set(['d1', 'd2', 'gone']);
    const known = new Set(['d1', 'd2', 'gone']);
    const res = reconcileSelection([{ id: 'd1' }], prev, known);
    expect([...res.selected]).toEqual(['d1']);
    expect([...res.known]).toEqual(['d1']);
  });

  it('supports Select all, Select none, and individual toggles', () => {
    const all = selectAllDocs(docs);
    expect(all.size).toBe(3);

    const none = selectNoDocs();
    expect(none.size).toBe(0);

    const toggledOn = toggleDocSelection(none, 'd2');
    expect([...toggledOn]).toEqual(['d2']);

    const toggledOff = toggleDocSelection(toggledOn, 'd2');
    expect(toggledOff.size).toBe(0);
  });

  it('formats Settings selection summary cleanly', () => {
    expect(formatSelectionSummary(0, 0)).toBe('No documents');
    expect(formatSelectionSummary(30, 0)).toBe('None (0 of 30)');
    expect(formatSelectionSummary(1, 1)).toBe('All 1 document');
    expect(formatSelectionSummary(30, 30)).toBe('All 30 documents');
    expect(formatSelectionSummary(30, 3)).toBe('3 of 30 documents');
  });

  it('formats Composer badge and hides it when Include documents is OFF', () => {
    expect(formatComposerBadge(false, 30, 30)).toBeNull();
    expect(formatComposerBadge(false, 30, 3)).toBeNull();
    expect(formatComposerBadge(true, 0, 0)).toBe('Docs: None');
    expect(formatComposerBadge(true, 30, 0)).toBe('Docs: 0 of 30');
    expect(formatComposerBadge(true, 30, 30)).toBe('Docs: All (30)');
    expect(formatComposerBadge(true, 30, 3)).toBe('Docs: 3 of 30');
  });

  it('returns null when Include documents is OFF or 0 docs are checked, else selected docIds', () => {
    const all = selectAllDocs(docs);
    expect(effectiveSearchDocIds(false, docs, all)).toBeNull();
    expect(effectiveSearchDocIds(true, docs, selectNoDocs())).toBeNull();
    expect(effectiveSearchDocIds(true, docs, new Set(['d1', 'd3']))).toEqual(['d1', 'd3']);
    expect(effectiveSearchDocIds(true, docs, all)).toEqual(['d1', 'd2', 'd3']);
  });
});
