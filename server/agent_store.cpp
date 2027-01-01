#include "agent_store.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace fs = std::filesystem;

namespace bmoe::server::agent {

std::time_t now_s() {
    return std::time(nullptr);
}

std::string new_id(const char * prefix) {
    static std::mutex m;
    static std::mt19937_64 rng{std::random_device{}()};
    static std::atomic<unsigned> seq{0};
    uint64_t r;
    {
        std::lock_guard<std::mutex> lk(m);
        r = rng();
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s%010llx%04x%08llx", prefix, (unsigned long long) now_s(),
                  seq.fetch_add(1) & 0xffff, (unsigned long long) (r & 0xffffffffull));
    return buf;
}

namespace {

bool read_json(const fs::path & p, json & out, std::vector<std::string> & warnings) {
    std::error_code ec;
    if (!fs::exists(p, ec)) return false;
    std::ostringstream ss;
    {
        // Closed before any rename below: Windows will not rename a file that is still open.
        std::ifstream f(p, std::ios::binary);
        ss << f.rdbuf();
    }
    try {
        out = json::parse(ss.str());
        return true;
    } catch (const std::exception & e) {
        warnings.push_back(p.u8string() + " does not parse (" + e.what() + "); set aside as .bad");
        fs::rename(p, fs::u8path(p.u8string() + ".bad"), ec);
        return false;
    }
}

json find_by_id(const json & arr, const std::string & id) {
    for (const json & e : arr)
        if (e.value("id", "") == id) return e;
    return nullptr;
}

bool erase_by_id(json & arr, const std::string & id) {
    for (auto it = arr.begin(); it != arr.end(); ++it)
        if (it->value("id", "") == id) {
            arr.erase(it);
            return true;
        }
    return false;
}

json summary(const json & c) {
    json s = c;
    s.erase("items");
    return s;
}

} // namespace

AgentStore::AgentStore(std::string data_dir) : data_dir_(std::move(data_dir)) {}


// ---- chatter memories ----

namespace {

bool is_space_byte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// Cuts `s` to at most `max_chars` UTF-8 characters (code points), never inside a character.
std::string cap_chars(const std::string & s, size_t max_chars) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;
        if (n == max_chars) return s.substr(0, i);
        ++n;
    }
    return s;
}

std::string trim_ascii(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space_byte(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && is_space_byte(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

} // namespace

std::string normalize_chatter_name(const std::string & raw) {
    // Same rules as ui/src/lib/profile.ts normalizeProfileName: '·' becomes a space, whitespace
    // collapses, trim, cap at 32 characters, trim again.
    std::string s;
    bool space = false;
    for (size_t i = 0; i < raw.size();) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        const bool middot = c == 0xC2 && i + 1 < raw.size() && static_cast<unsigned char>(raw[i + 1]) == 0xB7;
        if (middot || is_space_byte(c)) {
            space = true;
            i += middot ? 2 : 1;
            continue;
        }
        if (space && !s.empty()) s += ' ';
        space = false;
        size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        s += raw.substr(i, std::min(len, raw.size() - i));
        i += len;
    }
    return trim_ascii(cap_chars(s, 32));
}

std::string cap_memory_text(const std::string & raw) {
    return cap_chars(trim_ascii(raw), k_memory_max_chars);
}

std::string ascii_lower(const std::string & s) {
    std::string out = s;
    for (char & c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

namespace {
// Sets (or, with an empty text, removes) a chatter, matching an existing key case-insensitively.
// The latest saved spelling of the name becomes the key.
void set_chatter_locked(json & chatters, const std::string & name, const std::string & text) {
    const std::string key = ascii_lower(name);
    for (auto it = chatters.begin(); it != chatters.end();) {
        if (ascii_lower(it.key()) == key) it = chatters.erase(it);
        else ++it;
    }
    if (!text.empty()) chatters[name] = text;
}
} // namespace

std::string AgentStore::dir() const {
    return (fs::u8path(data_dir_) / "agent").u8string();
}

std::vector<std::string> AgentStore::load() {
    std::vector<std::string> warnings;
    std::lock_guard<std::mutex> lk(m_);
    const fs::path d = fs::u8path(dir());
    json j;
    if (read_json(d / "workspaces.json", j, warnings) && j.is_array()) workspaces_ = j;
    if (read_json(d / "tasks.json", j, warnings) && j.is_array()) tasks_ = j;
    if (read_json(d / "providers.json", j, warnings) && j.is_array()) providers_ = j;
    if (read_json(d / "system_prompts.json", j, warnings) && j.is_object()) {
        json clean{{"default_text", j.contains("default_text") && j["default_text"].is_string()
                                        ? j["default_text"].get<std::string>()
                                        : std::string()},
                   {"presets", json::array()}};
        if (j.contains("presets") && j["presets"].is_array()) {
            for (const json & p : j["presets"]) {
                if (p.is_object() && p.contains("id") && p["id"].is_string() && !p["id"].get<std::string>().empty() &&
                    p.contains("name") && p["name"].is_string() && !p["name"].get<std::string>().empty() &&
                    p.contains("text") && p["text"].is_string()) {
                    clean["presets"].push_back(json{{"id", p["id"]}, {"name", p["name"]}, {"text", p["text"]}});
                }
            }
        }
        system_prompts_ = std::move(clean);
    }
    if (read_json(d / "chatter_memories.json", j, warnings) && j.is_object()) {
        json clean{{"household", ""}, {"chatters", json::object()}};
        if (j.contains("household") && j["household"].is_string())
            clean["household"] = cap_memory_text(j["household"].get<std::string>());
        if (j.contains("chatters") && j["chatters"].is_object()) {
            for (auto it = j["chatters"].begin(); it != j["chatters"].end(); ++it) {
                if (!it.value().is_string()) continue;
                const std::string name = normalize_chatter_name(it.key());
                const std::string text = cap_memory_text(it.value().get<std::string>());
                if (name.empty() || text.empty()) continue;
                set_chatter_locked(clean["chatters"], name, text);
            }
        }
        memories_ = std::move(clean);
    }
    if (read_json(d / "chatter_pins.json", j, warnings) && j.is_object()) {
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!it.value().is_array()) continue;
            const std::string key = ascii_lower(normalize_chatter_name(it.key()));
            std::vector<std::string> ids;
            for (const json & v : it.value()) {
                if (!v.is_string()) continue;
                const std::string cid = v.get<std::string>();
                if (cid.empty()) continue;
                if (std::find(ids.begin(), ids.end(), cid) == ids.end()) ids.push_back(cid);
            }
            if (!ids.empty()) pins_[key] = std::move(ids);
        }
    }
    if (read_json(d / "skills.json", j, warnings) && j.is_object())
        for (auto it = j.begin(); it != j.end(); ++it)
            if (it.value().is_boolean()) skills_[it.key()] = it.value().get<bool>();
    if (read_json(fs::u8path(data_dir_) / "credentials.json", j, warnings) && j.is_object())
        for (auto it = j.begin(); it != j.end(); ++it)
            if (it.value().is_string()) keys_[it.key()] = it.value().get<std::string>();
    std::error_code ec;
    for (fs::directory_iterator it(d / "conversations", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".json") continue;
        json c;
        if (!read_json(it->path(), c, warnings) || !c.is_object() || !c.contains("id") || !c["id"].is_string())
            continue;
        if (!c.contains("items") || !c["items"].is_array()) c["items"] = json::array();
        const std::string st = c.value("state", "idle");
        // A run lives in this process: one that was going when the server stopped did not finish.
        if (st == "running" || st == "waiting") {
            c["state"] = "idle";
            for (json & item : c["items"]) {
                if (item.value("streaming", false)) item["streaming"] = false;
                const std::string is = item.value("state", "");
                if (is == "running" || is == "waiting") item["state"] = "error";
            }
            c["items"].push_back(
                {{"id", new_id("i")},
                 {"kind", "notice"},
                 {"level", "warn"},
                 {"text", "The server stopped while this conversation was running; its run ended there."}});
            save_conversation_locked(c);
        }
        conversations_[c["id"].get<std::string>()] = c;
    }
    return warnings;
}

void AgentStore::save_conversation_locked(const json & c) const {
    std::string err;
    const fs::path p = fs::u8path(dir()) / "conversations" / (c.value("id", "") + ".json");
    if (!write_file_atomic(p.u8string(), c.dump(-1, ' ', false, json::error_handler_t::replace), false, err))
        std::fprintf(stderr, "warning: %s\n", err.c_str());
}

void AgentStore::save_list_locked(const std::string & file, const json & j) const {
    std::string err;
    if (!write_file_atomic((fs::u8path(dir()) / file).u8string(), j.dump(2, ' ', false, json::error_handler_t::replace),
                           false, err))
        std::fprintf(stderr, "warning: %s\n", err.c_str());
}

bool AgentStore::save_credentials_locked(std::string & err) const {
    json j = json::object();
    for (const auto & [id, key] : keys_)
        j[id] = key;
    return write_file_atomic((fs::u8path(data_dir_) / "credentials.json").u8string(),
                             j.dump(2, ' ', false, json::error_handler_t::replace), true, err);
}


namespace {

std::string make_snippet(const std::string & text, size_t match_pos, size_t match_len) {
    constexpr size_t k_radius = 48;
    const size_t start_raw = match_pos > k_radius ? match_pos - k_radius : 0;
    size_t start = start_raw;
    // Advance to a UTF-8 code-point boundary.
    while (start < text.size() && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) ++start;
    const size_t end_raw = std::min(text.size(), match_pos + match_len + k_radius);
    size_t end = end_raw;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
    std::string raw = text.substr(start, end - start);
    // Collapse whitespace/newlines into single spaces.
    std::string flat;
    flat.reserve(raw.size());
    bool space = false;
    for (unsigned char ch : raw) {
        if (is_space_byte(ch)) {
            space = true;
        } else {
            if (space && !flat.empty()) flat += ' ';
            space = false;
            flat += static_cast<char>(ch);
        }
    }
    if (start > 0 && !flat.empty()) flat = "..." + flat;
    if (end < text.size() && !flat.empty()) flat += "...";
    return flat;
}

} // namespace

json AgentStore::search_conversations(const std::string & query, const std::string & chatter) const {
    const std::string q = ascii_lower(trim_ascii(query));
    const std::string pin_key = ascii_lower(normalize_chatter_name(chatter));
    std::vector<json> out;
    {
        std::lock_guard<std::mutex> lk(m_);
        std::vector<std::string> pinned_ids;
        if (const auto pit = pins_.find(pin_key); pit != pins_.end()) pinned_ids = pit->second;
        const auto is_pinned = [&](const std::string & id) {
            return std::find(pinned_ids.begin(), pinned_ids.end(), id) != pinned_ids.end();
        };
        for (const auto & [id, c] : conversations_) {
            const std::string title = c.value("title", std::string());
            const bool title_hit = q.empty() || ascii_lower(title).find(q) != std::string::npos;
            std::string snippet;
            bool body_hit = false;
            if (!q.empty() && c.contains("items") && c["items"].is_array()) {
                for (const json & item : c["items"]) {
                    if (!item.is_object()) continue;
                    const std::string kind = item.value("kind", "");
                    if (kind != "user" && kind != "assistant") continue;
                    if (!item.contains("text") || !item["text"].is_string()) continue;
                    const std::string & text = item["text"].get_ref<const std::string &>();
                    const std::string low = ascii_lower(text);
                    const size_t pos = low.find(q);
                    if (pos != std::string::npos) {
                        body_hit = true;
                        snippet = make_snippet(text, pos, q.size());
                        break;
                    }
                }
            }
            if (!title_hit && !body_hit) continue;
            json s = summary(c);
            if (!snippet.empty()) s["match_snippet"] = snippet;
            s["pinned"] = is_pinned(id);
            out.push_back(std::move(s));
        }
    }
    std::sort(out.begin(), out.end(), [](const json & a, const json & b) {
        const bool pa = a.value("pinned", false);
        const bool pb = b.value("pinned", false);
        if (pa != pb) return pa;
        return a.value("updated", 0LL) > b.value("updated", 0LL);
    });
    json arr = json::array();
    for (json & s : out) arr.push_back(std::move(s));
    return arr;
}

std::vector<std::string> AgentStore::pinned_conversations(const std::string & chatter) const {
    const std::string key = ascii_lower(normalize_chatter_name(chatter));
    std::lock_guard<std::mutex> lk(m_);
    const auto it = pins_.find(key);
    if (it == pins_.end()) return {};
    std::vector<std::string> live;
    for (const std::string & id : it->second)
        if (conversations_.count(id)) live.push_back(id);
    return live;
}

bool AgentStore::set_conversation_pinned(const std::string & chatter,
                                         const std::string & id,
                                         bool pinned,
                                         std::vector<std::string> & out) {
    const std::string key = ascii_lower(normalize_chatter_name(chatter));
    std::lock_guard<std::mutex> lk(m_);
    if (!conversations_.count(id)) return false;
    auto & vec = pins_[key];
    vec.erase(std::remove(vec.begin(), vec.end(), id), vec.end());
    if (pinned) vec.push_back(id);
    if (vec.empty()) pins_.erase(key);
    json pj = json::object();
    for (const auto & [k, v] : pins_) pj[k] = v;
    save_list_locked("chatter_pins.json", pj);
    if (const auto it = pins_.find(key); it != pins_.end()) out = it->second;
    else out.clear();
    return true;
}

json AgentStore::list_conversations() const {
    std::vector<json> out;
    {
        std::lock_guard<std::mutex> lk(m_);
        for (const auto & [id, c] : conversations_)
            out.push_back(summary(c));
    }
    std::sort(out.begin(), out.end(),
              [](const json & a, const json & b) { return a.value("updated", 0LL) > b.value("updated", 0LL); });
    json arr = json::array();
    for (json & s : out)
        arr.push_back(std::move(s));
    return arr;
}

bool conversation_reaches(const json & conv) {
    return conv.value("workspace", json(nullptr)).is_string() || conv.value("route", "local") != "local" ||
           conv.value("agent", "builtin") != "builtin";
}

bool network_may_not_set(const json & fields) {
    return (fields.contains("workspace") && !fields["workspace"].is_null()) ||
           (fields.contains("route") && fields["route"] != "local") ||
           (fields.contains("mode") && fields["mode"] == "full") ||
           (fields.contains("agent") && fields["agent"] != "builtin");
}

bool AgentStore::reaches(const std::string & id) const {
    std::lock_guard<std::mutex> lk(m_);
    const auto it = conversations_.find(id);
    return it != conversations_.end() && conversation_reaches(it->second);
}

bool AgentStore::conversation(const std::string & id, json & out) const {
    std::lock_guard<std::mutex> lk(m_);
    const auto it = conversations_.find(id);
    if (it == conversations_.end()) return false;
    out = it->second;
    return true;
}

json AgentStore::create_conversation(json fields) {
    const std::time_t t = now_s();
    json c{{"id", new_id("c")},
           {"title", fields.value("title", std::string())},
           {"workspace", fields.value("workspace", json(nullptr))},
           {"mode", fields.value("mode", std::string("ask"))},
           {"route", fields.value("route", std::string("local"))},
           {"agent", fields.value("agent", std::string("builtin"))},
           {"system", fields.value("system", std::string())},
           {"state", "idle"},
           {"created", t},
           {"updated", t},
           {"task", fields.value("task", json(nullptr))},
           {"items", fields.contains("items") && fields["items"].is_array() ? fields["items"] : json::array()}};
    std::lock_guard<std::mutex> lk(m_);
    conversations_[c["id"].get<std::string>()] = c;
    save_conversation_locked(c);
    return c;
}

bool AgentStore::edit_conversation(const std::string & id,
                                   const std::function<void(json &)> & edit,
                                   bool persist,
                                   json * after) {
    std::lock_guard<std::mutex> lk(m_);
    const auto it = conversations_.find(id);
    if (it == conversations_.end()) return false;
    edit(it->second);
    it->second["updated"] = now_s();
    if (persist) save_conversation_locked(it->second);
    if (after) *after = it->second;
    return true;
}

bool AgentStore::remove_conversation(const std::string & id) {
    std::lock_guard<std::mutex> lk(m_);
    if (!conversations_.erase(id)) return false;
    bool pins_changed = false;
    for (auto it = pins_.begin(); it != pins_.end();) {
        auto & vec = it->second;
        const size_t before = vec.size();
        vec.erase(std::remove(vec.begin(), vec.end(), id), vec.end());
        if (vec.size() != before) pins_changed = true;
        if (vec.empty()) it = pins_.erase(it);
        else ++it;
    }
    if (pins_changed) {
        json pj = json::object();
        for (const auto & [k, vec] : pins_) pj[k] = vec;
        save_list_locked("chatter_pins.json", pj);
    }
    std::error_code ec;
    fs::remove(fs::u8path(dir()) / "conversations" / (id + ".json"), ec);
    return true;
}

bool AgentStore::upsert_item(const std::string & conversation, const json & item, bool persist) {
    return edit_conversation(
        conversation,
        [&](json & c) {
            const std::string id = item.value("id", "");
            for (json & existing : c["items"])
                if (existing.value("id", "") == id) {
                    existing = item;
                    return;
                }
            c["items"].push_back(item);
        },
        persist);
}

json AgentStore::workspaces() const {
    std::lock_guard<std::mutex> lk(m_);
    return workspaces_;
}

bool AgentStore::workspace(const std::string & id, json & out) const {
    std::lock_guard<std::mutex> lk(m_);
    out = find_by_id(workspaces_, id);
    return !out.is_null();
}

bool AgentStore::add_workspace(const std::string & path, const std::string & name, json & out, std::string & err) {
    std::error_code ec;
    const fs::path p = fs::u8path(path);
    if (path.empty() || !p.is_absolute() || !fs::is_directory(p, ec)) {
        err = "not a folder: " + path + " (give the absolute path of an existing folder)";
        return false;
    }
    const std::string real = fs::canonical(p, ec).u8string();
    if (ec) {
        err = "cannot resolve " + path;
        return false;
    }
    std::lock_guard<std::mutex> lk(m_);
    for (const json & w : workspaces_)
        if (w.value("path", "") == real) {
            out = w;
            return true;
        }
    std::string n = name;
    if (n.empty()) n = fs::u8path(real).filename().u8string();
    if (n.empty()) n = real;
    out = json{{"id", new_id("w")}, {"name", n}, {"path", real}};
    workspaces_.push_back(out);
    save_list_locked("workspaces.json", workspaces_);
    return true;
}

bool AgentStore::remove_workspace(const std::string & id) {
    std::lock_guard<std::mutex> lk(m_);
    if (!erase_by_id(workspaces_, id)) return false;
    save_list_locked("workspaces.json", workspaces_);
    return true;
}

std::map<std::string, bool> AgentStore::skill_switches() const {
    std::lock_guard<std::mutex> lk(m_);
    return skills_;
}

void AgentStore::set_skill_enabled(const std::string & name, bool enabled) {
    std::lock_guard<std::mutex> lk(m_);
    skills_[name] = enabled;
    json j = json::object();
    for (const auto & [n, on] : skills_)
        j[n] = on;
    save_list_locked("skills.json", j);
}

json AgentStore::tasks() const {
    std::lock_guard<std::mutex> lk(m_);
    return tasks_;
}

bool AgentStore::task(const std::string & id, json & out) const {
    std::lock_guard<std::mutex> lk(m_);
    out = find_by_id(tasks_, id);
    return !out.is_null();
}

void AgentStore::put_task(const json & task) {
    std::lock_guard<std::mutex> lk(m_);
    const std::string id = task.value("id", "");
    bool replaced = false;
    for (json & t : tasks_)
        if (t.value("id", "") == id) {
            t = task;
            replaced = true;
        }
    if (!replaced) tasks_.push_back(task);
    save_list_locked("tasks.json", tasks_);
}

bool AgentStore::remove_task(const std::string & id) {
    std::lock_guard<std::mutex> lk(m_);
    if (!erase_by_id(tasks_, id)) return false;
    save_list_locked("tasks.json", tasks_);
    return true;
}

json AgentStore::providers() const {
    std::lock_guard<std::mutex> lk(m_);
    json out = json::array();
    for (json p : providers_) {
        const auto k = keys_.find(p.value("id", ""));
        p["has_key"] = k != keys_.end() && !k->second.empty();
        out.push_back(p);
    }
    return out;
}

bool AgentStore::provider(const std::string & id, json & out, std::string & key) const {
    std::lock_guard<std::mutex> lk(m_);
    out = find_by_id(providers_, id);
    if (out.is_null()) return false;
    const auto k = keys_.find(id);
    key = k == keys_.end() ? "" : k->second;
    out["has_key"] = !key.empty();
    return true;
}

bool AgentStore::put_provider(const json & provider, const std::string * key, std::string & err) {
    std::lock_guard<std::mutex> lk(m_);
    const std::string id = provider.value("id", "");
    json stored = provider;
    stored.erase("api_key");
    stored.erase("has_key");
    bool replaced = false;
    for (json & p : providers_)
        if (p.value("id", "") == id) {
            p = stored;
            replaced = true;
        }
    if (!replaced) providers_.push_back(stored);
    if (key) {
        if (key->empty())
            keys_.erase(id);
        else
            keys_[id] = *key;
        if (!save_credentials_locked(err)) return false;
    }
    save_list_locked("providers.json", providers_);
    return true;
}

bool AgentStore::remove_provider(const std::string & id) {
    std::lock_guard<std::mutex> lk(m_);
    if (!erase_by_id(providers_, id)) return false;
    keys_.erase(id);
    std::string err;
    if (!save_credentials_locked(err)) std::fprintf(stderr, "warning: %s\n", err.c_str());
    save_list_locked("providers.json", providers_);
    return true;
}

json AgentStore::system_prompts() const {
    std::lock_guard<std::mutex> lk(m_);
    return system_prompts_;
}

void AgentStore::set_system_prompts(json data) {
    std::lock_guard<std::mutex> lk(m_);
    system_prompts_ = std::move(data);
    save_list_locked("system_prompts.json", system_prompts_);
}

json AgentStore::memories() const {
    std::lock_guard<std::mutex> lk(m_);
    return memories_;
}

json AgentStore::update_memories(const std::string * household, const std::string * chatter, const std::string * text) {
    std::lock_guard<std::mutex> lk(m_);
    if (household) memories_["household"] = cap_memory_text(*household);
    if (chatter && text) {
        const std::string name = normalize_chatter_name(*chatter);
        if (!name.empty()) set_chatter_locked(memories_["chatters"], name, cap_memory_text(*text));
    }
    save_list_locked("chatter_memories.json", memories_);
    return memories_;
}

} // namespace bmoe::server::agent
