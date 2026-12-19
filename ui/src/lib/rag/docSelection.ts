// Pure helpers for per-document RAG inclusion and selection state.
// Supports Select all, Select none, individual checkbox toggles, reconciled persistence across
// document additions/removals, and clear composer/settings labels.

export interface DocIdLike {
  id: string;
}

export function reconcileSelection(
  docs: readonly DocIdLike[],
  prevSelected: ReadonlySet<string>,
  prevKnown: ReadonlySet<string>,
): { selected: Set<string>; known: Set<string> } {
  const selected = new Set<string>();
  const known = new Set<string>();
  for (const d of docs) {
    known.add(d.id);
    // Keep previous state for known docs; newly added docs start selected by default.
    if (!prevKnown.has(d.id) || prevSelected.has(d.id)) {
      selected.add(d.id);
    }
  }
  return { selected, known };
}

export function selectAllDocs(docs: readonly DocIdLike[]): Set<string> {
  return new Set(docs.map((d) => d.id));
}

export function selectNoDocs(): Set<string> {
  return new Set<string>();
}

export function toggleDocSelection(selected: ReadonlySet<string>, id: string): Set<string> {
  const next = new Set(selected);
  if (next.has(id)) next.delete(id);
  else next.add(id);
  return next;
}

export function formatSelectionSummary(total: number, selectedCount: number): string {
  if (total <= 0) return 'No documents';
  if (selectedCount <= 0) return `None (0 of ${total})`;
  if (selectedCount >= total) {
    return total === 1 ? 'All 1 document' : `All ${total} documents`;
  }
  return `${selectedCount} of ${total} documents`;
}

export function formatComposerBadge(includeDocuments: boolean, total: number, selectedCount: number): string | null {
  if (!includeDocuments) return null;
  if (total <= 0) return 'Docs: None';
  if (selectedCount <= 0) return `Docs: 0 of ${total}`;
  if (selectedCount >= total) return `Docs: All (${total})`;
  return `Docs: ${selectedCount} of ${total}`;
}

/**
 * Returns the exact list of document IDs to pass to /api/rag/search, or null when RAG should be
 * skipped entirely (Include documents is OFF, or 0 documents are selected).
 */
export function effectiveSearchDocIds(
  includeDocuments: boolean,
  docs: readonly DocIdLike[],
  selected: ReadonlySet<string>,
): string[] | null {
  if (!includeDocuments) return null;
  const ids = docs.filter((d) => selected.has(d.id)).map((d) => d.id);
  return ids.length > 0 ? ids : null;
}
