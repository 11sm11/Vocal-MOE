// HTTP client for bmoe-server's host-shared RAG endpoints (/api/rag/...).
// Uses the same API-key auth headers as lib/api.ts so desktop WebView2 and remote browsers
// share the exact same document library and ONNX embedding model/vocab.

import { failed, request } from '../api';
import { auth } from '../auth';
import type { RetrievedChunk } from './ragPrompt';
import type { RagChunkRecord, RagDocumentRecord } from './ragStore';

export interface RagServerModelStatus {
  hasModel: boolean;
  modelName: string;
  modelSize: number;
  modelUpdatedAt: number;
  hasVocab: boolean;
  vocabName: string;
  vocabSize: number;
  vocabUpdatedAt: number;
}

export interface RagDocumentsResponse {
  documents: RagDocumentRecord[];
  model: RagServerModelStatus;
}

export function int8BufferToBase64(buf: ArrayBuffer): string {
  const bytes = new Uint8Array(buf);
  let binary = '';
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode(...bytes.subarray(i, i + chunk));
  }
  return btoa(binary);
}

export async function fetchServerRagDocuments(): Promise<RagDocumentsResponse> {
  return request<RagDocumentsResponse>('GET', 'api/rag/documents');
}

export async function uploadServerRagDocument(
  doc: RagDocumentRecord,
  chunks: RagChunkRecord[],
): Promise<{ ok: boolean; documents: RagDocumentRecord[] }> {
  const payload = {
    document: doc,
    chunks: chunks.map((c) => ({
      id: c.id,
      documentId: c.documentId,
      chunkIndex: c.chunkIndex,
      text: c.text,
      sourceFileName: c.sourceFileName,
      sourceType: c.sourceType,
      pageNumber: c.pageNumber,
      startLine: c.startLine,
      endLine: c.endLine,
      citationAnchor: c.citationAnchor,
      vectorB64: int8BufferToBase64(c.vector),
      scale: c.scale,
    })),
  };
  return request<{ ok: boolean; documents: RagDocumentRecord[] }>('POST', 'api/rag/documents', payload);
}

export async function deleteServerRagDocument(id: string): Promise<{ ok: boolean; removed: boolean }> {
  return request<{ ok: boolean; removed: boolean }>('DELETE', `api/rag/documents/${encodeURIComponent(id)}`);
}

export async function searchServerRag(
  vector: Float32Array | readonly number[],
  opts?: { topK?: number; minScore?: number; docIds?: string[] },
): Promise<RetrievedChunk[]> {
  const body: Record<string, unknown> = {
    vector: Array.from(vector),
    topK: opts?.topK ?? 4,
    minScore: opts?.minScore ?? 0.2,
  };
  if (opts?.docIds !== undefined) {
    body.docIds = opts.docIds;
  }
  const res = await request<{ hits: RetrievedChunk[] }>('POST', 'api/rag/search', body);
  return Array.isArray(res?.hits) ? res.hits : [];
}

export async function uploadServerRagModel(bytes: ArrayBuffer, name: string): Promise<RagServerModelStatus> {
  const headers: Record<string, string> = {
    ...auth.headers(),
    'Content-Type': 'application/octet-stream',
  };
  const res = await fetch(`api/rag/model?name=${encodeURIComponent(name)}`, {
    method: 'POST',
    headers,
    body: bytes,
  });
  if (!res.ok) throw await failed(res);
  const data = (await res.json()) as { model: RagServerModelStatus };
  return data.model;
}

export async function downloadServerRagModel(): Promise<ArrayBuffer> {
  const res = await fetch('api/rag/model', { headers: auth.headers() });
  if (!res.ok) throw await failed(res);
  return res.arrayBuffer();
}

export async function uploadServerRagVocab(text: string, name: string): Promise<RagServerModelStatus> {
  const headers: Record<string, string> = {
    ...auth.headers(),
    'Content-Type': 'application/octet-stream',
  };
  const res = await fetch(`api/rag/vocab?name=${encodeURIComponent(name)}`, {
    method: 'POST',
    headers,
    body: new TextEncoder().encode(text),
  });
  if (!res.ok) throw await failed(res);
  const data = (await res.json()) as { model: RagServerModelStatus };
  return data.model;
}

export async function downloadServerRagVocab(): Promise<string> {
  const res = await fetch('api/rag/vocab', { headers: auth.headers() });
  if (!res.ok) throw await failed(res);
  return res.text();
}
