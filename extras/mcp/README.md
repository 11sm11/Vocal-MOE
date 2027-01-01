# Optional MCP servers

Two local MCP stdio servers for Vocal MOE:

- **[agentmem.py](agentmem.py)** stores versioned memories in SQLite with FTS5 full-text search. When it is connected, Vocal MOE's sidebar **Memories** button (beta 1.64 and later) automatically reads and edits these memories. Requires Python 3.8+ with SQLite FTS5; no extra packages.
- **[chat_rag_mcp.py](chat_rag_mcp.py)** provides semantic search over saved Vocal MOE conversations. It reuses the 384-dimensional ONNX embedding model and `vocab.txt` used by Vocal MOE's document search.

## Prepare the files

1. Copy `agentmem.py` and/or `chat_rag_mcp.py` to a folder on the computer running Vocal MOE, for example `C:\mcp` on Windows or `/opt/vocal-moe-mcp` on Linux. Use the actual folder in the paths below.
2. For `chat_rag_mcp.py`, install its dependencies:

   ```sh
   python -m pip install numpy onnxruntime
   ```

   On Linux and macOS, use `python3` in place of `python` if that is how Python is installed.
3. `chat_rag_mcp.py` needs these two files:

   ```text
   <Vocal MOE data folder>/rag/model/model.onnx
   <Vocal MOE data folder>/rag/model/vocab.txt
   ```

   The embedding model must accept `input_ids`, `attention_mask`, and `token_type_ids` and return 384-dimensional token embeddings. The vocabulary must be a BERT WordPiece `vocab.txt`.

### Default data folders

| Platform | Vocal MOE data folder |
| --- | --- |
| Windows | `%LOCALAPPDATA%\BigMoeOnEdge` |
| Linux | `~/.local/share/bigmoeonedge` (or `$XDG_DATA_HOME/bigmoeonedge` if set) |
| macOS | `~/Library/Application Support/BigMoeOnEdge` |

`chat_rag_mcp.py` reads conversations from `<data folder>/agent/conversations/*.json` and saves its index to `<data folder>/rag/chat_index.json`. Searching automatically indexes new or changed conversations and removes deleted ones from the index.

## Add the servers in Vocal MOE

Open **Settings → Tools → MCP**. Add each server separately as described below.

### Add agentmem.py

1. Click **Add MCP server** and use the **Form** mode.
2. Fill in the fields:

   | Field | Value |
   | --- | --- |
   | **Name** | `agent-mem` |
   | **Command** | `python` (Windows) or `python3` (Linux/macOS) |
   | Arguments: **Script path** | The full path to the script, for example `C:\mcp\agentmem.py` or `/opt/vocal-moe-mcp/agentmem.py`. Alternatively, click **Upload script** and choose `agentmem.py`. |
   | Arguments: **Extra arguments** | Leave empty. |
   | Env vars: **Environment variables (KEY=VALUE, one per line)** | Leave empty to use the default database, or enter `AGENTMEM_DB=C:\mcp-data\mem.db`. |
   | Trust level: **Trust** | **Ask before running**. Choose **Read-only (no approval card)** only if you want the model to save and delete memories without asking first, including in plain chat. |

3. Leave **Prefix tool names with server name** off, and leave **HTTP URL (instead of command)** empty.
4. Click **Save**, then **Reload MCP**.
5. Open the sidebar **Memories** button. The dialog should now show the memories stored by `agent-mem`.

### Add chat_rag_mcp.py

1. Click **Add MCP server** again and use the **Form** mode.
2. Fill in the fields:

   | Field | Value |
   | --- | --- |
   | **Name** | `chat_rag` |
   | **Command** | The same Python interpreter used to install `numpy` and `onnxruntime`: `python` on Windows or `python3` on Linux/macOS. |
   | Arguments: **Script path** | The full path to the script, for example `C:\mcp\chat_rag_mcp.py` or `/opt/vocal-moe-mcp/chat_rag_mcp.py`. Alternatively, click **Upload script** and choose `chat_rag_mcp.py`. |
   | Arguments: **Extra arguments** | Leave empty. |
   | Env vars: **Environment variables (KEY=VALUE, one per line)** | Leave empty for the default Vocal MOE data folder. For a custom data folder, enter `VOCALMOE_DATA_DIR=C:\mcp-data\vocal-moe`. |
   | Trust level: **Trust** | **Read-only (no approval card)** lets the model search past conversations directly, including in plain chat. **Ask before running** asks for approval before each tool call. |

3. Leave **Prefix tool names with server name** off, and leave **HTTP URL (instead of command)** empty.
4. If you have many conversations, optionally set **Timeout (ms, optional)** to `120000` to give the first indexing run more time (the default is 30 seconds).
5. Click **Save**, then **Reload MCP**. Make sure both servers are enabled.
6. In a chat, ask the assistant to build the conversation index or search your past conversations.

Enter absolute paths in the environment fields; the configuration stores these values as written and does not expand variables such as `%LOCALAPPDATA%`. After changing any setting, click **Save** and **Reload MCP**.

## Alternative: edit mcp.json

You can add one or both servers directly to `mcp.json` in Vocal MOE's data folder (or the file given by `--mcp-servers-config`). Merge these entries into the existing `mcpServers` object, replacing the paths with your own, then click **Reload MCP** in **Settings → Tools → MCP**.

```json
{
  "mcpServers": {
    "agent-mem": {
      "command": "python3",
      "args": ["/opt/vocal-moe-mcp/agentmem.py"],
      "env": {},
      "prefix": false
    },
    "chat_rag": {
      "command": "python3",
      "args": ["/opt/vocal-moe-mcp/chat_rag_mcp.py"],
      "env": {},
      "prefix": false,
      "timeout_ms": 120000
    }
  }
}
```

On Windows, use `python` and escape backslashes in JSON, for example `"C:\\mcp\\agentmem.py"`.

## Environment variables

All are optional.

| Script | Variable | Default | Purpose |
| --- | --- | --- | --- |
| `agentmem.py` | `AGENTMEM_DB` | `~/.agentmem/mem.db` | Path to the SQLite memory database. |
| `chat_rag_mcp.py` | `VOCALMOE_DATA_DIR` | Platform data folder above | Base folder containing `agent/conversations` and `rag`. |
| `chat_rag_mcp.py` | `CHAT_RAG_CONVERSATIONS` | `<base>/agent/conversations` | Folder containing saved conversation JSON files. |
| `chat_rag_mcp.py` | `CHAT_RAG_DIR` | `<base>/rag` | Folder containing `model/model.onnx`, `model/vocab.txt`, and `chat_index.json`. |

`LOCALAPPDATA` (Windows) and `XDG_DATA_HOME` (Linux) determine the default data folder when `VOCALMOE_DATA_DIR` is not set.

## Tools

### agentmem.py

Use a chatter's name (for example `alex`) as the namespace for that person's memories, `household` for shared memories, or `chatter` for a generic individual chatter. Writing to an existing key in the same namespace keeps the previous version in history.

| Tool | Purpose |
| --- | --- |
| `memory_write` | Save a memory. |
| `memory_search` | Full-text search memories. |
| `memory_list` | List memories, optionally by namespace. |
| `memory_history` | Show all versions of a keyed memory. |
| `memory_restore` | Restore an earlier version. |
| `memory_forget` | Soft-delete a keyed memory. |
| `memory_delete` | Permanently delete a memory by id. |
| `memory_namespaces` | List namespaces and their active memory counts. |

Run `python agentmem.py --stats` to print memory counts by namespace.

### chat_rag_mcp.py

| Tool | Purpose |
| --- | --- |
| `search_chat_rag` | Semantic search over past conversations; refreshes the index automatically. |
| `index_chat_rag` | Index new or changed conversations, or rebuild everything with `force=true`. |
| `recompile_chat_rag` | Rebuild the entire index. |
| `rag_status` | Show index statistics and the paths in use. |
