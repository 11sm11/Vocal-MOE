#!/usr/bin/env python3
"""
chat_rag_mcp.py - RAG search over VocalMOE conversation logs.

Uses the SAME embedding model and storage format as VocalMOE's built-in
document RAG (rag/model/model.onnx + vocab.txt, chunks stored as JSON with
base64 float vectors). Conversations live in agent/conversations/*.json.

Tools:
  search_chat_rag(query, limit)  - semantic search over indexed conversations
  index_chat_rag(force)          - (re)index; picks up new/changed conversations
  recompile_chat_rag()           - force full re-index of everything
  rag_status()                   - index stats
"""

import base64
import json
import os
import re
import struct
import sys
import time
import unicodedata

import numpy as np
import onnxruntime as ort

# ---------------------------------------------------------------- paths
def default_data_dir():
    home = os.path.expanduser("~")
    if os.name == "nt":
        local = os.environ.get("LOCALAPPDATA") or os.path.join(home, "AppData", "Local")
        return os.path.join(local, "BigMoeOnEdge")
    if sys.platform == "darwin":
        return os.path.join(home, "Library", "Application Support", "BigMoeOnEdge")
    share = os.environ.get("XDG_DATA_HOME") or os.path.join(home, ".local", "share")
    return os.path.join(share, "bigmoeonedge")

def env_path(name, default):
    return os.path.expanduser(os.environ.get(name) or default)

BASE = env_path("VOCALMOE_DATA_DIR", default_data_dir())
CONV_DIR = env_path("CHAT_RAG_CONVERSATIONS", os.path.join(BASE, "agent", "conversations"))
RAG_DIR = env_path("CHAT_RAG_DIR", os.path.join(BASE, "rag"))
MODEL_PATH = os.path.join(RAG_DIR, "model", "model.onnx")
VOCAB_PATH = os.path.join(RAG_DIR, "model", "vocab.txt")
INDEX_PATH = os.path.join(RAG_DIR, "chat_index.json")

MAX_SEQ = 256          # truncate conversations at 256 tokens
CHUNK_CHARS = 1200     # ~1200 chars per chunk
CHUNK_OVERLAP = 200
MIN_QUERY_SCORE = 0.25 # cosine threshold for "found something"

# ---------------------------------------------------------------- vocab
_vocab = None
_vocab_index = None

def load_vocab():
    global _vocab, _vocab_index
    if _vocab is not None:
        return _vocab, _vocab_index
    with open(VOCAB_PATH, encoding="utf-8") as f:
        _vocab = [line.rstrip("\n") for line in f]
    _vocab_index = {tok: i for i, tok in enumerate(_vocab)}
    return _vocab, _vocab_index

def tokenize(text):
    """BERT cased wordpiece tokenizer (pure Python)."""
    vocab, index = load_vocab()
    # normalize
    text = unicodedata.normalize("NFKD", text)
    text = "".join(c for c in text if unicodedata.category(c) != "Mn" or c == " ")
    text = text.replace("\u0085", " ").replace("\u00a0", " ")

    # basic split: words, punctuation, cjk
    tokens = []
    buf = []
    for ch in text:
        if ch.isalnum() or ch in "_":
            buf.append(ch)
        else:
            if buf:
                tokens.append("".join(buf))
                buf = []
            if not ch.isspace():
                tokens.append(ch)
    if buf:
        tokens.append("".join(buf))

    ids = [index.get("[UNK]", 100)]
    for tok in tokens:
        lower = tok.lower()
        if lower in index:
            ids.append(index[lower])
            continue
        # wordpiece
        start = 0
        n = len(lower)
        while start < n:
            end = n
            found = None
            while end > start:
                piece = lower[start:end]
                if start == 0:
                    candidate = piece
                else:
                    candidate = "##" + piece
                if candidate in index:
                    found = index[candidate]
                    break
                end -= 1
            if found is None:
                ids.append(index.get("[UNK]", 100))
                start = end + 1
            else:
                ids.append(found)
                start = end
    return ids

# ---------------------------------------------------------------- embedding
_session = None

def get_session():
    global _session
    if _session is None:
        _session = ort.InferenceSession(MODEL_PATH)
    return _session

def embed(text):
    """Return (vector_b64, scale) matching VocalMOE's chunk format."""
    ids = tokenize(text)[:MAX_SEQ]
    if not ids:
        ids = [101, 102]  # [CLS] [SEP]
    attn = [1] * len(ids)
    types = [0] * len(ids)
    sess = get_session()
    out = sess.run(
        None,
        {
            "input_ids": np.array([ids], dtype=np.int64),
            "attention_mask": np.array([attn], dtype=np.int64),
            "token_type_ids": np.array([types], dtype=np.int64),
        },
    )
    hidden = out[0][0]  # (seq, 384)
    mask = np.array(attn, dtype=bool)
    vec = hidden[mask].mean(axis=0)  # mean pooling over real tokens
    vec = vec / (np.linalg.norm(vec) + 1e-9)

    # quantize to int16 like VocalMOE does
    scale = float(np.max(np.abs(vec))) / 32767.0
    if scale == 0:
        scale = 1.0
    q = np.clip(np.round(vec / scale), -32768, 32767).astype(np.int16)
    return base64.b64encode(q.tobytes()).decode("ascii"), scale

def decode_vector(b64, scale):
    raw = base64.b64decode(b64)
    return np.frombuffer(raw, dtype=np.int16).astype(np.float32) * scale

# ---------------------------------------------------------------- conversations
def load_conversations():
    """Return list of dicts: id, title, text, mtime."""
    convs = []
    if not os.path.isdir(CONV_DIR):
        return convs
    for name in sorted(os.listdir(CONV_DIR)):
        if not name.endswith(".json"):
            continue
        path = os.path.join(CONV_DIR, name)
        try:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
        except (json.JSONDecodeError, OSError):
            continue
        conv_id = data.get("id") or name[:-5]
        title = data.get("title") or ""
        items = data.get("items") or []
        parts = []
        for it in items:
            kind = it.get("kind", "")
            text = it.get("text", "")
            if not text:
                continue
            if kind == "user":
                parts.append("USER: " + text)
            elif kind == "assistant":
                parts.append("ASSISTANT: " + text)
        full = title + "\n" + "\n".join(parts)
        mtime = os.path.getmtime(path)
        convs.append({"id": conv_id, "title": title, "text": full, "mtime": mtime})
    return convs

def chunk_text(text):
    """Split into overlapping chunks of ~CHUNK_CHARS."""
    if len(text) <= CHUNK_CHARS:
        return [text] if text.strip() else []
    chunks = []
    start = 0
    while start < len(text):
        end = min(start + CHUNK_CHARS, len(text))
        chunks.append(text[start:end])
        if end >= len(text):
            break
        start = end - CHUNK_OVERLAP
    return chunks

# ---------------------------------------------------------------- index
def load_index():
    if os.path.exists(INDEX_PATH):
        try:
            with open(INDEX_PATH, encoding="utf-8") as f:
                return json.load(f)
        except (json.JSONDecodeError, OSError):
            pass
    return {"version": 1, "chunks": [], "conversations": {}}

def save_index(index):
    os.makedirs(os.path.dirname(os.path.abspath(INDEX_PATH)), exist_ok=True)
    tmp = INDEX_PATH + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(index, f, ensure_ascii=False)
    os.replace(tmp, INDEX_PATH)

def needs_reindex(index, convs):
    """True if any conversation is new, changed, or deleted since indexing."""
    indexed = index.get("conversations", {})
    if len(indexed) != len(convs):
        return True
    for c in convs:
        entry = indexed.get(c["id"])
        if entry is None or entry.get("mtime") != c["mtime"]:
            return True
    return False

def build_index(force=False):
    index = load_index()
    convs = load_conversations()
    if not force and not needs_reindex(index, convs):
        return index, convs, False

    indexed = {} if force else dict(index.get("conversations", {}))
    # drop metadata and chunks for conversations no longer present
    present_ids = {c["id"] for c in convs}
    indexed = {cid: meta for cid, meta in indexed.items() if cid in present_ids}
    if force:
        index["chunks"] = []
    else:
        changed_ids = {
            c["id"] for c in convs
            if indexed.get(c["id"]) is None or indexed[c["id"]].get("mtime") != c["mtime"]
        }
        index["chunks"] = [
            ch for ch in index.get("chunks", [])
            if ch.get("conversationId") in present_ids and ch.get("conversationId") not in changed_ids
        ]

    for c in convs:
        entry = indexed.get(c["id"])
        if not force and entry is not None and entry.get("mtime") == c["mtime"]:
            continue  # unchanged
        chunks = chunk_text(c["text"])
        new_chunks = []
        for i, chunk in enumerate(chunks):
            vec_b64, scale = embed(chunk)
            new_chunks.append({
                "id": f"{c['id']}#{i}",
                "conversationId": c["id"],
                "title": c["title"],
                "chunkIndex": i,
                "text": chunk,
                "vectorB64": vec_b64,
                "scale": scale,
            })
        index["chunks"].extend(new_chunks)
        indexed[c["id"]] = {"title": c["title"], "mtime": c["mtime"], "chunkCount": len(new_chunks)}

    index["conversations"] = indexed
    save_index(index)
    return index, convs, True

# ---------------------------------------------------------------- search
def search(query, limit=5):
    index, convs, rebuilt = build_index()
    chunks = index.get("chunks", [])
    if not chunks:
        return {"results": [], "rebuilt": rebuilt, "note": "index empty"}

    qvec_b64, qscale = embed(query)
    qvec = decode_vector(qvec_b64, qscale)

    scored = []
    for ch in chunks:
        cvec = decode_vector(ch["vectorB64"], ch["scale"])
        score = float(np.dot(qvec, cvec) / (np.linalg.norm(qvec) * np.linalg.norm(cvec) + 1e-9))
        scored.append((score, ch))
    scored.sort(key=lambda x: -x[0])

    results = []
    for score, ch in scored[:limit]:
        results.append({
            "score": round(score, 4),
            "conversationId": ch["conversationId"],
            "title": ch.get("title", ""),
            "text": ch["text"][:600],
        })
    return {"results": results, "rebuilt": rebuilt, "totalChunks": len(chunks)}

# ---------------------------------------------------------------- mcp plumbing
def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()

def result(req_id, payload):
    send({"jsonrpc": "2.0", "id": req_id, "result": payload})

def error(req_id, code, message):
    send({"jsonrpc": "2.0", "id": req_id, "error": {"code": code, "message": message}})

TOOLS = [
    {
        "name": "search_chat_rag",
        "description": "Semantic search over past conversations (RAG). Automatically indexes new and changed conversations and returns matching conversation chunks with scores.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "query": {"type": "string", "description": "What to search for (natural language)."},
                "limit": {"type": "integer", "description": "Max results (default 5)."},
            },
            "required": ["query"],
        },
    },
    {
        "name": "index_chat_rag",
        "description": "Build or refresh the conversation RAG index. Only re-embeds conversations that are new or changed since the last index. force=true re-indexes everything.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "force": {"type": "boolean", "description": "Re-index all conversations (default false = incremental)."},
            },
        },
    },
    {
        "name": "recompile_chat_rag",
        "description": "Force a full re-index of all conversations.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "rag_status",
        "description": "Show conversation RAG index stats: number of conversations indexed, chunks, index path.",
        "inputSchema": {"type": "object", "properties": {}},
    },
]

def handle_tool(name, args):
    if name == "search_chat_rag":
        query = args.get("query", "")
        limit = int(args.get("limit", 5))
        return search(query, limit)
    if name == "index_chat_rag":
        force = bool(args.get("force", False))
        index, convs, rebuilt = build_index(force=force)
        return {
            "rebuilt": rebuilt,
            "conversations": len(convs),
            "chunks": len(index.get("chunks", [])),
            "indexPath": INDEX_PATH,
        }
    if name == "recompile_chat_rag":
        t0 = time.time()
        index, convs, rebuilt = build_index(force=True)
        return {
            "rebuilt": True,
            "conversations": len(convs),
            "chunks": len(index.get("chunks", [])),
            "elapsedSeconds": round(time.time() - t0, 1),
            "indexPath": INDEX_PATH,
        }
    if name == "rag_status":
        index = load_index()
        convs = index.get("conversations", {})
        return {
            "conversationsIndexed": len(convs),
            "chunks": len(index.get("chunks", [])),
            "indexPath": INDEX_PATH,
            "conversationDir": CONV_DIR,
            "modelPath": MODEL_PATH,
        }
    return None

def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            continue
        method = msg.get("method")
        req_id = msg.get("id")
        if method == "initialize":
            result(req_id, {
                "protocolVersion": "2024-11-05",
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "chat_rag", "version": "1.0.0"},
            })
        elif method == "notifications/initialized" or method == "initialized":
            pass
        elif method == "tools/list":
            result(req_id, {"tools": TOOLS})
        elif method == "tools/call":
            params = msg.get("params", {})
            name = params.get("name", "")
            args = params.get("arguments", {}) or {}
            try:
                out = handle_tool(name, args)
                if out is None:
                    error(req_id, -32601, f"Unknown tool: {name}")
                else:
                    result(req_id, {"content": [{"type": "text", "text": json.dumps(out, ensure_ascii=False)}]})
            except Exception as e:
                error(req_id, -32603, f"{type(e).__name__}: {e}")
        elif method == "ping":
            result(req_id, {})
        elif req_id is not None:
            error(req_id, -32601, f"Unknown method: {method}")

if __name__ == "__main__":
    main()
