// Reactive Svelte 5 store for Vocal MOE RAG (host-shared via bmoe-server /api/rag/... with
// local IndexedDB cache & offline fallback).
// Keeps indexed documents, quantized 384-dim vectors, imported model.onnx + vocab.txt, and
// per-document inclusion/selection state in sync between the desktop app and remote browsers.

import { extractPdfPages } from '../lib/documentFiles';
import {
  effectiveSearchDocIds,
  formatComposerBadge,
  formatSelectionSummary,
  reconcileSelection,
  selectAllDocs,
  selectNoDocs,
  toggleDocSelection,
} from '../lib/rag/docSelection';
import { OnnxEmbedder } from '../lib/rag/onnxEmbedder';
import { QuantizedHnswIndex, quantizeInt8 } from '../lib/rag/quantizedIndex';
import {
  deleteServerRagDocument,
  downloadServerRagModel,
  downloadServerRagVocab,
  fetchServerRagDocuments,
  searchServerRag,
  uploadServerRagDocument,
  uploadServerRagModel,
  uploadServerRagVocab,
} from '../lib/rag/ragApi';
import { checkSupportedRagFile, chunkPdfPages, chunkPlainText } from '../lib/rag/ragChunker';
import { formatFoundStatus, formatSearchingStatus, spliceRagPrompt, type RetrievedChunk } from '../lib/rag/ragPrompt';
import {
  deleteRagDocument,
  getRagModelFile,
  listAllRagChunks,
  listRagDocuments,
  saveRagDocumentWithChunks,
  saveRagModelFile,
  type RagChunkRecord,
  type RagDocumentRecord,
} from '../lib/rag/ragStore';

const MIN_SIMILARITY_SCORE = 0.2;
const SELECTION_STORAGE_KEY = 'bmoe.rag.selection.v1';

interface StoredSelection {
  selected: string[];
  known: string[];
}

function loadStoredSelection(): { selected: Set<string>; known: Set<string> } {
  try {
    if (typeof localStorage === 'undefined') return { selected: new Set(), known: new Set() };
    const raw = localStorage.getItem(SELECTION_STORAGE_KEY);
    if (!raw) return { selected: new Set(), known: new Set() };
    const parsed = JSON.parse(raw) as Partial<StoredSelection> | null;
    return {
      selected: new Set(Array.isArray(parsed?.selected) ? parsed.selected.filter((x): x is string => typeof x === 'string') : []),
      known: new Set(Array.isArray(parsed?.known) ? parsed.known.filter((x): x is string => typeof x === 'string') : []),
    };
  } catch {
    return { selected: new Set(), known: new Set() };
  }
}

function saveStoredSelection(selected: ReadonlySet<string>, known: ReadonlySet<string>): void {
  try {
    if (typeof localStorage === 'undefined') return;
    const payload: StoredSelection = { selected: [...selected], known: [...known] };
    localStorage.setItem(SELECTION_STORAGE_KEY, JSON.stringify(payload));
  } catch {
    // ignore storage quota / private mode errors
  }
}

class RagStore {
  documents = $state<RagDocumentRecord[]>([]);
  /** Whether RAG document search is enabled for the active chat (OFF by default on new chat). */
  includeDocuments = $state(false);
  /** Checked document IDs when includeDocuments is ON. */
  selectedDocIds = $state<Set<string>>(new Set());
  /** True when backed by bmoe-server's host-shared /api/rag/... endpoints. */
  serverSynced = $state(false);
  modelFileName = $state<string | null>(null);
  vocabFileName = $state<string | null>(null);
  modelReady = $state(false);
  loadingModel = $state(false);
  indexing = $state(false);
  statusMessage = $state('');
  errorMessage = $state('');

  private readonly embedder = new OnnxEmbedder();
  private readonly index = new QuantizedHnswIndex();
  private readonly chunkMap = new Map<string, RagChunkRecord>();
  private knownDocIds = new Set<string>();
  private hydrated = false;
  private initPromise: Promise<void> | null = null;

  get hasDocuments(): boolean {
    return this.documents.length > 0;
  }

  get isReady(): boolean {
    return this.modelReady && this.embedder.isReady();
  }

  get selectedCount(): number {
    let n = 0;
    for (const d of this.documents) if (this.selectedDocIds.has(d.id)) n++;
    return n;
  }

  get selectedDocuments(): RagDocumentRecord[] {
    return this.documents.filter((d) => this.selectedDocIds.has(d.id));
  }

  get allSelected(): boolean {
    return this.documents.length > 0 && this.selectedCount === this.documents.length;
  }

  get selectionSummary(): string {
    return formatSelectionSummary(this.documents.length, this.selectedCount);
  }

  get composerBadge(): string | null {
    return formatComposerBadge(this.includeDocuments, this.documents.length, this.selectedCount);
  }

  private applyDocuments(docs: RagDocumentRecord[]): void {
    this.documents = docs;
    const rec = reconcileSelection(docs, this.selectedDocIds, this.knownDocIds);
    this.selectedDocIds = rec.selected;
    this.knownDocIds = rec.known;
    saveStoredSelection(this.selectedDocIds, this.knownDocIds);
  }

  setIncludeDocuments(on: boolean): void {
    this.includeDocuments = on;
  }

  toggleIncludeDocuments(): void {
    this.includeDocuments = !this.includeDocuments;
  }

  toggleDocument(id: string): void {
    this.selectedDocIds = toggleDocSelection(this.selectedDocIds, id);
    saveStoredSelection(this.selectedDocIds, this.knownDocIds);
  }

  selectAllDocuments(): void {
    this.selectedDocIds = selectAllDocs(this.documents);
    saveStoredSelection(this.selectedDocIds, this.knownDocIds);
  }

  selectNoDocuments(): void {
    this.selectedDocIds = selectNoDocs();
    saveStoredSelection(this.selectedDocIds, this.knownDocIds);
  }

  async init(): Promise<void> {
    if (this.hydrated) return;
    if (this.initPromise) return this.initPromise;
    this.initPromise = this.doInit();
    try {
      await this.initPromise;
    } finally {
      this.initPromise = null;
    }
  }

  private async doInit(): Promise<void> {
    this.hydrated = true;
    const stored = loadStoredSelection();
    this.selectedDocIds = stored.selected;
    this.knownDocIds = stored.known;

    try {
      const [localDocs, localChunks, localModel, localVocab] = await Promise.all([
        listRagDocuments(),
        listAllRagChunks(),
        getRagModelFile('model.onnx'),
        getRagModelFile('vocab.txt'),
      ]);

      this.index.clear();
      this.chunkMap.clear();
      for (const c of localChunks) {
        this.chunkMap.set(c.id, c);
        this.index.add(c.id, { data: new Int8Array(c.vector), scale: c.scale });
      }

      let modelBytes: ArrayBuffer | null =
        localModel && localModel.data instanceof ArrayBuffer ? localModel.data : null;
      let vocabText: string | null =
        localVocab && typeof localVocab.data === 'string' ? localVocab.data : null;
      this.modelFileName = localModel?.name ?? null;
      this.vocabFileName = localVocab?.name ?? null;

      // Sync with bmoe-server's host-shared RAG store when available.
      try {
        const remote = await fetchServerRagDocuments();
        this.serverSynced = true;

        // Transparent one-time migration: push any local IndexedDB docs not yet on the server.
        const serverIds = new Set(remote.documents.map((d) => d.id));
        let mergedDocs = remote.documents;
        if (localDocs.length > 0) {
          const chunksByDoc = new Map<string, RagChunkRecord[]>();
          for (const c of localChunks) {
            const arr = chunksByDoc.get(c.documentId) ?? [];
            arr.push(c);
            chunksByDoc.set(c.documentId, arr);
          }
          for (const doc of localDocs) {
            if (!serverIds.has(doc.id)) {
              const docChunks = chunksByDoc.get(doc.id) ?? [];
              if (docChunks.length > 0) {
                const up = await uploadServerRagDocument(doc, docChunks);
                mergedDocs = up.documents;
                serverIds.add(doc.id);
              }
            }
          }
        }
        this.applyDocuments(mergedDocs);

        // Sync ONNX embedding model & vocab between desktop and server so remote browsers
        // automatically download them once and cache locally.
        const mStatus = remote.model;
        if (mStatus.hasModel) {
          const needDownload =
            !modelBytes || (mStatus.modelUpdatedAt > 0 && (localModel?.updatedAt ?? 0) < mStatus.modelUpdatedAt);
          if (needDownload) {
            const downloaded = await downloadServerRagModel();
            modelBytes = downloaded;
            this.modelFileName = mStatus.modelName || 'model.onnx';
            await saveRagModelFile({
              key: 'model.onnx',
              name: this.modelFileName,
              data: downloaded,
              size: downloaded.byteLength,
              updatedAt: mStatus.modelUpdatedAt || Date.now(),
            });
          } else {
            this.modelFileName = mStatus.modelName || this.modelFileName;
          }
        } else if (modelBytes) {
          void uploadServerRagModel(modelBytes, this.modelFileName || 'model.onnx').catch(() => {});
        }

        if (mStatus.hasVocab) {
          const needDownload =
            !vocabText || (mStatus.vocabUpdatedAt > 0 && (localVocab?.updatedAt ?? 0) < mStatus.vocabUpdatedAt);
          if (needDownload) {
            const downloaded = await downloadServerRagVocab();
            vocabText = downloaded;
            this.vocabFileName = mStatus.vocabName || 'vocab.txt';
            await saveRagModelFile({
              key: 'vocab.txt',
              name: this.vocabFileName,
              data: downloaded,
              size: downloaded.length,
              updatedAt: mStatus.vocabUpdatedAt || Date.now(),
            });
          } else {
            this.vocabFileName = mStatus.vocabName || this.vocabFileName;
          }
        } else if (vocabText) {
          void uploadServerRagVocab(vocabText, this.vocabFileName || 'vocab.txt').catch(() => {});
        }
      } catch {
        // Offline / unit tests: fall back gracefully to local IndexedDB documents.
        this.serverSynced = false;
        this.applyDocuments(localDocs);
      }

      if (modelBytes && vocabText) {
        await this.loadEmbedder(modelBytes, vocabText);
      }
    } catch (e) {
      this.errorMessage = e instanceof Error ? e.message : String(e);
    }
  }

  private async loadEmbedder(modelBytes: ArrayBuffer, vocabText: string): Promise<void> {
    this.loadingModel = true;
    this.errorMessage = '';
    try {
      await this.embedder.load(modelBytes, vocabText);
      this.modelReady = this.embedder.isReady();
    } catch (e) {
      this.modelReady = false;
      this.errorMessage = e instanceof Error ? e.message : String(e);
    } finally {
      this.loadingModel = false;
    }
  }

  async importModelFile(file: File): Promise<boolean> {
    this.errorMessage = '';
    this.statusMessage = '';
    try {
      const buf = await file.arrayBuffer();
      const now = Date.now();
      await saveRagModelFile({
        key: 'model.onnx',
        name: file.name,
        data: buf,
        size: buf.byteLength,
        updatedAt: now,
      });
      this.modelFileName = file.name;
      // Host on bmoe-server so remote browsers get it automatically.
      try {
        await uploadServerRagModel(buf, file.name);
        this.serverSynced = true;
      } catch {
        // keep local cache even if server upload fails
      }
      const vocabRec = await getRagModelFile('vocab.txt');
      if (vocabRec && typeof vocabRec.data === 'string') {
        await this.loadEmbedder(buf, vocabRec.data);
      }
      return true;
    } catch (e) {
      this.errorMessage = e instanceof Error ? e.message : String(e);
      return false;
    }
  }

  async importVocabFile(file: File): Promise<boolean> {
    this.errorMessage = '';
    this.statusMessage = '';
    try {
      const text = await file.text();
      const now = Date.now();
      await saveRagModelFile({
        key: 'vocab.txt',
        name: file.name,
        data: text,
        size: text.length,
        updatedAt: now,
      });
      this.vocabFileName = file.name;
      try {
        await uploadServerRagVocab(text, file.name);
        this.serverSynced = true;
      } catch {
        // keep local cache even if server upload fails
      }
      const modelRec = await getRagModelFile('model.onnx');
      if (modelRec && modelRec.data instanceof ArrayBuffer) {
        await this.loadEmbedder(modelRec.data, text);
      }
      return true;
    } catch (e) {
      this.errorMessage = e instanceof Error ? e.message : String(e);
      return false;
    }
  }

  async ingestDocument(
    file: File,
  ): Promise<{ ok: boolean; errorCode?: 'model_not_ready' | 'unsupported_doc' | 'unsupported_type' | 'empty' | 'failed' }> {
    this.errorMessage = '';
    this.statusMessage = '';
    const check = checkSupportedRagFile(file.name, file.type);
    if (!check.ok) {
      return { ok: false, errorCode: check.reason };
    }
    if (!this.isReady) {
      return { ok: false, errorCode: 'model_not_ready' };
    }

    this.indexing = true;
    try {
      let drafts;
      if (check.sourceType === 'PDF') {
        const pages = await extractPdfPages(await file.arrayBuffer());
        drafts = chunkPdfPages(file.name, pages);
      } else {
        const text = await file.text();
        drafts = chunkPlainText(file.name, text);
      }

      if (drafts.length === 0) {
        return { ok: false, errorCode: 'empty' };
      }

      const docId = `rag-${Date.now()}-${Math.random().toString(36).slice(2, 8)}`;
      const records: RagChunkRecord[] = [];
      for (const d of drafts) {
        const vec = await this.embedder.embed(d.text);
        const q = quantizeInt8(vec);
        const raw = new ArrayBuffer(q.data.byteLength);
        new Int8Array(raw).set(q.data);
        const rec: RagChunkRecord = {
          id: `${docId}#${d.chunkIndex}`,
          documentId: docId,
          chunkIndex: d.chunkIndex,
          text: d.text,
          sourceFileName: d.sourceFileName,
          sourceType: d.sourceType,
          pageNumber: d.pageNumber,
          startLine: d.startLine,
          endLine: d.endLine,
          citationAnchor: d.citationAnchor,
          vector: raw,
          scale: q.scale,
        };
        records.push(rec);
      }

      const doc: RagDocumentRecord = {
        id: docId,
        fileName: file.name,
        sourceType: check.sourceType,
        chunkCount: records.length,
        createdAt: Date.now(),
      };
      await saveRagDocumentWithChunks(doc, records);

      let nextDocs = [doc, ...this.documents];
      try {
        const up = await uploadServerRagDocument(doc, records);
        this.serverSynced = true;
        if (Array.isArray(up.documents)) nextDocs = up.documents;
      } catch {
        // Keep local IndexedDB copy if server is unreachable.
      }

      for (const rec of records) {
        this.chunkMap.set(rec.id, rec);
        this.index.add(rec.id, { data: new Int8Array(rec.vector), scale: rec.scale });
      }
      this.applyDocuments(nextDocs);
      return { ok: true };
    } catch (e) {
      this.errorMessage = e instanceof Error ? e.message : String(e);
      return { ok: false, errorCode: 'failed' };
    } finally {
      this.indexing = false;
    }
  }

  async removeDocument(documentId: string): Promise<void> {
    this.errorMessage = '';
    try {
      if (this.serverSynced) {
        await deleteServerRagDocument(documentId).catch(() => {});
      }
      const removedIds = await deleteRagDocument(documentId);
      for (const cid of removedIds) {
        this.chunkMap.delete(cid);
        this.index.remove(cid);
      }
      for (const [cid, c] of this.chunkMap.entries()) {
        if (c.documentId === documentId) {
          this.chunkMap.delete(cid);
          this.index.remove(cid);
        }
      }
      this.applyDocuments(this.documents.filter((d) => d.id !== documentId));
    } catch (e) {
      this.errorMessage = e instanceof Error ? e.message : String(e);
    }
  }

  /**
   * Retrieves top-k relevant chunks for a user prompt and splices them into the prompt with
   * citations. Respects includeDocuments and selectedDocIds: skips RAG completely when
   * includeDocuments is OFF or 0 documents are selected.
   */
  async retrieveForPrompt(
    userPrompt: string,
    topK = 4,
    onStatus?: (status: string) => void,
  ): Promise<{ prompt: string; chunks: RetrievedChunk[] }> {
    const docIds = effectiveSearchDocIds(this.includeDocuments, this.documents, this.selectedDocIds);
    if (!docIds || !this.isReady || !userPrompt.trim()) {
      return { prompt: userPrompt, chunks: [] };
    }

    const docSet = new Set(docIds);
    const activeNames = this.documents.filter((d) => docSet.has(d.id)).map((d) => d.fileName);
    onStatus?.(formatSearchingStatus(activeNames));

    try {
      const queryVec = await this.embedder.embed(userPrompt);
      let chunks: RetrievedChunk[] = [];

      if (this.serverSynced) {
        try {
          chunks = await searchServerRag(queryVec, {
            topK,
            minScore: MIN_SIMILARITY_SCORE,
            docIds,
          });
        } catch {
          chunks = this.searchLocal(queryVec, topK, docSet);
        }
      } else {
        chunks = this.searchLocal(queryVec, topK, docSet);
      }

      onStatus?.(formatFoundStatus(chunks));
      return { prompt: spliceRagPrompt(userPrompt, chunks), chunks };
    } catch {
      onStatus?.('');
      return { prompt: userPrompt, chunks: [] };
    }
  }

  private searchLocal(queryVec: Float32Array, topK: number, docSet: ReadonlySet<string>): RetrievedChunk[] {
    if (this.index.size === 0) return [];
    const candidateK = Math.min(this.index.size, Math.max(topK * 8, 32));
    const hits = this.index.search(queryVec, candidateK);
    const chunks: RetrievedChunk[] = [];
    for (const hit of hits) {
      if (hit.score < MIN_SIMILARITY_SCORE) continue;
      const rec = this.chunkMap.get(hit.id);
      if (!rec || !docSet.has(rec.documentId)) continue;
      chunks.push({
        id: rec.id,
        documentId: rec.documentId,
        text: rec.text,
        sourceFileName: rec.sourceFileName,
        sourceType: rec.sourceType,
        pageNumber: rec.pageNumber,
        startLine: rec.startLine,
        endLine: rec.endLine,
        citationAnchor: rec.citationAnchor,
        score: hit.score,
      });
      if (chunks.length >= topK) break;
    }
    return chunks;
  }
}

export const rag = new RagStore();
