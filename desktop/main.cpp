// bmoe-desktop: the native window around the web UI (docs/desktop-app.md). It starts bmoe-server
// as a child process on a port of its own, shows the UI the server serves, and adds what a browser
// cannot do as `window.bmoeDesktop`. No engine logic here, and no platform code: os.h is what each
// system implements, server/platform.h what the server already knows (the data folder, opening a
// URL, the build's target).
#include "app_core.h"
#include "os.h"
#include "supervisor.h"
#ifdef _WIN32
#include "tools_server.h"
#include "image_gen.h"
#include "sapi_tts.h"
#endif

#include "platform.h"
#include "server.h"

#include "bmoe/version.h"

#ifdef _WIN32
// See server/curl_fetch.cpp: the subprocess header's chdir support is off.
#define SUBPROCESS_HAVE_CWD 0
#include "sheredom/subprocess.h"
#endif

#include "webview/webview.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <memory>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;
using namespace bmoe;
using namespace bmoe::desktop;

namespace {

constexpr const char * kAppTitle = "Vocal MOE";
constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 820;
// A server that ends on its own is started again, but not forever: a driver that ends it at every
// start would otherwise loop. Past this many ends in this long, the window says so and waits.
constexpr int kMaxAutoRestarts = 3;
constexpr std::chrono::seconds kAutoRestartWindow{120};

// One thing after another, off the UI thread: starting, restarting and stopping the server, which
// wait for it.
class Serial {
public:
    Serial() : t_([this] { loop(); }) {}
    ~Serial() { finish(); }
    void post(std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (done_) return;
            q_.push_back(std::move(fn));
        }
        cv_.notify_one();
    }
    // Drops what has not started and waits for what has.
    void finish() {
        {
            std::lock_guard<std::mutex> lk(m_);
            done_ = true;
            q_.clear();
        }
        cv_.notify_one();
        if (t_.joinable()) t_.join();
    }

private:
    void loop() {
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] { return done_ || !q_.empty(); });
                if (q_.empty()) return;
                fn = std::move(q_.front());
                q_.pop_front();
            }
            fn();
        }
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
    bool done_ = false;
    std::thread t_;
};

std::string page(const std::string & title, const std::string & body) {
    // Text only, escaped: an error carries the server's log, which is not markup.
    std::string esc;
    for (const char c : body) {
        if (c == '<')
            esc += "&lt;";
        else if (c == '>')
            esc += "&gt;";
        else if (c == '&')
            esc += "&amp;";
        else
            esc += c;
    }
    return "<!doctype html><meta charset=utf-8><title>" + std::string(kAppTitle) +
           "</title><style>body{font:15px system-ui,sans-serif;margin:3em;color:#222;background:#fafafa}"
           "@media(prefers-color-scheme:dark){body{color:#ddd;background:#1b1b1b}}"
           "pre{white-space:pre-wrap;font-size:12px;opacity:.8}</style><h2>" +
           title + "</h2><pre>" + esc + "</pre>";
}

struct Options {
    std::string data_dir; // --data-dir: handed on to the server too
    bool devtools = false;
    std::vector<std::string> server_args; // after --
};

#ifdef _WIN32
// Settings > Check for updates: the page cannot reach GitHub itself (its Content-Security-Policy
// allows connections to its own server only), so the app asks Windows' curl.exe for the newest
// releases of 11sm11/Vocal-MOE and hands the page the list. Throws with the reason when it fails.
json github_releases() {
    std::error_code ec;
    const fs::path out = fs::temp_directory_path(ec) /
                         ("vocalmoe-releases-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    const std::string out_s = out.u8string();
    const std::vector<std::string> args = {"curl.exe", "-sS", "-L", "--max-time", "20", "--connect-timeout", "10",
                                          "--proto", "=https", "--proto-redir", "=https",
                                          "-A", "VocalMOE-desktop",
                                          "-H", "Accept: application/vnd.github+json",
                                          "-o", out_s, "-w", "%{http_code}", "--",
                                          "https://api.github.com/repos/11sm11/Vocal-MOE/releases?per_page=10"};
    std::vector<const char *> cmd;
    for (const auto & a : args) cmd.push_back(a.c_str());
    cmd.push_back(nullptr);
    subprocess_s proc;
    const int opts = subprocess_option_combined_stdout_stderr | subprocess_option_inherit_environment |
                     subprocess_option_no_window;
    if (subprocess_create(cmd.data(), opts, &proc) != 0) throw std::runtime_error("curl.exe could not be started");
    std::string status;
    char buf[1024];
    unsigned got;
    while ((got = subprocess_read_stdout(&proc, buf, sizeof buf)) > 0) status.append(buf, got);
    int rc = 0;
    subprocess_join(&proc, &rc);
    subprocess_destroy(&proc);
    std::string body;
    {
        std::ifstream in(out, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        body = ss.str();
    }
    fs::remove(out, ec);
    while (!status.empty() && std::isspace(static_cast<unsigned char>(status.back()))) status.pop_back();
    if (rc != 0) throw std::runtime_error(status.empty() ? "curl.exe exited with " + std::to_string(rc) : status);
    const int code = std::atoi(status.c_str());
    json list = json::parse(body, nullptr, false);
    if (code == 403 || code == 429) throw std::runtime_error("GitHub is limiting requests right now; try again later");
    if (code != 200) throw std::runtime_error("GitHub answered with status " + std::to_string(code));
    if (list.is_discarded() || !list.is_array()) throw std::runtime_error("GitHub sent an answer that could not be read");
    // Only what the page compares: each release's tag, page, and the names of its files.
    json slim = json::array();
    for (const auto & r : list) {
        if (!r.is_object()) continue;
        json assets = json::array();
        if (r.contains("assets") && r["assets"].is_array())
            for (const auto & a : r["assets"])
                if (a.is_object() && a.contains("name") && a["name"].is_string()) assets.push_back(a["name"]);
        slim.push_back(json{{"tag_name", r.value("tag_name", std::string())},
                            {"html_url", r.value("html_url", std::string())},
                            {"draft", r.value("draft", false)},
                            {"assets", assets}});
    }
    return slim;
}
#endif

class DesktopApp {
public:
    DesktopApp(webview::webview & w, Options opt)
        : w_(w), opt_(std::move(opt)),
          data_dir_(opt_.data_dir.empty() ? server::platform::default_data_dir() : opt_.data_dir),
          prefs_path_((fs::u8path(data_dir_) / kPrefsFile).u8string()),
          updates_dir_((fs::u8path(data_dir_) / "updates").u8string()),
          log_path_((fs::u8path(data_dir_) / "logs" / "server.log").u8string()),
          key_path_((fs::u8path(data_dir_) / kNetworkKeyFile).u8string()),
          chat_key_path_((fs::u8path(data_dir_) / kChatKeyFile).u8string()),
          port_path_((fs::u8path(data_dir_) / kServerPortFile).u8string()),
          sup_(log_path_, [this](int status) { serial_.post([this, status] { on_server_exit(status); }); }) {
        std::string warning;
        prefs_ = load_prefs(prefs_path_, warning);
        if (!warning.empty()) std::fprintf(stderr, "bmoe-desktop: %s\n", warning.c_str());
    }

    void setup() {
        w_.set_title(kAppTitle);
        w_.set_size(kWindowWidth, kWindowHeight, WEBVIEW_HINT_NONE);
        w_.init(bridge_script());
        bind_all();
        os::Hooks hooks;
        hooks.open = [this] { os::show_window(w_); };
        hooks.quit = [this] { quit(); };
        hooks.restart = [this] {
            w_.set_html(page("Restarting…", "Starting the engine's server again."));
            serial_.post([this] {
                restarts_.clear();
                start_server();
            });
        };
        hooks.close_requested = [this] {
            if (has_tray_ && prefs().close_to_tray) {
                os::hide_window(w_);
                return true;
            }
            quitting_ = true;
            return false;
        };
        has_tray_ = os::attach(w_, hooks);
        // Start minimized to tray: the server and the tray icon start as usual, the window stays
        // hidden until the tray icon (or a second launch) opens it. Without a tray it is shown.
        if (has_tray_ && prefs().start_minimized_to_tray) os::hide_window(w_);
        w_.set_html(page("Starting…", "Starting the engine's server."));
        serial_.post([this] { start_server(); });
    }

    // After the window's loop has ended: nothing more is started, and the server is stopped.
    void shutdown() {
        quitting_ = true;
        sup_.stop();
#ifdef _WIN32
        tools_.reset(); // stops the tool server and takes its entry out of mcp.json
        stop_image_workers();
        sapi::shutdown();
#endif
        serial_.finish();
        sup_.stop();
    }

private:
    DesktopPrefs prefs() {
        std::lock_guard<std::mutex> lk(m_);
        return prefs_;
    }

    std::string origin() const { return server_origin(port_.load()); }

    void quit() {
        quitting_ = true;
        sup_.stop();
        w_.terminate();
    }

    // Runs on the serial thread.
    void start_server() {
        if (quitting_) return;
        sup_.stop();
        {
            std::lock_guard<std::mutex> lk(m_);
            notice_.clear();
        }
        std::string err;
#ifdef _WIN32
        // The app's own tools (the Android app's), listening and named in mcp.json before the
        // engine starts and reads it. Started once; a restart of the engine keeps them.
        if (!tools_) {
            images_ = std::make_unique<images::ImageGen>(data_dir_);
            tools_ = std::make_unique<tools::ToolServer>(data_dir_, [this] {
                w_.dispatch([this] { w_.eval("window.dispatchEvent(new Event('bmoe-tools-changed'))"); });
            }, images_.get());
            tools_->start();
        }
#endif
        // The key exists before a server that reads it starts; one that cannot be written keeps the
        // server on this computer rather than open to the network.
        const bool network = prefs().serve_on_network && !network_key(key_path_, false, err).empty();
        if (prefs().serve_on_network && !network) {
            show_error("The engine's server did not start", "Serving the network needs a key: " + err);
            return;
        }
        const fs::path exe = fs::u8path(server::platform::executable_dir());
        const ServerLaunch launch =
            server_launch((exe / os::kServerExecutable).u8string(), os::resources_dir(), opt_.data_dir, prefs().port,
                          port_path_, server::platform::current_pid(), network ? key_path_ : "", opt_.server_args);
        // The chat password, when one is set, goes beside the network key the same way.
        ServerLaunch with_chat = launch;
        if (network && !read_chat_key(chat_key_path_).empty())
            with_chat.args.insert(with_chat.args.end(), {"--chat-key-file", chat_key_path_});
        int port = 0;
        bool stuck_after_bind = false;
        const auto progress = [this](const std::string & module) {
            w_.dispatch([this, module] { w_.set_html(page("Starting…", module.empty() ? "" : "Loading " + module)); });
        };
        if (!sup_.start(with_chat, port_path_, port, err, stuck_after_bind, progress)) {
            if (!quitting_) {
                // A start that took its port but never answered is not about the port: the advice
                // to pick another one would point at the wrong thing.
                const std::string advice =
                    stuck_after_bind ? ""
                                     : "If its port is in use, choose another in Settings or close what uses it.\n";
                show_error("The engine's server did not start", err + "\n" + advice + "Its log: " + log_path_);
            }
            return;
        }
        // The server moved past a port in use: said once, so a client set up for the old one is
        // pointed at the new one.
        const int preferred = prefs().port ? prefs().port : server::k_default_port;
        std::string notice;
        if (port != preferred)
            notice = "Port " + std::to_string(preferred) + " is in use, so the server is on port " +
                     std::to_string(port) + ".";
        {
            std::lock_guard<std::mutex> lk(m_);
            notice_ = notice;
        }
        port_ = port;
        const std::string url = origin() + "/";
        const double scale = prefs().ui_scale;
        w_.dispatch([this, url, scale, notice] {
            w_.navigate(url);
            os::set_zoom(w_, scale);
            if (!notice.empty()) notify_now(kAppTitle, notice);
        });
    }

    // Runs on the serial thread, after a server ended that nobody stopped.
    void on_server_exit(int status) {
        if (quitting_) return;
        const auto now = std::chrono::steady_clock::now();
        while (!restarts_.empty() && now - restarts_.front() > kAutoRestartWindow)
            restarts_.pop_front();
        if ((int) restarts_.size() >= kMaxAutoRestarts) {
            show_error("The engine's server keeps stopping",
                       "It ended with status " + std::to_string(status) + " " + std::to_string(kMaxAutoRestarts) +
                           " times in a row. Restart it from the menu once the cause is fixed.\nIts log: " + log_path_);
            w_.dispatch([this] { notify_now(kAppTitle, "The engine's server keeps stopping."); });
            return;
        }
        restarts_.push_back(now);
        w_.dispatch([this] { w_.set_html(page("Restarting…", "The engine's server stopped; starting it again.")); });
        start_server();
    }

    void show_error(const std::string & title, const std::string & body) {
        w_.dispatch([this, title, body] { w_.set_html(page(title, body)); });
    }

    void notify_now(const std::string & title, const std::string & body) {
        if (prefs().notifications) os::notify(title, body);
    }

    // While the server serves the network: each address another device uses, and the key it sends,
    // which the window's own page sends too.
    json network() {
        if (!prefs().serve_on_network) return nullptr;
        std::string err;
        json addresses = json::array();
        for (const std::string & ip : server::platform::lan_addresses())
            addresses.push_back("http://" + ip + ":" + std::to_string(port_.load()));
        return json{{"addresses", addresses},
                    {"key", network_key(key_path_, false, err)},
                    {"chatPassword", read_chat_key(chat_key_path_)}};
    }

    json info() {
        json net = network();
        std::lock_guard<std::mutex> lk(m_);
        return json{{"version", version()},
                    {"target", server::platform::build_target()},
                    {"prefs", prefs_to_json(prefs_)},
                    {"port", port_.load()},
                    {"url", server_origin(port_.load()) + "/"},
                    {"notice", notice_},
                    {"tray", has_tray_},
                    {"dataDir", data_dir_},
                    {"log", log_path_},
                    {"network", net}};
    }

    // A binding: answered only for a page of the server's own origin, with the call's arguments as
    // the JSON array the page passed; a thrown error rejects the page's promise with its message.
    void bind(const std::string & name, std::function<json(const json & args)> fn) {
        w_.bind(
            "__bmoe_" + name,
            [this, name, fn](const std::string & id, const std::string & req, void *) {
                if (!same_origin(os::current_url(w_), origin())) {
                    w_.resolve(id, 1, js_string("bmoeDesktop." + name + " answers the app's own pages only"));
                    return;
                }
                try {
                    const json args = json::parse(req);
                    w_.resolve(id, 0, fn(args.is_array() ? args : json::array()).dump());
                } catch (const std::exception & e) {
                    w_.resolve(id, 1, js_string(e.what()));
                }
            },
            nullptr);
    }

    static std::string arg_string(const json & args, size_t i) {
        if (args.size() <= i || !args[i].is_string()) throw std::runtime_error("expected a string argument");
        return args[i].get<std::string>();
    }

    void bind_all() {
        bind("info", [this](const json &) { return info(); });
        for (const auto & [name, what] : {std::pair{"pickFolder", os::Pick::Folder}, {"pickFile", os::Pick::ModelFile}})
            bind(name, [this, what = what](const json &) {
                const std::string p = os::pick_path(w_, what);
                return p.empty() ? json() : json(p);
            });
        bind("notify", [this](const json & a) {
            notify_now(arg_string(a, 0), a.size() > 1 && a[1].is_string() ? a[1].get<std::string>() : "");
            return json();
        });
        bind("openExternal", [](const json & a) {
            const std::string url = arg_string(a, 0);
            if (url.compare(0, 8, "https://") != 0 && url.compare(0, 7, "http://") != 0)
                throw std::runtime_error("only http and https links open in the browser");
            server::platform::open_url(url);
            return json();
        });
        bind("setPrefs", [this](const json & a) {
            if (a.empty() || !a[0].is_object()) throw std::runtime_error("expected an object of preferences");
            DesktopPrefs next;
            std::string err;
            {
                std::lock_guard<std::mutex> lk(m_);
                next = prefs_;
            }
            const DesktopPrefs old = next;
            if (!merge_prefs(next, a[0], err)) throw std::runtime_error(err);
            if (!save_prefs(prefs_path_, next, err)) throw std::runtime_error(err);
            {
                std::lock_guard<std::mutex> lk(m_);
                prefs_ = next;
            }
            os::set_zoom(w_, next.ui_scale);
            // A new port or a new audience is a new server: the page then moves to it.
            if (next.port != old.port || next.serve_on_network != old.serve_on_network)
                serial_.post([this] { start_server(); });
            return prefs_to_json(next);
        });
        // Answered once the server is up again, or not.
        w_.bind(
            "__bmoe_restartServer",
            [this](const std::string & id, const std::string &, void *) {
                if (!same_origin(os::current_url(w_), origin())) {
                    w_.resolve(id, 1, js_string("bmoeDesktop.restartServer answers the app's own pages only"));
                    return;
                }
                w_.set_html(page("Restarting…", "Starting the engine's server again."));
                // Asked for by a person: the count of ends on its own starts over.
                serial_.post([this] {
                    restarts_.clear();
                    start_server();
                });
                w_.resolve(id, 0, "true");
            },
            nullptr);
        // A new key ends the old one's access at once: the server restarts with it.
        bind("newNetworkKey", [this](const json &) {
            std::string err;
            if (network_key(key_path_, true, err).empty()) throw std::runtime_error(err);
            if (prefs().serve_on_network) serial_.post([this] { start_server(); });
            return json(true);
        });
        // The chat password (Vocal MOE Remote): saved beside the network key; a change restarts the
        // server, as a new network key does. "" clears it.
        bind("setChatPassword", [this](const json & a) {
            std::string key = arg_string(a, 0);
            const size_t b = key.find_first_not_of(" \t");
            key = b == std::string::npos ? "" : key.substr(b, key.find_last_not_of(" \t") - b + 1);
            if (key.find_first_of("\r\n") != std::string::npos) throw std::runtime_error("the chat password must be one line");
            if (key.size() > 200) throw std::runtime_error("the chat password is longer than 200 bytes");
            std::string err;
            if (!key.empty() && key == network_key(key_path_, false, err))
                throw std::runtime_error("the chat password must differ from the API key");
            if (!write_chat_key(chat_key_path_, key, err)) throw std::runtime_error(err);
            if (prefs().serve_on_network) serial_.post([this] { start_server(); });
            return json(true);
        });
#ifdef _WIN32
        // Settings > Tools, and the approval of a tool the model wants to add.
        bind("toolsState", [this](const json &) { return tools_ ? tools_->state() : json(); });
        bind("toolsSet", [this](const json & a) {
            if (!tools_) return json();
            if (a.empty() || !a[0].is_object()) throw std::runtime_error("expected an object of tool settings");
            return tools_->set(a[0]);
        });
        bind("toolsAnswer", [this](const json & a) {
            if (!tools_) return json();
            if (a.size() < 2 || !a[0].is_number() || !a[1].is_boolean()) throw std::runtime_error("expected an id and true or false");
            return tools_->answer(a[0].get<long long>(), a[1].get<bool>());
        });
        bind("toolsImport", [this](const json & a) { return tools_ ? tools_->import_tool(arg_string(a, 0)) : json(); });
        bind("toolsEnable", [this](const json & a) {
            if (!tools_) return json();
            if (a.size() < 2 || !a[1].is_boolean()) throw std::runtime_error("expected a name and true or false");
            return tools_->set_enabled(arg_string(a, 0), a[1].get<bool>());
        });
        bind("toolsDelete", [this](const json & a) { return tools_ ? tools_->remove(arg_string(a, 0)) : json(); });
        bind("toolsUpdateCode", [this](const json & a) {
            if (!tools_) return json();
            return tools_->update_code(arg_string(a, 0), arg_string(a, 1));
        });
        bind("mcpSave", [this](const json & a) {
            if (!tools_) return json();
            if (a.empty() || !a[0].is_object()) throw std::runtime_error("expected an MCP server object");
            return tools_->mcp_save(a[0]);
        });
        bind("mcpEnable", [this](const json & a) {
            if (!tools_) return json();
            if (a.size() < 2 || !a[1].is_boolean()) throw std::runtime_error("expected a name and true or false");
            return tools_->mcp_enable(arg_string(a, 0), a[1].get<bool>());
        });
        bind("mcpDelete", [this](const json & a) { return tools_ ? tools_->mcp_remove(arg_string(a, 0)) : json(); });
        bind("mcpUploadScript", [this](const json & a) {
            if (!tools_) return json();
            return tools_->mcp_upload_script(arg_string(a, 0), arg_string(a, 1));
        });
        bind("mcpOpenScript", [this](const json & a) { return tools_ ? tools_->mcp_open_script(arg_string(a, 0)) : json(); });
        bind("mcpList", [this](const json &) { return tools_ ? tools_->mcp_list() : json(); });
        bind("mcpRestore", [this](const json &) { return tools_ ? tools_->mcp_restore() : json(); });
        // Settings > Image generation, and the chat's /imagine command.
        bind("imageState", [this](const json &) { return images_ ? images_->state() : json(); });
        bind("imageSet", [this](const json & a) {
            if (!images_) return json();
            if (a.empty() || !a[0].is_object()) throw std::runtime_error("expected an object of image generation settings");
            return images_->set(a[0]);
        });
        // Answered when sd-cli has finished, which takes a while: it runs off the window's thread.
        w_.bind("__bmoe_checkReleases",
                [this](const std::string & id, const std::string &, void *) { releases_call(id); }, nullptr);
        for (const char * name : {"imageGenerate", "imageRead", "imageChat", "imageRemember"})
            w_.bind("__bmoe_" + std::string(name),
                    [this, name = std::string(name)](const std::string & id, const std::string & req, void *) {
                        image_call(name, id, req);
                    },
                    nullptr);
#endif
#ifdef _WIN32
        // Settings > Voice: Windows speech (SAPI 5), on its own thread (sapi_tts.h). Each answer
        // comes back from a worker thread, so the window never waits on speech.
        for (const char * name : {"ttsVoices", "ttsSpeak", "ttsStop", "ttsStatus"})
            w_.bind("__bmoe_" + std::string(name),
                    [this, name = std::string(name)](const std::string & id, const std::string & req, void *) {
                        tts_call(name, id, req);
                    },
                    nullptr);
#endif
        bind("applyUpdate", [this](const json & a) {
            const std::string path = arg_string(a, 0);
            if (!is_update_file(path, updates_dir_))
                throw std::runtime_error("only an installer the server downloaded and checked can be run");
            std::string err;
            if (!os::run_installer(path, err)) throw std::runtime_error(err);
            w_.dispatch([this] { quit(); });
            return json(true);
        });
    }

#ifdef _WIN32
    // A call of the image generation bridge, answered later from a worker thread.
    void image_call(const std::string & name, const std::string & id, const std::string & req) {
        if (!same_origin(os::current_url(w_), origin())) {
            w_.resolve(id, 1, js_string("bmoeDesktop." + name + " answers the app's own pages only"));
            return;
        }
        json args;
        try {
            args = json::parse(req);
        } catch (const std::exception &) {
            args = json::array();
        }
        if (!args.is_array()) args = json::array();
        {
            std::lock_guard<std::mutex> lk(image_m_);
            if (image_done_) {
                w_.resolve(id, 1, js_string("the app is closing"));
                return;
            }
            image_workers_.emplace_back([this, name, id, args] {
                int status = 0;
                std::string answer;
                try {
                    answer = image_answer(name, args).dump();
                } catch (const std::exception & e) {
                    status = 1;
                    answer = js_string(e.what());
                }
                w_.dispatch([this, id, status, answer] { w_.resolve(id, status, answer); });
            });
        }
    }

    json image_answer(const std::string & name, const json & a) {
        if (!images_) return nullptr;
        if (name == "imageRead") return images_->read(arg_string(a, 0));
        if (name == "imageChat") return images_->chat_images(arg_string(a, 0));
        const std::string prompt = arg_string(a, 0);
        images::Result r;
        // /edit: an optional last argument {referenceFile} or {referenceImage} names the image to edit.
        std::string temporary;
        std::string reference;
        if (!a.empty() && a.back().is_object()) {
            try {
                reference = images_->reference(a.back(), temporary);
            } catch (const std::exception & e) {
                return json{{"ok", false}, {"message", e.what()}};
            }
        }
        if (name == "imageGenerate") {
            r = images_->generate(prompt, a.size() > 1 && a[1].is_number_integer() ? a[1].get<long long>() : -1, reference);
        } else {
            // imageRemember(prompt, conversation, after): generate, and keep it with the conversation.
            r = images_->generate(prompt, -1, reference);
        }
        images::ImageGen::remove_reference(temporary);
        if (!r.ok) return json{{"ok", false}, {"message", r.message}};
        json out{{"ok", true}, {"file", r.file}, {"seconds", r.seconds}, {"image", images_->read(r.file)}};
        if (name == "imageRemember") {
            const json e = images_->add_chat_image(arg_string(a, 1), r.file, prompt,
                                                  a.size() > 2 && a[2].is_string() ? a[2].get<std::string>() : "");
            out["id"] = e["id"];
            out["after"] = e["after"];
        }
        return out;
    }

    // A call of the Windows speech bridge, answered from a worker thread.
    void tts_call(const std::string & name, const std::string & id, const std::string & req) {
        if (!same_origin(os::current_url(w_), origin())) {
            w_.resolve(id, 1, js_string("bmoeDesktop." + name + " answers the app's own pages only"));
            return;
        }
        json args;
        try {
            args = json::parse(req);
        } catch (const std::exception &) {
            args = json::array();
        }
        if (!args.is_array()) args = json::array();
        std::lock_guard<std::mutex> lk(image_m_);
        if (image_done_) {
            w_.resolve(id, 1, js_string("the app is closing"));
            return;
        }
        image_workers_.emplace_back([this, name, id, args] {
            int status = 0;
            std::string answer;
            try {
                json r;
                if (name == "ttsVoices") {
                    r = sapi::voices();
                } else if (name == "ttsSpeak") {
                    const double rate = args.size() > 2 && args[2].is_number() ? args[2].get<double>() : 1.0;
                    r = sapi::speak(arg_string(args, 0), args.size() > 1 && args[1].is_string() ? args[1].get<std::string>() : "",
                                    rate);
                } else if (name == "ttsStop") {
                    r = sapi::stop();
                } else {
                    r = sapi::status();
                }
                answer = r.dump();
            } catch (const std::exception & e) {
                status = 1;
                answer = js_string(e.what());
            }
            w_.dispatch([this, id, status, answer] { w_.resolve(id, status, answer); });
        });
    }

    // Settings > Check for updates, answered from a worker thread (it waits on the network).
    void releases_call(const std::string & id) {
        if (!same_origin(os::current_url(w_), origin())) {
            w_.resolve(id, 1, js_string("bmoeDesktop.checkReleases answers the app's own pages only"));
            return;
        }
        std::lock_guard<std::mutex> lk(image_m_);
        if (image_done_) {
            w_.resolve(id, 1, js_string("the app is closing"));
            return;
        }
        image_workers_.emplace_back([this, id] {
            int status = 0;
            std::string answer;
            try {
                answer = github_releases().dump();
            } catch (const std::exception & e) {
                status = 1;
                answer = js_string(e.what());
            }
            w_.dispatch([this, id, status, answer] { w_.resolve(id, status, answer); });
        });
    }

    void stop_image_workers() {
        std::vector<std::thread> workers;
        {
            std::lock_guard<std::mutex> lk(image_m_);
            image_done_ = true;
            workers.swap(image_workers_);
        }
        for (auto & t : workers)
            if (t.joinable()) t.join();
    }
#endif

    webview::webview & w_;
    Options opt_;
    std::string data_dir_, prefs_path_, updates_dir_, log_path_, key_path_, chat_key_path_, port_path_;
    std::mutex m_;
    DesktopPrefs prefs_;
    std::string notice_;
    std::atomic<int> port_{0};
    bool has_tray_ = false;
    std::atomic<bool> quitting_{false};
    std::deque<std::chrono::steady_clock::time_point> restarts_; // the serial thread's
#ifdef _WIN32
    std::unique_ptr<tools::ToolServer> tools_; // Windows: the app's tools (tools_server.h)
    std::unique_ptr<images::ImageGen> images_; // Windows: local image generation (image_gen.h)
    std::mutex image_m_;
    std::vector<std::thread> image_workers_;
    bool image_done_ = false;
#endif
    ServerSupervisor sup_;
    Serial serial_; // last: its thread is the first thing stopped
};

void print_usage() {
    std::printf("usage: bmoe-desktop [--data-dir PATH] [--devtools] [-- bmoe-server options]\n"
                "\n"
                "  --data-dir PATH  settings and models (default: the per-user application data folder)\n"
                "  --devtools       allow the page's developer tools\n"
                "  --version        print the version\n"
                "  -- ...           everything after is passed to bmoe-server\n");
}

} // namespace

// The entry point each system's file calls (os_*.cpp: main, or WinMain), with UTF-8 arguments.
int app_main(int argc, char ** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--data-dir" && i + 1 < argc)
            opt.data_dir = argv[++i];
        else if (a == "--devtools")
            opt.devtools = true;
        else if (a == "--version") {
            std::printf("%s\n", version());
            return 0;
        } else if (a == "-h" || a == "--help") {
            print_usage();
            return 0;
        } else if (a == "--") {
            for (++i; i < argc; ++i)
                opt.server_args.push_back(argv[i]);
        } else if (a.compare(0, 5, "-psn_") == 0) {
            // macOS hands an app started from Finder a process serial number; nothing to do with it.
        } else {
            std::fprintf(stderr, "bmoe-desktop: unknown argument %s\n", a.c_str());
            print_usage();
            return 2;
        }
    }
    const std::string data_dir = opt.data_dir.empty() ? server::platform::default_data_dir() : opt.data_dir;
    std::error_code ec;
    fs::create_directories(fs::u8path(data_dir), ec);
    if (!os::claim_single_instance(data_dir)) return 0;
    try {
        webview::webview w(opt.devtools, nullptr);
        DesktopApp app(w, opt);
        app.setup();
        w.run();
        app.shutdown();
    } catch (const webview::exception & e) {
        std::fprintf(stderr, "bmoe-desktop: %s\n", e.what());
        return 1;
    }
    return 0;
}
