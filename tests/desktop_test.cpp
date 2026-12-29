// Unit tests for the desktop app's own rules (desktop/app_core.h), with no window and no server:
// the preferences and their bounds, the arguments the server is started with, which pages the bridge
// answers, and which file may be run as an update.
//
// Checks are explicit (not <cassert>): the Release build defines NDEBUG, which compiles assert out.

#include "app_core.h"
#include "webview_fetch.h"
#include "mcp_config.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace bmoe::desktop;

static int failures = 0;

static void check(bool ok, const std::string & what) {
    std::printf("[%s] %s\n", ok ? "ok" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

static void prefs_tests() {
    DesktopPrefs p;
    std::string err;
    check(merge_prefs(p, json{{"closeToTray", false}, {"port", 9000}, {"notifications", false}, {"uiScale", 1.25}},
                      err) &&
              !p.close_to_tray && p.port == 9000 && !p.notifications && p.ui_scale == 1.25,
          "prefs: every field applies");
    const DesktopPrefs before = p;
    check(!merge_prefs(p, json{{"port", 80}}, err) && p.port == before.port, "prefs: a privileged port is refused");
    check(!merge_prefs(p, json{{"port", 70000}}, err), "prefs: a port past 65535 is refused");
    // The start-up question is whether the server serves, asked where no key is needed (#644):
    // a server without a model can already serve the UI. A backend probe cannot.
    check(std::string(kServerReadyPath) == "/health", "ready: the app asks the route that needs no key");
    check(server_readiness(200, "").serving && server_readiness(503, R"({"code":"no_model"})").serving &&
              server_readiness(401, "").serving && !server_readiness(0, "").serving,
          "ready: the running server may have no model");
    const auto starting = server_readiness(503, R"({"code":"starting","step":3,"module":"test","probing":true})");
    check(!starting.serving && starting.step == 3 && starting.module == "test" && starting.probing,
          "ready: the backend probe reports progress before the server can serve the app");
    check(merge_prefs(p, json{{"port", 0}}, err) && p.port == 0, "prefs: port 0 is the server's default");
    check(!merge_prefs(p, json{{"uiScale", 10}}, err) && !merge_prefs(p, json{{"uiScale", 0.5}}, err),
          "prefs: a scale out of bounds is refused");
    check(!merge_prefs(p, json{{"closeToTray", "yes"}}, err), "prefs: a flag that is not a boolean is refused");
    p = before;
    check(!merge_prefs(p, json{{"notifications", true}, {"port", "x"}}, err) && !p.notifications,
          "prefs: a refused patch applies nothing of itself");
    check(merge_prefs(p, json{{"somethingNewer", 1}}, err), "prefs: a field from a newer app is ignored");
    check(!DesktopPrefs{}.serve_on_network, "prefs: the network is not served until asked");
    check(!DesktopPrefs{}.start_minimized_to_tray && !prefs_to_json(DesktopPrefs{}).value("startMinimizedToTray", true),
          "prefs: the window is shown at start until asked otherwise");
    {
        DesktopPrefs m;
        check(merge_prefs(m, json{{"startMinimizedToTray", true}}, err) && m.start_minimized_to_tray &&
                  prefs_to_json(m).value("startMinimizedToTray", false),
              "prefs: start minimized to tray is a preference");
        check(!merge_prefs(m, json{{"startMinimizedToTray", "yes"}}, err) && m.start_minimized_to_tray,
              "prefs: start minimized to tray that is not a boolean is refused");
    }
    check(merge_prefs(p, json{{"serveOnNetwork", true}}, err) && p.serve_on_network &&
              prefs_to_json(p).value("serveOnNetwork", false),
          "prefs: serving the network is a preference");
    check(!merge_prefs(p, json::array(), err), "prefs: not an object");

    const fs::path dir = fs::temp_directory_path() / "bmoe_desktop_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const std::string path = (dir / kPrefsFile).u8string();
    std::string warning;
    const DesktopPrefs d = load_prefs(path, warning);
    check(d.close_to_tray && d.port == 0 && warning.empty(), "prefs: no file, the defaults and no warning");
    check(save_prefs(path, before, err), "prefs: saved: " + err);
    const DesktopPrefs back = load_prefs(path, warning);
    check(back.port == 9000 && !back.close_to_tray && back.ui_scale == 1.25, "prefs: read back as saved");
    std::ofstream(fs::u8path(path)) << "{not json";
    load_prefs(path, warning);
    check(!warning.empty(), "prefs: a broken file is said, and the defaults used");
    fs::remove_all(dir, ec);
}

static void origin_tests() {
    const std::string o = server_origin(8765);
    check(o == "http://127.0.0.1:8765", "origin: the server's");
    check(same_origin("http://127.0.0.1:8765/", o) && same_origin("http://127.0.0.1:8765/#/chat", o) &&
              same_origin("http://127.0.0.1:8765", o) && same_origin("http://127.0.0.1:8765/?x=1", o),
          "origin: the server's pages");
    check(!same_origin("http://127.0.0.1:87650/", o) && !same_origin("http://127.0.0.1:8765.evil.org/", o) &&
              !same_origin("https://example.org/", o) && !same_origin("data:text/html,x", o) && !same_origin("", o) &&
              !same_origin("http://127.0.0.1:8766/", o),
          "origin: nothing else, not even a prefix of it");
}

static void update_file_tests() {
    const fs::path dir = fs::temp_directory_path() / "bmoe_desktop_test_updates";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "updates" / "sub");
    std::ofstream(dir / "updates" / "BigMoeOnEdge-setup.exe") << "x";
    std::ofstream(dir / "elsewhere.exe") << "x";
    std::ofstream(dir / "updates" / "sub" / "deeper.exe") << "x";
    const std::string u = (dir / "updates").u8string();
    check(is_update_file((dir / "updates" / "BigMoeOnEdge-setup.exe").u8string(), u), "update: a file of the folder");
    check(!is_update_file((dir / "elsewhere.exe").u8string(), u), "update: a file elsewhere is not");
    check(!is_update_file((dir / "updates" / ".." / "elsewhere.exe").u8string(), u), "update: nor one reached by ..");
    check(!is_update_file((dir / "updates" / "sub" / "deeper.exe").u8string(), u), "update: nor one in a subfolder");
    check(!is_update_file((dir / "updates" / "missing.exe").u8string(), u), "update: nor a missing one");
    check(!is_update_file(u, u), "update: nor the folder itself");
#if !defined(_WIN32)
    fs::create_symlink(dir / "elsewhere.exe", dir / "updates" / "link.exe", ec);
    check(!is_update_file((dir / "updates" / "link.exe").u8string(), u), "update: nor a link out of it");
#endif
    fs::remove_all(dir, ec);
}

static void network_key_tests() {
    const std::string a = new_network_key(), b = new_network_key();
    check(a.size() == 64 && a.find_first_not_of("0123456789abcdef") == std::string::npos && a != b,
          "key: 64 hex digits, a new one each time");
    const fs::path dir = fs::temp_directory_path() / "bmoe_desktop_test_key";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const std::string path = (dir / "network-key").u8string();
    std::string err;
    const std::string first = network_key(path, false, err);
    check(first.size() == 64 && network_key(path, false, err) == first, "key: made once, then kept");
    const std::string next = network_key(path, true, err);
    check(next.size() == 64 && next != first && network_key(path, false, err) == next, "key: replaced on request");
#if !defined(_WIN32)
    const fs::perms perms = fs::status(fs::u8path(path), ec).permissions();
    check((perms & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none,
          "key: readable by this user only");
#endif
    fs::remove_all(dir, ec);
}

static void launch_tests() {
    const ServerLaunch l =
        server_launch("/app/bmoe-server", "", "", 8766, "/data/server.port", 42, "", {"--models-only"});
    check(l.server_path == "/app/bmoe-server" &&
              l.args == std::vector<std::string>{"--port", "8766", "--port-fallback", "--port-file",
                                                 "/data/server.port", "--parent-pid", "42", "--models-only"},
          "launch: the port preferred, the server free to move past it and to say where, the app's pid, then "
          "what the person passed");
    const ServerLaunch d = server_launch("/app/bmoe-server", "", "", 0, "/data/server.port", 0, "", {});
    check(d.args == std::vector<std::string>{"--port-fallback", "--port-file", "/data/server.port"},
          "launch: no port chosen names none, so the server's default holds");
    const fs::path res = fs::temp_directory_path() / "bmoe_desktop_test_res";
    std::error_code ec;
    fs::remove_all(res, ec);
    fs::create_directories(res / "ui");
    fs::create_directories(res / "catalog");
    fs::create_directories(res / "skills");
    std::ofstream(res / "ui" / "index.html") << "x";
    std::ofstream(res / "catalog" / "models.json") << "{}";
    const ServerLaunch n =
        server_launch("/app/bmoe-server", "", "", 8766, "/data/server.port", 0, "/data/network-key", {});
    check(n.args == std::vector<std::string>{"--port", "8766", "--port-fallback", "--port-file", "/data/server.port",
                                             "--host", "0.0.0.0", "--api-key-file", "/data/network-key"},
          "launch: serving the network listens on every address behind the key's file");
    const ServerLaunch b =
        server_launch("/x/bmoe-server", res.u8string(), "/data", 8765, "/data/server.port", 0, "", {});
    check(b.args.size() == 13 && b.args[5] == "--data-dir" && b.args[6] == "/data" && b.args[7] == "--ui-dir" &&
              b.args[9] == "--catalog" && b.args[11] == "--skills-dir",
          "launch: a bundle's UI, catalog and skills, and the data folder the app was given");
    fs::remove_all(res, ec);
    const std::string js = bridge_script();
    bool all = true;
    for (const char * n :
         {"info", "pickFolder", "notify", "openExternal", "setPrefs", "restartServer", "newNetworkKey", "applyUpdate",
          "toolsUpdateCode", "mcpSave", "mcpEnable", "mcpDelete", "mcpUploadScript", "mcpOpenScript", "mcpList", "mcpRestore"})
        all = all && js.find(std::string("'") + n + "'") != std::string::npos;
    check(all && js.find("bmoeDesktop") != std::string::npos, "bridge: window.bmoeDesktop with every call");
    check(js_string("a\"b</script>") == "\"a\\\"b</script>\"", "js: a string literal, quotes escaped");
}

static void mcp_config_tests() {
    using namespace bmoe::desktop::mcp;
    const fs::path dir = fs::temp_directory_path() / "bmoe_desktop_test_mcp";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path mcp_path = dir / "mcp.json";

    // Malformed mcp.json is never wiped by write_phone_entry: original stays and no backup is made from it.
    const std::string broken = "{ \"mcpServers\": { \"roku\": { missing comma } }";
    {
        std::ofstream out(mcp_path, std::ios::binary);
        out << broken;
    }
    check(!write_phone_entry(mcp_path, 9001, "secret"),
          "mcp: write_phone_entry refuses to overwrite malformed mcp.json");
    {
        std::ifstream in(mcp_path, std::ios::binary);
        std::string cur((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::ifstream bak(fs::path(mcp_path.u8string() + ".bak"), std::ios::binary);
        std::string bak_s((std::istreambuf_iterator<char>(bak)), std::istreambuf_iterator<char>());
        check(cur == broken && bak_s.empty() && !has_valid_backup(mcp_path),
              "mcp: malformed file kept intact and not copied to .bak");
    }
    std::string warn;
    check(list_servers(mcp_path, warn).empty() && !warn.empty(),
          "mcp: list_servers reports warning on malformed mcp.json");
    fs::remove(mcp_path, ec);
    fs::remove(fs::path(mcp_path.u8string() + ".bak"), ec);

    // Write internal phone entry + user server CRUD, toggle, rename, and phone protection.
    check(write_phone_entry(mcp_path, 9123, "tok"), "mcp: write_phone_entry writes phone server");
    std::string err;
    check(!save_server(mcp_path, {{"name", "phone"}, {"command", "python"}}, err),
          "mcp: refuses reserved phone name");
    check(save_server(mcp_path,
                      {{"name", "roku"},
                       {"command", "python"},
                       {"args", {"C:\\Scripts\\roku_mcp.py", "--verbose"}},
                       {"env", {{"ROKU_HOST", "192.168.1.83"}}},
                       {"trust", "read"},
                       {"prefix", false},
                       {"timeout_ms", 60000}},
                      err),
          "mcp: save_server adds user server");
    const ordered_json listed = list_servers(mcp_path, warn);
    check(warn.empty() && listed.size() == 1 && listed[0]["name"] == "roku" &&
              listed[0]["enabled"] == true && listed[0]["scriptPath"] == "C:\\Scripts\\roku_mcp.py" &&
              listed[0]["prefix"] == false && listed[0]["trust"] == "read",
          "mcp: list_servers excludes phone and detects script path");

    // Toggle disabled: true and back.
    check(set_server_enabled(mcp_path, "roku", false, err), "mcp: disable server");
    check(list_servers(mcp_path, warn)[0]["enabled"] == false, "mcp: disabled server shows enabled=false");
    check(set_server_enabled(mcp_path, "roku", true, err), "mcp: re-enable server");
    check(list_servers(mcp_path, warn)[0]["enabled"] == true, "mcp: re-enabled server shows enabled=true");

    // Rename server.
    check(save_server(mcp_path,
                      {{"oldName", "roku"}, {"name", "living_roku"}, {"command", "python"}, {"args", {"roku_mcp.py"}}},
                      err),
          "mcp: rename server");
    const ordered_json renamed = list_servers(mcp_path, warn);
    check(renamed.size() == 1 && renamed[0]["name"] == "living_roku", "mcp: old name removed after rename");

    // Delete refuses phone, removes user server, keeps phone entry.
    check(!delete_server(mcp_path, "phone", err), "mcp: delete refuses phone");
    check(delete_server(mcp_path, "living_roku", err), "mcp: delete removes user server");
    check(list_servers(mcp_path, warn).empty(), "mcp: user server list empty after delete");
    ordered_json raw_cfg;
    check(read_mcp_file(mcp_path, raw_cfg, err) && raw_cfg["mcpServers"].contains("phone"),
          "mcp: phone entry preserved after user CRUD");

    // Script upload sanitization.
    std::string clean;
    check(sanitize_script_filename("roku_mcp.py", clean, err) && clean == "roku_mcp.py",
          "mcp: valid .py filename accepted");
    check(!sanitize_script_filename("../evil.py", clean, err), "mcp: path traversal rejected");
    check(!sanitize_script_filename("sub\\a.py", clean, err), "mcp: backslash rejected");
    check(!sanitize_script_filename("malware.exe", clean, err), "mcp: disallowed extension rejected");
    check(!sanitize_script_filename("CON.py", clean, err), "mcp: Windows reserved name rejected");
    fs::path saved;
    check(save_uploaded_script(dir, "demo_mcp.py", "print(1)\n", saved, err) &&
              fs::exists(saved) && saved.filename() == "demo_mcp.py",
          "mcp: save_uploaded_script writes script into data_dir");
    fs::remove_all(dir, ec);
}

static void mcp_backup_tests() {
    using namespace bmoe::desktop::mcp;
    const fs::path dir = fs::temp_directory_path() / "bmoe_desktop_test_mcp_backup";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path p = dir / "mcp.json";
    const fs::path bak = dir / "mcp.json.bak";
    const auto get = [](const fs::path & f) {
        std::ifstream in(f, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const auto put = [](const fs::path & f, const std::string & s) {
        std::ofstream out(f, std::ios::binary | std::ios::trunc);
        out << s;
    };
    std::string err;

    // Startup seeds a backup from an existing valid file (users upgrading), and replaces an invalid one.
    const std::string initial = R"({"mcpServers":{"memory":{"command":"python","args":["memory_mcp.py"]}}})";
    put(p, initial);
    check(!has_valid_backup(p), "mcp backup: none before the first start");
    check(write_phone_entry(p, 9100, "first") && get(bak) == initial && has_valid_backup(p),
          "mcp backup: startup seeds backup from a valid mcp.json");
    put(bak, "not json");
    check(!has_valid_backup(p), "mcp backup: invalid backup is not offered");
    const std::string before_restart = get(p);
    check(write_phone_entry(p, 9100, "first") && get(bak) == before_restart && has_valid_backup(p),
          "mcp backup: startup replaces an invalid backup with the valid config");
    const std::string seeded = get(bak);
    check(write_phone_entry(p, 9100, "first") && get(bak) == seeded,
          "mcp backup: startup keeps an existing valid backup");

    std::string before = get(p);
    check(save_server(p, {{"name", "roku"}, {"command", "python"}, {"args", {"roku_mcp.py"}}}, err) && get(bak) == before,
          "mcp backup: adding a server backs up the prior valid config");
    before = get(p);
    check(save_server(p, {{"oldName", "roku"}, {"name", "roku"}, {"command", "python3"}, {"args", {"roku_mcp.py"}}}, err) &&
              get(bak) == before,
          "mcp backup: editing a server backs up the prior valid config");
    before = get(p);
    check(set_server_enabled(p, "roku", false, err) && get(bak) == before,
          "mcp backup: disabling a server backs up the prior valid config");
    before = get(p);
    check(delete_server(p, "roku", err) && get(bak) == before,
          "mcp backup: deleting a server backs up the prior valid config");

    const std::string saved = get(bak);
    check(!save_server(p, {{"name", "phone"}, {"command", "python"}}, err) && get(bak) == saved,
          "mcp backup: a refused change leaves the backup alone");

    // Restore after a valid edit, keeping the current phone entry.
    check(write_phone_entry(p, 9200, "second"), "mcp backup: phone entry changes");
    check(restore_backup(p, err), "mcp backup: restore after a valid edit");
    ordered_json restored = ordered_json::parse(get(p));
    check(restored["mcpServers"].contains("roku") &&
              restored["mcpServers"]["roku"]["command"] == "python3" &&
              restored["mcpServers"]["roku"]["disabled"] == true,
          "mcp backup: restore brings back the previous servers");
    check(restored["mcpServers"]["phone"]["url"] == "http://127.0.0.1:9200/mcp" &&
              restored["mcpServers"]["phone"]["headers"]["Authorization"] == "Bearer second",
          "mcp backup: restore keeps the current phone entry");
    check(get(bak) == saved, "mcp backup: restore leaves the backup unchanged");

    // A manual typo: startup and edits must not touch either file.
    const std::string broken = "{ broken";
    put(p, broken);
    check(!write_phone_entry(p, 9300, "third") && get(p) == broken && get(bak) == saved,
          "mcp backup: startup with malformed config keeps both files untouched");
    check(!write_phone_entry(p, 0, "third") && get(p) == broken && get(bak) == saved,
          "mcp backup: stopping with malformed config keeps both files untouched");
    check(!save_server(p, {{"name", "x"}, {"command", "python"}}, err) &&
              !set_server_enabled(p, "memory", false, err) && !delete_server(p, "memory", err) &&
              get(p) == broken && get(bak) == saved,
          "mcp backup: edits to a malformed config keep both files untouched");

    check(restore_backup(p, err, 9300, "third"), "mcp backup: restore after a malformed typo");
    restored = ordered_json::parse(get(p));
    check(restored["mcpServers"].contains("roku") && restored["mcpServers"].contains("memory") &&
              restored["mcpServers"]["phone"]["url"] == "http://127.0.0.1:9300/mcp" &&
              restored["mcpServers"]["phone"]["headers"]["Authorization"] == "Bearer third",
          "mcp backup: restore from a typo writes the running phone entry");
    check(get(bak) == saved, "mcp backup: restore from a typo leaves the backup unchanged");

    // No valid backup: restore refuses and changes nothing.
    put(p, broken);
    put(bak, "bad backup");
    check(!restore_backup(p, err) && !err.empty() && get(p) == broken,
          "mcp backup: restore refuses an invalid backup");
    fs::remove(bak, ec);
    check(!restore_backup(p, err) && get(p) == broken, "mcp backup: restore refuses a missing backup");

    // A fresh install gets a backup once the first valid config is written.
    fs::remove(p, ec);
    check(write_phone_entry(p, 9400, "fresh") && has_valid_backup(p) && get(bak) == get(p),
          "mcp backup: first start creates a backup of the new config");
    fs::remove_all(dir, ec);
}

using namespace bmoe::desktop::tools;

int main() {
    prefs_tests();
    origin_tests();
    update_file_tests();
    network_key_tests();
    launch_tests();
    mcp_config_tests();
    mcp_backup_tests();

    {
        BrowserAction a;
        std::string err;
        check(!parse_browser_action(BrowserActionKind::Click, "{}", a, err) && err.find("target") != std::string::npos,
              "browser_click without a target is rejected");
        check(parse_browser_action(BrowserActionKind::Click, R"({"selector":"  #go "})", a, err) && a.selector == "#go",
              "browser_click accepts a selector");
        check(parse_browser_action(BrowserActionKind::Click, R"({"text":"Sign in"})", a, err) && a.text == "Sign in" &&
                  a.button == "left" && !a.double_click,
              "browser_click accepts visible text with left single click by default");
        check(parse_browser_action(BrowserActionKind::Click,
                                   R"({"x":120,"y":"40.5","button":"Right","double_click":true})", a, err) &&
                  a.has_point && a.x == 120 && a.y == 40.5 && a.button == "right" && a.double_click,
              "browser_click accepts coordinates, button and double_click");
        check(!parse_browser_action(BrowserActionKind::Click, R"({"x":10})", a, err), "browser_click needs both x and y");
        check(!parse_browser_action(BrowserActionKind::Click, R"({"x":-1,"y":2})", a, err),
              "browser_click rejects negative coordinates");
        check(!parse_browser_action(BrowserActionKind::Click, R"({"text":"a","button":"up"})", a, err),
              "browser_click rejects an unknown button");
        check(!parse_browser_action(BrowserActionKind::Click, R"({"selector":5})", a, err),
              "browser_click rejects a non-string selector");

        check(!parse_browser_action(BrowserActionKind::Type, "{}", a, err) && err.find("text") != std::string::npos,
              "browser_type without text or key is rejected");
        check(!parse_browser_action(BrowserActionKind::Type, R"({"clear":true})", a, err),
              "browser_type with only clear is rejected");
        check(parse_browser_action(BrowserActionKind::Type,
                                   R"({"text":"hello","selector":"input[name=q]","clear":true,"press_enter":"true"})", a,
                                   err) &&
                  a.has_text && a.text == "hello" && a.selector == "input[name=q]" && a.clear && a.press_enter,
              "browser_type accepts text, selector, clear and press_enter");
        check(parse_browser_action(BrowserActionKind::Type, R"({"key":"esc"})", a, err) && a.key == "Escape" && !a.has_text,
              "browser_type accepts a special key alone");
        check(parse_browser_action(BrowserActionKind::Type, R"({"key":"arrowdown","x":5,"y":6})", a, err) &&
                  a.key == "ArrowDown" && a.has_point,
              "browser_type accepts a key and a focus point");
        check(!parse_browser_action(BrowserActionKind::Type, R"({"key":"F5"})", a, err),
              "browser_type rejects an unsupported key");
        check(!parse_browser_action(BrowserActionKind::Type, R"({"text":"x","clear":"maybe"})", a, err),
              "browser_type rejects a non-boolean clear");
        check(parse_browser_action(BrowserActionKind::Type, R"({"text":""})", a, err) && a.has_text && a.text.empty(),
              "browser_type accepts empty text when text is given");

        double dx = 0, dy = 0;
        check(parse_browser_action(BrowserActionKind::Scroll, "{}", a, err) && a.direction == "down" && a.amount == 500,
              "browser_scroll defaults to down by 500 px");
        browser_scroll_deltas(a, dx, dy);
        check(dx == 0 && dy == 500, "browser_scroll down is a positive vertical delta");
        check(parse_browser_action(BrowserActionKind::Scroll, R"({"direction":"UP","amount":10})", a, err) &&
                  a.direction == "up" && a.amount == 50,
              "browser_scroll clamps a small amount to 50");
        browser_scroll_deltas(a, dx, dy);
        check(dx == 0 && dy == -50, "browser_scroll up is a negative vertical delta");
        check(parse_browser_action(BrowserActionKind::Scroll, R"({"direction":"left","amount":99999})", a, err) &&
                  a.amount == 4000,
              "browser_scroll clamps a large amount to 4000");
        browser_scroll_deltas(a, dx, dy);
        check(dx == -4000 && dy == 0, "browser_scroll left is a negative horizontal delta");
        check(parse_browser_action(BrowserActionKind::Scroll, R"({"direction":"right"})", a, err), "browser_scroll right");
        browser_scroll_deltas(a, dx, dy);
        check(dx == 500 && dy == 0, "browser_scroll right is a positive horizontal delta");
        check(parse_browser_action(BrowserActionKind::Scroll, R"({"direction":"up","delta_x":30,"delta_y":-70})", a, err) &&
                  a.has_delta,
              "browser_scroll accepts explicit deltas");
        browser_scroll_deltas(a, dx, dy);
        check(dx == 30 && dy == -70, "explicit deltas override direction and amount");
        check(parse_browser_action(BrowserActionKind::Scroll, R"({"delta_y":20000})", a, err) && a.delta_y == 10000 &&
                  a.delta_x == 0,
              "explicit deltas are clamped");
        check(!parse_browser_action(BrowserActionKind::Scroll, R"({"direction":"sideways"})", a, err),
              "browser_scroll rejects an unknown direction");
        check(!parse_browser_action(BrowserActionKind::Scroll, R"({"amount":"lots"})", a, err),
              "browser_scroll rejects a non-numeric amount");
        check(!parse_browser_action(BrowserActionKind::Scroll, "[]", a, err), "arguments must be an object");
    }

    {
        BrowserImageRequest image;
        std::string err;
        check(parse_browser_save_image(R"({"selector":" figure img "})", image, err) && image.selector == "figure img" &&
                  !image.has_point, "browser_save_image accepts a selector");
        check(parse_browser_save_image(R"({"text":"Red fox"})", image, err) && image.text == "Red fox",
              "browser_save_image accepts text");
        check(parse_browser_save_image(R"({"alt":"A sunset"})", image, err) && image.text == "A sunset",
              "browser_save_image accepts alt");
        check(parse_browser_save_image(R"({"x":0,"y":"40.5"})", image, err) && image.has_point &&
                  image.x == 0 && image.y == 40.5, "browser_save_image accepts coordinates");
        for (const char * bad : {"{}", "[]", "not json", R"({"selector":""})", R"({"selector":5})",
                                 R"({"alt":false})", R"({"text":[]})", R"({"x":10})", R"({"y":10})",
                                 R"({"x":-1,"y":2})", R"({"x":1,"y":20000})", R"({"x":"left","y":2})"})
            check(!parse_browser_save_image(bad, image, err) && !err.empty(),
                  std::string("browser_save_image rejects ") + bad);
        const std::string long_selector(1001, 'a');
        check(!parse_browser_save_image("{\"selector\":\"" + long_selector + "\"}", image, err),
              "browser_save_image rejects an overly long selector");

        std::string selector = "old";
        check(parse_browser_read("{}", selector, err) && selector.empty(), "browser_read without a selector reads the whole page");
        check(parse_browser_read(R"({"max_chars":1000})", selector, err) && selector.empty(),
              "browser_read keeps its existing arguments");
        check(parse_browser_read(R"({"selector":" main article "})", selector, err) && selector == "main article",
              "browser_read accepts a selector");
        check(parse_browser_read(R"({"selector":null})", selector, err) && selector.empty(),
              "browser_read treats a null selector as omitted");
        check(!parse_browser_read(R"({"selector":3})", selector, err) && !err.empty(),
              "browser_read rejects a non-string selector");
        check(!parse_browser_read(R"({"selector":"  "})", selector, err) && !err.empty(),
              "browser_read rejects an empty selector");
        check(!parse_browser_read("{\"selector\":\"" + long_selector + "\"}", selector, err),
              "browser_read rejects an overly long selector");
        check(!parse_browser_read("[]", selector, err), "browser_read arguments must be an object");
    }

    if (failures) {
        std::printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    std::printf("\nall desktop checks passed\n");
    return 0;
}
