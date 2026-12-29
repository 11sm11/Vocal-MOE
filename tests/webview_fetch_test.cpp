#include "webview_fetch.h"
#include "html_text.h"

#include <cstdio>
#include <limits>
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
                       std::string(6000, 'a')) == BrowserWall::None,
          "article embedding a CAPTCHA script");
    check(browser_wall(200, page, "Hello", "<p>Hello</p>", "Hello") == BrowserWall::None, "ordinary short page");
    check(needs_browser_fallback(401, "text/html", "<form><input type='password'></form>", "Sign in"),
          "fallback for HTTP 401 login page");


    {
        using html_text::html_to_text;
        const std::string html =
            "<html><HEAD><TITLE>Brake\npads &amp; shoes</TITLE>"
            "<SCRIPT type=\"text/javascript\">\nconst a = '<main>hidden</main>';\n<!-- hidden comment -->\n</SCRIPT >"
            "<style media=\"all\">\nbody { color: red; }\n</style></HEAD>"
            "<body><!-- first\nsecond -->"
            "<header>Header</header><p data-x=\"a > b\">Visible product</p>"
            "<nav><nav>inner</nav>outer menu</nav>"
            "<svg><svg><text>inner svg</text></svg><text>outer svg</text></svg>"
            "<svg/><p>After svg</p></body></html>";
        const auto t = html_to_text(html);
        check(t.title == "Brake pads & shoes", "multiline title");
        check(t.body == "Header\nVisible product\nAfter svg", "multiline scripts, styles, comments and nested blocks removed: " + t.body);

        std::string blocks;
        for (const char * name : {"script", "style", "noscript", "svg", "template", "iframe", "head", "nav", "footer",
                                  "aside", "form", "button", "select", "canvas"})
            blocks += std::string("<") + name + ">\nhidden\n</" + name + ">";
        check(html_to_text(blocks + "<p>kept</p>").body == "kept", "all excluded block types");

        check(html_to_text("<p>Before</p><script>\nleaked();\n").body == "Before", "unclosed script");
        check(html_to_text("<p>Before</p><style>\n.a {}\n").body == "Before", "unclosed style");
        check(html_to_text("<p>Before</p><!-- unclosed\ncomment").body == "Before", "unclosed comment");
        check(html_to_text("<head><meta charset=\"utf-8\"><body><p>Body</p></body>").body == "Body", "unclosed head");
        check(html_to_text("<p>Before</p><nav><p>After</p>").body == "Before\nAfter", "unclosed navigation wrapper");

        const std::string content = std::string(300, 'x') + "\n" + std::string(300, 'y');
        const auto main = html_to_text("<p>Outside</p><main><p>" + content +
                                       "</p><article><p>Nested article</p></article></main><p>Outside end</p>");
        check(main.body == content + "\nNested article", "multiline main extraction");
        const auto nested = html_to_text("<article><p>" + content +
                                         "</p><article>Inner</article><p>End of outer</p></article><p>Outside</p>");
        check(nested.body == content + "\nInner\nEnd of outer", "nested article extraction");

        std::string big = "<html><body><script>\n";
        for (int i = 0; i < 10000; ++i) big += "window.value = " + std::to_string(i) + ";\n";
        big += "</script><div id=\"root\"></div></body></html>";
        const auto cleaned = html_to_text(big);
        check(cleaned.body.empty(), "large multiline script removed");
        check(needs_browser_fallback(200, "text/html", big, cleaned.body), "cleaned script-only page triggers browser");
        check(html_text::normalize_page_text("  First\t line \r\n\r\n\r\nSecond\u00a0line\n") == "First line\n\nSecond line",
              "rendered text whitespace normalization");
    }

    for (const char * url : {
             "https://www.oreillyauto.com/shop/b/brakes/brake-pads---shoes/brake-pads/a99314144bb6",
             "https://www.oreillyauto.com/shop/b/brakes/brake-pads---shoes/brake-pads/a99314144bb6?q=brake%20pads&next=http%3A%2F%2Flocalhost%2F#details",
             "https://www.oreillyauto.com:443/shop/search?filter=a@b&x=[1,2]#/localhost",
             "https://www.oreillyauto.com/shop/a%2Fb/c%3Fd?redirect=https://example.com/"}) {
        check(browser_url_allowed(url), std::string("deep product URL allowed: ") + url);
        check(browser_navigation(url) == BrowserNavigation::Allow, std::string("deep product navigation allowed: ") + url);
    }
    for (const char * url : {"about:blank", "about:srcdoc", "javascript:void(0)", "blob:https://example.com/123",
                             "data:text/html,hello", "mailto:info@example.com", "tel:+15555550100",
                             "intent://open#Intent;scheme=example;end", "oreillyauto://product/123"})
        check(browser_navigation(url) == BrowserNavigation::Ignore, std::string("secondary navigation ignored: ") + url);
    for (const char * url : {"file:///C:/Windows/win.ini", "edge://settings", "chrome://settings", "http://localhost/",
                             "http://127.0.0.1:8080/", "http://[::1]/", "http://192.168.0.1/", "http://10.0.0.1/",
                             "http://169.254.169.254/", "http://2130706433/"})
        check(browser_navigation(url) == BrowserNavigation::Block, std::string("dangerous navigation blocked: ") + url);

    for (const char * url : {"https://example.com/brake pads", "https://example.com/search?q=brake pads",
                             "https://example.com?q=brake pads", "https://example.com/page#brake pads",
                             "https://example.com#brake pads"}) {
        check(browser_url_allowed(url), std::string("space in path, query or fragment allowed: ") + url);
        check(browser_navigation(url) == BrowserNavigation::Allow, std::string("navigation with space allowed: ") + url);
    }
    for (const char * url : {"http s://example.com/", " https://example.com/", "https://exam ple.com/",
                             "https://example.com :443/", "https://example.com:44 3/", "https://example.com ",
                             "https://example.com\\@localhost/", "https://example.com\\.evil.com/",
                             "https:\\\\example.com/", "http://localhost/brake pads", "http://127.0.0.1?q=brake pads"})
        check(!browser_url_allowed(url), std::string("invalid authority or local URL blocked: ") + url);

    for (const std::string & url : {std::string("https://example.com/\0tail", 25),
                                    std::string("https://example.com/") + std::string(1, '\0'),
                                    std::string("https://exa") + std::string(1, '\0') + "mple.com/",
                                    std::string("https://example.com/?q=a\tb"),
                                    std::string("https://example.com/#a\nb"),
                                    std::string("https://example.com/") + std::string(1, '\x7f')}) {
        check(!browser_url_allowed(url), "embedded NUL or control character blocked");
        check(browser_navigation(url) == BrowserNavigation::Block, "navigation with NUL or control character blocked");
    }

    {
        const std::string heb =
            "We noticed something unusual. Something about your browsing behavior made our system think you were a bot. "
            "Please try again later or contact support if you believe this is a mistake. Reference: 123456789.";
        struct Case {
            const char * name;
            std::string html, text;
        };
        const Case cases[] = {
            {"H-E-B block text", "<html><body><p>" + heb + "</p></body></html>", heb},
            {"DataDome", "<html><body><iframe src='https://geo.captcha-delivery.com/captcha/'></iframe></body></html>",
             std::string(200, 'x')},
            {"PerimeterX", "<html><body><div id='px-captcha'></div></body></html>", std::string(200, 'x')},
            {"AWS WAF", "<html><body><div id='aws-waf-captcha'></div></body></html>", std::string(200, 'x')},
            {"Incapsula", "<html><body><iframe src='/_Incapsula_Resource?x=1'></iframe></body></html>",
             std::string(200, 'x')},
        };
        for (const auto & c : cases) {
            check(browser_wall(200, page, "", c.html, c.text) == BrowserWall::Challenge,
                  std::string(c.name) + " detected as challenge");
            check(needs_browser_fallback(200, "text/html; charset=utf-8", c.html, c.text),
                  std::string(c.name) + " HTTP 200 triggers fallback");
            check(!needs_browser_fallback(200, "application/json", c.html, c.text),
                  std::string(c.name) + " JSON does not trigger fallback");
        }
        check(needs_browser_fallback(200, "text/html",
                                     "<html><head><title>Pardon Our Interruption</title></head><body></body></html>",
                                     std::string(200, 'x')),
              "challenge title triggers fallback");

        {
            std::string css = ".imperva-block-page { display: block; margin: 0 auto; padding: 24px; }\n";
            const std::string message =
                "We noticed something unusual. Something about your browsing behavior made our system think you were a bot.";
            const std::string prefix = "<html><head><title>H-E-B</title><style>";
            const std::string suffix = "</style></head><body><div class=\"imperva-block-page\">" + message +
                                       "</div></body></html>";
            const std::string rule = ".imperva-block-page p { font-size: 16px; line-height: 1.5; }\n";
            while (prefix.size() + css.size() + rule.size() + suffix.size() <= 2200) css += rule;
            css += std::string(2200 - prefix.size() - css.size() - suffix.size(), 'x');
            const std::string imperva = prefix + css + suffix;
            std::string imperva_text = css + message;
            check(imperva.size() == 2200, "Imperva payload is 2200 characters");
            check(browser_wall(200, page, "H-E-B", imperva, imperva_text) == BrowserWall::Challenge,
                  "2200-character Imperva block page detected as challenge");
            check(needs_browser_fallback(200, "text/html", imperva, imperva_text),
                  "2200-character Imperva block page triggers fallback");

            // The class marker alone is enough, even when the page text has no challenge wording.
            const std::string neutral(2200, 'x');
            check(browser_wall(200, page, "", "<div class=\"IMPERVA-BLOCK-PAGE\">" + neutral + "</div>", neutral) ==
                      BrowserWall::Challenge,
                  "imperva-block-page marker detected independently");
        }

        std::string long_article =
            "This article explains bots and CAPTCHAs. A website may say: We noticed something unusual, "
            "pardon our interruption, or confirm you are human. It discusses Imperva Incapsula, PerimeterX, "
            "DataDome and AWS WAF. ";
        while (long_article.size() <= 5000) long_article += "More discussion about automated traffic and website security. ";
        const std::string long_html = "<html><head><title>How websites detect bots</title></head><body><article><p>" +
                                      long_article +
                                      "</p></article><code>.imperva-block-page</code><script src='https://js.datadome.co/tags.js'></script></body></html>";
        check(long_article.size() > 5000, "long article is above the short-page cutoff");
        check(browser_wall(200, page, "How websites detect bots", long_html, long_article) == BrowserWall::None,
              "long article about bots is not a challenge");
        check(!needs_browser_fallback(200, "text/html", long_html, long_article),
              "long article about bots does not trigger fallback");
    }

    {
        // Remote challenge CDP helpers: base64 decoding and input validation/encoding.
        check(base64_decode("SGVsbG8sIFdvcmxkIQ==") == "Hello, World!", "base64_decode decodes standard payload");
        check(base64_decode("QUI=") == "AB", "base64_decode handles padding");
        check(base64_decode("  SGVs\nbG8= ") == "Hello", "base64_decode ignores whitespace");

        std::string method, params, err;
        RemoteChallengeInput click;
        click.type = "mousePressed";
        click.x = 320.5;
        click.y = 240.0;
        click.button = "left";
        click.click_count = 1;
        check(build_cdp_input_command(click, method, params, err) && method == "Input.dispatchMouseEvent" &&
                  params.find("\"mousePressed\"") != std::string::npos &&
                  params.find("\"buttons\":1") != std::string::npos,
              "mousePressed builds Input.dispatchMouseEvent with buttons=1");

        RemoteChallengeInput wheel;
        wheel.type = "mouseWheel";
        wheel.x = 500;
        wheel.y = 400;
        wheel.delta_x = 0;
        wheel.delta_y = 240;
        check(build_cdp_input_command(wheel, method, params, err) && method == "Input.dispatchMouseEvent" &&
                  params.find("\"mouseWheel\"") != std::string::npos &&
                  params.find("\"deltaY\":240") != std::string::npos,
              "mouseWheel builds Input.dispatchMouseEvent scroll payload");

        for (const double dx : {-180.0, 180.0}) {
            wheel.delta_x = dx;
            wheel.delta_y = 0;
            check(build_cdp_input_command(wheel, method, params, err) && method == "Input.dispatchMouseEvent" &&
                      params.find("\"mouseWheel\"") != std::string::npos &&
                      params.find(dx < 0 ? "\"deltaX\":-180" : "\"deltaX\":180") != std::string::npos &&
                      params.find("\"deltaY\":0") != std::string::npos,
                  "mouseWheel forwards horizontal scrolling in both directions");
        }
        wheel.delta_x = -75;
        wheel.delta_y = 120;
        check(build_cdp_input_command(wheel, method, params, err) &&
                  params.find("\"deltaX\":-75") != std::string::npos &&
                  params.find("\"deltaY\":120") != std::string::npos,
              "mouseWheel forwards diagonal scrolling");
        wheel.delta_x = 10001;
        check(!build_cdp_input_command(wheel, method, params, err), "mouseWheel rejects excessive horizontal delta");

        RemoteChallengeInput resize;
        resize.type = "resize";
        resize.width = 1600;
        resize.height = 800;
        check(build_cdp_input_command(resize, method, params, err) &&
                  method == "Native.resize" &&
                  params.find("\"width\":1600") != std::string::npos &&
                  params.find("\"height\":800") != std::string::npos &&
                  params.find("deviceScaleFactor") == std::string::npos,
              "resize builds native viewport request without device emulation");
        for (const double width : {0.0, -1.0, 199.0, 4097.0, 1280.5, std::numeric_limits<double>::infinity(),
                                   std::numeric_limits<double>::quiet_NaN()}) {
            resize.width = width;
            check(!build_cdp_input_command(resize, method, params, err), "resize rejects invalid viewport width");
        }
        resize.width = 1280;
        resize.height = 0;
        check(!build_cdp_input_command(resize, method, params, err), "resize rejects invalid viewport height");

        RemoteChallengeInput txt;
        txt.type = "insertText";
        txt.text = "user@example.com";
        check(build_cdp_input_command(txt, method, params, err) && method == "Input.insertText" &&
                  params.find("user@example.com") != std::string::npos,
              "insertText builds Input.insertText payload");

        RemoteChallengeInput enter;
        enter.type = "keyDown";
        enter.key = "Enter";
        enter.code = "Enter";
        enter.windows_virtual_key_code = 13;
        check(build_cdp_input_command(enter, method, params, err) && method == "Input.dispatchKeyEvent" &&
                  params.find("\"windowsVirtualKeyCode\":13") != std::string::npos &&
                  params.find("\"text\":\"\\r\"") != std::string::npos,
              "Enter keyDown includes carriage return text and VK code");

        RemoteChallengeInput bad;
        bad.type = "evalScript";
        check(!build_cdp_input_command(bad, method, params, err), "unsupported input type is rejected");

        RemoteChallengeInput neg;
        neg.type = "mousePressed";
        neg.x = -5;
        neg.y = 10;
        check(!build_cdp_input_command(neg, method, params, err), "negative pointer coordinates are rejected");
    }

    {
        struct ScaleCase { int dpi; int width; int height; };
        for (const ScaleCase sc : {ScaleCase{96, 1280, 720}, ScaleCase{120, 1600, 900},
                                   ScaleCase{144, 1920, 1080}, ScaleCase{192, 2560, 1440}}) {
            const double scale = sc.dpi / 96.0;
            check(remote_css_to_pixels(1280, scale) == sc.width &&
                      remote_css_to_pixels(720, scale) == sc.height,
                  "CSS viewport converts to physical pixels at Windows DPI " + std::to_string(sc.dpi));
            check(remote_pixels_to_css(sc.width, scale) == 1280 &&
                      remote_pixels_to_css(sc.height, scale) == 720,
                  "physical pixels convert back to CSS viewport at Windows DPI " + std::to_string(sc.dpi));
            bool roundtrip = true;
            for (int css = 100; css <= 1600; ++css) {
                if (remote_pixels_to_css(remote_css_to_pixels(css, scale), scale) != css) roundtrip = false;
            }
            check(roundtrip, "DPI conversion preserves CSS viewport through rounding");
        }
        check(remote_css_to_pixels(600, 1.5 * 1.25) == 1125 &&
                  remote_pixels_to_css(1125, 1.5 * 1.25) == 600,
              "DPI conversion accounts for browser zoom");
        check(remote_css_to_pixels(640, 0.0) == 640 && remote_pixels_to_css(640, 0.0) == 640,
              "invalid DPI scale falls back to 100 percent");

        std::string method, params, err;
        for (const char * type : {"mouseMoved", "mousePressed", "mouseReleased"}) {
            RemoteChallengeInput ev;
            ev.type = type;
            ev.x = 100;
            ev.y = 200;
            ev.button = ev.type == "mouseMoved" ? "none" : "left";
            check(build_cdp_input_command(ev, method, params, err) && method == "Input.dispatchMouseEvent" &&
                      params.find("\"pointerType\":\"mouse\"") != std::string::npos,
                  std::string(type) + " identifies the pointer as a mouse");
        }

        RemoteChallengeInput click;
        click.type = "mousePressed";
        click.x = 0;
        click.y = 240.5;
        click.button = "left";
        auto sequence = remote_input_sequence(click, nullptr);
        check(sequence.size() == 2 && sequence[0].type == "mouseMoved" &&
                  sequence[1].type == "mousePressed" &&
                  sequence[0].x == click.x && sequence[0].y == click.y &&
                  sequence[1].x == click.x && sequence[1].y == click.y &&
                  sequence[0].button == "none" && sequence[0].click_count == 0,
              "click without a preceding hover sends a hover at the click point first");
        if (sequence.size() == 2) {
            check(build_cdp_input_command(sequence[0], method, params, err) &&
                      params.find("\"button\":\"none\"") != std::string::npos &&
                      params.find("\"buttons\":0") != std::string::npos &&
                      params.find("\"pointerType\":\"mouse\"") != std::string::npos,
                  "generated hover has no pressed buttons");
        }

        RemoteChallengeInput previous;
        previous.type = "mouseMoved";
        previous.x = click.x;
        previous.y = click.y;
        previous.button = "none";
        sequence = remote_input_sequence(click, &previous);
        check(sequence.size() == 1 && sequence[0].type == "mousePressed",
              "existing hover at the click point is not duplicated");

        previous.x = 10;
        sequence = remote_input_sequence(click, &previous);
        check(sequence.size() == 2 && sequence[0].type == "mouseMoved" && sequence[0].x == click.x,
              "hover at a different point is followed by a new hover before clicking");

        previous.x = click.x;
        previous.type = "mouseReleased";
        sequence = remote_input_sequence(click, &previous);
        check(sequence.size() == 2, "click after a non-hover event sends a hover first");

        sequence = remote_input_sequence(previous, nullptr);
        check(sequence.size() == 1 && sequence[0].type == "mouseReleased",
              "mouse release does not add a hover");

        click.x = -1;
        check(remote_input_sequence(click, nullptr).empty(), "invalid click produces no input events");
    }

#ifndef _WIN32
    WebViewFetcher f("");
    const BrowserPage p = f.fetch("https://example.com/", 403);
    check(!p.ok && !p.error.empty(), "non-Windows stub is unavailable");
    check(!f.open_live("https://example.com/").ok, "non-Windows open_live is unavailable");
    check(!f.read_live().ok, "non-Windows read_live is unavailable");
    {
        BrowserAction a;
        std::string err;
        check(parse_browser_action(BrowserActionKind::Click, R"({"text":"Go"})", a, err), "click action parses");
        const BrowserActionResult r = f.act_live(a);
        check(!r.ok && !r.error.empty(), "non-Windows act_live reports that no action ran");
    }
    check(!f.remote_state().active, "non-Windows remote_state is inactive");
    check(!f.remote_frame(0, 0).active, "non-Windows remote_frame is inactive");
    {
        std::string err;
        RemoteChallengeInput click;
        click.type = "mousePressed";
        click.x = 10;
        click.y = 20;
        check(!f.remote_input(click, err) && !err.empty(), "non-Windows remote_input reports inactive");
        check(!f.remote_close(err), "non-Windows remote_close returns false");
    }
    f.shutdown();
#endif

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

    {
        BrowserImageRequest image;
        std::string err;
        check(parse_browser_save_image(R"({"text":"a \"quoted\" image"})", image, err),
              "browser_save_image accepts quoted text");
        const std::string script = browser_save_image_script(image, "extract");
        check(script.find("credentials: credentials") != std::string::npos &&
                  script.find("get('include')") != std::string::npos &&
                  script.find("toDataURL('image/png')") != std::string::npos,
              "browser_save_image fetches with the page session and has a canvas fallback");
        const std::string escaped = std::string("a ") + char(92) + "\"quoted" + char(92) + "\" image";
        check(script.find(escaped) != std::string::npos,
                  "browser_save_image escapes the target text in the page script");
        const std::string read = browser_read_selector_script("#section");
        check(read.find("\"#section\"") != std::string::npos && read.find("a[href]") != std::string::npos &&
                  read.find("No element matches selector") != std::string::npos,
              "browser_read selector script reads the selected element and its links");

        // A PNG header for a 3 x 2 image.
        std::string png = std::string("\x89PNG\r\n\x1a\n", 8);
        png += std::string("\x00\x00\x00\x0dIHDR", 8);
        png += std::string("\x00\x00\x00\x03\x00\x00\x00\x02", 8);
        BrowserImageResult decoded;
        check(decode_browser_image(R"({"ok":true,"png":"iVBORw0KGgoAAAANSUhEUgAAAAI="})", decoded) == false,
              "browser_save_image rejects a truncated PNG");
        const std::string conversion = browser_convert_image_script(png, "image/png");
        const std::string begin = "const data = \"";
        const size_t at = conversion.find(begin);
        const size_t end = at == std::string::npos ? at : conversion.find('"', at + begin.size());
        check(at != std::string::npos && end != std::string::npos, "image conversion script carries the image data");
        if (at != std::string::npos && end != std::string::npos) {
            const std::string encoded = conversion.substr(at + begin.size(), end - at - begin.size());
            check(base64_decode(encoded) == png, "image conversion script preserves binary data");
            check(decode_browser_image("{\"ok\":true,\"png\":\"" + encoded + "\"}", decoded) &&
                      decoded.png == png && decoded.width == 3 && decoded.height == 2,
                  "browser_save_image decodes PNG and reads its dimensions");
        }
        check(!decode_browser_image(R"({"ok":true,"png":"PGh0bWw+"})", decoded) && decoded.png.empty(),
              "browser_save_image does not save non-PNG data as PNG");
        check(!decode_browser_image(R"({"ok":false,"error":"No image"})", decoded) && decoded.error == "No image",
              "browser_save_image preserves page errors");

#if !defined(_WIN32)
        WebViewFetcher browser("unused");
        const BrowserImageResult none = browser.save_image_live(image);
        check(!none.ok && none.error == "No live browser session is open. Call browser_open(url) first.",
              "browser_save_image requires a live browser session");
#endif
    }

    return failures ? 1 : 0;
}
