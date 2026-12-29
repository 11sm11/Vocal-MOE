// The Windows app's tools, the Android app's (examples/android/.../tools): web search, reading a
// page, this computer, location, calendar, clipboard, and tools the model writes or installs.
// Served to the engine as an MCP server over HTTP on loopback, named in the data folder's mcp.json
// as trusted (its tools only read: no approval card) and unprefixed, exactly as the phone does.
#pragma once

#include "image_gen.h"
#include "webview_fetch.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <string>

namespace bmoe::desktop::tools {

using nlohmann::ordered_json;
using json = nlohmann::ordered_json; // the desktop app's (app_core.h)

class ToolServer {
public:
    // Told (from a tool thread) when the model asks to add a tool, or a waiting ask ends.
    using Notify = std::function<void()>;

    // image_gen, when given, adds the generate_image tool while image generation is switched on.
    ToolServer(std::string data_dir, Notify notify, images::ImageGen * image_gen = nullptr);
    ~ToolServer();
    ToolServer(const ToolServer &) = delete;
    ToolServer & operator=(const ToolServer &) = delete;

    // Listens on loopback and names itself in <data>/mcp.json, keeping any other MCP servers the
    // file lists. False when it could not listen: then its entry is removed and the engine starts
    // without these tools.
    bool start();
    void stop();

    // Settings > Tools, for the page: the switches, the search provider and keys, the saved tools,
    // and the tool waiting for approval, if any.
    json state() const;
    // Changes settings: {master, web, device, location, calendar, clipboard, custom, provider,
    // braveKey, tavilyKey, searxUrl}. Answers the new state; throws on a bad value.
    json set(const json & patch);
    // The person's answer to the waiting ask identified by id.
    json answer(long long id, bool yes);
    // Settings > Tools > Import tool: a tool's JSON definition from a file. Answers {ok, message}.
    json import_tool(const std::string & text);
    json set_enabled(const std::string & name, bool on);
    json remove(const std::string & name);
    // Updates an existing custom tool's JS code in place after validating syntax and run(args).
    json update_code(const std::string & name, const std::string & code);
    // Settings > Tools > MCP: manage user servers in <data>/mcp.json and upload/edit scripts.
    json mcp_save(const json & req);
    json mcp_enable(const std::string & name, bool on);
    json mcp_remove(const std::string & name);
    json mcp_upload_script(const std::string & filename, const std::string & content);
    json mcp_open_script(const std::string & path);
    json mcp_list() const;
    json mcp_restore();
    // Remote interactive WebView2 challenge clearing.
    json webview_state() const;
    RemoteChallengeFrame webview_frame(uint64_t after_seq = 0, int wait_ms = 0) const;
    json webview_input(const json & req);
    json webview_close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bmoe::desktop::tools
