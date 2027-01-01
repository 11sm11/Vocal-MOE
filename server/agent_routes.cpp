#include "agent_routes.h"

#include "access.h"
#include "agent_skills.h"
#include "agent_tools.h"
#include "connect.h"
#include "http_reply.h"
#include "platform.h"

#include <cpp-httplib/httplib.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace bmoe::server {

using namespace agent;

namespace {

// A refusal of the agent's policy: its code is always sent, as every agent route sends one.
void send_refusal(httplib::Response & res, const Refusal & r) {
    send_json(res, json{{"error", r.error}, {"code", r.code}}, r.status);
}

bool local(const httplib::Request & req) {
    return is_loopback_peer(req.remote_addr);
}

// The connect facts as `req`'s client reaches this server: from another device, the address it
// asked at (its Host), with this server's own scheme, so what it copies works from where it is.
ConnectFacts facts_for(const httplib::Request & req, const AgentRouteDeps & d) {
    ConnectFacts f = local_connect_facts(d);
    if (local(req)) return f;
    const std::string host = req.get_header_value("Host");
    const size_t scheme_end = f.origin.find("://");
    if (!host.empty() && scheme_end != std::string::npos) f.origin = f.origin.substr(0, scheme_end + 3) + host;
    return f;
}

// A server started with --chat-only takes no agent work: no workspaces, tasks or tool runs.
bool refuse_chat_only(const AgentRouteDeps & d, httplib::Response & res) {
    if (d.agent->capabilities(false).value("tools", true)) return false;
    send_error(res, 409, "this server runs plain chat only: it was started without the agent", "chat_only");
    return true;
}

// The chat password (access.h, chat_tier_request) is plain chat: conversations that reach this
// computer's files or a saved provider (a workspace, another agent, another route) stay behind the
// admin API key, and so does giving a conversation one of those or the "full" mode.
bool chat_hidden(const json & conv) {
    return chat_tier_request() &&
           (conv.value("workspace", json(nullptr)).is_string() || conv.value("route", std::string("local")) != "local" ||
            conv.value("agent", std::string(k_builtin_agent)) != k_builtin_agent);
}

bool chat_hidden_id(const AgentRouteDeps & d, const std::string & id) {
    json conv;
    return chat_tier_request() && d.store->conversation(id, conv) && chat_hidden(conv);
}

bool chat_may_not_set(const json & fields) {
    return chat_tier_request() &&
           ((fields.contains("workspace") && !fields["workspace"].is_null()) ||
            (fields.contains("route") && fields["route"] != "local") ||
            (fields.contains("mode") && fields["mode"] == "full") ||
            (fields.contains("agent") && fields["agent"] != k_builtin_agent));
}

void refuse_chat_tier(httplib::Response & res) {
    send_error(res, 403, "this password only allows chat access; the admin API key is required for server controls",
               k_chat_only_code);
}

void refuse_remote(httplib::Response & res) {
    send_error(res, 403,
               "only a client on this computer may do this: it reaches this computer's files, processes or keys",
               k_local_only_code);
}

bool valid_mode(const std::string & m) {
    return m == "ask" || m == "read_only" || m == "full";
}

// DarkProof: authenticated remote clients have full access to all conversations (workspaces,
// providers, and tools).
bool hidden_from(const httplib::Request & /*req*/, const json & /*conv*/) {
    return false;
}

// `route` names the engine or a saved provider and one of its models. "" when it does.
std::string route_refusal(const AgentStore & store, const std::string & route) {
    if (route == "local") return "";
    const size_t slash = route.find('/');
    if (slash == std::string::npos || slash + 1 >= route.size())
        return "route must be \"local\" or \"<provider id>/<model>\"";
    json p;
    std::string key;
    if (!store.provider(route.substr(0, slash), p, key)) return "no saved provider " + route.substr(0, slash);
    return "";
}

// Reads the conversation fields a create or a change may set into `out`; false with the reason.
bool read_conversation_fields(
    const json & body, const AgentStore & store, const Agent & agent, json & out, std::string & err) {
    if (body.contains("title")) {
        if (!body["title"].is_string()) return err = "title must be a string", false;
        out["title"] = body["title"];
    }
    if (body.contains("mode")) {
        if (!body["mode"].is_string() || !valid_mode(body["mode"].get<std::string>()))
            return err = "mode must be ask, read_only or full", false;
        out["mode"] = body["mode"];
    }
    if (body.contains("route")) {
        if (!body["route"].is_string()) return err = "route must be a string", false;
        err = route_refusal(store, body["route"].get<std::string>());
        if (!err.empty()) return false;
        out["route"] = body["route"];
    }
    if (body.contains("workspace")) {
        json w;
        if (!body["workspace"].is_null() &&
            (!body["workspace"].is_string() || !store.workspace(body["workspace"].get<std::string>(), w)))
            return err = "no such workspace", false;
        out["workspace"] = body["workspace"];
    }
    if (body.contains("system")) {
        // The person's own system prompt; "" takes it away.
        if (!body["system"].is_string()) return err = "system must be a string", false;
        if (body["system"].get<std::string>().size() > agent::k_system_max_bytes)
            return err = "system is longer than " + std::to_string(agent::k_system_max_bytes) + " bytes", false;
        out["system"] = body["system"];
    }
    if (body.contains("agent")) {
        // Another agent works in a folder of this computer: it needs one, and a computer that runs
        // programs.
        if (!body["agent"].is_string() || !agent.knows_agent(body["agent"].get<std::string>()))
            return err = "no such agent", false;
        out["agent"] = body["agent"];
    }
    return true;
}

const char * content_type_of(const std::string & path) {
    static const std::pair<const char *, const char *> types[] = {{".html", "text/html; charset=utf-8"},
                                                                  {".htm", "text/html; charset=utf-8"},
                                                                  {".css", "text/css"},
                                                                  {".js", "text/javascript"},
                                                                  {".json", "application/json"},
                                                                  {".md", "text/markdown; charset=utf-8"},
                                                                  {".png", "image/png"},
                                                                  {".jpg", "image/jpeg"},
                                                                  {".jpeg", "image/jpeg"},
                                                                  {".gif", "image/gif"},
                                                                  {".webp", "image/webp"},
                                                                  {".svg", "image/svg+xml"},
                                                                  {".bmp", "image/bmp"},
                                                                  {".pdf", "application/pdf"},
                                                                  {".csv", "text/csv; charset=utf-8"}};
    std::string ext = fs::u8path(path).extension().u8string();
    for (char & c : ext)
        c = (char) std::tolower((unsigned char) c);
    for (const auto & [e, t] : types)
        if (ext == e) return t;
    return "text/plain; charset=utf-8";
}

json skill_json(const Skill & s, bool enabled) {
    return json{{"name", s.name},     {"title", s.title},   {"description", s.description},
                {"source", s.source}, {"enabled", enabled}, {"body", s.body}};
}

// A provider's id from its name: lowercase letters, digits and hyphens, so a route `<id>/<model>`
// splits at the first slash.
std::string slug(const std::string & name) {
    std::string out;
    for (char c : name) {
        const unsigned char u = (unsigned char) c;
        if (std::isalnum(u))
            out += (char) std::tolower(u);
        else if (!out.empty() && out.back() != '-')
            out += '-';
    }
    while (!out.empty() && out.back() == '-')
        out.pop_back();
    return out.empty() ? "provider" : out.substr(0, 40);
}

bool read_provider(const json & body, json & out, std::string & err) {
    const std::string name = body.value("name", out.value("name", ""));
    const std::string base = body.value("base_url", out.value("base_url", ""));
    if (name.empty()) return err = "name is required", false;
    if (base.compare(0, 8, "https://") != 0 && base.compare(0, 7, "http://") != 0)
        return err = "base_url must be an http(s) URL, such as https://api.example.com/v1", false;
    json models = body.contains("models") ? body["models"] : out.value("models", json::array());
    if (!models.is_array()) return err = "models must be an array of model names", false;
    for (const json & m : models)
        if (!m.is_string() || m.get<std::string>().empty())
            return err = "models must be an array of model names", false;
    out["name"] = name;
    out["base_url"] = base;
    out["models"] = models;
    return true;
}

bool read_task(const json & body, const AgentStore & store, const Agent & agent, json & task, std::string & err) {
    for (const char * k : {"title", "prompt"})
        if (body.contains(k)) {
            if (!body[k].is_string()) return err = std::string(k) + " must be a string", false;
            task[k] = body[k];
        }
    if (task.value("prompt", "").empty()) return err = "prompt is required", false;
    if (task.value("title", "").empty()) task["title"] = task.value("prompt", "").substr(0, k_title_max_chars);
    json fields = json::object();
    if (!read_conversation_fields(body, store, agent, fields, err)) return false;
    for (auto it = fields.begin(); it != fields.end(); ++it)
        if (it.key() != "title") task[it.key()] = it.value();
    if (!task.contains("mode")) task["mode"] = "read_only";
    if (!task.contains("route")) task["route"] = "local";
    if (!task.contains("workspace")) task["workspace"] = nullptr;
    if (body.contains("schedule")) {
        Schedule s;
        if (!parse_schedule(body["schedule"], s, err)) return false;
        task["schedule"] = schedule_json(s);
    }
    if (!task.contains("schedule")) return err = "schedule is required", false;
    if (body.contains("enabled")) {
        if (!body["enabled"].is_boolean()) return err = "enabled must be a boolean", false;
        task["enabled"] = body["enabled"];
    }
    if (!task.contains("enabled")) task["enabled"] = true;
    return true;
}

// What the agent offers, its conversations and their runs.
void register_conversation_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    // DarkProof: authenticated remote clients see the full agent & MCP capabilities.
    svr.Get("/api/agent", [&d](const httplib::Request & /*req*/, httplib::Response & res) {
        send_json(res, d.agent->capabilities(true));
    });

    // ---- conversations ----
    svr.Get("/api/conversations", [&d](const httplib::Request & /*req*/, httplib::Response & res) {
        json list = d.agent->list_conversations();
        if (chat_tier_request() && list.is_array()) {
            json kept = json::array();
            for (json & c : list)
                if (!chat_hidden(c)) kept.push_back(std::move(c));
            list = std::move(kept);
        }
        send_json(res, list);
    });
    svr.Post("/api/conversations", [&d](const httplib::Request & req, httplib::Response & res) {
        json body;
        if (!parse_body(req, res, body)) return;
        json fields = json::object();
        std::string err;
        if (!read_conversation_fields(body, *d.store, *d.agent, fields, err))
            return send_error(res, 400, err, "invalid_request");
        if (chat_may_not_set(fields)) return refuse_chat_tier(res);
        if (fields.value("agent", std::string(agent::k_builtin_agent)) != agent::k_builtin_agent &&
            !fields.value("workspace", json(nullptr)).is_string())
            return send_error(res, 400, "another agent works in a folder: pick a workspace for it", "invalid_request");
        if (body.contains("items")) {
            // A conversation the UI kept before the server did: its messages, as they were.
            if (!body["items"].is_array()) return send_error(res, 400, "items must be an array", "invalid_request");
            json items = json::array();
            for (const json & it : body["items"]) {
                const std::string kind = it.is_object() ? it.value("kind", "") : "";
                if ((kind != "user" && kind != "assistant") || !it.contains("text") || !it["text"].is_string())
                    return send_error(res, 400, "an imported item is {kind: user | assistant, text}",
                                      "invalid_request");
                json item{{"id", new_id("i")}, {"kind", kind}, {"text", it["text"]}};
                if (kind == "assistant") {
                    item["reasoning"] = "";
                    item["streaming"] = false;
                }
                items.push_back(item);
            }
            fields["items"] = items;
        }
        json c = d.store->create_conversation(fields);
        d.bus->publish("conversation",
                       json{{"id", c["id"]}, {"title", c["title"]}, {"state", "idle"}, {"updated", c["updated"]}},
                       conversation_audience(c));
        send_json(res, c);
    });
    svr.Get("/api/conversations/search", [&d](const httplib::Request & req, httplib::Response & res) {
        const std::string q = req.has_param("q") ? req.get_param_value("q") : "";
        const std::string chatter = req.has_param("chatter") ? req.get_param_value("chatter") : "";
        json list = d.store->search_conversations(q, chatter);
        if (chat_tier_request() && list.is_array()) {
            json kept = json::array();
            for (json & c : list)
                if (!chat_hidden(c)) kept.push_back(std::move(c));
            list = std::move(kept);
        }
        send_json(res, list);
    });
    svr.Get("/api/conversations/pins", [&d](const httplib::Request & req, httplib::Response & res) {
        const std::string chatter = req.has_param("chatter") ? req.get_param_value("chatter") : "";
        const std::vector<std::string> ids = d.store->pinned_conversations(chatter);
        json filtered = json::array();
        for (const std::string & id : ids) {
            if (chat_hidden_id(d, id)) continue;
            filtered.push_back(id);
        }
        send_json(res, json{{"chatter", agent::normalize_chatter_name(chatter)}, {"pinned", filtered}});
    });
    svr.Put(R"(/api/conversations/([^/]+)/pin)", [&d](const httplib::Request & req, httplib::Response & res) {
        const std::string id = req.matches[1].str();
        if (chat_hidden_id(d, id)) return refuse_chat_tier(res);
        json body;
        if (!parse_body(req, res, body)) return;
        if (!body.is_object() || !body.contains("pinned") || !body["pinned"].is_boolean())
            return send_error(res, 400, "pinned (boolean) is required", "invalid_request");
        std::string chatter;
        if (body.contains("chatter")) {
            if (!body["chatter"].is_string()) return send_error(res, 400, "chatter must be a string", "invalid_request");
            chatter = body["chatter"].get<std::string>();
        }
        const bool pinned = body["pinned"].get<bool>();
        std::vector<std::string> pins;
        if (!d.store->set_conversation_pinned(chatter, id, pinned, pins))
            return send_error(res, 404, "no such conversation", "not_found");
        json filtered = json::array();
        for (const std::string & pid : pins) {
            if (chat_hidden_id(d, pid)) continue;
            filtered.push_back(pid);
        }
        send_json(res, json{{"id", id},
                            {"chatter", agent::normalize_chatter_name(chatter)},
                            {"pinned", pinned},
                            {"pinned_ids", filtered}});
    });
    svr.Get(R"(/api/conversations/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        json c;
        if (!d.agent->conversation(req.matches[1].str(), c))
            return send_error(res, 404, "no such conversation", "not_found");
        if (hidden_from(req, c)) return refuse_remote(res);
        if (chat_hidden(c)) return refuse_chat_tier(res);
        send_json(res, c);
    });
    // What the model reads before the conversation (#625), exactly as sent: the agent's lines where it
    // has a folder, then the person's own (`own`, the conversation's `system`, which PATCH sets).
    // `tokens` is what it takes of the context, counted by the loaded model's tokenizer as /tokenize
    // counts (null with no model ready, or for a conversation answered elsewhere: a provider counts
    // with its own). Another agent program writes its own prompt, so there is none of ours to show.
    svr.Get(R"(/api/conversations/([^/]+)/system)", [&d](const httplib::Request & req, httplib::Response & res) {
        json c;
        if (!d.agent->conversation(req.matches[1].str(), c))
            return send_error(res, 404, "no such conversation", "not_found");
        if (hidden_from(req, c)) return refuse_remote(res);
        if (chat_hidden(c)) return refuse_chat_tier(res);
        const bool external = c.value("agent", std::string(agent::k_builtin_agent)) != agent::k_builtin_agent;
        const std::string text = external ? std::string() : d.agent->system_prompt(c, !local(req));
        json tokens = nullptr;
        if (!text.empty() && c.value("route", std::string("local")) == "local" && d.host)
            d.host->with_session([&](const HostedSession & s) { tokens = s.tokenize(text, false, true).size(); });
        send_json(res, json{{"text", text},
                            {"own", c.value("system", std::string())},
                            {"tokens", tokens},
                            {"external", external}});
    });
    // Host-shared saved system prompt presets and optional default system prompt for new chats.
    svr.Get("/api/system-prompts", [&d](const httplib::Request &, httplib::Response & res) {
        send_json(res, d.store->system_prompts());
    });
    svr.Put("/api/system-prompts", [&d](const httplib::Request & req, httplib::Response & res) {
        json body;
        if (!parse_body(req, res, body)) return;
        std::string default_text;
        if (body.contains("default_text")) {
            if (!body["default_text"].is_string())
                return send_error(res, 400, "default_text must be a string", "invalid_request");
            default_text = body["default_text"].get<std::string>();
            if (default_text.size() > agent::k_system_max_bytes)
                return send_error(res, 400,
                                  "default_text is longer than " + std::to_string(agent::k_system_max_bytes) + " bytes",
                                  "invalid_request");
        }
        json presets = json::array();
        if (body.contains("presets")) {
            if (!body["presets"].is_array())
                return send_error(res, 400, "presets must be an array", "invalid_request");
            if (body["presets"].size() > 50)
                return send_error(res, 400, "at most 50 saved system prompts are allowed", "invalid_request");
            for (const json & p : body["presets"]) {
                if (!p.is_object())
                    return send_error(res, 400, "each preset must be an object", "invalid_request");
                if (!p.contains("name") || !p["name"].is_string())
                    return send_error(res, 400, "preset name must be a string", "invalid_request");
                const std::string name = p["name"].get<std::string>();
                if (name.empty() || name.size() > 80)
                    return send_error(res, 400, "preset name must be 1 to 80 bytes", "invalid_request");
                if (!p.contains("text") || !p["text"].is_string())
                    return send_error(res, 400, "preset text must be a string", "invalid_request");
                const std::string text = p["text"].get<std::string>();
                if (text.size() > agent::k_system_max_bytes)
                    return send_error(res, 400,
                                      "preset text is longer than " + std::to_string(agent::k_system_max_bytes) + " bytes",
                                      "invalid_request");
                std::string id = (p.contains("id") && p["id"].is_string()) ? p["id"].get<std::string>() : std::string();
                if (id.empty() || id.size() > 64) id = agent::new_id("sp");
                presets.push_back(json{{"id", id}, {"name", name}, {"text", text}});
            }
        }
        json clean{{"default_text", default_text}, {"presets", presets}};
        d.store->set_system_prompts(clean);
        send_json(res, clean);
    });
    // Household (family) facts and per-chatter memories, kept on this host so every device shares
    // them. Open to the chat password too (access.cpp): a family member chatting from a phone reads
    // and edits them.
    // MCP-backed memories (e.g. agent-mem): when a connected MCP server exposes memory_list and
    // memory_write, the Memories dialog reads and updates it directly; otherwise the UI falls back
    // to the built-in file memories (/api/memories).
    struct MemoryMcpTarget {
        std::string server;
        bool has_namespaces = false;
        bool has_delete = false;
        bool has_forget = false;
    };
    const auto find_memory_mcp = [&d](MemoryMcpTarget & out) -> bool {
        if (!d.mcp || d.mcp->empty()) return false;
        const std::vector<McpTool> tools = d.mcp->tools();
        std::map<std::string, std::map<std::string, bool>> by_server;
        for (const McpTool & t : tools) by_server[t.server][t.name] = true;
        for (const auto & [srv, names] : by_server) {
            if (names.count("memory_list") && names.count("memory_write")) {
                out.server = srv;
                out.has_namespaces = names.count("memory_namespaces") > 0;
                out.has_delete = names.count("memory_delete") > 0;
                out.has_forget = names.count("memory_forget") > 0;
                return true;
            }
        }
        return false;
    };
    svr.Get("/api/memories/mcp", [&d, find_memory_mcp](const httplib::Request & req, httplib::Response & res) {
        MemoryMcpTarget target;
        if (!find_memory_mcp(target)) {
            send_json(res, json{{"available", false}});
            return;
        }
        json namespaces = json::array();
        if (target.has_namespaces) {
            std::string ns_text;
            if (d.mcp->call(target.server, "memory_namespaces", json::object(), ns_text)) {
                json parsed = json::parse(ns_text, nullptr, false);
                if (parsed.is_array()) namespaces = std::move(parsed);
            }
        }
        json list_args{{"limit", 200}};
        if (req.has_param("ns")) {
            const std::string ns = req.get_param_value("ns");
            if (!ns.empty()) list_args["ns"] = ns;
        }
        std::string list_text;
        if (!d.mcp->call(target.server, "memory_list", list_args, list_text)) {
            send_json(res, json{{"available", false}, {"error", list_text}});
            return;
        }
        json entries = json::parse(list_text, nullptr, false);
        if (!entries.is_array()) {
            send_json(res, json{{"available", false}, {"error", "invalid memory_list response"}});
            return;
        }
        send_json(res, json{{"available", true},
                            {"server", target.server},
                            {"namespaces", namespaces},
                            {"entries", entries}});
    });
    svr.Post("/api/memories/mcp", [&d, find_memory_mcp](const httplib::Request & req, httplib::Response & res) {
        MemoryMcpTarget target;
        if (!find_memory_mcp(target))
            return send_error(res, 404, "no memory MCP server connected", "no_memory_mcp");
        json body;
        if (!parse_body(req, res, body)) return;
        if (!body.is_object() || !body.contains("content") || !body["content"].is_string())
            return send_error(res, 400, "content (string) is required", "invalid_request");
        const std::string content = body["content"].get<std::string>();
        if (content.empty()) return send_error(res, 400, "content must not be empty", "invalid_request");
        json args{{"content", content}};
        if (body.contains("ns") && body["ns"].is_string() && !body["ns"].get<std::string>().empty())
            args["ns"] = body["ns"].get<std::string>();
        std::string key;
        if (body.contains("key") && body["key"].is_string() && !body["key"].get<std::string>().empty()) {
            key = body["key"].get<std::string>();
            args["key"] = key;
        }
        if (body.contains("tags") && body["tags"].is_array()) args["tags"] = body["tags"];
        std::string text;
        if (!d.mcp->call(target.server, "memory_write", args, text))
            return send_error(res, 502, text.empty() ? "memory_write failed" : text, "mcp_error");
        // When editing an unkeyed entry, replace_id removes the old row after the new one is saved.
        if (key.empty() && target.has_delete && body.contains("replace_id") && body["replace_id"].is_number_integer()) {
            const int64_t rid = body["replace_id"].get<int64_t>();
            if (rid > 0) {
                std::string del_text;
                d.mcp->call(target.server, "memory_delete", json{{"id", rid}}, del_text);
            }
        }
        json parsed = json::parse(text, nullptr, false);
        send_json(res, json{{"ok", true}, {"entry", parsed.is_discarded() ? json(text) : parsed}});
    });
    svr.Delete("/api/memories/mcp", [&d, find_memory_mcp](const httplib::Request & req, httplib::Response & res) {
        MemoryMcpTarget target;
        if (!find_memory_mcp(target))
            return send_error(res, 404, "no memory MCP server connected", "no_memory_mcp");
        if (req.has_param("id")) {
            if (!target.has_delete)
                return send_error(res, 400, "memory_delete is not supported by this MCP server", "unsupported");
            const std::string raw_id = req.get_param_value("id");
            int64_t id = 0;
            try {
                size_t used = 0;
                id = std::stoll(raw_id, &used);
                if (used != raw_id.size() || id <= 0)
                    return send_error(res, 400, "id must be a positive integer", "invalid_request");
            } catch (...) {
                return send_error(res, 400, "id must be a positive integer", "invalid_request");
            }
            std::string text;
            if (!d.mcp->call(target.server, "memory_delete", json{{"id", id}}, text))
                return send_error(res, 502, text.empty() ? "memory_delete failed" : text, "mcp_error");
            json parsed = json::parse(text, nullptr, false);
            send_json(res, json{{"ok", true}, {"result", parsed.is_discarded() ? json(text) : parsed}});
            return;
        }
        if (req.has_param("key")) {
            if (!target.has_forget)
                return send_error(res, 400, "memory_forget is not supported by this MCP server", "unsupported");
            const std::string key = req.get_param_value("key");
            const std::string ns = req.has_param("ns") && !req.get_param_value("ns").empty()
                                       ? req.get_param_value("ns")
                                       : "default";
            std::string text;
            if (!d.mcp->call(target.server, "memory_forget", json{{"key", key}, {"ns", ns}}, text))
                return send_error(res, 502, text.empty() ? "memory_forget failed" : text, "mcp_error");
            json parsed = json::parse(text, nullptr, false);
            send_json(res, json{{"ok", true}, {"result", parsed.is_discarded() ? json(text) : parsed}});
            return;
        }
        send_error(res, 400, "id or key query parameter is required", "invalid_request");
    });
    svr.Get("/api/memories", [&d](const httplib::Request &, httplib::Response & res) {
        send_json(res, d.store->memories());
    });
    svr.Put("/api/memories", [&d](const httplib::Request & req, httplib::Response & res) {
        json body;
        if (!parse_body(req, res, body)) return;
        if (!body.is_object()) return send_error(res, 400, "the body must be an object", "invalid_request");
        std::string household, chatter, text;
        const bool has_household = body.contains("household");
        const bool has_chatter = body.contains("chatter");
        if (has_household) {
            if (!body["household"].is_string())
                return send_error(res, 400, "household must be a string", "invalid_request");
            household = body["household"].get<std::string>();
        }
        if (has_chatter) {
            if (!body["chatter"].is_string())
                return send_error(res, 400, "chatter must be a string", "invalid_request");
            chatter = agent::normalize_chatter_name(body["chatter"].get<std::string>());
            if (chatter.empty()) return send_error(res, 400, "chatter must be a name", "invalid_request");
            if (!body.contains("text") || !body["text"].is_string())
                return send_error(res, 400, "text must be a string when chatter is given", "invalid_request");
            text = body["text"].get<std::string>();
        } else if (body.contains("text")) {
            return send_error(res, 400, "text needs the chatter it belongs to", "invalid_request");
        }
        // Only the fields given change, in one locked step, so two people editing different
        // memories from different phones never overwrite each other.
        send_json(res, d.store->update_memories(has_household ? &household : nullptr, has_chatter ? &chatter : nullptr,
                                                has_chatter ? &text : nullptr));
    });
    svr.Patch(R"(/api/conversations/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        const std::string id = req.matches[1].str();
        json body;
        if (!parse_body(req, res, body)) return;
        json fields = json::object();
        std::string err;
        if (!read_conversation_fields(body, *d.store, *d.agent, fields, err))
            return send_error(res, 400, err, "invalid_request");
        if (chat_may_not_set(fields) || chat_hidden_id(d, id)) return refuse_chat_tier(res);
        // The mode may change while a run goes (a person allows everything while a card waits); what
        // the run works in and with may not.
        if ((fields.contains("workspace") || fields.contains("route") || fields.contains("system")) &&
            d.agent->running(id))
            return send_error(res, 409, "this conversation is running: stop it first", "busy");
        if (fields.contains("agent")) {
            // The agent is chosen before the first message: another one would not know what was said.
            json before;
            if (d.store->conversation(id, before) && !before["items"].empty() &&
                before.value("agent", std::string(agent::k_builtin_agent)) != fields.value("agent", ""))
                return send_error(res, 409, "the agent is chosen before the first message: start a new conversation",
                                  "busy");
            const bool external = fields.value("agent", "") != agent::k_builtin_agent;
            const json ws =
                fields.contains("workspace") ? fields["workspace"] : before.value("workspace", json(nullptr));
            if (external && !ws.is_string())
                return send_error(res, 400, "another agent works in a folder: pick a workspace for it",
                                  "invalid_request");
        }
        json after;
        if (!d.store->edit_conversation(
                id,
                [&](json & c) {
                    for (auto it = fields.begin(); it != fields.end(); ++it)
                        c[it.key()] = it.value();
                },
                true, &after))
            return send_error(res, 404, "no such conversation", "not_found");
        json view;
        d.agent->conversation(id, view);
        d.bus->publish("conversation",
                       json{{"id", id},
                            {"title", view.value("title", "")},
                            {"state", view.value("state", "idle")},
                            {"updated", view.value("updated", 0LL)}},
                       conversation_audience(view));
        view.erase("items");
        send_json(res, view);
    });
    svr.Delete(R"(/api/conversations/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        json conv;
        if (d.store->conversation(req.matches[1].str(), conv) && hidden_from(req, conv)) return refuse_remote(res);
        if (chat_hidden_id(d, req.matches[1].str())) return refuse_chat_tier(res);
        const Refusal r = d.agent->remove_conversation(req.matches[1].str());
        if (!r.ok()) return send_refusal(res, r);
        send_json(res, json{{"ok", true}});
    });

    const auto message = [&d](const httplib::Request & req, httplib::Response & res, bool edit) {
        const std::string id = req.matches[1].str();
        json body;
        if (!parse_body(req, res, body)) return;
        json conv;
        if (!d.store->conversation(id, conv)) return send_error(res, 404, "no such conversation", "not_found");
        if (hidden_from(req, conv)) return refuse_remote(res);
        if (chat_hidden(conv)) return refuse_chat_tier(res);
        const json images = body.value("images", json::array());
        if (!images.is_array()) return send_error(res, 400, "images must be an array of data URLs", "invalid_request");
        if (!body.contains("text") || !body["text"].is_string() ||
            (body["text"].get<std::string>().empty() && images.empty()))
            return send_error(res, 400, "text must be a non-empty string", "invalid_request");
        // Said here, before the message is kept: a model without a projector would refuse the turn
        // after the item is on the screen. A provider route carries text only (the agent refuses
        // that one too, for the clients that reach it another way).
        if (!images.empty() && conv.value("route", "local") != "local")
            return send_error(res, 400, "this route does not carry images", "no_vision");
        if (!images.empty() && d.host && !d.host->vision())
            return send_error(res, 400,
                              "the loaded model reads no images: load it with its projector (mmproj) file beside it",
                              "no_vision");
        // Absent, the Thinking setting decides (Agent::send): a client that never asks gets what the
        // person set, as on the OpenAI and Anthropic routes.
        std::optional<bool> think;
        if (body.contains("think") && body["think"].is_boolean()) think = body["think"].get<bool>();
        json item;
        const Refusal r = edit ? d.agent->edit(id, body.value("item", ""), body["text"].get<std::string>(), images,
                                               think, !local(req), item)
                               : d.agent->send(id, body["text"].get<std::string>(), images, think, !local(req), item);
        if (!r.ok()) return send_refusal(res, r);
        send_json(res, json{{"item", item}}, 202);
    };
    svr.Post(R"(/api/conversations/([^/]+)/messages)",
             [message](const httplib::Request & req, httplib::Response & res) { message(req, res, false); });
    svr.Post(R"(/api/conversations/([^/]+)/edit)",
             [message](const httplib::Request & req, httplib::Response & res) { message(req, res, true); });
    svr.Post(R"(/api/conversations/([^/]+)/approval)", [&d](const httplib::Request & req, httplib::Response & res) {
        json body;
        if (!parse_body(req, res, body)) return;
        const std::string decision = body.value("decision", "");
        if (decision != "approve" && decision != "deny")
            return send_error(res, 400, "decision must be approve or deny", "invalid_request");
        const Refusal r = d.agent->approve(req.matches[1].str(), body.value("item", ""), decision == "approve");
        if (!r.ok()) return send_refusal(res, r);
        send_json(res, json{{"ok", true}});
    });
    svr.Post(R"(/api/conversations/([^/]+)/stop)", [&d](const httplib::Request & req, httplib::Response & res) {
        json conv;
        if (d.store->conversation(req.matches[1].str(), conv) && hidden_from(req, conv)) return refuse_remote(res);
        if (chat_hidden_id(d, req.matches[1].str())) return refuse_chat_tier(res);
        send_json(res, json{{"stopped", d.agent->stop(req.matches[1].str())}});
    });
    svr.Get(R"(/api/conversations/([^/]+)/file)", [&d](const httplib::Request & req, httplib::Response & res) {
        json conv;
        if (!d.store->conversation(req.matches[1].str(), conv))
            return send_error(res, 404, "no such conversation", "not_found");
        json w;
        if (!conv.value("workspace", json(nullptr)).is_string() ||
            !d.store->workspace(conv["workspace"].get<std::string>(), w))
            return send_error(res, 404, "this conversation has no workspace", "not_found");
        std::string path, err;
        if (!resolve_in_workspace(w.value("path", ""), req.get_param_value("path"), path, err))
            return send_error(res, 403, err, "outside_workspace");
        std::error_code ec;
        if (!fs::is_regular_file(fs::u8path(path), ec)) return send_error(res, 404, "no such file", "not_found");
        if (fs::file_size(fs::u8path(path), ec) > k_preview_max_bytes)
            return send_error(res, 413, "the file is too large to preview", "too_large");
        std::ifstream f(fs::u8path(path), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        res.set_content(ss.str(), content_type_of(path));
        // Whatever the file holds is shown, never run as part of this origin: its policy is the one
        // every preview response gets (preview_headers in access.h), set after routing, in one place.
        res.set_header("Content-Disposition", "inline");
        // An edited page or an updated image is read again, never taken from the browser's cache.
        res.set_header("Cache-Control", "no-store");
    });
}

// The folders the agent works in, and the skills it may use there.
void register_workspace_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    // ---- workspaces ----
    svr.Get("/api/workspaces",
            [&d](const httplib::Request &, httplib::Response & res) { send_json(res, d.store->workspaces()); });
    svr.Post("/api/workspaces", [&d](const httplib::Request & req, httplib::Response & res) {
        if (refuse_chat_only(d, res)) return;
        json body;
        if (!parse_body(req, res, body)) return;
        json w;
        std::string err;
        if (!d.store->add_workspace(body.value("path", ""), body.value("name", ""), w, err))
            return send_error(res, 400, err, "not_a_folder");
        send_json(res, w);
    });
    // The Preview drawer, by workspace: an HTML page or an image inside it, sandboxed like every
    // workspace tool (preview_target). Its policy is the preview one (preview_headers, access.h).
    svr.Get(R"(/api/workspaces/([^/]+)/preview)", [&d](const httplib::Request & req, httplib::Response & res) {
        json w;
        if (!d.store->workspace(req.matches[1].str(), w))
            return send_error(res, 404, "no such workspace", "not_found");
        if (!req.has_param("path") || req.get_param_value("path").empty())
            return send_error(res, 400, "path is missing", "invalid_request");
        const PreviewTarget t = preview_target(w.value("path", ""), req.get_param_value("path"));
        if (!t.ok)
            return send_error(res, t.status, t.err,
                              t.status == 403   ? "outside_workspace"
                              : t.status == 404 ? "not_found"
                              : t.status == 413 ? "too_large"
                                                : "unsupported");
        std::ifstream f(fs::u8path(t.abs), std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        res.set_content(ss.str(), t.mime);
        res.set_header("Content-Disposition", "inline");
        res.set_header("Cache-Control", "no-store");
    });

    svr.Delete(R"(/api/workspaces/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        if (!d.store->remove_workspace(req.matches[1].str()))
            return send_error(res, 404, "no such workspace", "not_found");
        send_json(res, json{{"ok", true}});
    });

    // ---- skills ----
    svr.Get("/api/skills", [&d](const httplib::Request & req, httplib::Response & res) {
        std::string ws;
        if (req.has_param("workspace")) {
            json w;
            if (d.store->workspace(req.get_param_value("workspace"), w)) ws = w.value("path", "");
        }
        json out = json::array();
        for (const auto & [s, on] : d.agent->skills(ws))
            out.push_back(skill_json(s, on));
        send_json(res, out);
    });
    const auto write_skill = [&d](const httplib::Request & req, httplib::Response & res, const std::string & name,
                                  bool create) {
        json body;
        if (!parse_body(req, res, body)) return;
        Skill s;
        s.name = name.empty() ? body.value("name", "") : name;
        s.description = body.value("description", "");
        s.title = body.value("title", "");
        s.body = body.value("body", "");
        if (!valid_skill_name(s.name))
            return send_error(res, 400, "name must be kebab-case: lowercase letters, digits and hyphens",
                              "invalid_request");
        if (s.description.empty() || s.description.size() > k_skill_description_max)
            return send_error(res, 400, "description is required (it is how the agent knows when the skill helps)",
                              "invalid_request");
        if (s.body.size() > k_skill_body_max)
            return send_error(res, 400, "the instructions are too long", "invalid_request");
        const fs::path dir = fs::u8path(d.user_skills_dir) / s.name;
        std::error_code ec;
        if (create && fs::exists(dir / "SKILL.md", ec))
            return send_error(res, 409, "a skill of yours already has that name", "exists");
        std::string err;
        if (!write_file_atomic((dir / "SKILL.md").u8string(), render_skill(s), false, err))
            return send_error(res, 500, err, "failed");
        Skill back;
        parse_skill(render_skill(s), back, err);
        back.source = "user";
        send_json(res,
                  skill_json(back, d.store->skill_switches().count(s.name) ? d.store->skill_switches()[s.name] : true));
    };
    svr.Post("/api/skills",
             [write_skill](const httplib::Request & req, httplib::Response & res) { write_skill(req, res, "", true); });
    svr.Put(R"(/api/skills/([^/]+))", [write_skill](const httplib::Request & req, httplib::Response & res) {
        write_skill(req, res, req.matches[1].str(), false);
    });
    svr.Patch(R"(/api/skills/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        json body;
        if (!parse_body(req, res, body)) return;
        if (!body.contains("enabled") || !body["enabled"].is_boolean())
            return send_error(res, 400, "enabled must be a boolean", "invalid_request");
        const std::string name = req.matches[1].str();
        if (!valid_skill_name(name)) return send_error(res, 404, "no such skill", "not_found");
        d.store->set_skill_enabled(name, body["enabled"].get<bool>());
        send_json(res, json{{"name", name}, {"enabled", body["enabled"]}});
    });
    svr.Delete(R"(/api/skills/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        const std::string name = req.matches[1].str();
        std::error_code ec;
        const fs::path dir = fs::u8path(d.user_skills_dir) / name;
        if (!valid_skill_name(name) || !fs::exists(dir / "SKILL.md", ec))
            return send_error(res, 404,
                              "no skill of yours has that name (a bundled skill can be switched off, not deleted)",
                              "not_found");
        fs::remove_all(dir, ec);
        if (ec) return send_error(res, 500, "could not delete the skill: " + ec.message(), "failed");
        send_json(res, json{{"ok", true}});
    });
}

// Tasks the scheduler runs on their own.
void register_schedule_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    // ---- tasks ----
    svr.Get("/api/tasks", [&d](const httplib::Request &, httplib::Response & res) {
        json out = json::array();
        for (const json & t : d.store->tasks())
            out.push_back(d.agent->task_view(t));
        send_json(res, out);
    });
    const auto put_task = [&d](const httplib::Request & req, httplib::Response & res, const std::string & id) {
        json body;
        if (!parse_body(req, res, body)) return;
        json task;
        if (!id.empty() && !d.store->task(id, task)) return send_error(res, 404, "no such task", "not_found");
        if (id.empty()) task = json{{"id", new_id("t")}, {"created", now_s()}, {"last_run", nullptr}};
        std::string err;
        if (!read_task(body, *d.store, *d.agent, task, err)) return send_error(res, 400, err, "invalid_request");
        d.store->put_task(task);
        d.agent->tasks_changed();
        const json view = d.agent->task_view(task);
        d.bus->publish("task", view, EventBus::Audience::Everyone);
        send_json(res, view);
    };
    svr.Post("/api/tasks", [&d, put_task](const httplib::Request & req, httplib::Response & res) {
        if (!refuse_chat_only(d, res)) put_task(req, res, "");
    });
    svr.Put(R"(/api/tasks/([^/]+))", [&d, put_task](const httplib::Request & req, httplib::Response & res) {
        if (!refuse_chat_only(d, res)) put_task(req, res, req.matches[1].str());
    });
    svr.Delete(R"(/api/tasks/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        if (!d.store->remove_task(req.matches[1].str())) return send_error(res, 404, "no such task", "not_found");
        d.agent->tasks_changed();
        send_json(res, json{{"ok", true}});
    });
    svr.Post(R"(/api/tasks/([^/]+)/run)", [&d](const httplib::Request & req, httplib::Response & res) {
        if (refuse_chat_only(d, res)) return;
        const Refusal r = d.agent->run_task(req.matches[1].str());
        if (!r.ok()) return send_refusal(res, r);
        json t;
        d.store->task(req.matches[1].str(), t);
        send_json(res, d.agent->task_view(t), 202);
    });
}

// The model providers a conversation may route to, and connecting other apps to this server.
void register_connect_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    // ---- providers ----
    svr.Get("/api/providers",
            [&d](const httplib::Request &, httplib::Response & res) { send_json(res, d.store->providers()); });
    const auto put_provider = [&d](const httplib::Request & req, httplib::Response & res, const std::string & id) {
        json body;
        if (!parse_body(req, res, body)) return;
        json p = json::object();
        std::string key;
        if (!id.empty() && !d.store->provider(id, p, key)) return send_error(res, 404, "no such provider", "not_found");
        std::string err;
        if (!read_provider(body, p, err)) return send_error(res, 400, err, "invalid_request");
        if (id.empty()) {
            // The id stays what it was first made from: a route names it in saved conversations.
            std::string base = slug(p.value("name", "")), pid = base;
            json other;
            for (int n = 2; d.store->provider(pid, other, key); ++n)
                pid = base + "-" + std::to_string(n);
            p["id"] = pid;
        }
        if (body.contains("api_key") && !body["api_key"].is_string() && !body["api_key"].is_null())
            return send_error(res, 400, "api_key must be a string", "invalid_request");
        std::string new_key;
        const bool set_key = body.contains("api_key") && body["api_key"].is_string();
        if (set_key) new_key = body["api_key"].get<std::string>();
        if (!d.store->put_provider(p, set_key ? &new_key : nullptr, err)) return send_error(res, 500, err, "failed");
        json view;
        d.store->provider(p.value("id", ""), view, key);
        send_json(res, view);
    };
    svr.Post("/api/providers",
             [put_provider](const httplib::Request & req, httplib::Response & res) { put_provider(req, res, ""); });
    svr.Put(R"(/api/providers/([^/]+))", [put_provider](const httplib::Request & req, httplib::Response & res) {
        put_provider(req, res, req.matches[1].str());
    });
    svr.Delete(R"(/api/providers/([^/]+))", [&d](const httplib::Request & req, httplib::Response & res) {
        if (!d.store->remove_provider(req.matches[1].str()))
            return send_error(res, 404, "no such provider", "not_found");
        send_json(res, json{{"ok", true}});
    });

    // ---- connecting other apps ----
    // What this server serves, as a client reaches it: the address it asked at, over the network.
    svr.Get("/api/serving", [&d](const httplib::Request & req, httplib::Response & res) {
        send_json(res, serving_facts(facts_for(req, d)));
    });
    // The list answers anywhere: to a client on the network it is the settings to type on its own
    // computer, with this server's address as that client reaches it. DarkProof: Connect and
    // Disconnect answer an authenticated client on the network too.
    svr.Get("/api/connect", [&d](const httplib::Request & req, httplib::Response & res) {
        // DarkProof: an authenticated client on the network gets the same Connect list, with the
        // files and the Connect/Disconnect state, as the person at this machine.
        if (!d.connections) return send_json(res, json{{"local", true}, {"clients", json::array()}});
        json out = d.connections->list(facts_for(req, d), true);
        out["network"] = d.serves_network;
        send_json(res, out);
    });
    const auto change = [&d](const httplib::Request & req, httplib::Response & res, bool on) {
        if (!d.connections) return send_error(res, 404, "no such app", "not_found");
        json result;
        int status = 0;
        std::string err;
        const ConnectFacts f = local_connect_facts(d);
        const bool ok = on ? d.connections->connect(req.matches[1].str(), f, result, status, err)
                           : d.connections->disconnect(req.matches[1].str(), f, result, status, err);
        if (!ok)
            return send_error(res, status, err, status == 404 ? "not_found" : status == 409 ? "conflict" : "failed");
        send_json(res, result);
    };
    svr.Post(R"(/api/connect/([^/]+))",
             [change](const httplib::Request & req, httplib::Response & res) { change(req, res, true); });
    svr.Delete(R"(/api/connect/([^/]+))",
               [change](const httplib::Request & req, httplib::Response & res) { change(req, res, false); });
}

} // namespace

// Settings > Tools of the Windows app (desktop/tools_server.h), for a browser on the network. The
// app names its loopback tool server, with its key, in mcp.json as "phone"; these routes pass the
// page's calls on to that server's /manage/* and answer what it answers. Behind the same access
// check as every /api route. Without such a tool server, GET state says {"available": false}.
struct ToolsEndpoint {
    std::string origin; // http://127.0.0.1:<port>
    std::string auth;   // the tool server's Authorization header
};

static bool read_tools_endpoint(const std::string & mcp_config_path, ToolsEndpoint & out) {
    if (mcp_config_path.empty()) return false;
    std::ifstream in(fs::u8path(mcp_config_path), std::ios::binary);
    if (!in) return false;
    json cfg;
    try {
        cfg = json::parse(in);
    } catch (const std::exception &) {
        return false;
    }
    if (!cfg.is_object() || !cfg.contains("mcpServers") || !cfg["mcpServers"].is_object()) return false;
    const json & servers = cfg["mcpServers"];
    if (!servers.contains("phone") || !servers["phone"].is_object()) return false;
    const json & p = servers["phone"];
    if (!p.contains("url") || !p["url"].is_string()) return false;
    std::string url = p["url"].get<std::string>();
    const std::string prefix = "http://127.0.0.1:";
    if (url.compare(0, prefix.size(), prefix) != 0) return false;
    const size_t slash = url.find('/', prefix.size());
    out.origin = slash == std::string::npos ? url : url.substr(0, slash);
    if (out.origin.size() == prefix.size()) return false;
    out.auth.clear();
    if (p.contains("headers") && p["headers"].is_object() && p["headers"].contains("Authorization") &&
        p["headers"]["Authorization"].is_string())
        out.auth = p["headers"]["Authorization"].get<std::string>();
    return true;
}

// The browser finds the tool server through mcp.json. While that file is malformed, use the last
// endpoint read from it, or the last-known-good backup, so the browser can still restore it.
bool tools_endpoint(const std::string & mcp_config_path, ToolsEndpoint & out) {
    static std::mutex m;
    static std::map<std::string, ToolsEndpoint> known;
    if (read_tools_endpoint(mcp_config_path, out)) {
        std::lock_guard<std::mutex> lk(m);
        known[mcp_config_path] = out;
        return true;
    }
    if (mcp_config_path.empty()) return false;
    std::ifstream in(fs::u8path(mcp_config_path), std::ios::binary);
    if (!in) return false;
    const json cfg = json::parse(in, nullptr, false);
    if (cfg.is_object() && (!cfg.contains("mcpServers") || cfg["mcpServers"].is_object())) return false;
    {
        std::lock_guard<std::mutex> lk(m);
        const auto it = known.find(mcp_config_path);
        if (it != known.end()) {
            out = it->second;
            return true;
        }
    }
    return read_tools_endpoint(mcp_config_path + ".bak", out);
}

void remember_tools_endpoint(const std::string & mcp_config_path) {
    ToolsEndpoint e;
    tools_endpoint(mcp_config_path, e);
}

// Passes one call to the tool server. False when it could not be reached or did not answer.
bool tools_forward(const ToolsEndpoint & e, const char * method, const char * path, const std::string & body,
                   int & status, std::string & answer, std::string * content_type = nullptr,
                   httplib::Headers * out_headers = nullptr) {
    httplib::Client cli(e.origin);
    cli.set_connection_timeout(2, 0);
    cli.set_read_timeout(30, 0);
    httplib::Headers headers;
    if (!e.auth.empty()) headers.emplace("Authorization", e.auth);
    httplib::Result res = std::string(method) == "GET" ? cli.Get(path, headers)
                                                      : cli.Post(path, headers, body, "application/json");
    if (!res) return false;
    status = res->status;
    answer = res->body;
    if (content_type) {
        const auto ct = res->headers.find("Content-Type");
        *content_type = ct != res->headers.end() ? ct->second : std::string("application/octet-stream");
    }
    if (out_headers) *out_headers = res->headers;
    return true;
}

void register_tools_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    // Read at request time: the routes are registered before wire_app fills d (server_run.cpp).
    svr.Get("/api/tools/state", [&d](const httplib::Request &, httplib::Response & res) {
        const std::string & mcp_path = d.mcp_config_path;
        ToolsEndpoint e;
        int status = 0;
        std::string answer;
        if (!tools_endpoint(mcp_path, e) || !tools_forward(e, "GET", "/manage/state", "", status, answer) || status != 200) {
            send_json(res, json{{"available", false}});
            return;
        }
        json state = json::parse(answer, nullptr, false);
        if (!state.is_object()) {
            send_json(res, json{{"available", false}});
            return;
        }
        state["available"] = true;
        send_json(res, state);
    });
    const auto forward = [&d](const char * path) {
        return [&d, path](const httplib::Request & req, httplib::Response & res) {
            const std::string & mcp_path = d.mcp_config_path;
            ToolsEndpoint e;
            int status = 0;
            std::string answer;
            if (!tools_endpoint(mcp_path, e)) return send_error(res, 404, "this server has no Tools settings", "no_tools");
            if (!tools_forward(e, "POST", path, req.body, status, answer))
                return send_error(res, 502, "the app's tool server did not answer", "tools_unreachable");
            res.status = status;
            res.set_content(answer, "application/json");
        };
    };
    svr.Post("/api/tools/set", forward("/manage/set"));
    svr.Post("/api/tools/import", forward("/manage/import"));
    svr.Post("/api/tools/enable", forward("/manage/enable"));
    svr.Post("/api/tools/delete", forward("/manage/delete"));
    svr.Post("/api/tools/code", forward("/manage/code"));
    svr.Post("/api/tools/mcp/save", forward("/manage/mcp/save"));
    svr.Post("/api/tools/mcp/enable", forward("/manage/mcp/enable"));
    svr.Post("/api/tools/mcp/delete", forward("/manage/mcp/delete"));
    svr.Post("/api/tools/mcp/upload", forward("/manage/mcp/upload"));
    svr.Post("/api/tools/mcp/open-script", forward("/manage/mcp/open-script"));
    svr.Post("/api/tools/mcp/restore", forward("/manage/mcp/restore"));
    svr.Get("/api/tools/mcp", [&d](const httplib::Request &, httplib::Response & res) {
        ToolsEndpoint e;
        int status = 0;
        std::string answer;
        if (!tools_endpoint(d.mcp_config_path, e)) return send_error(res, 404, "this server has no Tools settings", "no_tools");
        if (!tools_forward(e, "GET", "/manage/mcp", "", status, answer))
            return send_error(res, 502, "the app's tool server did not answer", "tools_unreachable");
        res.status = status;
        res.set_content(answer, "application/json");
    });
    svr.Post("/api/tools/mcp/reload", [&d](const httplib::Request &, httplib::Response & res) {
        if (!d.reload_mcp) return send_error(res, 404, "this server has no MCP reload", "no_mcp");
        send_json(res, d.reload_mcp());
    });
    // Remote interactive WebView2 challenge clearing: live screencast, pointer/keyboard input, close.
    svr.Get("/api/tools/webview/state", [&d](const httplib::Request & req, httplib::Response & res) {
        ToolsEndpoint e;
        int status = 0;
        std::string answer;
        res.set_header("Cache-Control", "no-store");
        const unsigned long long generation = d.agent ? d.agent->webview_owner_generation() : 0;
        if (!tools_endpoint(d.mcp_config_path, e) || !tools_forward(e, "GET", "/manage/webview/state", "", status, answer) ||
            status != 200) {
            send_json(res, json{{"active", false}});
            return;
        }
        json state = json::parse(answer, nullptr, false);
        if (d.agent && state.is_object()) {
            if (state.contains("active") && state["active"] == true) {
                const std::string owner = d.agent->webview_owner();
                if (!owner.empty()) {
                    if (req.has_param("conversation") && owner != req.get_param_value("conversation")) {
                        send_json(res, json{{"active", false}});
                        return;
                    }
                    state["conversation_id"] = owner;
                    answer = state.dump();
                }
            } else if (state.contains("active") && state["active"] == false) {
                d.agent->clear_webview_owner_if_inactive(generation);
            }
        }
        res.status = status;
        res.set_content(answer, "application/json");
    });
    svr.Get("/api/tools/webview/frame", [&d](const httplib::Request & req, httplib::Response & res) {
        ToolsEndpoint e;
        res.set_header("Cache-Control", "no-store");
        if (!tools_endpoint(d.mcp_config_path, e)) {
            res.status = 404;
            send_json(res, json{{"active", false}});
            return;
        }
        std::string path = "/manage/webview/frame";
        std::string qs;
        if (req.has_param("after")) {
            try {
                const uint64_t after = std::stoull(req.get_param_value("after"));
                qs += "after=" + std::to_string(after);
            } catch (...) {
            }
        }
        if (req.has_param("wait")) {
            try {
                const int wait = std::clamp(std::stoi(req.get_param_value("wait")), 0, 3000);
                if (!qs.empty()) qs += "&";
                qs += "wait=" + std::to_string(wait);
            } catch (...) {
            }
        }
        if (!qs.empty()) path += "?" + qs;
        int status = 0;
        std::string answer;
        std::string content_type;
        httplib::Headers out_headers;
        if (!tools_forward(e, "GET", path.c_str(), "", status, answer, &content_type, &out_headers)) {
            return send_error(res, 502, "the app's tool server did not answer", "tools_unreachable");
        }
        res.status = status;
        for (const char * h : {"X-WebView-Seq", "X-WebView-Session", "X-WebView-Width", "X-WebView-Height"}) {
            const auto it = out_headers.find(h);
            if (it != out_headers.end()) res.set_header(h, it->second);
        }
        if (status != 204) {
            res.set_content(answer, content_type);
        }
    });
    svr.Post("/api/tools/webview/input", forward("/manage/webview/input"));
    svr.Post("/api/tools/webview/close", [&d, close = forward("/manage/webview/close")](const httplib::Request & req,
                                                                                       httplib::Response & res) {
        close(req, res);
        if (d.agent) d.agent->set_webview_owner("");
    });
}

// Images the Windows app's local image generation saved (desktop/image_gen.h), in
// <data>/generated_images, for a client on the network (Vocal MOE Remote): the generate_image tool's
// result names its image with [[vocalmoe-image:<file>]], and the /imagine images kept with each
// conversation are listed in generated_images/chats.json. Behind the same access check as every
// /api route. A file is named by its bare name only, as the desktop app reads it.
bool generated_image_name(const std::string & n) {
    if (n.size() < 5 || n.size() > 120 || n.compare(n.size() - 4, 4, ".png") != 0) return false;
    return n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == std::string::npos &&
           n.find("..") == std::string::npos;
}

std::string read_whole(const fs::path & p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void register_generated_image_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    // Read at request time: the routes are registered before wire_app fills d (server_run.cpp), so
    // copies taken here were empty, and d.store null crashed the server on the first request.
    const auto images_dir = [&d] {
        return d.data_dir.empty() ? std::string() : (fs::u8path(d.data_dir) / "generated_images").u8string();
    };

    svr.Get(R"(/api/generated-images/file/([^/]+))", [&d, images_dir](const httplib::Request & req, httplib::Response & res) {
        const std::string dir = images_dir();
        const std::string name = req.matches[1].str();
        if (dir.empty() || !generated_image_name(name)) return send_error(res, 404, "no such image", "not_found");
        const fs::path p = fs::u8path(dir) / name;
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) return send_error(res, 404, "no such image", "not_found");
        const std::string bytes = read_whole(p);
        if (bytes.empty()) return send_error(res, 404, "no such image", "not_found");
        res.set_content(bytes, "image/png");
        res.set_header("Content-Disposition", "inline");
    });

    // The /imagine images kept with a conversation: [{id, file, prompt, after}].
    svr.Get(R"(/api/generated-images/chat/([^/]+))", [&d, images_dir](const httplib::Request & req, httplib::Response & res) {
        const std::string dir = images_dir();
        AgentStore * const store = d.store;
        if (!store) return send_error(res, 503, "store unavailable", "unavailable");
        const std::string id = req.matches[1].str();
        json conv;
        if (!store->conversation(id, conv)) return send_error(res, 404, "no such conversation", "not_found");
        if (hidden_from(req, conv)) return refuse_remote(res);
        if (chat_hidden(conv)) return refuse_chat_tier(res);
        json all = dir.empty() ? json() : json::parse(read_whole(fs::u8path(dir) / "chats.json"), nullptr, false);
        if (all.is_object() && all.contains(id) && all[id].is_array()) return send_json(res, all[id]);
        send_json(res, json::array());
    });

    // /imagine from a client on the network: the app's tool server draws the image and keeps it with
    // the conversation, as the desktop window's /imagine does. Body {conversation, prompt, after}, and
    // for /edit optionally referenceFile (a saved image's bare name) or referenceImage (a data URL).
    svr.Post("/api/generated-images/imagine", [&d](const httplib::Request & req, httplib::Response & res) {
        const std::string & mcp_path = d.mcp_config_path;
        AgentStore * const store = d.store;
        if (!store) return send_error(res, 503, "store unavailable", "unavailable");
        json b = json::parse(req.body, nullptr, false);
        if (!b.is_object() || !b.contains("conversation") || !b["conversation"].is_string() ||
            !b.contains("prompt") || !b["prompt"].is_string())
            return send_error(res, 400, "expected a conversation and a prompt", "invalid_request");
        json conv;
        if (!store->conversation(b["conversation"].get<std::string>(), conv))
            return send_error(res, 404, "no such conversation", "not_found");
        if (hidden_from(req, conv)) return refuse_remote(res);
        if (chat_hidden(conv)) return refuse_chat_tier(res);
        ToolsEndpoint e;
        if (!tools_endpoint(mcp_path, e)) return send_error(res, 404, "this server has no image generation", "no_images");
        httplib::Client cli(e.origin);
        cli.set_connection_timeout(2, 0);
        cli.set_read_timeout(600, 0);
        httplib::Headers headers;
        if (!e.auth.empty()) headers.emplace("Authorization", e.auth);
        httplib::Result r = cli.Post("/manage/imagine", headers, b.dump(), "application/json");
        if (!r) return send_error(res, 502, "the app's tool server did not answer", "tools_unreachable");
        if (r->status == 404) return send_error(res, 404, "this server has no image generation", "no_images");
        res.status = r->status;
        res.set_content(r->body, "application/json");
    });
}

void register_agent_routes(httplib::Server & svr, const AgentRouteDeps & d) {
    register_conversation_routes(svr, d);
    register_workspace_routes(svr, d);
    register_schedule_routes(svr, d);
    register_connect_routes(svr, d);
    register_tools_routes(svr, d);
    register_generated_image_routes(svr, d);
}

ConnectFacts local_connect_facts(const AgentRouteDeps & d) {
    ConnectFacts f;
    f.origin = d.origin;
    f.has_key = d.has_key;
    f.home = d.home;
    f.windows = platform::windows_paths();
    f.has_program = [](const std::string & p) { return !platform::find_program(p).empty(); };
    const json info = d.host ? d.host->info() : json();
    const json model = info.value("model", json());
    if (model.is_object() && info.value("state", "") == "ready") {
        f.model = model.value("name", "");
        f.context = model.value("n_ctx", 0);
        f.vision = model.value("vision", false);
        f.reasoning = model.value("think_ctl", "none") != "none";
    }
    if (f.context <= 0 && d.configured_ctx) f.context = d.configured_ctx();
    return f;
}

} // namespace bmoe::server
