#!/usr/bin/env python3
"""
agent-mem - local-first memory server for MCP agents.

Zero dependencies (Python 3.8+ stdlib). Storage: SQLite + FTS5.
Database: ~/.agentmem/mem.db (override with the AGENTMEM_DB environment variable).
Run as an MCP stdio server:  python3 agentmem.py
Inspect:                      python3 agentmem.py --stats

Features
  - namespaces per agent / project / chatter
  - stable keys with versioned writes (history + restore)
  - full-text search (FTS5, BM25 ranked) with LIKE fallback
  - soft delete (forget) + hard delete

Namespace convention
  - Per-chatter memories: the chatter's name (e.g. 'alex')
  - Shared memories: 'household'
  - Generic individual chatter: 'chatter'
"""
import json
import os
import re
import sqlite3
import sys
import time

SERVER_NAME = "agent-mem"
SERVER_VERSION = "0.1.0"
DEFAULT_PROTOCOL = "2024-11-05"

DB_PATH = os.environ.get("AGENTMEM_DB") or os.path.join(
    os.path.expanduser("~"), ".agentmem", "mem.db"
)


# ---------------------------------------------------------------- storage
def connect():
    d = os.path.dirname(DB_PATH)
    if d and not os.path.isdir(d):
        os.makedirs(d, exist_ok=True)
    con = sqlite3.connect(DB_PATH, timeout=10)
    con.row_factory = sqlite3.Row
    con.execute("PRAGMA journal_mode=WAL")
    con.execute("PRAGMA foreign_keys=ON")
    init_schema(con)
    return con


def init_schema(con):
    con.executescript(
        """
        CREATE TABLE IF NOT EXISTS memories (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            ns          TEXT NOT NULL DEFAULT 'default',
            key         TEXT,
            version     INTEGER NOT NULL DEFAULT 1,
            content     TEXT NOT NULL,
            tags        TEXT NOT NULL DEFAULT '',
            created_at  TEXT NOT NULL,
            superseded  INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS idx_mem_ns_key ON memories(ns, key, version);
        CREATE INDEX IF NOT EXISTS idx_mem_active ON memories(ns, superseded);

        CREATE VIRTUAL TABLE IF NOT EXISTS mem_fts USING fts5(
            content, tags, key,
            ns UNINDEXED, mem_id UNINDEXED,
            tokenize = 'porter unicode61'
        );
        """
    )
    con.commit()


def now():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def _fts_delete(con, mem_id):
    con.execute("DELETE FROM mem_fts WHERE mem_id = ?", (mem_id,))


def _fts_insert(con, ns, mem_id, key, content, tags):
    con.execute(
        "INSERT INTO mem_fts(content, tags, key, ns, mem_id) VALUES (?,?,?,?,?)",
        (content, tags or "", key or "", ns, mem_id),
    )


def norm_tags(tags):
    if tags is None:
        return ""
    if isinstance(tags, str):
        return ",".join(t.strip() for t in tags.split(",") if t.strip())
    return ",".join(str(t).strip() for t in tags if str(t).strip())


def write(ns, content, key=None, tags=None):
    ns = (ns or "default").strip() or "default"
    tags = norm_tags(tags)
    con = connect()
    with con:
        prev = con.execute(
            "SELECT id, version FROM memories WHERE ns=? AND key=? AND superseded=0 "
            "AND key IS NOT NULL ORDER BY version DESC LIMIT 1",
            (ns, key),
        ).fetchone()
        version = 1
        if prev:
            version = prev["version"] + 1
            con.execute("UPDATE memories SET superseded=1 WHERE id=?", (prev["id"],))
            _fts_delete(con, prev["id"])
        cur = con.execute(
            "INSERT INTO memories(ns, key, version, content, tags, created_at, superseded)"
            " VALUES (?,?,?,?,?,?,0)",
            (ns, key, version, content, tags, now()),
        )
        mem_id = cur.lastrowid
        _fts_insert(con, ns, mem_id, key, content, tags)
    con.close()
    return {"id": mem_id, "ns": ns, "key": key, "version": version, "superseded_prev": bool(prev)}


def fetch(mem_id):
    con = connect()
    row = con.execute("SELECT * FROM memories WHERE id=?", (mem_id,)).fetchone()
    con.close()
    return dict(row) if row else None


def _fmt(row):
    out = {
        "id": row["id"],
        "ns": row["ns"],
        "key": row["key"],
        "version": row["version"],
        "content": row["content"],
        "created_at": row["created_at"],
    }
    if row["tags"]:
        out["tags"] = row["tags"].split(",")
    if row["superseded"]:
        out["superseded"] = True
    return out


_UNSAFE = re.compile(r'[^\w\s"\'\-]', re.UNICODE)


def _sanitize_query(q):
    q = _UNSAFE.sub(" ", q or "")
    toks = [t for t in q.split() if t.strip()]
    return " ".join(toks)


def _fts_match(con, expr, ns, limit, include_superseded):
    sql = (
        "SELECT m.* FROM mem_fts f JOIN memories m ON m.id = f.mem_id "
        "WHERE mem_fts MATCH ? "
    )
    params = [expr]
    if ns:
        sql += "AND m.ns = ? "
        params.append(ns)
    if not include_superseded:
        sql += "AND m.superseded = 0 "
    sql += "ORDER BY bm25(mem_fts) LIMIT ?"
    params.append(limit)
    try:
        return con.execute(sql, params).fetchall()
    except sqlite3.OperationalError:
        return []


def search(query, ns=None, limit=10, include_superseded=False):
    """Search memories. Tries strict AND match first, then OR (still BM25
    ranked), then plain substring. Question-style queries ('where is the
    deploy region?') therefore still find the right note."""
    limit = max(1, min(int(limit or 10), 50))
    toks = [t for t in _sanitize_query(query).split() if len(t) > 1]
    con = connect()
    rows, seen = [], set()
    if toks:
        quoted = ['"%s"' % t.replace('"', "") for t in toks]
        for expr in (" ".join(quoted), " OR ".join(quoted)):
            for r in _fts_match(con, expr, ns, limit, include_superseded):
                if r["id"] not in seen:
                    seen.add(r["id"])
                    rows.append(r)
            if len(rows) >= limit:
                break
    if not rows and toks:
        sql = "SELECT * FROM memories WHERE 1=1 "
        params = []
        for t in toks:
            sql += "AND content LIKE ? "
            params.append("%" + t + "%")
        if ns:
            sql += "AND ns = ? "
            params.append(ns)
        if not include_superseded:
            sql += "AND superseded = 0 "
        sql += "ORDER BY id DESC LIMIT ?"
        params.append(limit)
        rows = con.execute(sql, params).fetchall()
    con.close()
    return [_fmt(r) for r in rows[:limit]]


def list_memories(ns=None, limit=50, include_superseded=False):
    limit = max(1, min(int(limit or 50), 200))
    sql = "SELECT * FROM memories WHERE 1=1 "
    params = []
    if ns:
        sql += "AND ns = ? "
        params.append(ns)
    if not include_superseded:
        sql += "AND superseded = 0 "
    sql += "ORDER BY id DESC LIMIT ?"
    params.append(limit)
    con = connect()
    rows = con.execute(sql, params).fetchall()
    con.close()
    return [_fmt(r) for r in rows]


def history(key, ns="default"):
    con = connect()
    rows = con.execute(
        "SELECT * FROM memories WHERE ns=? AND key=? ORDER BY version",
        (ns or "default", key),
    ).fetchall()
    con.close()
    return [_fmt(r) for r in rows]


def restore(key, version, ns="default"):
    """Make an old version the active one (append-only: creates a new version)."""
    con = connect()
    row = con.execute(
        "SELECT * FROM memories WHERE ns=? AND key=? AND version=?",
        (ns or "default", key, int(version)),
    ).fetchone()
    con.close()
    if not row:
        return None
    return write(ns, row["content"], key=key, tags=row["tags"])


def forget(key, ns="default"):
    con = connect()
    with con:
        rows = con.execute(
            "SELECT id FROM memories WHERE ns=? AND key=? AND superseded=0",
            (ns or "default", key),
        ).fetchall()
        for r in rows:
            con.execute("UPDATE memories SET superseded=1 WHERE id=?", (r["id"],))
            _fts_delete(con, r["id"])
    con.close()
    return len(rows)


def delete(mem_id):
    con = connect()
    with con:
        cur = con.execute("DELETE FROM memories WHERE id=?", (int(mem_id),))
        _fts_delete(con, int(mem_id))
    con.close()
    return cur.rowcount


def namespaces():
    con = connect()
    rows = con.execute(
        "SELECT ns, COUNT(*) c FROM memories WHERE superseded=0 GROUP BY ns ORDER BY c DESC"
    ).fetchall()
    con.close()
    return [{"ns": r["ns"], "active": r["c"]} for r in rows]


# ---------------------------------------------------------------- tools

WRITE_DESCRIPTION = (
    "Save a memory to a namespace. Use a chatter's name (e.g. 'alex') for that "
    "person's memories, 'household' for shared memories, or 'chatter' for a generic "
    "individual chatter. Writing with an existing key in the same namespace creates "
    "a new version and keeps the previous one in history."
)

SEARCH_DESCRIPTION = (
    "Full-text search across stored memories (BM25 ranked), optionally restricted "
    "to one namespace."
)

LIST_DESCRIPTION = (
    "List recent memories, optionally filtered by namespace."
)

HISTORY_DESCRIPTION = (
    "Show all versions of a keyed memory, oldest first."
)

RESTORE_DESCRIPTION = (
    "Restore a previous version of a keyed memory by saving it as a new active "
    "version."
)

FORGET_DESCRIPTION = (
    "Soft-delete a keyed memory by marking it superseded. It can be restored with "
    "memory_restore."
)

DELETE_DESCRIPTION = (
    "Permanently delete a memory by id, including its full-text search entry."
)

NAMESPACES_DESCRIPTION = (
    "List all namespaces and the number of active memories in each."
)

TOOLS = [
    {
        "name": "memory_write",
        "description": WRITE_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {
                "content": {"type": "string", "description": "The text to remember."},
                "ns": {"type": "string", "description": "Namespace (project or agent id). Default 'default'."},
                "key": {"type": "string", "description": "Optional stable key, e.g. 'deploy.region'."},
                "tags": {
                    "type": "array",
                    "items": {"type": "string"},
                    "description": "Optional tags for filtering.",
                },
            },
            "required": ["content"],
        },
    },
    {
        "name": "memory_search",
        "description": SEARCH_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {
                "query": {"type": "string"},
                "ns": {"type": "string", "description": "Restrict to one namespace."},
                "limit": {"type": "integer", "default": 10},
            },
            "required": ["query"],
        },
    },
    {
        "name": "memory_list",
        "description": LIST_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {
                "ns": {"type": "string"},
                "limit": {"type": "integer", "default": 50},
                "include_superseded": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "name": "memory_history",
        "description": HISTORY_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {
                "key": {"type": "string"},
                "ns": {"type": "string", "default": "default"},
            },
            "required": ["key"],
        },
    },
    {
        "name": "memory_restore",
        "description": RESTORE_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {
                "key": {"type": "string"},
                "version": {"type": "integer"},
                "ns": {"type": "string", "default": "default"},
            },
            "required": ["key", "version"],
        },
    },
    {
        "name": "memory_forget",
        "description": FORGET_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {
                "key": {"type": "string"},
                "ns": {"type": "string", "default": "default"},
            },
            "required": ["key"],
        },
    },
    {
        "name": "memory_delete",
        "description": DELETE_DESCRIPTION,
        "inputSchema": {
            "type": "object",
            "properties": {"id": {"type": "integer"}},
            "required": ["id"],
        },
    },
    {
        "name": "memory_namespaces",
        "description": NAMESPACES_DESCRIPTION,
        "inputSchema": {"type": "object", "properties": {}},
    },
]


def _dispatch(name, args):
    args = args or {}
    if name == "memory_write":
        return write(args.get("ns"), args.get("content", ""), key=args.get("key"), tags=args.get("tags"))
    if name == "memory_search":
        return search(args.get("query", ""), ns=args.get("ns"), limit=args.get("limit", 10))
    if name == "memory_list":
        return list_memories(ns=args.get("ns"), limit=args.get("limit", 50), include_superseded=args.get("include_superseded", False))
    if name == "memory_history":
        return history(args.get("key", ""), ns=args.get("ns", "default"))
    if name == "memory_restore":
        return restore(args.get("key", ""), args.get("version", 1), ns=args.get("ns", "default"))
    if name == "memory_forget":
        return {"forged": forget(args.get("key", ""), ns=args.get("ns", "default"))}
    if name == "memory_delete":
        return {"deleted": delete(args.get("id", 0))}
    if name == "memory_namespaces":
        return namespaces()
    return {"error": "unknown tool: %s" % name}


# ---------------------------------------------------------------- MCP stdio
def _send(msg):
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def _result(req_id, result):
    _send({"jsonrpc": "2.0", "id": req_id, "result": result})


def _error(req_id, code, message):
    _send({"jsonrpc": "2.0", "id": req_id, "error": {"code": code, "message": message}})


def handle(msg):
    method = msg.get("method")
    req_id = msg.get("id")
    params = msg.get("params") or {}

    if method == "initialize":
        _result(req_id, {
            "protocolVersion": params.get("protocolVersion") or DEFAULT_PROTOCOL,
            "capabilities": {"tools": {}},
            "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
        })
    elif method == "notifications/initialized" or method == "initialized":
        pass  # notification, no response
    elif method == "tools/list":
        _result(req_id, {"tools": TOOLS})
    elif method == "tools/call":
        name = params.get("name")
        args = params.get("arguments") or {}
        try:
            out = _dispatch(name, args)
            _result(req_id, {"content": [{"type": "text", "text": json.dumps(out, indent=2)}]})
        except Exception as e:
            _result(req_id, {"content": [{"type": "text", "text": "error: %s" % e}], "isError": True})
    elif method == "ping":
        _result(req_id, {})
    elif req_id is not None:
        _error(req_id, -32601, "method not found: %s" % method)


def main():
    if "--stats" in sys.argv:
        ns = namespaces()
        print(json.dumps({"server": SERVER_NAME, "version": SERVER_VERSION, "namespaces": ns}, indent=2))
        return
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(msg, list):
            for m in msg:
                handle(m)
        else:
            handle(msg)


if __name__ == "__main__":
    main()