#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bmoe::desktop::tools {

// Lexical checks only (no DNS): http(s) URLs whose host is not a local or private literal.
bool browser_url_allowed(const std::string & url);
// The same, and every address the host resolves to must be public.
bool browser_url_public(const std::string & url);

enum class BrowserNavigation { Allow, Ignore, Block };
// Lexical classification of a top-level navigation. Ignored navigations are cancelled without
// failing the page that is already loading.
BrowserNavigation browser_navigation(const std::string & url);

bool needs_browser_fallback(int status, const std::string & content_type, const std::string & body,
                            const std::string & text);

enum class BrowserWall { None, Challenge, Login };
BrowserWall browser_wall(int status, const std::string & url, const std::string & title, const std::string & html,
                         const std::string & text);

struct BrowserPage {
    bool ok = false;
    bool final_error = false; // do not replace this result with the original HTTP response
    std::string url, title, html, text, error;
    int viewport_width = 0;  // CSS pixels, when the live browser reports its viewport
    int viewport_height = 0;
};

// Live state of an interactive WebView2 challenge/login pause, exposed to remote clients.
struct RemoteChallengeState {
    bool active = false;
    uint64_t session_id = 0;
    std::string url;
    std::string title;
    std::string reason; // "challenge" or "login"
    int viewport_width = 0;
    int viewport_height = 0;
    uint64_t frame_seq = 0;
};

struct RemoteChallengeFrame {
    bool ok = false;
    bool active = false;
    uint64_t session_id = 0;
    uint64_t seq = 0;
    int width = 0;
    int height = 0;
    std::string content_type = "image/jpeg";
    std::string bytes;
};

struct RemoteChallengeInput {
    std::string type; // mouseMoved, mousePressed, mouseReleased, mouseWheel, insertText, keyDown, keyUp, resize
    double x = 0.0;
    double y = 0.0;
    std::string button = "left";
    int click_count = 1;
    double delta_x = 0.0;
    double delta_y = 0.0;
    double width = 0.0;
    double height = 0.0;
    std::string text;
    std::string key;
    std::string code;
    int windows_virtual_key_code = 0;
};

// Portable helpers for remote challenge CDP input validation/encoding and base64 JPEG decoding.
bool validate_remote_input(const RemoteChallengeInput & in, std::string & error);
bool build_cdp_input_command(const RemoteChallengeInput & in, std::string & method, std::string & params_json,
                             std::string & error);
int remote_css_to_pixels(int css, double scale);
int remote_pixels_to_css(int pixels, double scale);
// Ensure a click is preceded by a hover at the same point.
std::vector<RemoteChallengeInput> remote_input_sequence(const RemoteChallengeInput & in,
                                                       const RemoteChallengeInput * previous);
std::string base64_decode(const std::string & in);

enum class BrowserActionKind { Click, Type, Scroll };

// One browser_click, browser_type or browser_scroll request, checked by parse_browser_action.
struct BrowserAction {
    BrowserActionKind kind = BrowserActionKind::Click;
    std::string selector;       // CSS selector to target (click, type)
    std::string text;           // click: visible text to find; type: text to type
    bool has_text = false;      // type: "text" was given
    bool has_point = false;     // x and y were given
    double x = 0.0, y = 0.0;    // CSS viewport coordinates
    std::string button = "left";
    bool double_click = false;
    bool clear = false;         // type: select all and delete before typing
    bool press_enter = false;   // type: press Enter after typing
    std::string key;            // type: special key to press after typing
    std::string direction = "down";
    int amount = 500;
    bool has_delta = false;     // scroll: delta_x and/or delta_y were given
    double delta_x = 0.0, delta_y = 0.0;
};

struct BrowserActionResult {
    bool ok = false;
    std::string error;
    std::string summary; // what was done, e.g. which element was clicked
    std::string url, title;
    int viewport_width = 0, viewport_height = 0;
    std::string screenshot_png;
};

// Checks a browser_click/browser_type/browser_scroll argument object (JSON text).
bool parse_browser_action(BrowserActionKind kind, const std::string & args_json, BrowserAction & out,
                          std::string & error);
// Scroll deltas in CSS pixels for a checked scroll action (positive y scrolls down).
void browser_scroll_deltas(const BrowserAction & action, double & delta_x, double & delta_y);

// A browser_save_image request, checked by parse_browser_save_image.
struct BrowserImageRequest {
    std::string selector;
    std::string text; // matches an image's alt, title, aria-label or nearby caption
    bool has_point = false;
    double x = 0.0, y = 0.0;
};

struct BrowserImageResult {
    bool ok = false;
    std::string error;
    std::string url, alt;
    int width = 0, height = 0;
    std::string png;
};

bool parse_browser_save_image(const std::string & args_json, BrowserImageRequest & out, std::string & error);
// Reads the optional selector of browser_read; an omitted selector leaves selector empty.
bool parse_browser_read(const std::string & args_json, std::string & selector, std::string & error);
std::string browser_read_selector_script(const std::string & selector);
// mode is "locate" (find the image) or "extract" (find and encode it).
std::string browser_save_image_script(const BrowserImageRequest & request, const std::string & mode,
                                      const std::string & expected = {});
std::string browser_convert_image_script(const std::string & bytes, const std::string & mime,
                                         int fallback_width = 0, int fallback_height = 0);
// Decodes and checks a PNG returned by the page.
bool decode_browser_image(const std::string & result_json, BrowserImageResult & out);

// A persistent browser with its own profile, separate from the app's UI.
class WebViewFetcher {
public:
    explicit WebViewFetcher(std::string data_dir);
    ~WebViewFetcher();
    WebViewFetcher(const WebViewFetcher &) = delete;
    WebViewFetcher & operator=(const WebViewFetcher &) = delete;

    BrowserPage fetch(const std::string & url, int initial_status);
    // Persistent interactive co-browse session (stays open across turns until closed).
    BrowserPage open_live(const std::string & url);
    BrowserPage read_live(std::string * out_screenshot_png = nullptr, const std::string & selector = {});
    // Click, type or scroll in the live browser, then report the page and a viewport screenshot.
    BrowserActionResult act_live(const BrowserAction & action);
    // Save an image from the live page as PNG.
    BrowserImageResult save_image_live(const BrowserImageRequest & request);
    void resume();   // allow fetches when the tool server starts
    void cancel();   // interrupt a fetch, including one waiting for the person
    void shutdown(); // close the browser and join its thread

    // Remote challenge clearing (thread-safe; may be called from HTTP worker threads).
    RemoteChallengeState remote_state() const;
    RemoteChallengeFrame remote_frame(uint64_t after_seq = 0, int wait_ms = 0) const;
    bool remote_input(const RemoteChallengeInput & input, std::string & error);
    bool remote_close(std::string & error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bmoe::desktop::tools
