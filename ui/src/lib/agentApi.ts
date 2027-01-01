// Typed client for the agent's routes (docs/agent.md) and the desktop app's (docs/desktop-app.md).
import { auth } from './auth';
import { failed, request } from './api';
import {
  isBackends,
  isConnectList,
  isServing,
  isConnectResult,
  isConversation,
  isConversationList,
  isConversationSummary,
  isItem,
  isListOf,
  isProvider,
  isSkill,
  isTask,
  isWorkspace,
  type Backends,
  type ConnectList,
  type Serving,
  type ConnectResult,
  type DisconnectResult,
  type Conversation,
  type ConversationSummary,
  type Item,
  type Mode,
  type Provider,
  type ProviderDraft,
  type Skill,
  type Task,
  type TaskDraft,
  type AgentCapabilities,
  isAgentCapabilities,
  type Workspace,
} from './agent';
import { isObject } from './guards';
import { isSavedSystemPrompts, type SavedSystemPrompts } from './systemPrompts';
import {
  isMcpMemoriesResponse,
  isMemories,
  type McpMemoriesResponse,
  type McpMemoryWrite,
  type Memories,
  type MemoriesUpdate,
} from './memories';

const seg = encodeURIComponent;

/** What `POST /api/conversations` takes; `items` carries an imported history (user and assistant only). */
export interface NewConversation {
  workspace?: string | null;
  mode?: Mode;
  route?: string;
  agent?: string;
  title?: string;
  /** The person's own system prompt; '' or absent for none. */
  system?: string;
  items?: { kind: 'user' | 'assistant'; text: string; reasoning?: string }[];
}

/**
 * A conversation's system prompt exactly as the model reads it: the agent's lines where it has a
 * folder, then `own`, the person's (the conversation's `system`). `tokens` is what it takes of the
 * context (null with no model ready, or on a provider); `external` when another agent program writes its own.
 */
export interface SystemPrompt {
  text: string;
  own: string;
  tokens: number | null;
  external: boolean;
}
const isSystemPrompt = (v: unknown): v is SystemPrompt =>
  isObject(v) && typeof v.text === 'string' && typeof v.own === 'string' && (v.tokens === null || typeof v.tokens === 'number') && typeof v.external === 'boolean';

/** A preview file's bytes, as the server typed them. */
export interface PreviewFile {
  blob: Blob;
  type: string;
}

export const agentApi = {
  capabilities: () => request<AgentCapabilities>('GET', 'api/agent', undefined, isAgentCapabilities),
  workspaces: () => request<Workspace[]>('GET', 'api/workspaces', undefined, isListOf<Workspace>(isWorkspace)),
  addWorkspace: (path: string, name?: string) =>
    request<Workspace>('POST', 'api/workspaces', name ? { path, name } : { path }, isWorkspace),
  removeWorkspace: (id: string) => request<unknown>('DELETE', `api/workspaces/${seg(id)}`),

  conversations: () => request<ConversationSummary[]>('GET', 'api/conversations', undefined, isConversationList),
  searchConversations: (query: string, chatter = '') => {
    const qs = new URLSearchParams({ q: query });
    if (chatter.trim()) qs.set('chatter', chatter.trim());
    return request<ConversationSummary[]>('GET', `api/conversations/search?${qs.toString()}`, undefined, isConversationList);
  },
  conversationPins: (chatter = '') => {
    const qs = chatter.trim() ? `?chatter=${seg(chatter.trim())}` : '';
    return request<{ chatter: string; pinned: string[] }>(
      'GET',
      `api/conversations/pins${qs}`,
      undefined,
      (v): v is { chatter: string; pinned: string[] } =>
        isObject(v) && Array.isArray(v.pinned) && v.pinned.every((x) => typeof x === 'string'),
    );
  },
  setConversationPinned: (id: string, chatter: string, pinned: boolean) =>
    request<{ id: string; pinned: boolean; pinned_ids: string[] }>(
      'PUT',
      `api/conversations/${seg(id)}/pin`,
      { chatter, pinned },
      (v): v is { id: string; pinned: boolean; pinned_ids: string[] } =>
        isObject(v) && typeof v.pinned === 'boolean' && Array.isArray(v.pinned_ids),
    ),
  createConversation: (body: NewConversation) =>
    request<ConversationSummary>('POST', 'api/conversations', body, isConversationSummary),
  conversation: (id: string) => request<Conversation>('GET', `api/conversations/${seg(id)}`, undefined, isConversation),
  patchConversation: (
    id: string,
    body: { title?: string; mode?: Mode; route?: string; workspace?: string | null; agent?: string; system?: string },
  ) =>
    request<unknown>('PATCH', `api/conversations/${seg(id)}`, body),
  deleteConversation: (id: string) => request<unknown>('DELETE', `api/conversations/${seg(id)}`),
  send: (id: string, text: string, think?: boolean, images?: string[]) =>
    request<{ item: Item }>(
      'POST',
      `api/conversations/${seg(id)}/messages`,
      { text, ...(think === undefined ? {} : { think }), ...(images && images.length ? { images } : {}) },
      (v): v is { item: Item } => isObject(v) && isItem(v.item),
    ),
  edit: (id: string, item: string, text: string, images?: string[]) =>
    request<{ item: Item }>(
      'POST',
      `api/conversations/${seg(id)}/edit`,
      {
        item,
        text,
        ...(images && images.length ? { images } : {}),
      },
      (v): v is { item: Item } => isObject(v) && isItem(v.item),
    ),
  approval: (id: string, item: string, decision: 'approve' | 'deny') =>
    request<unknown>('POST', `api/conversations/${seg(id)}/approval`, { item, decision }),
  stop: (id: string) => request<unknown>('POST', `api/conversations/${seg(id)}/stop`),
  fileUrl: (id: string, path: string) => `api/conversations/${seg(id)}/file?path=${seg(path)}`,
  /** A workspace file for the preview, with the key when there is one (an iframe's own request cannot carry it). */
  async file(id: string, path: string, signal?: AbortSignal): Promise<PreviewFile> {
    const res = await fetch(agentApi.fileUrl(id, path), { headers: auth.headers(), signal });
    if (!res.ok) throw await failed(res);
    const type = res.headers.get('Content-Type') ?? '';
    return { blob: await res.blob(), type };
  },

  /** What the model reads before a conversation, exactly as sent (#625); `own` is set with patchConversation. */
  systemPrompt: (id: string) => request<SystemPrompt>('GET', `api/conversations/${seg(id)}/system`, undefined, isSystemPrompt),
  /** Host-shared saved system prompt presets and optional default system prompt for new chats. */
  systemPrompts: () => request<SavedSystemPrompts>('GET', 'api/system-prompts', undefined, isSavedSystemPrompts),
  saveSystemPrompts: (body: SavedSystemPrompts) =>
    request<SavedSystemPrompts>('PUT', 'api/system-prompts', body, isSavedSystemPrompts),

  /** Household (family) facts and per-chatter memories kept on the host. */
  memories: () => request<Memories>('GET', 'api/memories', undefined, isMemories),
  /** Changes only the fields given; answers with the full updated memories. */
  saveMemories: (body: MemoriesUpdate) => request<Memories>('PUT', 'api/memories', body, isMemories),
  mcpMemories: (ns?: string) =>
    request<McpMemoriesResponse>(
      'GET',
      ns ? `api/memories/mcp?ns=${seg(ns)}` : 'api/memories/mcp',
      undefined,
      isMcpMemoriesResponse,
    ),
  writeMcpMemory: (body: McpMemoryWrite) => request<{ ok: boolean; entry?: unknown }>('POST', 'api/memories/mcp', body),
  deleteMcpMemory: (id: number) => request<{ ok: boolean }>('DELETE', `api/memories/mcp?id=${seg(String(id))}`),
  forgetMcpMemory: (ns: string, key: string) =>
    request<{ ok: boolean }>('DELETE', `api/memories/mcp?ns=${seg(ns)}&key=${seg(key)}`),

  skills: () => request<Skill[]>('GET', 'api/skills', undefined, isListOf<Skill>(isSkill)),
  createSkill: (s: { name: string; description: string; body: string }) => request<unknown>('POST', 'api/skills', s),
  updateSkill: (name: string, s: { name: string; description: string; body: string }) =>
    request<unknown>('PUT', `api/skills/${seg(name)}`, s),
  enableSkill: (name: string, enabled: boolean) => request<unknown>('PATCH', `api/skills/${seg(name)}`, { enabled }),
  deleteSkill: (name: string) => request<unknown>('DELETE', `api/skills/${seg(name)}`),

  tasks: () => request<Task[]>('GET', 'api/tasks', undefined, isListOf<Task>(isTask)),
  createTask: (t: TaskDraft) => request<unknown>('POST', 'api/tasks', t),
  updateTask: (id: string, t: TaskDraft) => request<unknown>('PUT', `api/tasks/${seg(id)}`, t),
  deleteTask: (id: string) => request<unknown>('DELETE', `api/tasks/${seg(id)}`),
  runTask: (id: string) => request<unknown>('POST', `api/tasks/${seg(id)}/run`),

  providers: () => request<Provider[]>('GET', 'api/providers', undefined, isListOf<Provider>(isProvider)),
  createProvider: (p: ProviderDraft) => request<unknown>('POST', 'api/providers', p),
  updateProvider: (id: string, p: ProviderDraft) => request<unknown>('PUT', `api/providers/${seg(id)}`, p),
  deleteProvider: (id: string) => request<unknown>('DELETE', `api/providers/${seg(id)}`),

  serving: () => request<Serving>('GET', 'api/serving', undefined, isServing),
  connections: () => request<ConnectList>('GET', 'api/connect', undefined, isConnectList),
  connect: (id: string) => request<ConnectResult>('POST', `api/connect/${seg(id)}`, {}, isConnectResult),
  disconnect: (id: string) =>
    request<DisconnectResult>('DELETE', `api/connect/${seg(id)}`, undefined, (v): v is DisconnectResult => isObject(v) && Array.isArray(v.files) && Array.isArray(v.kept)),

  /** With `refresh`, the server reads the release feed from the network first (the first run does). */
  backends: (refresh = false) => request<Backends>('GET', refresh ? 'api/backends?refresh=1' : 'api/backends', undefined, isBackends),
  installBackend: (id: string) => request<unknown>('POST', `api/backends/${seg(id)}/install`),
};
