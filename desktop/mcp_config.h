// MCP servers config (<data>/mcp.json) management for Settings > Tools.
// Pure cross-platform JSON/file helpers so desktop_test exercises the exact production rules.
#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace bmoe::desktop::mcp {

using nlohmann::ordered_json;

inline constexpr const char * kInternalServer = "phone";
inline constexpr size_t kMaxScriptBytes = 512 * 1024;

// Reads <data>/mcp.json (stripping any UTF-8 BOM). Missing or empty file yields an empty
// {"mcpServers": {}} object. Returns false with err when the file exists and is malformed.
bool read_mcp_file(const std::filesystem::path & mcp_path, ordered_json & out, std::string & err);

// True when <mcp_path>.bak exists and is a valid MCP config.
bool has_valid_backup(const std::filesystem::path & mcp_path);

// Restores <mcp_path> from <mcp_path>.bak without changing the backup. Keeps the current "phone"
// entry, or writes the running tool server's entry (live_port > 0) when the current one is unreadable.
bool restore_backup(const std::filesystem::path & mcp_path, std::string & err);
bool restore_backup(const std::filesystem::path & mcp_path, std::string & err, int live_port, const std::string & live_key);

// Updates or removes the internal "phone" server entry in mcp.json (port <= 0 removes it).
// Never wipes a malformed mcp.json: leaves it and its backup untouched and returns false.
bool write_phone_entry(const std::filesystem::path & mcp_path, int port, const std::string & key);

// First argument ending in a script extension (.py, .js, .ts, .mjs, .cjs, .ps1, .bat, .cmd, .sh),
// or the first argument naming an existing regular file on disk.
std::string detect_script_path(const std::vector<std::string> & args);

// Lists user-managed MCP servers from mcp.json (excluding "phone").
// If mcp.json is malformed, sets warning and returns an empty array without modifying the file.
ordered_json list_servers(const std::filesystem::path & mcp_path, std::string & warning);

// Adds or updates an MCP server entry in mcp.json (supports optional oldName for renaming).
bool save_server(const std::filesystem::path & mcp_path, const ordered_json & req, std::string & err);

// Sets or clears "disabled": true on a named MCP server entry in mcp.json.
bool set_server_enabled(const std::filesystem::path & mcp_path, const std::string & name, bool enabled, std::string & err);

// Removes a named MCP server entry from mcp.json (refusing "phone").
bool delete_server(const std::filesystem::path & mcp_path, const std::string & name, std::string & err);

// Validates a script filename (rejecting path traversal, unsafe chars, or disallowed extensions).
bool sanitize_script_filename(const std::string & raw_name, std::string & out_name, std::string & err);

// Saves an uploaded MCP script into data_dir/<sanitized_name> and returns its full path.
bool save_uploaded_script(const std::filesystem::path & data_dir,
                          const std::string & filename,
                          const std::string & content,
                          std::filesystem::path & saved_path,
                          std::string & err);

} // namespace bmoe::desktop::mcp
