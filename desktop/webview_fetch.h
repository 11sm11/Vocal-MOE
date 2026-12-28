#pragma once

#include <memory>
#include <string>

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
};

// A persistent browser with its own profile, separate from the app's UI.
class WebViewFetcher {
public:
    explicit WebViewFetcher(std::string data_dir);
    ~WebViewFetcher();
    WebViewFetcher(const WebViewFetcher &) = delete;
    WebViewFetcher & operator=(const WebViewFetcher &) = delete;

    BrowserPage fetch(const std::string & url, int initial_status);
    void resume();   // allow fetches when the tool server starts
    void cancel();   // interrupt a fetch, including one waiting for the person
    void shutdown(); // close the browser and join its thread

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace bmoe::desktop::tools
