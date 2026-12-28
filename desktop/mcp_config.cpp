#include "mcp_config.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace bmoe::desktop::mcp {

namespace {

std::string trim(const std::string & s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lower_ascii(std::string s) {
    for (char & c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string read_text(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_text(const fs::path & p, const std::string & s) {
    std::error_code ec;
    if (!p.parent_path().empty()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
    return static_cast<bool>(out);
}

std::string str_field(const ordered_json & o, const char * key) {
    return o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : std::string();
}

bool has_script_extension(const std::string & path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = lower_ascii(path.substr(dot));
    return ext == ".py" || ext == ".js" || ext == ".ts" || ext == ".mjs" || ext == ".cjs" ||
           ext == ".ps1" || ext == ".bat" || ext == ".cmd" || ext == ".sh";
}

bool is_windows_reserved(const std::string & stem_lower) {
    if (stem_lower == "con" || stem_lower == "prn" || stem_lower == "aux" || stem_lower == "nul") return true;
    if (stem_lower.size() == 4 && (stem_lower.rfind("com", 0) == 0 || stem_lower.rfind("lpt", 0) == 0) &&
        stem_lower[3] >= '1' && stem_lower[3] <= '9')
        return true;
    return false;
}

bool validate_entry(const ordered_json & entry, std::string & err) {
    if (!entry.is_object()) {
        err = "MCP server entry must be a JSON object.";
        return false;
    }
    const std::string cmd = trim(str_field(entry, "command"));
    const std::string url = trim(str_field(entry, "url"));
    if (cmd.empty() && url.empty()) {
        err = "Enter a command (for example, python) or an http:// URL.";
        return false;
    }
    if (cmd.empty() && url.rfind("http://", 0) != 0) {
        err = "HTTP MCP URL must start with http://.";
        return false;
    }
    return true;
}

fs::path backup_path(const fs::path & mcp_path) {
    fs::path bak = mcp_path;
    bak += ".bak";
    return bak;
}

ordered_json phone_entry(int port, const std::string & key) {
    return {{"url", "http://127.0.0.1:" + std::to_string(port) + "/mcp"},
            {"headers", {{"Authorization", "Bearer " + key}}},
            {"trust", "read"},
            {"prefix", false},
            {"timeout_ms", 300000}};
}

bool has_content(const fs::path & p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    std::string raw = read_text(p);
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF)
        raw.erase(0, 3);
    return !trim(raw).empty();
}

} // namespace

bool read_mcp_file(const fs::path & mcp_path, ordered_json & out, std::string & err) {
    err.clear();
    std::error_code ec;
    if (!fs::exists(mcp_path, ec)) {
        out = ordered_json{{"mcpServers", ordered_json::object()}};
        return true;
    }
    std::string raw = read_text(mcp_path);
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
    }
    if (trim(raw).empty()) {
        out = ordered_json{{"mcpServers", ordered_json::object()}};
        return true;
    }
    ordered_json parsed = ordered_json::parse(raw, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        err = "mcp.json is not valid JSON";
        return false;
    }
    if (!parsed.contains("mcpServers")) {
        parsed["mcpServers"] = ordered_json::object();
    } else if (!parsed["mcpServers"].is_object()) {
        err = "mcp.json has a non-object mcpServers field";
        return false;
    }
    out = std::move(parsed);
    return true;
}

namespace {

// Copies the current mcp.json to mcp.json.bak only when it is a valid, non-empty config.
bool backup_current(const fs::path & mcp_path, std::string & err) {
    if (!has_content(mcp_path)) return true;
    ordered_json cfg;
    if (!read_mcp_file(mcp_path, cfg, err)) return false;
    if (!write_text(backup_path(mcp_path), read_text(mcp_path))) {
        err = "Could not write mcp.json.bak.";
        return false;
    }
    return true;
}

} // namespace

bool has_valid_backup(const fs::path & mcp_path) {
    const fs::path bak = backup_path(mcp_path);
    if (!has_content(bak)) return false;
    ordered_json cfg;
    std::string err;
    return read_mcp_file(bak, cfg, err);
}

bool restore_backup(const fs::path & mcp_path, std::string & err) {
    return restore_backup(mcp_path, err, 0, std::string());
}

bool restore_backup(const fs::path & mcp_path, std::string & err, int live_port, const std::string & live_key) {
    err.clear();
    const fs::path bak = backup_path(mcp_path);
    ordered_json restored;
    if (!has_content(bak) || !read_mcp_file(bak, restored, err)) {
        err = "There is no valid mcp.json.bak to restore.";
        return false;
    }
    ordered_json current;
    std::string current_err;
    if (read_mcp_file(mcp_path, current, current_err) && current["mcpServers"].contains(kInternalServer)) {
        restored["mcpServers"][kInternalServer] = current["mcpServers"][kInternalServer];
    } else if (live_port > 0) {
        restored["mcpServers"][kInternalServer] = phone_entry(live_port, live_key);
    }
    if (!write_text(mcp_path, restored.dump(2))) {
        err = "Could not write mcp.json.";
        return false;
    }
    return true;
}

bool write_phone_entry(const fs::path & mcp_path, int port, const std::string & key) {
    ordered_json cfg;
    std::string err;
    if (!read_mcp_file(mcp_path, cfg, err)) {
        std::fprintf(stderr, "warning: %s (%s); kept original file and .bak backup untouched\n",
                     mcp_path.u8string().c_str(), err.c_str());
        return false;
    }
    const auto seed_backup = [&]() {
        if (has_valid_backup(mcp_path)) return;
        std::string backup_err;
        if (!backup_current(mcp_path, backup_err))
            std::fprintf(stderr, "warning: %s: %s\n", mcp_path.u8string().c_str(), backup_err.c_str());
    };
    seed_backup();
    if (port > 0) {
        cfg["mcpServers"][kInternalServer] = phone_entry(port, key);
    } else {
        cfg["mcpServers"].erase(kInternalServer);
    }
    if (port <= 0 && cfg["mcpServers"].empty() && cfg.size() == 1) {
        std::error_code ec;
        fs::remove(mcp_path, ec);
        return true;
    }
    const bool written = write_text(mcp_path, cfg.dump(2));
    if (written && port > 0) seed_backup();
    return written;
}

std::string detect_script_path(const std::vector<std::string> & args) {
    for (const std::string & a : args) {
        if (!a.empty() && has_script_extension(a)) return a;
    }
    std::error_code ec;
    for (const std::string & a : args) {
        if (!a.empty() && fs::is_regular_file(fs::u8path(a), ec)) return a;
    }
    return {};
}

ordered_json list_servers(const fs::path & mcp_path, std::string & warning) {
    warning.clear();
    ordered_json cfg;
    std::string err;
    if (!read_mcp_file(mcp_path, cfg, err)) {
        warning = err + ". Fix or remove mcp.json before editing MCP servers.";
        return ordered_json::array();
    }
    ordered_json out = ordered_json::array();
    for (const auto & [name, entry] : cfg["mcpServers"].items()) {
        if (name == kInternalServer || !entry.is_object()) continue;
        const bool disabled = entry.contains("disabled") && entry["disabled"].is_boolean() && entry["disabled"].get<bool>();
        std::vector<std::string> args;
        if (entry.contains("args") && entry["args"].is_array()) {
            for (const auto & a : entry["args"]) {
                if (a.is_string()) args.push_back(a.get<std::string>());
            }
        }
        ordered_json env = ordered_json::object();
        if (entry.contains("env") && entry["env"].is_object()) {
            for (const auto & [k, v] : entry["env"].items()) {
                if (v.is_string()) env[k] = v.get<std::string>();
            }
        }
        ordered_json headers = ordered_json::object();
        if (entry.contains("headers") && entry["headers"].is_object()) {
            for (const auto & [k, v] : entry["headers"].items()) {
                if (v.is_string()) headers[k] = v.get<std::string>();
            }
        }
        int timeout_ms = 0;
        if (entry.contains("timeout_ms") && entry["timeout_ms"].is_number_integer()) {
            timeout_ms = entry["timeout_ms"].get<int>();
        }
        const bool prefix = entry.contains("prefix") && entry["prefix"].is_boolean() ? entry["prefix"].get<bool>() : true;
        out.push_back({
            {"name", name},
            {"enabled", !disabled},
            {"command", str_field(entry, "command")},
            {"args", args},
            {"env", env},
            {"cwd", str_field(entry, "cwd")},
            {"timeout_ms", timeout_ms},
            {"trust", str_field(entry, "trust")},
            {"prefix", prefix},
            {"url", str_field(entry, "url")},
            {"headers", headers},
            {"scriptPath", detect_script_path(args)},
            {"raw", entry},
        });
    }
    return out;
}

bool save_server(const fs::path & mcp_path, const ordered_json & req, std::string & err) {
    err.clear();
    if (!req.is_object()) {
        err = "Expected an MCP server object.";
        return false;
    }
    const std::string name = trim(str_field(req, "name"));
    if (name.empty()) {
        err = "MCP server name cannot be empty.";
        return false;
    }
    if (name == kInternalServer) {
        err = "The name \"phone\" is reserved for built-in tools.";
        return false;
    }
    const std::string old_name = trim(str_field(req, "oldName"));
    if (!old_name.empty() && old_name == kInternalServer) {
        err = "The built-in \"phone\" server cannot be edited.";
        return false;
    }

    ordered_json cfg;
    if (!read_mcp_file(mcp_path, cfg, err)) {
        err += " (fix or restore mcp.json before saving)";
        return false;
    }

    ordered_json & servers = cfg["mcpServers"];
    if (!old_name.empty() && old_name != name && servers.contains(name)) {
        err = "An MCP server named \"" + name + "\" already exists.";
        return false;
    }

    ordered_json entry;
    if (req.contains("raw") && req["raw"].is_object()) {
        entry = req["raw"];
        if (req.contains("enabled") && req["enabled"].is_boolean()) {
            if (req["enabled"].get<bool>()) entry.erase("disabled");
            else entry["disabled"] = true;
        }
    } else {
        entry = ordered_json::object();
        const std::string cmd = trim(str_field(req, "command"));
        const std::string url = trim(str_field(req, "url"));
        if (!cmd.empty()) {
            entry["command"] = cmd;
            ordered_json args = ordered_json::array();
            if (req.contains("args") && req["args"].is_array()) {
                for (const auto & a : req["args"]) {
                    if (a.is_string() && !a.get<std::string>().empty()) args.push_back(a.get<std::string>());
                }
            }
            if (!args.empty()) entry["args"] = std::move(args);
            if (req.contains("env") && req["env"].is_object() && !req["env"].empty()) {
                ordered_json env = ordered_json::object();
                for (const auto & [k, v] : req["env"].items()) {
                    if (!k.empty() && v.is_string()) env[k] = v.get<std::string>();
                }
                if (!env.empty()) entry["env"] = std::move(env);
            }
            const std::string cwd = trim(str_field(req, "cwd"));
            if (!cwd.empty()) entry["cwd"] = cwd;
        } else if (!url.empty()) {
            entry["url"] = url;
            if (req.contains("headers") && req["headers"].is_object() && !req["headers"].empty()) {
                ordered_json headers = ordered_json::object();
                for (const auto & [k, v] : req["headers"].items()) {
                    if (!k.empty() && v.is_string()) headers[k] = v.get<std::string>();
                }
                if (!headers.empty()) entry["headers"] = std::move(headers);
            }
        }
        if (req.contains("timeout_ms") && req["timeout_ms"].is_number_integer()) {
            const int t = req["timeout_ms"].get<int>();
            if (t > 0) entry["timeout_ms"] = t;
        }
        const std::string trust = trim(str_field(req, "trust"));
        if (!trust.empty()) entry["trust"] = trust;
        if (req.contains("prefix") && req["prefix"].is_boolean()) {
            entry["prefix"] = req["prefix"].get<bool>();
        }
        if (req.contains("enabled") && req["enabled"].is_boolean() && !req["enabled"].get<bool>()) {
            entry["disabled"] = true;
        }
    }

    if (!validate_entry(entry, err)) return false;
    if (!old_name.empty() && old_name != name) servers.erase(old_name);
    servers[name] = std::move(entry);
    if (!backup_current(mcp_path, err)) return false;
    if (!write_text(mcp_path, cfg.dump(2))) {
        err = "Could not write mcp.json.";
        return false;
    }
    return true;
}

bool set_server_enabled(const fs::path & mcp_path, const std::string & name, bool enabled, std::string & err) {
    err.clear();
    if (name.empty() || name == kInternalServer) {
        err = "Invalid MCP server name.";
        return false;
    }
    ordered_json cfg;
    if (!read_mcp_file(mcp_path, cfg, err)) {
        err += " (fix or restore mcp.json before saving)";
        return false;
    }
    ordered_json & servers = cfg["mcpServers"];
    if (!servers.contains(name) || !servers[name].is_object()) {
        err = "No MCP server named \"" + name + "\".";
        return false;
    }
    if (enabled) servers[name].erase("disabled");
    else servers[name]["disabled"] = true;
    if (!backup_current(mcp_path, err)) return false;
    if (!write_text(mcp_path, cfg.dump(2))) {
        err = "Could not write mcp.json.";
        return false;
    }
    return true;
}

bool delete_server(const fs::path & mcp_path, const std::string & name, std::string & err) {
    err.clear();
    if (name.empty() || name == kInternalServer) {
        err = "Invalid MCP server name.";
        return false;
    }
    ordered_json cfg;
    if (!read_mcp_file(mcp_path, cfg, err)) {
        err += " (fix or restore mcp.json before saving)";
        return false;
    }
    cfg["mcpServers"].erase(name);
    if (!backup_current(mcp_path, err)) return false;
    if (!write_text(mcp_path, cfg.dump(2))) {
        err = "Could not write mcp.json.";
        return false;
    }
    return true;
}

bool sanitize_script_filename(const std::string & raw_name, std::string & out_name, std::string & err) {
    err.clear();
    out_name.clear();
    const std::string trimmed = trim(raw_name);
    if (trimmed.empty() || trimmed.size() > 128) {
        err = "Invalid script filename.";
        return false;
    }
    if (trimmed.find('/') != std::string::npos || trimmed.find('\\') != std::string::npos ||
        trimmed.find("..") != std::string::npos || trimmed[0] == '.') {
        err = "Filename must not contain path separators or traversal.";
        return false;
    }
    for (unsigned char c : trimmed) {
        const bool ok = std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == ' ';
        if (!ok) {
            err = "Filename contains unsupported characters.";
            return false;
        }
    }
    if (!has_script_extension(trimmed)) {
        err = "Unsupported script file extension.";
        return false;
    }
    const size_t dot = trimmed.find_last_of('.');
    const std::string stem = lower_ascii(trimmed.substr(0, dot));
    if (stem.empty() || is_windows_reserved(stem)) {
        err = "Invalid script filename.";
        return false;
    }
    out_name = trimmed;
    return true;
}

bool save_uploaded_script(const fs::path & data_dir,
                          const std::string & filename,
                          const std::string & content,
                          fs::path & saved_path,
                          std::string & err) {
    err.clear();
    if (content.size() > kMaxScriptBytes) {
        err = "Script file is too large (max 512 KB).";
        return false;
    }
    std::string clean_name;
    if (!sanitize_script_filename(filename, clean_name, err)) return false;
    fs::path dst = data_dir / fs::u8path(clean_name);
    if (!write_text(dst, content)) {
        err = "Could not save uploaded script.";
        return false;
    }
    saved_path = dst;
    return true;
}

} // namespace bmoe::desktop::mcp
