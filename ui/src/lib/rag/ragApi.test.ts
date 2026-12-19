import { afterEach, describe, expect, it, vi } from 'vitest';
import {
  deleteServerRagDocument,
  fetchServerRagDocuments,
  int8BufferToBase64,
  searchServerRag,
  uploadServerRagDocument,
  uploadServerRagModel,
  uploadServerRagVocab,
} from './ragApi';

describe('ragApi', () => {
  afterEach(() => {
    vi.unstubAllGlobals();
  });

  it('encodes Int8Array ArrayBuffer to base64 accurately', () => {
    const arr = new Int8Array([127, -128, 0, 1]);
    const b64 = int8BufferToBase64(arr.buffer);
    const decoded = atob(b64);
    expect(decoded.length).toBe(4);
    expect(decoded.charCodeAt(0)).toBe(127);
    expect(decoded.charCodeAt(1)).toBe(128);
    expect(decoded.charCodeAt(2)).toBe(0);
    expect(decoded.charCodeAt(3)).toBe(1);
  });

  it('lists documents and model status from GET api/rag/documents', async () => {
    const fetchMock = vi.fn().mockResolvedValue(
      new Response(
        JSON.stringify({
          documents: [{ id: 'doc-1', fileName: 'notes.md', sourceType: 'TEXT', chunkCount: 2, createdAt: 10 }],
          model: { hasModel: true, modelName: 'model.onnx', modelSize: 100, modelUpdatedAt: 1, hasVocab: true, vocabName: 'vocab.txt', vocabSize: 50, vocabUpdatedAt: 1 },
        }),
        { status: 200, headers: { 'Content-Type': 'application/json' } },
      ),
    );
    vi.stubGlobal('fetch', fetchMock);

    const res = await fetchServerRagDocuments();
    expect(fetchMock).toHaveBeenCalledWith('api/rag/documents', expect.objectContaining({ method: 'GET' }));
    expect(res.documents).toHaveLength(1);
    expect(res.model.hasModel).toBe(true);
  });

  it('posts document with base64 vectors to POST api/rag/documents', async () => {
    const fetchMock = vi.fn().mockResolvedValue(
      new Response(JSON.stringify({ ok: true, documents: [] }), { status: 200 }),
    );
    vi.stubGlobal('fetch', fetchMock);

    const vec = new Int8Array([10, 20, 30]).buffer;
    await uploadServerRagDocument(
      { id: 'doc-1', fileName: 'a.txt', sourceType: 'TEXT', chunkCount: 1, createdAt: 1 },
      [
        {
          id: 'doc-1#0',
          documentId: 'doc-1',
          chunkIndex: 0,
          text: 'hello',
          sourceFileName: 'a.txt',
          sourceType: 'TEXT',
          pageNumber: null,
          startLine: 1,
          endLine: 1,
          citationAnchor: 'a.txt#L1',
          vector: vec,
          scale: 0.01,
        },
      ],
    );

    const [url, init] = fetchMock.mock.calls[0];
    expect(url).toBe('api/rag/documents');
    expect(init.method).toBe('POST');
    const body = JSON.parse(init.body as string);
    expect(body.chunks[0].vectorB64).toBe(int8BufferToBase64(vec));
  });

  it('sends docIds filter to POST api/rag/search', async () => {
    const fetchMock = vi.fn().mockResolvedValue(
      new Response(
        JSON.stringify({
          hits: [{ id: 'doc-2#0', documentId: 'doc-2', text: 'match', sourceFileName: 'b.pdf', sourceType: 'PDF', pageNumber: 2, startLine: null, endLine: null, citationAnchor: 'b.pdf#p2', score: 0.85 }],
        }),
        { status: 200 },
      ),
    );
    vi.stubGlobal('fetch', fetchMock);

    const hits = await searchServerRag(new Float32Array([1, 0, 0]), { topK: 4, minScore: 0.2, docIds: ['doc-2'] });
    const [url, init] = fetchMock.mock.calls[0];
    expect(url).toBe('api/rag/search');
    expect(JSON.parse(init.body as string)).toEqual({
      vector: [1, 0, 0],
      topK: 4,
      minScore: 0.2,
      docIds: ['doc-2'],
    });
    expect(hits).toHaveLength(1);
    expect(hits[0].documentId).toBe('doc-2');
  });

  it('deletes document via DELETE api/rag/documents/:id', async () => {
    const fetchMock = vi.fn().mockResolvedValue(new Response(JSON.stringify({ ok: true, removed: true }), { status: 200 }));
    vi.stubGlobal('fetch', fetchMock);
    const res = await deleteServerRagDocument('doc-1');
    expect(fetchMock).toHaveBeenCalledWith('api/rag/documents/doc-1', expect.objectContaining({ method: 'DELETE' }));
    expect(res.removed).toBe(true);
  });

  it('uploads binary model and vocab with application/octet-stream', async () => {
    const fetchMock = vi.fn().mockImplementation(() =>
      Promise.resolve(
        new Response(
          JSON.stringify({ model: { hasModel: true, modelName: 'm.onnx', modelSize: 4, modelUpdatedAt: 1, hasVocab: true, vocabName: 'v.txt', vocabSize: 3, vocabUpdatedAt: 1 } }),
          { status: 200 },
        ),
      ),
    );
    vi.stubGlobal('fetch', fetchMock);

    await uploadServerRagModel(new Uint8Array([1, 2, 3, 4]).buffer, 'm.onnx');
    expect(fetchMock.mock.calls[0][0]).toBe('api/rag/model?name=m.onnx');
    expect(fetchMock.mock.calls[0][1].headers['Content-Type']).toBe('application/octet-stream');

    await uploadServerRagVocab('a\nb', 'v.txt');
    expect(fetchMock.mock.calls[1][0]).toBe('api/rag/vocab?name=v.txt');
    expect(fetchMock.mock.calls[1][1].headers['Content-Type']).toBe('application/octet-stream');
  });
});
