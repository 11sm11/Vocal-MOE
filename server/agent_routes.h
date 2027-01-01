// The agent's HTTP routes (docs/agent.md, docs/server-api.md#agent): conversations and their runs,
// workspaces, skills, tasks, providers and connecting other apps. Registered by server_run.cpp
// beside the rest of the API; the policy they call lives in agent.h, agent_store.h and connect.h.
#pragma once

#include "agent.h"
#include "agent_store.h"
#include "connect.h"
#include "engine_host.h"
#include "json_util.h"

#include <functional>
#include <string>

namespace httplib {
class Server;
}

namespace bmoe::server {

struct AgentRouteDeps {
    agent::Agent * agent = nullptr;
    agent::AgentStore * store = nullptr;
    EngineHost * host = nullptr;
    EventBus * bus = nullptr;
    McpHub * mcp = nullptr;
    std::string user_skills_dir;         // `<data>/skills`: where a person's own skills are written
    json clients;                        // catalog/clients.json, parsed ({} when there is none)
    Connections * connections = nullptr; // Connect and Disconnect over that catalog
    std::string origin;                  // the address clients reach this server at, for their settings
    bool has_key = false;                // the server requires an API key
    bool serves_network = false;         // bound beyond loopback: other devices may reach it
    std::string home;                    // the user's home folder (platform::home_dir())
    std::function<int()> configured_ctx; // the context a load would serve, while none is loaded
    // The MCP servers' config (<data>/mcp.json): names the Windows app's tool server, whose
    // Settings > Tools bmoe-server passes on to a browser over /api/tools/*.
    std::string mcp_config_path;
    // Reloads McpHub from mcp_config_path after Settings > Tools edits mcp.json.
    std::function<json()> reload_mcp;
    // The data folder: holds generated_images, the images the Windows app's local image generation
    // saved, which /api/generated-images/* serves to a client on the network (Vocal MOE Remote).
    std::string data_dir;
};

// The facts an agent's settings are written from, for an agent on this computer: this server's
// address, the loaded model, its context (or the configured one while none is loaded).
ConnectFacts local_connect_facts(const AgentRouteDeps & deps);

// `deps` must outlive the server.
void register_agent_routes(httplib::Server & svr, const AgentRouteDeps & deps);
// Remembers the desktop tool server named in mcp.json, for when that file later becomes malformed.
void remember_tools_endpoint(const std::string & mcp_config_path);

} // namespace bmoe::server
