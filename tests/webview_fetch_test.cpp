#include "webview_fetch.h"

#include <cstdio>
#include <string>

using namespace bmoe::desktop::tools;

static int failures = 0;
static void check(bool ok, const std::string & what) {
    std::printf("[%s] %s\n", ok ? "ok" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

int main() {
    const std::string article(600, 'a');
    for (int status : {403, 429, 503, 406})
        check(needs_browser_fallback(status, "text/html", "", ""), "fallback on HTTP " + std::to_string(status));
    for (int status : {404, 410, 500})
        check(!needs_browser_fallback(status, "text/html", "<html></html>", ""), "no fallback on HTTP " + std::to_string(status));

    check(needs_browser_fallback(200, "text/html; charset=utf-8", "<html><title>Just a moment...</title></html>", article),
          "Cloudflare title");
    check(needs_browser_fallback(200, "text/html", "<p>Checking your browser before accessing</p>", article),
          "checking browser");
    check(needs_browser_fallback(200, "text/html", "<noscript>Enable JavaScript and cookies to continue</noscript>", article),
          "JavaScript and cookies notice");
    check(needs_browser_fallback(200, "text/html", "<div id='cf-browser-verification'></div>", article),
          "Cloudflare verification marker");
    check(needs_browser_fallback(200, "text/html", "<script src='/cdn-cgi/challenge-platform/x'></script>", article),
          "Cloudflare challenge platform");
    check(needs_browser_fallback(200, "text/html", "<html><div id='root'></div><SCRIPT src='app.js'></SCRIPT></html>", ""),
          "empty SPA shell");
    check(needs_browser_fallback(200, "", "<html><div id='root'></div><script src='app.js'></script></html>", ""),
          "HTML without content type");
    check(!needs_browser_fallback(200, "text/html", "<html><p>Hello</p></html>", "Hello"), "normal short HTML");
    check(!needs_browser_fallback(200, "text/html", "<html><p>Article</p><script src='a.js'></script></html>", article),
          "normal article with scripts");
    check(!needs_browser_fallback(200, "application/json", "{\"html\":\"<script>Just a moment...</script>\"}", ""),
          "JSON 200");
    check(!needs_browser_fallback(200, "text/plain", "<script>Checking your browser</script>", ""), "plain text 200");

    for (const char * url : {"https://example.com/", "http://example.com:8080/a?b=c", "HTTPS://example.com",
                             "https://8.8.8.8/", "https://[2606:4700:4700::1111]/", "https://example.com/localhost"})
        check(browser_url_allowed(url), std::string("allowed: ") + url);

    for (const char * url : {"", "file:///C:/Windows/win.ini", "edge://settings", "chrome://settings", "about:blank",
                             "javascript:alert(1)", "data:text/html,hello", "ftp://example.com/", "http://localhost/",
                             "http://LOCALHOST.:80/", "http://app.localhost/", "http://127.0.0.1:8080/",
                             "http://127.1/", "http://2130706433/", "http://0x7f000001/", "http://0177.0.0.1/",
                             "http://[::1]/", "http://[::]/", "http://[::ffff:127.0.0.1]/", "http://0.0.0.0/",
                             "http://10.0.0.1/", "http://172.16.0.1/", "http://192.168.1.1/", "http://169.254.169.254/",
                             "http://100.64.0.1/", "http://[fd00::1]/", "http://[fe80::1]/", "http://printer.local/",
                             "http://intranet/", "http://example.com@127.0.0.1/", "http://127.0.0.1\\@example.com/",
                             "http://%31%32%37.0.0.1/", "http://example.com:99999/", "http:///example.com",
                             " http://example.com/", "http://example.com/\n"})
        check(!browser_url_allowed(url), std::string("blocked: ") + url);

    check(!browser_url_public("http://localhost/"), "resolved loopback blocked");
    check(browser_url_public("https://8.8.8.8/"), "public literal address");

    const std::string page = "https://example.com/article";
    check(browser_wall(403, page, "Just a moment...", "<html></html>", "") == BrowserWall::Challenge, "challenge title");
    check(browser_wall(200, page, "Check", "<div class='cf-turnstile'></div>", "Please wait") == BrowserWall::Challenge,
          "Turnstile");
    check(browser_wall(200, page, "Check", "<div class='h-captcha'></div>", "") == BrowserWall::Challenge, "hCaptcha");
    check(browser_wall(200, page, "Check", "<div class='g-recaptcha'></div>", "") == BrowserWall::Challenge, "reCAPTCHA");
    check(browser_wall(200, page, "Check", "<p>Verify you are human</p>", "Verify you are human") == BrowserWall::Challenge,
          "human verification text");
    check(browser_wall(200, "https://example.com/login", "Account", "<form><input type=\"password\"></form>", article + article + article) ==
              BrowserWall::Login,
          "password on login URL");
    check(browser_wall(200, page, "Account", "<form><input type=password></form>", "Welcome back") == BrowserWall::Login,
          "short page with password");
    check(browser_wall(401, page, "Members", "<p>Sign in</p>", "Sign in") == BrowserWall::Login, "HTTP 401 sign-in");
    check(browser_wall(403, page, "Members", "<p>Log in</p>", "Log in") == BrowserWall::Login, "HTTP 403 sign-in");
    check(browser_wall(200, page, "Members", "<p>Please sign in to continue.</p>", "Please sign in to continue.") ==
              BrowserWall::Login,
          "sign-in wall text");
    check(browser_wall(200, page, "Article", "<article>Text</article><a>Sign in</a>", article + " Sign in") == BrowserWall::None,
          "article with sign-in link");
    check(browser_wall(200, page, "Article", "<article>Text</article><script src='https://www.google.com/recaptcha/api.js'></script>",
                       std::string(2000, 'a')) == BrowserWall::None,
          "article embedding a CAPTCHA script");
    check(browser_wall(200, page, "Hello", "<p>Hello</p>", "Hello") == BrowserWall::None, "ordinary short page");
    check(needs_browser_fallback(401, "text/html", "<form><input type='password'></form>", "Sign in"),
          "fallback for HTTP 401 login page");

#ifndef _WIN32
    WebViewFetcher f("");
    const BrowserPage p = f.fetch("https://example.com/", 403);
    check(!p.ok && !p.error.empty(), "non-Windows stub is unavailable");
    f.shutdown();
#endif
    return failures ? 1 : 0;
}
