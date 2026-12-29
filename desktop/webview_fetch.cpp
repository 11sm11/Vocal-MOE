#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#ifndef BMOE_WEBVIEW_FETCH_PORTABLE
#include <objbase.h>
#include <ole2.h>
#include <WebView2.h>
#include "webview/webview.h"
#endif
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#endif

#include "webview_fetch.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace bmoe::desktop::tools {

namespace {

std::string low(std::string s) {
    for (char & c : s) c = (char) std::tolower((unsigned char) c);
    return s;
}

bool has(const std::string & s, const char * part) { return s.find(part) != std::string::npos; }

bool any(const std::string & s, std::initializer_list<const char *> parts) {
    for (const char * p : parts)
        if (has(s, p)) return true;
    return false;
}

bool suffix(const std::string & s, const std::string & end) {
    return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

bool public_v4(const unsigned char * b) {
    if (b[0] == 0 || b[0] == 10 || b[0] == 127 || b[0] >= 224) return false;
    if (b[0] == 169 && b[1] == 254) return false;
    if (b[0] == 172 && (b[1] & 0xf0) == 16) return false;
    if (b[0] == 192 && b[1] == 168) return false;
    if (b[0] == 192 && b[1] == 0 && b[2] == 0) return false;
    if (b[0] == 198 && (b[1] == 18 || b[1] == 19)) return false;
    if (b[0] == 100 && (b[1] & 0xc0) == 64) return false;
    return true;
}

bool public_v6(const unsigned char * b) {
    bool first10 = true;
    for (int i = 0; i < 10; ++i) first10 = first10 && b[i] == 0;
    if (first10 && b[10] == 0xff && b[11] == 0xff) return public_v4(b + 12);
    if (first10 && b[10] == 0 && b[11] == 0) return false; // ::, ::1 and IPv4-compatible addresses
    if ((b[0] & 0xfe) == 0xfc) return false;
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return false;
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0xc0) return false;
    if (b[0] == 0xff) return false;
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xff && b[3] == 0x9b) {
        bool nat = true;
        for (int i = 4; i < 12; ++i) nat = nat && b[i] == 0;
        if (nat) return public_v4(b + 12);
    }
    return true;
}

bool digits(const std::string & s) {
    if (s.empty()) return false;
    for (unsigned char c : s)
        if (!std::isdigit(c)) return false;
    return true;
}

bool numeric_label(const std::string & s) {
    if (digits(s)) return true;
    if (s.size() >= 2 && s[0] == '0' && s[1] == 'x') {
        for (size_t i = 2; i < s.size(); ++i)
            if (!std::isxdigit((unsigned char) s[i])) return false;
        return true;
    }
    return false;
}

bool split_url(const std::string & url, std::string & host) {
    if (url.empty()) return false;
    const size_t scheme_end = url.find("://");
    const size_t suffix_start = scheme_end == std::string::npos ? std::string::npos : url.find_first_of("/?#", scheme_end + 3);
    for (size_t i = 0; i < url.size(); ++i) {
        const unsigned char c = (unsigned char) url[i];
        if (c < 0x20 || c == 0x7f || c == '\\') return false;
        if (c == 0x20 && (suffix_start == std::string::npos || i < suffix_start)) return false;
    }
    const size_t sep = url.find("://");
    if (sep == std::string::npos) return false;
    const std::string scheme = low(url.substr(0, sep));
    if (scheme != "http" && scheme != "https") return false;
    const size_t start = sep + 3;
    const size_t end = url.find_first_of("/?#", start);
    const std::string auth = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (auth.empty() || auth.find('@') != std::string::npos) return false;
    std::string port;
    bool has_port = false;
    if (auth[0] == '[') {
        const size_t close = auth.find(']');
        if (close == std::string::npos) return false;
        host = low(auth.substr(1, close - 1));
        in6_addr a{};
        if (inet_pton(AF_INET6, host.c_str(), &a) != 1) return false;
        if (close + 1 < auth.size()) {
            if (auth[close + 1] != ':') return false;
            has_port = true;
            port = auth.substr(close + 2);
        }
    } else {
        const size_t colon = auth.find(':');
        host = low(auth.substr(0, colon));
        if (colon != std::string::npos) {
            has_port = true;
            port = auth.substr(colon + 1);
        }
        for (unsigned char c : host)
            if (!(std::isalnum(c) || c == '.' || c == '-' || c == '_')) return false;
        while (!host.empty() && host.back() == '.') host.pop_back();
    }
    if (host.empty()) return false;
    if (has_port) {
        if (!digits(port) || port.size() > 5) return false;
        if (std::stoi(port) > 65535) return false;
    }
    return true;
}

std::string url_path(const std::string & url) {
    const size_t sep = url.find("://");
    if (sep == std::string::npos) return {};
    const size_t start = url.find_first_of("/?#", sep + 3);
    if (start == std::string::npos) return "/";
    const size_t end = url.find_first_of("?#", start);
    return low(url.substr(start, end == std::string::npos ? std::string::npos : end - start));
}

bool password_input(const std::string & html) {
    size_t at = 0;
    while ((at = html.find("<input", at)) != std::string::npos) {
        const size_t end = html.find('>', at);
        const std::string tag = html.substr(at, end == std::string::npos ? std::string::npos : end - at);
        size_t t = tag.find("type");
        while (t != std::string::npos) {
            size_t i = t + 4;
            while (i < tag.size() && std::isspace((unsigned char) tag[i])) ++i;
            if (i < tag.size() && tag[i] == '=') {
                ++i;
                while (i < tag.size() && std::isspace((unsigned char) tag[i])) ++i;
                if (i < tag.size() && (tag[i] == '"' || tag[i] == '\'')) ++i;
                if (tag.compare(i, 8, "password") == 0) return true;
            }
            t = tag.find("type", t + 4);
        }
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return false;
}

bool is_html_type(const std::string & content_type, const std::string & body) {
    const std::string type = low(content_type);
    if (has(type, "html")) return true;
    if (!type.empty()) return false;
    const size_t first = body.find_first_not_of(" \t\r\n");
    return first != std::string::npos && body[first] == '<';
}

size_t chars(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char) s[a])) ++a;
    while (b > a && std::isspace((unsigned char) s[b - 1])) --b;
    size_t n = 0;
    for (size_t i = a; i < b; ++i)
        if (((unsigned char) s[i] & 0xc0) != 0x80) ++n;
    return n;
}

} // namespace

bool browser_url_allowed(const std::string & url) {
    std::string host;
    if (!split_url(url, host)) return false;
    if (host == "localhost" || suffix(host, ".localhost") || suffix(host, ".local") ||
        suffix(host, ".internal") || host == "localhost.localdomain")
        return false;
    in6_addr v6{};
    if (inet_pton(AF_INET6, host.c_str(), &v6) == 1)
        return public_v6(reinterpret_cast<const unsigned char *>(&v6));
    const size_t dot = host.rfind('.');
    const std::string last = dot == std::string::npos ? host : host.substr(dot + 1);
    if (numeric_label(last)) {
        // Browsers accept shortened, octal and hexadecimal IPv4 forms. Allow only the canonical form.
        std::vector<std::string> parts;
        size_t at = 0;
        for (;;) {
            const size_t d = host.find('.', at);
            parts.push_back(host.substr(at, d == std::string::npos ? std::string::npos : d - at));
            if (d == std::string::npos) break;
            at = d + 1;
        }
        if (parts.size() != 4) return false;
        unsigned char b[4]{};
        for (size_t i = 0; i < 4; ++i) {
            if (!digits(parts[i]) || parts[i].size() > 3 || (parts[i].size() > 1 && parts[i][0] == '0')) return false;
            const int n = std::stoi(parts[i]);
            if (n > 255) return false;
            b[i] = (unsigned char) n;
        }
        return public_v4(b);
    }
    // A single-label name is a local network name.
    if (host.find('.') == std::string::npos) return false;
    return true;
}

namespace {
enum class HostResolution { Public, Private, Unresolved };

HostResolution resolve_host(const std::string & host) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo * res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        if (res) freeaddrinfo(res);
        return HostResolution::Unresolved;
    }
    bool ok = true;
    for (addrinfo * a = res; a && ok; a = a->ai_next) {
        if (a->ai_family == AF_INET) {
            const auto * s = reinterpret_cast<const sockaddr_in *>(a->ai_addr);
            ok = public_v4(reinterpret_cast<const unsigned char *>(&s->sin_addr));
        } else if (a->ai_family == AF_INET6) {
            const auto * s = reinterpret_cast<const sockaddr_in6 *>(a->ai_addr);
            ok = public_v6(reinterpret_cast<const unsigned char *>(&s->sin6_addr));
        } else {
            ok = false;
        }
    }
    freeaddrinfo(res);
    return ok ? HostResolution::Public : HostResolution::Private;
}
} // namespace

bool browser_url_public(const std::string & url) {
    if (!browser_url_allowed(url)) return false;
    std::string host;
    split_url(url, host);
    return resolve_host(host) == HostResolution::Public;
}

BrowserNavigation browser_navigation(const std::string & url) {
    if (browser_url_allowed(url)) return BrowserNavigation::Allow;
    const size_t colon = url.find(':');
    const std::string scheme = colon == std::string::npos ? std::string() : low(url.substr(0, colon));
    if (scheme == "http" || scheme == "https") return BrowserNavigation::Block;
    if (scheme == "file" || scheme == "edge" || scheme == "chrome" || scheme == "chrome-extension" ||
        scheme == "chrome-untrusted" || scheme == "edge-extension" || scheme == "devtools" ||
        scheme == "view-source" || scheme == "filesystem")
        return BrowserNavigation::Block;
    if (scheme.empty()) return BrowserNavigation::Block;
    for (unsigned char c : scheme)
        if (!(std::isalnum(c) || c == '+' || c == '-' || c == '.')) return BrowserNavigation::Block;
    return BrowserNavigation::Ignore;
}

BrowserWall browser_wall(int status, const std::string & url, const std::string & title, const std::string & html,
                         const std::string & text) {
    const std::string h = low(html), t = low(title), body = low(text);
    const size_t n = chars(text);
    const bool short_page = n < 5000;

    if (any(t, {"just a moment", "checking your browser", "attention required! | cloudflare", "verify you are human",
                "verify you're human", "security check", "are you a robot", "robot check", "captcha",
                "access to this page has been denied", "pardon our interruption", "human verification",
                "unusual traffic"}))
        return BrowserWall::Challenge;
    if (short_page &&
        any(body, {"verify you are human", "verify you're human", "verify that you are human", "checking your browser",
                   "checking if the site connection is secure", "complete the security check", "i'm not a robot",
                   "i am not a robot", "enable javascript and cookies", "please complete the captcha",
                   "solve the captcha", "press & hold", "press and hold to confirm", "we noticed something unusual",
                   "think you were a bot", "browsing behavior made our system", "pardon our interruption",
                   "unusual traffic from your", "human verification", "confirm you are human",
                   "confirm you're human", "prove you are human", "prove you're human",
                   "access to this page has been denied", "are you a human"}))
        return BrowserWall::Challenge;
    if (short_page && any(h, {"cf-browser-verification", "cf-challenge", "cf_chl_", "challenge-platform", "cf-turnstile",
                              "challenges.cloudflare.com", "hcaptcha.com", "h-captcha", "g-recaptcha",
                              "google.com/recaptcha", "recaptcha/api", "px-captcha", "perimeterx",
                              "_incapsula_resource", "incapsula", "captcha-delivery.com", "datadome",
                              "aws-waf-captcha", "awswaf", "imperva-block-page"})) {
        // A login form may also contain a CAPTCHA; either way the person needs to see the page.
        return BrowserWall::Challenge;
    }

    const std::string path = url_path(url);
    const bool login_url = any(path, {"/login", "/log-in", "/signin", "/sign-in", "/sign_in", "/auth", "/account/login",
                                      "/accounts/", "/session/new", "/sso"});
    const bool sign_in = any(body, {"sign in", "sign-in", "log in", "log-in", "login", "signin"}) ||
                         any(t, {"sign in", "log in", "login", "signin", "authentication required"});
    const bool password = password_input(h);
    if (password && (login_url || short_page || status == 401 || status == 403)) return BrowserWall::Login;
    if (short_page && sign_in && (login_url || status == 401 || status == 403)) return BrowserWall::Login;
    if (short_page && any(body, {"sign in to continue", "log in to continue", "login to continue",
                                 "please sign in to view", "please log in to view", "sign in to view this",
                                 "log in to view this", "you must be logged in", "you need to sign in"}))
        return BrowserWall::Login;
    return BrowserWall::None;
}

bool needs_browser_fallback(int status, const std::string & content_type, const std::string & body,
                            const std::string & text) {
    if (status == 403 || status == 429 || status == 503 || status == 406) return true;
    const bool html = is_html_type(content_type, body);
    if (status == 401) return html && browser_wall(401, "", "", body, text) != BrowserWall::None;
    if (status != 200 || !html) return false;
    const std::string h = low(body);
    std::string title;
    size_t start = h.find("<title");
    while (start != std::string::npos) {
        const size_t after = start + 6;
        if (after < h.size() && (h[after] == '>' || std::isspace((unsigned char) h[after]))) break;
        start = h.find("<title", after);
    }
    if (start != std::string::npos) {
        const size_t open = h.find('>', start);
        const size_t close = open == std::string::npos ? std::string::npos : h.find("</title", open + 1);
        if (open != std::string::npos && close != std::string::npos) title = h.substr(open + 1, close - open - 1);
    }
    if (browser_wall(status, "", title, body, text) != BrowserWall::None) return true;
    if (any(h, {"just a moment...", "just a moment…", "checking your browser", "enable javascript and cookies",
                "cf-browser-verification", "challenge-platform"}))
        return true;
    return chars(text) < 150 && has(h, "<script");
}

std::string base64_decode(const std::string & in) {
    static const int8_t kTable[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    };
    std::string out;
    out.reserve((in.size() * 3) / 4);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        const int8_t d = kTable[c];
        if (d < 0) continue;
        val = (val << 6) | static_cast<uint32_t>(d);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

bool validate_remote_input(const RemoteChallengeInput & in, std::string & error) {
    if (in.type == "resize") {
        if (!std::isfinite(in.width) || !std::isfinite(in.height) || in.width < 200.0 || in.height < 100.0 ||
            in.width > 4096.0 || in.height > 4096.0 || std::floor(in.width) != in.width ||
            std::floor(in.height) != in.height) {
            error = "Invalid browser viewport size.";
            return false;
        }
        return true;
    }
    const bool is_mouse = in.type == "mouseMoved" || in.type == "mousePressed" || in.type == "mouseReleased";
    const bool is_wheel = in.type == "mouseWheel";
    const bool is_text = in.type == "insertText";
    const bool is_key = in.type == "keyDown" || in.type == "keyUp";
    if (!is_mouse && !is_wheel && !is_text && !is_key) {
        error = "Unsupported input type.";
        return false;
    }
    if (is_mouse || is_wheel) {
        if (!std::isfinite(in.x) || !std::isfinite(in.y) || in.x < 0.0 || in.y < 0.0 || in.x > 16384.0 ||
            in.y > 16384.0) {
            error = "Invalid pointer coordinates.";
            return false;
        }
    }
    if (is_mouse) {
        if (in.button != "left" && in.button != "right" && in.button != "middle" && in.button != "none") {
            error = "Invalid mouse button.";
            return false;
        }
        if (in.click_count < 0 || in.click_count > 3) {
            error = "Invalid click count.";
            return false;
        }
    }
    if (is_wheel) {
        if (!std::isfinite(in.delta_x) || !std::isfinite(in.delta_y) || std::fabs(in.delta_x) > 10000.0 ||
            std::fabs(in.delta_y) > 10000.0) {
            error = "Invalid scroll delta.";
            return false;
        }
    }
    if (is_text) {
        if (in.text.empty() || in.text.size() > 4096) {
            error = "Invalid text input length.";
            return false;
        }
    }
    if (is_key) {
        if (in.key.empty() || in.key.size() > 64) {
            error = "Invalid key name.";
            return false;
        }
        if (in.windows_virtual_key_code < 0 || in.windows_virtual_key_code > 255) {
            error = "Invalid virtual key code.";
            return false;
        }
    }
    return true;
}

bool build_cdp_input_command(const RemoteChallengeInput & in, std::string & method, std::string & params_json,
                             std::string & error) {
    if (!validate_remote_input(in, error)) return false;
    nlohmann::json params = nlohmann::json::object();
    if (in.type == "resize") {
        // Native resize; never sent to the DevTools protocol.
        method = "Native.resize";
        params["width"] = static_cast<int>(in.width);
        params["height"] = static_cast<int>(in.height);
    } else if (in.type == "mouseMoved" || in.type == "mousePressed" || in.type == "mouseReleased") {
        method = "Input.dispatchMouseEvent";
        params["type"] = in.type;
        params["x"] = in.x;
        params["y"] = in.y;
        params["button"] = in.button;
        params["pointerType"] = "mouse";
        params["clickCount"] = in.type == "mouseMoved" ? 0 : in.click_count;
        if (in.type == "mouseMoved" && in.button == "none") params["buttons"] = 0;
        if (in.type == "mouseMoved" && in.button == "left") {
            params["buttons"] = 1;
        } else if (in.type == "mousePressed" && in.button == "left") {
            params["buttons"] = 1;
        }
    } else if (in.type == "mouseWheel") {
        method = "Input.dispatchMouseEvent";
        params["type"] = "mouseWheel";
        params["x"] = in.x;
        params["y"] = in.y;
        params["deltaX"] = in.delta_x;
        params["deltaY"] = in.delta_y;
    } else if (in.type == "insertText") {
        method = "Input.insertText";
        params["text"] = in.text;
    } else {
        method = "Input.dispatchKeyEvent";
        params["type"] = in.type;
        params["key"] = in.key;
        if (!in.code.empty()) params["code"] = in.code;
        if (in.windows_virtual_key_code > 0) {
            params["windowsVirtualKeyCode"] = in.windows_virtual_key_code;
            params["nativeVirtualKeyCode"] = in.windows_virtual_key_code;
        }
        if (in.type == "keyDown" && in.key == "Enter") {
            params["text"] = "\r";
            params["unmodifiedText"] = "\r";
        }
    }
    params_json = params.dump();
    return true;
}

namespace {
double valid_remote_scale(double scale) {
    return std::isfinite(scale) && scale > 0.0 ? scale : 1.0;
}
} // namespace

int remote_css_to_pixels(int css, double scale) {
    return static_cast<int>(std::lround(css * valid_remote_scale(scale)));
}

int remote_pixels_to_css(int pixels, double scale) {
    return static_cast<int>(std::lround(pixels / valid_remote_scale(scale)));
}

std::vector<RemoteChallengeInput> remote_input_sequence(const RemoteChallengeInput & in,
                                                       const RemoteChallengeInput * previous) {
    std::vector<RemoteChallengeInput> sequence;
    std::string error;
    if (!validate_remote_input(in, error)) return sequence;
    if (in.type == "mousePressed") {
        const bool hovered = previous && previous->type == "mouseMoved" &&
                             previous->x == in.x && previous->y == in.y;
        if (!hovered) {
            RemoteChallengeInput hover;
            hover.type = "mouseMoved";
            hover.x = in.x;
            hover.y = in.y;
            hover.button = "none";
            hover.click_count = 0;
            sequence.push_back(std::move(hover));
        }
    }
    sequence.push_back(in);
    return sequence;
}


namespace {

bool action_number(const nlohmann::json & v, double & out) {
    if (v.is_number()) {
        out = v.get<double>();
        return std::isfinite(out);
    }
    if (v.is_string()) {
        const std::string s = v.get<std::string>();
        try {
            size_t used = 0;
            out = std::stod(s, &used);
            return used == s.size() && std::isfinite(out);
        } catch (...) {
            return false;
        }
    }
    return false;
}

bool action_bool(const nlohmann::json & v, bool & out) {
    if (v.is_boolean()) {
        out = v.get<bool>();
        return true;
    }
    if (v.is_string()) {
        std::string s = v.get<std::string>();
        for (char & c : s) c = (char) std::tolower((unsigned char) c);
        if (s == "true" || s == "1") { out = true; return true; }
        if (s == "false" || s == "0") { out = false; return true; }
    }
    return false;
}

bool action_present(const nlohmann::json & args, const char * key) {
    return args.contains(key) && !args[key].is_null();
}

std::string action_lower(std::string s) {
    for (char & c : s) c = (char) std::tolower((unsigned char) c);
    return s;
}

} // namespace

bool parse_browser_action(BrowserActionKind kind, const std::string & args_json, BrowserAction & out,
                          std::string & error) {
    out = BrowserAction{};
    out.kind = kind;
    error.clear();
    nlohmann::json args = args_json.empty() ? nlohmann::json::object() : nlohmann::json::parse(args_json, nullptr, false);
    if (args.is_discarded() || !args.is_object()) {
        error = "The tool arguments must be a JSON object.";
        return false;
    }
    const bool click = kind == BrowserActionKind::Click;
    const bool type = kind == BrowserActionKind::Type;
    const bool scroll = kind == BrowserActionKind::Scroll;

    if (click || type) {
        if (action_present(args, "selector")) {
            if (!args["selector"].is_string()) {
                error = "selector must be a string (a CSS selector).";
                return false;
            }
            out.selector = args["selector"].get<std::string>();
            const size_t b = out.selector.find_first_not_of(" \t\r\n");
            out.selector = b == std::string::npos ? std::string() : out.selector.substr(b, out.selector.find_last_not_of(" \t\r\n") - b + 1);
            if (out.selector.size() > 1000) {
                error = "selector is too long (at most 1000 characters).";
                return false;
            }
        }
    }
    if (click && action_present(args, "text")) {
        if (!args["text"].is_string()) {
            error = "text must be a string (visible text of the element to click).";
            return false;
        }
        out.text = args["text"].get<std::string>();
        const size_t b = out.text.find_first_not_of(" \t\r\n");
        out.text = b == std::string::npos ? std::string() : out.text.substr(b, out.text.find_last_not_of(" \t\r\n") - b + 1);
        if (out.text.size() > 500) {
            error = "text is too long (at most 500 characters).";
            return false;
        }
    }
    if (type && action_present(args, "text")) {
        if (!args["text"].is_string()) {
            error = "text must be a string.";
            return false;
        }
        out.text = args["text"].get<std::string>();
        out.has_text = true;
        if (out.text.size() > 20000) {
            error = "text is too long (at most 20000 characters).";
            return false;
        }
    }

    const bool has_x = action_present(args, "x"), has_y = action_present(args, "y");
    if (has_x != has_y) {
        error = "Give both x and y (CSS pixel coordinates inside the viewport), or neither.";
        return false;
    }
    if (has_x) {
        if (!action_number(args["x"], out.x) || !action_number(args["y"], out.y) || out.x < 0.0 || out.y < 0.0 ||
            out.x > 16384.0 || out.y > 16384.0) {
            error = "x and y must be numbers between 0 and 16384 (CSS pixels).";
            return false;
        }
        out.has_point = true;
    }

    if (click) {
        if (action_present(args, "button")) {
            if (!args["button"].is_string()) {
                error = "button must be \"left\", \"right\" or \"middle\".";
                return false;
            }
            out.button = action_lower(args["button"].get<std::string>());
            if (out.button != "left" && out.button != "right" && out.button != "middle") {
                error = "button must be \"left\", \"right\" or \"middle\".";
                return false;
            }
        }
        if (action_present(args, "double_click") && !action_bool(args["double_click"], out.double_click)) {
            error = "double_click must be true or false.";
            return false;
        }
        if (out.selector.empty() && out.text.empty() && !out.has_point) {
            error = "browser_click needs a target: selector, text, or x and y.";
            return false;
        }
    }

    if (type) {
        for (const char * flag : {"clear", "press_enter"}) {
            if (!action_present(args, flag)) continue;
            bool v = false;
            if (!action_bool(args[flag], v)) {
                error = std::string(flag) + " must be true or false.";
                return false;
            }
            (std::string(flag) == "clear" ? out.clear : out.press_enter) = v;
        }
        if (action_present(args, "key")) {
            if (!args["key"].is_string()) {
                error = "key must be a string.";
                return false;
            }
            static const char * const keys[] = {"Enter", "Tab", "Escape", "Backspace", "ArrowDown",
                                                "ArrowUp", "ArrowLeft", "ArrowRight", "Space"};
            const std::string want = action_lower(args["key"].get<std::string>());
            for (const char * k : keys)
                if (action_lower(k) == want) out.key = k;
            if (want == "esc") out.key = "Escape";
            if (want == "return") out.key = "Enter";
            if (want == "spacebar" || want == " ") out.key = "Space";
            if (out.key.empty()) {
                error = "key must be one of Enter, Tab, Escape, Backspace, ArrowDown, ArrowUp, ArrowLeft, ArrowRight, Space.";
                return false;
            }
        }
        if (!out.has_text && out.key.empty()) {
            error = "browser_type needs text to type or a key to press.";
            return false;
        }
    }

    if (scroll) {
        if (action_present(args, "direction")) {
            if (!args["direction"].is_string()) {
                error = "direction must be \"down\", \"up\", \"left\" or \"right\".";
                return false;
            }
            out.direction = action_lower(args["direction"].get<std::string>());
            if (out.direction != "down" && out.direction != "up" && out.direction != "left" && out.direction != "right") {
                error = "direction must be \"down\", \"up\", \"left\" or \"right\".";
                return false;
            }
        }
        if (action_present(args, "amount")) {
            double amount = 0;
            if (!action_number(args["amount"], amount)) {
                error = "amount must be a number of pixels.";
                return false;
            }
            out.amount = (int) std::lround(std::max(50.0, std::min(4000.0, std::fabs(amount))));
        }
        const bool dx = action_present(args, "delta_x"), dy = action_present(args, "delta_y");
        if (dx || dy) {
            if ((dx && !action_number(args["delta_x"], out.delta_x)) ||
                (dy && !action_number(args["delta_y"], out.delta_y))) {
                error = "delta_x and delta_y must be numbers of pixels.";
                return false;
            }
            out.delta_x = std::max(-10000.0, std::min(10000.0, out.delta_x));
            out.delta_y = std::max(-10000.0, std::min(10000.0, out.delta_y));
            out.has_delta = true;
        }
    }
    return true;
}

void browser_scroll_deltas(const BrowserAction & action, double & delta_x, double & delta_y) {
    if (action.has_delta) {
        delta_x = action.delta_x;
        delta_y = action.delta_y;
        return;
    }
    delta_x = 0.0;
    delta_y = 0.0;
    if (action.direction == "up") delta_y = -action.amount;
    else if (action.direction == "left") delta_x = -action.amount;
    else if (action.direction == "right") delta_x = action.amount;
    else delta_y = action.amount;
}

#if defined(_WIN32) && !defined(BMOE_WEBVIEW_FETCH_PORTABLE)

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

std::wstring wide(const std::string & s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::string narrow(const wchar_t * w) {
    if (!w || !*w) return {};
    const int wlen = (int) wcslen(w);
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, wlen, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s((size_t) n, '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, w, wlen, s.data(), n, nullptr, nullptr) != n) return {};
    return s;
}

template <class T>
class Com {
public:
    Com() = default;
    Com(const Com &) = delete;
    Com & operator=(const Com &) = delete;
    ~Com() { reset(); }
    void reset() {
        if (p_) {
            T * p = p_;
            p_ = nullptr;
            p->Release();
        }
    }
    void set(T * p) {
        if (p) p->AddRef();
        reset();
        p_ = p;
    }
    void attach(T * p) {
        reset();
        p_ = p;
    }
    T ** put() {
        reset();
        return &p_;
    }
    T * get() const { return p_; }
    T * operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

    template <class U>
    bool as(Com<U> & out) const {
        return p_ && SUCCEEDED(p_->QueryInterface(__uuidof(U), reinterpret_cast<void **>(out.put()))) && out;
    }

private:
    T * p_ = nullptr;
};

template <class I, class... Args>
class Callback final : public I {
public:
    explicit Callback(std::function<HRESULT(Args...)> f) : f_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void ** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(I))) {
            *out = static_cast<I *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override {
        try {
            return f_(args...);
        } catch (...) {
            return E_FAIL;
        }
    }

private:
    ~Callback() = default;
    std::atomic<ULONG> refs_{1};
    std::function<HRESULT(Args...)> f_;
};

template <class I, class... Args, class F>
void make_callback(Com<I> & out, F f, HRESULT (STDMETHODCALLTYPE I::*)(Args...)) {
    out.attach(new Callback<I, Args...>(std::function<HRESULT(Args...)>(std::move(f))));
}

template <class I, class F>
void callback(Com<I> & out, F f) {
    make_callback(out, std::move(f), &I::Invoke);
}

template <class T, class F>
std::string com_string(T * obj, F getter) {
    if (!obj) return {};
    LPWSTR s = nullptr;
    const HRESULT hr = (obj->*getter)(&s);
    std::string out = SUCCEEDED(hr) ? narrow(s) : std::string();
    if (s) CoTaskMemFree(s);
    return out;
}

constexpr UINT kWake = WM_APP + 0x51;
constexpr const wchar_t * kClass = L"VocalMOE.WebViewFetch";

struct Snapshot {
    bool valid = false;
    std::string url, title, html, text, ready;
};

} // namespace

struct WebViewFetcher::Impl {
    explicit Impl(std::string dir) : data_dir(std::move(dir)) {}

    std::string data_dir;
    std::timed_mutex fetch_m;
    std::mutex m;
    std::condition_variable cv;
    std::thread worker;
    HWND wake = nullptr;
    enum class JobKind { None, Fetch, OpenLive, ReadLive, Action };
    bool started = false, pending = false, done = false, quitting = false;
    std::atomic<bool> cancelled{false};
    JobKind request_kind = JobKind::None;
    std::string request_url;
    int request_status = 0;
    bool request_want_png = false;
    BrowserPage result;
    std::string result_png;
    BrowserAction request_action;
    BrowserActionResult result_action;

    // Remote challenge state shared between HTTP worker threads and the STA thread.
    mutable std::mutex remote_m;
    mutable std::condition_variable remote_cv;
    RemoteChallengeState rstate;
    RemoteChallengeFrame rframe;
    std::deque<RemoteChallengeInput> pending_inputs;
    bool remote_close_requested = false;
    uint64_t next_session_id = 1;

    // Everything below belongs to the STA thread.
    HWND hwnd = nullptr;
    int remote_viewport_width = 0, remote_viewport_height = 0;
    int remote_requested_width = 0, remote_requested_height = 0;
    bool remote_window_saved = false, applying_remote_viewport = false;
    WINDOWPLACEMENT remote_saved_placement{};
    RECT remote_saved_window{};
    bool remote_has_previous_input = false;
    RemoteChallengeInput remote_previous_input;
    webview::detail::mswebview2::loader loader;
    Com<ICoreWebView2Environment> env;
    Com<ICoreWebView2Controller> controller;
    Com<ICoreWebView2> view;
    Com<ICoreWebView2DevToolsProtocolEventReceiver> screencast_receiver;
    EventRegistrationToken screencast_token{};
    bool screencast_attached = false;
    std::shared_ptr<bool> alive;
    bool active = false, live_browse = false, blanking = false, completed = false, nav_success = false;
    bool blocked = false, closed_by_user = false, crashed = false, blank_done = false;
    UINT64 nav_id = 0;
    int status = 0;
    std::string nav_url;
    std::map<std::string, bool> dns;
    std::string blocked_url, blocked_reason;

    HostResolution resolution(const std::string & url) {
        if (!browser_url_allowed(url)) return HostResolution::Private;
        std::string host;
        split_url(url, host);
        const auto it = dns.find(host);
        if (it != dns.end()) return it->second ? HostResolution::Public : HostResolution::Private;
        const HostResolution r = resolve_host(host);
        // Do not cache transient DNS failures; the next request resolves the host again.
        if (r != HostResolution::Unresolved) dns.emplace(host, r == HostResolution::Public);
        return r;
    }

    bool allowed(const std::string & url) { return resolution(url) != HostResolution::Private; }

    std::string block_reason(const std::string & url) {
        const size_t colon = url.find(':');
        const std::string scheme = colon == std::string::npos ? std::string() : low(url.substr(0, colon));
        if (scheme != "http" && scheme != "https") return "non-http(s) address";
        if (!browser_url_allowed(url)) return "local, private, or invalid address";
        return "host resolves to a local or private address";
    }

    void block(const std::string & url) {
        if (blocked) return;
        blocked = true;
        blocked_url = url;
        blocked_reason = block_reason(url);
    }

    std::string blocked_error() const {
        std::string url = blocked_url;
        for (char & c : url)
            if ((unsigned char) c < 0x20 || (unsigned char) c == 0x7f) c = ' ';
        if (url.size() > 300) {
            size_t n = 300;
            while (n > 0 && ((unsigned char) url[n] & 0xc0) == 0x80) --n;
            url = url.substr(0, n) + "...";
        }
        return "The page tried to navigate to a blocked address: " + url + " (" + blocked_reason + ").";
    }

    void resize() {
        if (controller && hwnd) {
            RECT r{};
            GetClientRect(hwnd, &r);
            controller->put_Bounds(r);
        }
    }

    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        Impl * self = nullptr;
        if (msg == WM_NCCREATE) {
            auto * cs = reinterpret_cast<CREATESTRUCTW *>(lp);
            self = static_cast<Impl *>(cs->lpCreateParams);
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<Impl *>(GetWindowLongPtrW(w, GWLP_USERDATA));
        }
        if (self) {
            switch (msg) {
            case WM_CLOSE:
                ShowWindow(w, SW_HIDE);
                if (self->active) self->closed_by_user = true;
                return 0;
            case WM_SIZE:
                self->resize();
                if (wp != SIZE_MINIMIZED && !self->applying_remote_viewport &&
                    self->remote_viewport_width > 0) {
                    self->sync_remote_viewport();
                }
                return 0;
            case 0x02E0: // WM_DPICHANGED
                if (self->remote_viewport_width > 0 && self->remote_requested_width > 0) {
                    if (!self->applying_remote_viewport)
                        self->set_remote_viewport(self->remote_requested_width, self->remote_requested_height);
                    return 0;
                }
                break;
            case WM_MOVE:
                if (self->controller) self->controller->NotifyParentWindowPositionChanged();
                break;
            case kWake:
                return 0;
            default:
                break;
            }
        }
        return DefWindowProcW(w, msg, wp, lp);
    }

    void pump(std::chrono::milliseconds wait) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, (DWORD) wait.count(), QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    void cdp_call(const std::string & method, const std::string & params_json,
                  std::function<void(HRESULT, const std::string &)> on_done = nullptr) {
        if (!view || crashed) return;
        const std::shared_ptr<bool> life = alive;
        Com<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler> cb;
        callback(cb, [life, on_done = std::move(on_done)](HRESULT hr, LPCWSTR json_out) -> HRESULT {
            if (life && *life && on_done) {
                on_done(hr, narrow(json_out));
            }
            return S_OK;
        });
        const std::wstring wmethod = wide(method);
        const std::wstring wparams = wide(params_json);
        view->CallDevToolsProtocolMethod(wmethod.c_str(), wparams.c_str(), cb.get());
    }

    UINT window_dpi() const {
        const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
        return dpi ? dpi : 96;
    }

    double browser_zoom() const {
        double zoom = 1.0;
        if (!controller || FAILED(controller->get_ZoomFactor(&zoom)) || !std::isfinite(zoom) || zoom <= 0.0)
            return 1.0;
        return zoom;
    }

    double browser_scale() const {
        return (window_dpi() / 96.0) * browser_zoom();
    }

    void current_viewport(int & width, int & height) const {
        width = 1280;
        height = 720;
        if (hwnd) {
            RECT r{};
            if (GetClientRect(hwnd, &r)) {
                const double scale = browser_scale();
                const int w = remote_pixels_to_css(static_cast<int>(r.right - r.left), scale);
                const int h = remote_pixels_to_css(static_cast<int>(r.bottom - r.top), scale);
                if (w > 0 && h > 0) {
                    width = w;
                    height = h;
                    return;
                }
            }
        }
        if (remote_viewport_width > 0 && remote_viewport_height > 0) {
            width = remote_viewport_width;
            height = remote_viewport_height;
        }
    }

    void sync_remote_viewport() {
        current_viewport(remote_viewport_width, remote_viewport_height);
        std::lock_guard<std::mutex> lk(remote_m);
        if (rstate.active) {
            rstate.viewport_width = remote_viewport_width;
            rstate.viewport_height = remote_viewport_height;
        }
    }

    void store_remote_frame(const std::string & b64_jpeg, int width, int height) {
        if (b64_jpeg.empty()) return;
        std::string decoded = base64_decode(b64_jpeg);
        if (decoded.empty()) return;
        {
            std::lock_guard<std::mutex> lk(remote_m);
            if (!rstate.active) return;
            if (width > 0 && height > 0) {
                rstate.viewport_width = width;
                rstate.viewport_height = height;
            }
            ++rstate.frame_seq;
            rframe.ok = true;
            rframe.active = true;
            rframe.session_id = rstate.session_id;
            rframe.seq = rstate.frame_seq;
            rframe.width = rstate.viewport_width;
            rframe.height = rstate.viewport_height;
            rframe.content_type = "image/jpeg";
            rframe.bytes = std::move(decoded);
        }
        remote_cv.notify_all();
    }

    void request_capture_screenshot() {
        cdp_call("Page.captureScreenshot", R"({"format":"jpeg","quality":70})",
                 [this](HRESULT hr, const std::string & json_out) {
                     if (FAILED(hr) || json_out.empty()) return;
                     const auto j = nlohmann::json::parse(json_out, nullptr, false);
                     if (!j.is_object() || !j.contains("data") || !j["data"].is_string()) return;
                     int vw = 0, vh = 0;
                     current_viewport(vw, vh);
                     store_remote_frame(j["data"].get<std::string>(), vw, vh);
                 });
    }

    void set_remote_viewport(int width, int height) {
        RemoteChallengeInput resize_input;
        resize_input.type = "resize";
        resize_input.width = width;
        resize_input.height = height;
        std::string error;
        if (!validate_remote_input(resize_input, error) || !hwnd || !controller) return;

        // Preserve the requested CSS viewport, including portrait views taller than the
        // desktop monitor. Windows DPI scaling determines the actual window size.
        if (!remote_window_saved) {
            remote_saved_placement = WINDOWPLACEMENT{};
            remote_saved_placement.length = sizeof(WINDOWPLACEMENT);
            remote_window_saved = GetWindowPlacement(hwnd, &remote_saved_placement) != FALSE &&
                                  GetWindowRect(hwnd, &remote_saved_window) != FALSE;
        }

        applying_remote_viewport = true;
        if (IsZoomed(hwnd)) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        }

        bool changed = false;
        // Moving between monitors or changing DPI can take effect during the first resize.
        for (int attempt = 0; attempt < 2; ++attempt) {
            const UINT dpi = window_dpi();
            const double scale = browser_scale();
            const int pw = remote_css_to_pixels(width, scale);
            const int ph = remote_css_to_pixels(height, scale);
            RECT outer{0, 0, pw, ph};
            const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            const DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            const BOOL menu = GetMenu(hwnd) != nullptr;
            if (!AdjustWindowRectExForDpi(&outer, style, menu, ex_style, dpi)) {
                outer = RECT{0, 0, pw, ph};
                AdjustWindowRectEx(&outer, style, menu, ex_style);
            }
            changed = SetWindowPos(hwnd, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top,
                                   SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
            resize();
            if (!changed) break;
            RECT client{};
            if (!GetClientRect(hwnd, &client) ||
                (client.right - client.left == pw && client.bottom - client.top == ph)) break;
        }
        applying_remote_viewport = false;
        if (changed) {
            remote_requested_width = width;
            remote_requested_height = height;
        }
        sync_remote_viewport();
    }

    void start_remote_screencast() {
        int vw = 1280, vh = 720;
        current_viewport(vw, vh);
        nlohmann::json sc_params{
            {"format", "jpeg"},
            {"quality", 70},
            {"maxWidth", vw},
            {"maxHeight", vh},
            {"everyNthFrame", 1},
        };
        cdp_call("Page.startScreencast", sc_params.dump());
        request_capture_screenshot();
    }

    void start_remote_session(const std::string & url, const std::string & title, const std::string & reason) {
        if (view && !crashed) set_remote_viewport(1280, 720);
        int vw = 1280, vh = 720;
        current_viewport(vw, vh);
        {
            std::lock_guard<std::mutex> lk(remote_m);
            rstate = RemoteChallengeState{};
            rstate.active = true;
            rstate.session_id = next_session_id++;
            rstate.url = url;
            rstate.title = title;
            rstate.reason = reason;
            rstate.viewport_width = vw;
            rstate.viewport_height = vh;
            rstate.frame_seq = 0;
            rframe = RemoteChallengeFrame{};
            pending_inputs.clear();
            remote_close_requested = false;
        }
        remote_cv.notify_all();

        if (!view || crashed) return;
        if (!screencast_receiver) {
            view->GetDevToolsProtocolEventReceiver(L"Page.screencastFrame", screencast_receiver.put());
        }
        if (screencast_receiver && !screencast_attached) {
            const std::shared_ptr<bool> life = alive;
            Com<ICoreWebView2DevToolsProtocolEventReceivedEventHandler> handler;
            callback(handler,
                     [this, life](ICoreWebView2 *, ICoreWebView2DevToolsProtocolEventReceivedEventArgs * args) -> HRESULT {
                         if (!life || !*life || !args) return S_OK;
                         const std::string payload = com_string(
                             args, &ICoreWebView2DevToolsProtocolEventReceivedEventArgs::get_ParameterObjectAsJson);
                         const auto j = nlohmann::json::parse(payload, nullptr, false);
                         if (!j.is_object()) return S_OK;
                         if (j.contains("sessionId") && j["sessionId"].is_number_integer()) {
                             const long long sid = j["sessionId"].get<long long>();
                             cdp_call("Page.screencastFrameAck", nlohmann::json{{"sessionId", sid}}.dump());
                         }
                         if (j.contains("data") && j["data"].is_string()) {
                             int fw = 0, fh = 0;
                             current_viewport(fw, fh);
                             if (j.contains("metadata") && j["metadata"].is_object()) {
                                 // Screencast metadata is in DIP; CDP mouse input uses CSS pixels.
                                 const auto & md = j["metadata"];
                                 if (md.contains("deviceWidth") && md["deviceWidth"].is_number() &&
                                     md.contains("deviceHeight") && md["deviceHeight"].is_number()) {
                                     const double zoom = browser_zoom();
                                     const double mw = md["deviceWidth"].get<double>() / zoom;
                                     const double mh = md["deviceHeight"].get<double>() / zoom;
                                     if (std::isfinite(mw) && std::isfinite(mh) && mw > 0.0 && mh > 0.0 &&
                                         mw <= 16384.0 && mh <= 16384.0) {
                                         const int dw = static_cast<int>(std::lround(mw));
                                         const int dh = static_cast<int>(std::lround(mh));
                                         fw = dw;
                                         fh = dh;
                                     }
                                 }
                             }
                             store_remote_frame(j["data"].get<std::string>(), fw, fh);
                         }
                         return S_OK;
                     });
            if (SUCCEEDED(screencast_receiver->add_DevToolsProtocolEventReceived(handler.get(), &screencast_token))) {
                screencast_attached = true;
            }
        }
        start_remote_screencast();
    }

    void update_remote_metadata(const std::string & url, const std::string & title) {
        int vw = 1280, vh = 720;
        current_viewport(vw, vh);
        std::lock_guard<std::mutex> lk(remote_m);
        if (!rstate.active) return;
        if (!url.empty()) rstate.url = url;
        rstate.title = title;
        rstate.viewport_width = vw;
        rstate.viewport_height = vh;
    }

    void process_remote_requests() {
        std::deque<RemoteChallengeInput> batch;
        bool close_now = false;
        {
            std::lock_guard<std::mutex> lk(remote_m);
            if (!pending_inputs.empty()) batch.swap(pending_inputs);
            if (remote_close_requested) {
                close_now = true;
                remote_close_requested = false;
            }
        }
        if (close_now) {
            if (hwnd) ShowWindow(hwnd, SW_HIDE);
            if (active) closed_by_user = true;
            return;
        }
        bool focus_prepared = false;
        for (size_t i = 0; i < batch.size(); ++i) {
            const auto & ev = batch[i];
            std::string method, params, err;
            if (build_cdp_input_command(ev, method, params, err)) {
                if (ev.type == "resize") {
                    const int width = static_cast<int>(ev.width);
                    const int height = static_cast<int>(ev.height);
                    if (view && !crashed &&
                        (width != remote_requested_width || height != remote_requested_height)) {
                        set_remote_viewport(width, height);
                        cdp_call("Page.stopScreencast", "{}");
                        start_remote_screencast();
                    }
                } else {
                    // Clients send a hover immediately before a press; focus before that hover too.
                    const bool precedes_press = ev.type == "mouseMoved" && i + 1 < batch.size() &&
                                                batch[i + 1].type == "mousePressed" &&
                                                validate_remote_input(batch[i + 1], err);
                    if (!focus_prepared &&
                        (ev.type == "mousePressed" || ev.type == "keyDown" || ev.type == "insertText" ||
                         precedes_press)) {
                        prepare_remote_input();
                        focus_prepared = true;
                    }
                    const auto sequence = remote_input_sequence(
                        ev, remote_has_previous_input ? &remote_previous_input : nullptr);
                    for (const auto & input : sequence) {
                        if (!build_cdp_input_command(input, method, params, err)) continue;
                        cdp_call(method, params);
                    }
                }
                remote_previous_input = ev;
                remote_has_previous_input = true;
            }
        }
    }

    void prepare_remote_input() {
        if (!controller || !hwnd || !view || crashed) return;
        BOOL visible = FALSE;
        if (FAILED(controller->get_IsVisible(&visible)) || !visible)
            controller->put_IsVisible(TRUE);

        const HWND focus = GetFocus();
        if (focus && focus != hwnd && IsChild(hwnd, focus)) return;

        const HWND foreground = GetForegroundWindow();
        controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        // Preserve the foreground application if moving focus activated this browser.
        if (foreground && IsWindow(foreground) && foreground != hwnd && !IsChild(hwnd, foreground)) {
            const HWND now = GetForegroundWindow();
            if (now && now != foreground && (now == hwnd || IsChild(hwnd, now)))
                SetForegroundWindow(foreground);
        }
    }

    void stop_remote_session() {
        if (view && !crashed) {
            cdp_call("Page.stopScreencast", "{}");
        }
        remote_viewport_width = 0;
        remote_viewport_height = 0;
        remote_requested_width = 0;
        remote_requested_height = 0;
        remote_has_previous_input = false;
        remote_previous_input = RemoteChallengeInput{};
        if (remote_window_saved && hwnd && !IsIconic(hwnd) &&
            remote_saved_placement.showCmd != SW_SHOWMINIMIZED) {
            const RECT & saved = remote_saved_window;
            SetWindowPos(hwnd, nullptr, 0, 0, saved.right - saved.left, saved.bottom - saved.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            resize();
        }
        remote_window_saved = false;
        if (screencast_receiver && screencast_attached) {
            screencast_receiver->remove_DevToolsProtocolEventReceived(screencast_token);
            screencast_attached = false;
        }
        {
            std::lock_guard<std::mutex> lk(remote_m);
            rstate = RemoteChallengeState{};
            rframe = RemoteChallengeFrame{};
            pending_inputs.clear();
            remote_close_requested = false;
        }
        remote_cv.notify_all();
    }

    void close_browser() {
        stop_remote_session();
        screencast_receiver.reset();
        if (alive) *alive = false;
        alive.reset();
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        view.reset();
        if (controller) controller->Close();
        controller.reset();
        env.reset();
    }

    bool initialize(Clock::time_point deadline, std::string & error) {
        if (view && !crashed) return true;
        close_browser();
        crashed = false;
        std::error_code ec;
        const std::filesystem::path dir = std::filesystem::absolute(std::filesystem::u8path(data_dir), ec) / "webview-fetch";
        if (ec || data_dir.empty()) {
            error = "WebView2 data directory is not available.";
            return false;
        }
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            error = "Could not create the WebView2 data directory.";
            return false;
        }

        alive = std::make_shared<bool>(true);
        const std::shared_ptr<bool> life = alive;
        bool env_done = false, ctl_done = false;
        Com<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> env_cb;
        callback(env_cb, [this, life, &env_done](HRESULT hr, ICoreWebView2Environment * e) -> HRESULT {
            if (!*life) return S_OK;
            if (SUCCEEDED(hr) && e) env.set(e);
            env_done = true;
            return S_OK;
        });
        const std::wstring folder = dir.wstring();
        HRESULT hr = loader.create_environment_with_options(nullptr, folder.c_str(), nullptr, env_cb.get());
        if (FAILED(hr) || hr == S_FALSE) {
            error = "WebView2 is not available.";
            close_browser();
            return false;
        }
        while (!env_done && !cancelled && Clock::now() < deadline) pump(50ms);
        if (!env) {
            error = cancelled ? "Web fetch was cancelled." : "WebView2 could not start.";
            close_browser();
            return false;
        }

        Com<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> ctl_cb;
        callback(ctl_cb, [this, life, &ctl_done](HRESULT result_hr, ICoreWebView2Controller * c) -> HRESULT {
            if (!*life) {
                if (c) c->Close();
                return S_OK;
            }
            if (SUCCEEDED(result_hr) && c) controller.set(c);
            ctl_done = true;
            return S_OK;
        });
        hr = env->CreateCoreWebView2Controller(hwnd, ctl_cb.get());
        if (SUCCEEDED(hr))
            while (!ctl_done && !cancelled && Clock::now() < deadline) pump(50ms);
        if (!controller || FAILED(controller->get_CoreWebView2(view.put())) || !view) {
            error = cancelled ? "Web fetch was cancelled." : "WebView2 could not create a browser.";
            close_browser();
            return false;
        }

        bool ok = true;
        Com<ICoreWebView2Settings> settings;
        if (SUCCEEDED(view->get_Settings(settings.put())) && settings) {
            ok = SUCCEEDED(settings->put_AreDefaultScriptDialogsEnabled(FALSE)) && ok;
            settings->put_IsWebMessageEnabled(FALSE);
            settings->put_AreHostObjectsAllowed(FALSE);
            settings->put_AreDevToolsEnabled(FALSE);
        } else {
            ok = false;
        }
        Com<ICoreWebView2_8> audio;
        if (view.as(audio)) audio->put_IsMuted(TRUE);

        EventRegistrationToken token{};
        Com<ICoreWebView2NavigationStartingEventHandler> starting;
        callback(starting, [this, life](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs * args) -> HRESULT {
            if (!*life || !args) return S_OK;
            const std::string url = com_string(args, &ICoreWebView2NavigationStartingEventArgs::get_Uri);
            UINT64 id = 0;
            args->get_NavigationId(&id);
            if (blanking && url == "about:blank") {
                nav_id = id;
                return S_OK;
            }
            if (!active || blanking) {
                args->put_Cancel(TRUE);
                return S_OK;
            }
            const BrowserNavigation kind = browser_navigation(url);
            if (kind == BrowserNavigation::Ignore) {
                args->put_Cancel(TRUE);
                return S_OK;
            }
            if (kind == BrowserNavigation::Block || !allowed(url)) {
                args->put_Cancel(TRUE);
                block(url);
                return S_OK;
            }
            nav_id = id;
            nav_url = url;
            completed = false;
            nav_success = false;
            status = 0;
            return S_OK;
        });
        ok = SUCCEEDED(view->add_NavigationStarting(starting.get(), &token)) && ok;

        Com<ICoreWebView2NavigationStartingEventHandler> frame;
        callback(frame, [this, life](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs * args) -> HRESULT {
            if (!*life || !args) return S_OK;
            const std::string url = com_string(args, &ICoreWebView2NavigationStartingEventArgs::get_Uri);
            if (url == "about:blank" || url == "about:srcdoc") return S_OK;
            if (!active || blanking || !allowed(url)) args->put_Cancel(TRUE);
            return S_OK;
        });
        ok = SUCCEEDED(view->add_FrameNavigationStarting(frame.get(), &token)) && ok;

        Com<ICoreWebView2NavigationCompletedEventHandler> finished;
        callback(finished, [this, life](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs * args) -> HRESULT {
            if (!*life || !args) return S_OK;
            UINT64 id = 0;
            args->get_NavigationId(&id);
            if (id != nav_id) return S_OK;
            if (blanking) {
                blank_done = true;
            } else if (active) {
                BOOL success = FALSE;
                args->get_IsSuccess(&success);
                completed = true;
                nav_success = success != FALSE;
            }
            return S_OK;
        });
        ok = SUCCEEDED(view->add_NavigationCompleted(finished.get(), &token)) && ok;

        Com<ICoreWebView2NewWindowRequestedEventHandler> popup;
        callback(popup, [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs * args) -> HRESULT {
            if (args) args->put_Handled(TRUE);
            return S_OK;
        });
        ok = SUCCEEDED(view->add_NewWindowRequested(popup.get(), &token)) && ok;

        Com<ICoreWebView2PermissionRequestedEventHandler> permission;
        callback(permission, [](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs * args) -> HRESULT {
            if (args) args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            return S_OK;
        });
        ok = SUCCEEDED(view->add_PermissionRequested(permission.get(), &token)) && ok;

        Com<ICoreWebView2WebResourceRequestedEventHandler> resource;
        callback(resource, [this, life](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs * args) -> HRESULT {
            if (!*life || !args) return S_OK;
            Com<ICoreWebView2WebResourceRequest> req;
            if (FAILED(args->get_Request(req.put())) || !req) return S_OK;
            const std::string url = com_string(req.get(), &ICoreWebView2WebResourceRequest::get_Uri);
            const std::string l = low(url);
            if (l.compare(0, 5, "data:") == 0 || l.compare(0, 5, "blob:") == 0) return S_OK;
            if (active && !blanking && allowed(url)) return S_OK;
            Com<ICoreWebView2WebResourceResponse> response;
            if (env && SUCCEEDED(env->CreateWebResourceResponse(nullptr, 403, L"Forbidden", L"", response.put())))
                args->put_Response(response.get());
            return S_OK;
        });
        ok = SUCCEEDED(view->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)) && ok;
        ok = SUCCEEDED(view->add_WebResourceRequested(resource.get(), &token)) && ok;

        Com<ICoreWebView2_2> v2;
        if (view.as(v2)) {
            Com<ICoreWebView2WebResourceResponseReceivedEventHandler> received;
            callback(received, [this, life](ICoreWebView2 *, ICoreWebView2WebResourceResponseReceivedEventArgs * args) -> HRESULT {
                if (!*life || !args || !active || blanking) return S_OK;
                Com<ICoreWebView2WebResourceRequest> req;
                Com<ICoreWebView2WebResourceResponseView> resp;
                if (FAILED(args->get_Request(req.put())) || !req || FAILED(args->get_Response(resp.put())) || !resp)
                    return S_OK;
                const std::string url = com_string(req.get(), &ICoreWebView2WebResourceRequest::get_Uri);
                if (url == nav_url) {
                    int code = 0;
                    if (SUCCEEDED(resp->get_StatusCode(&code))) status = code;
                }
                return S_OK;
            });
            v2->add_WebResourceResponseReceived(received.get(), &token);
        }

        Com<ICoreWebView2_4> v4;
        if (view.as(v4)) {
            Com<ICoreWebView2DownloadStartingEventHandler> download;
            callback(download, [](ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs * args) -> HRESULT {
                if (args) {
                    args->put_Cancel(TRUE);
                    args->put_Handled(TRUE);
                }
                return S_OK;
            });
            v4->add_DownloadStarting(download.get(), &token);
        }

        Com<ICoreWebView2ProcessFailedEventHandler> failed;
        callback(failed, [this, life](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs * args) -> HRESULT {
            if (!*life || !args) return S_OK;
            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
            if (SUCCEEDED(args->get_ProcessFailedKind(&kind)) &&
                (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                 kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED))
                crashed = true;
            return S_OK;
        });
        view->add_ProcessFailed(failed.get(), &token);

        if (!ok) {
            error = "WebView2 could not apply the browser restrictions.";
            close_browser();
            return false;
        }
        resize();
        controller->put_IsVisible(TRUE);
        return true;
    }

    Snapshot snapshot(Clock::time_point deadline) {
        Snapshot out;
        if (!view || crashed) return out;
        struct State {
            bool done = false;
            Snapshot snap;
        };
        auto state = std::make_shared<State>();
        const std::shared_ptr<bool> life = alive;
        const UINT64 id = nav_id;
        Com<ICoreWebView2ExecuteScriptCompletedHandler> cb;
        callback(cb, [state](HRESULT hr, LPCWSTR json) -> HRESULT {
            state->done = true;
            if (FAILED(hr) || !json) return S_OK;
            try {
                const auto j = nlohmann::json::parse(narrow(json));
                if (!j.is_object()) return S_OK;
                state->snap.url = j.value("url", "");
                state->snap.title = j.value("title", "");
                state->snap.html = j.value("html", "");
                state->snap.text = j.value("text", "");
                state->snap.ready = j.value("ready", "");
                state->snap.valid = !state->snap.html.empty();
            } catch (...) {
                state->snap = Snapshot{};
            }
            return S_OK;
        });
        static const wchar_t * script =
            LR"JS((() => {
              const root = document.documentElement;
              if (!root) return null;
              let html = root.outerHTML;
              if (html.length > 3000000) html = html.slice(0, 3000000);
              let text = "";
              const main = document.querySelectorAll('main, article, [role="main"]');
              for (const element of main) {
                const candidate = element.innerText || "";
                if (candidate.trim().length >= 300) {
                  text = candidate;
                  break;
                }
              }
              if (!text && document.body) text = document.body.innerText || "";
              return {url: location.href, title: document.title || "", html: html,
                      text: text.slice(0, 40000), ready: document.readyState};
            })())JS";
        if (FAILED(view->ExecuteScript(script, cb.get()))) return out;
        const auto end = std::min(deadline, Clock::now() + 3s);
        while (!state->done && !cancelled && !crashed && Clock::now() < end) pump(30ms);
        if (!state->done || !*life || cancelled || crashed) return out;
        if (id != nav_id) return out;
        out = std::move(state->snap);
        if (out.valid) {
            const std::string source = com_string(view.get(), &ICoreWebView2::get_Source);
            if (!browser_url_allowed(out.url) || !browser_url_allowed(source)) out = Snapshot{};
        }
        return out;
    }

    BrowserWall wall(const Snapshot & s, int initial) const {
        const int code = status ? status : initial;
        return browser_wall(code, s.url, s.title, s.html, s.text);
    }

    void show() {
        SetWindowTextW(hwnd, L"Vocal MOE \u2014 Complete check or sign in (close when done)");
        resize();
        controller->put_IsVisible(TRUE);
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd);
        controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }

    void clear_page() {
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        active = false;
        live_browse = false;
        if (!view) return;
        if (crashed) {
            close_browser();
            return;
        }
        view->Stop();
        blanking = true;
        blank_done = false;
        nav_id = 0;
        const HRESULT hr = view->Navigate(L"about:blank");
        const auto end = Clock::now() + 2s;
        if (SUCCEEDED(hr)) {
            while (!blank_done && !crashed && Clock::now() < end) pump(30ms);
        }
        blanking = false;
        // If the old document could not be unloaded, discard this browser rather than reuse it.
        if (!blank_done || crashed) close_browser();
    }

    std::string capture_png_sync(Clock::time_point deadline) {
        if (!view || crashed) return {};
        struct State {
            bool done = false;
            std::string png;
        };
        auto st = std::make_shared<State>();
        cdp_call("Page.captureScreenshot", R"({"format":"png"})", [st](HRESULT hr, const std::string & json_out) {
            st->done = true;
            if (FAILED(hr) || json_out.empty()) return;
            const auto j = nlohmann::json::parse(json_out, nullptr, false);
            if (j.is_object() && j.contains("data") && j["data"].is_string()) {
                st->png = base64_decode(j["data"].get<std::string>());
            }
        });
        while (!st->done && !cancelled && !crashed && Clock::now() < deadline) pump(30ms);
        return st->png;
    }

    BrowserPage run_open_live(const std::string & url) {
        BrowserPage out;
        if (cancelled) {
            out.error = "Browser session was cancelled.";
            return out;
        }
        dns.clear();
        blocked = false;
        blocked_url.clear();
        blocked_reason.clear();
        if (!allowed(url)) {
            block(url);
            out.error = blocked_error();
            out.final_error = true;
            return out;
        }
        const auto deadline = Clock::now() + 20s;
        if (!initialize(deadline, out.error)) return out;

        live_browse = true;
        active = true;
        blanking = false;
        completed = false;
        nav_success = false;
        blocked = false;
        closed_by_user = false;
        nav_id = 0;
        status = 0;
        nav_url = url;

        const std::wstring target = wide(url);
        if (FAILED(view->Navigate(target.c_str()))) {
            out.error = "WebView2 could not open the page.";
            stop_remote_session();
            clear_page();
            return out;
        }
        const auto nav_end = Clock::now() + 12s;
        while (!completed && !blocked && !crashed && !cancelled && !closed_by_user && Clock::now() < nav_end) {
            pump(50ms);
        }
        if (blocked) {
            out.error = blocked_error();
            out.final_error = true;
            stop_remote_session();
            clear_page();
            return out;
        }
        if (crashed || cancelled) {
            out.error = cancelled ? "Browser session was cancelled." : "The WebView2 browser stopped unexpectedly.";
            stop_remote_session();
            clear_page();
            return out;
        }
        Snapshot snap = completed ? snapshot(Clock::now() + 3s) : Snapshot{};
        const std::string cur_url = snap.valid && !snap.url.empty() ? snap.url : nav_url;
        const std::string cur_title = snap.valid ? snap.title : std::string();
        SetWindowTextW(hwnd, L"Vocal MOE — Interactive browser (close when done)");
        resize();
        controller->put_IsVisible(TRUE);
        ShowWindow(hwnd, SW_SHOWNORMAL);
        start_remote_session(cur_url, cur_title, "browse");
        out.ok = true;
        out.url = cur_url;
        out.title = cur_title;
        return out;
    }

    BrowserPage run_read_live(bool want_png, std::string & out_png) {
        BrowserPage out;
        out_png.clear();
        if (!live_browse || !view || crashed) {
            out.error = "No live browser session is open. Call browser_open first.";
            return out;
        }
        Snapshot snap = snapshot(Clock::now() + 4s);
        if (!snap.valid) {
            out.error = "Could not read the current browser page (it may still be loading).";
            return out;
        }
        if (!allowed(snap.url)) {
            block(snap.url);
            out.error = blocked_error();
            out.final_error = true;
            return out;
        }
        update_remote_metadata(snap.url, snap.title);
        current_viewport(out.viewport_width, out.viewport_height);
        if (want_png) {
            out_png = capture_png_sync(Clock::now() + 2s);
        }
        out.ok = true;
        out.url = snap.url;
        out.title = snap.title;
        out.html = std::move(snap.html);
        out.text = std::move(snap.text);
        return out;
    }


    // Runs a script in the live page and returns its JSON result (null on failure).
    nlohmann::json eval_json(const std::string & script, Clock::time_point deadline) {
        if (!view || crashed) return nullptr;
        struct State {
            bool done = false;
            std::string json;
        };
        auto st = std::make_shared<State>();
        Com<ICoreWebView2ExecuteScriptCompletedHandler> cb;
        callback(cb, [st](HRESULT hr, LPCWSTR json) -> HRESULT {
            st->done = true;
            if (SUCCEEDED(hr) && json) st->json = narrow(json);
            return S_OK;
        });
        const std::wstring wide_script = wide(script);
        if (FAILED(view->ExecuteScript(wide_script.c_str(), cb.get()))) return nullptr;
        while (!st->done && !cancelled && !crashed && Clock::now() < deadline) pump(20ms);
        if (!st->done || st->json.empty()) return nullptr;
        return nlohmann::json::parse(st->json, nullptr, false);
    }

    void send_input(const RemoteChallengeInput & in) {
        std::string method, params, err;
        if (!build_cdp_input_command(in, method, params, err)) return;
        cdp_call(method, params);
        pump(25ms);
    }

    void send_click(double x, double y, const std::string & button, bool double_click) {
        prepare_remote_input();
        RemoteChallengeInput press;
        press.type = "mousePressed";
        press.x = x;
        press.y = y;
        press.button = button;
        press.click_count = 1;
        for (const RemoteChallengeInput & ev : remote_input_sequence(press, nullptr)) send_input(ev);
        RemoteChallengeInput release = press;
        release.type = "mouseReleased";
        send_input(release);
        if (double_click) {
            press.click_count = 2;
            release.click_count = 2;
            send_input(press);
            send_input(release);
        }
        remote_previous_input = release;
        remote_has_previous_input = true;
    }

    void send_key(const std::string & key) {
        prepare_remote_input();
        RemoteChallengeInput down;
        down.type = "keyDown";
        down.key = key == "Space" ? " " : key;
        if (key == "Enter") { down.code = "Enter"; down.windows_virtual_key_code = 13; }
        else if (key == "Tab") { down.code = "Tab"; down.windows_virtual_key_code = 9; }
        else if (key == "Escape") { down.code = "Escape"; down.windows_virtual_key_code = 27; }
        else if (key == "Backspace") { down.code = "Backspace"; down.windows_virtual_key_code = 8; }
        else if (key == "ArrowDown") { down.code = "ArrowDown"; down.windows_virtual_key_code = 40; }
        else if (key == "ArrowUp") { down.code = "ArrowUp"; down.windows_virtual_key_code = 38; }
        else if (key == "ArrowLeft") { down.code = "ArrowLeft"; down.windows_virtual_key_code = 37; }
        else if (key == "ArrowRight") { down.code = "ArrowRight"; down.windows_virtual_key_code = 39; }
        else if (key == "Space") { down.code = "Space"; down.windows_virtual_key_code = 32; }
        send_input(down);
        RemoteChallengeInput up = down;
        up.type = "keyUp";
        send_input(up);
    }

    void send_select_all() {
        prepare_remote_input();
        for (const char * type : {"keyDown", "keyUp"}) {
            const nlohmann::json p = {{"type", type}, {"key", "a"}, {"code", "KeyA"}, {"modifiers", 2},
                                      {"windowsVirtualKeyCode", 65}, {"nativeVirtualKeyCode", 65}};
            cdp_call("Input.dispatchKeyEvent", p.dump());
            pump(25ms);
        }
    }

    void send_text(const std::string & text) {
        prepare_remote_input();
        // Input.insertText takes at most 4096 bytes per event; split on UTF-8 boundaries.
        size_t at = 0;
        while (at < text.size()) {
            size_t end = std::min(text.size(), at + 4000);
            while (end < text.size() && end > at && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
            RemoteChallengeInput in;
            in.type = "insertText";
            in.text = text.substr(at, end - at);
            send_input(in);
            at = end;
        }
    }

    // Finds a visible element by selector or visible text, scrolls it into view and returns its center.
    nlohmann::json locate_element(const std::string & selector, const std::string & text) {
        const std::string script =
            "(() => {\n"
            "  const selector = " + nlohmann::json(selector).dump() + ";\n"
            "  const needle = " + nlohmann::json(text).dump() + ";\n"
            R"JS(  const visible = (el) => {
    const r = el.getBoundingClientRect();
    if (r.width < 1 || r.height < 1) return false;
    const s = getComputedStyle(el);
    return s.visibility !== 'hidden' && s.display !== 'none' && Number(s.opacity) !== 0;
  };
  const labelOf = (el) => ((el.innerText || el.value || '') + ' ' + (el.getAttribute('aria-label') || '') + ' ' +
    (el.getAttribute('placeholder') || '') + ' ' + (el.getAttribute('title') || '') + ' ' +
    (el.getAttribute('alt') || '')).replace(/\s+/g, ' ').trim();
  let el = null;
  if (selector) {
    let list;
    try { list = document.querySelectorAll(selector); } catch (e) { return {ok: false, error: 'Invalid CSS selector: ' + selector}; }
    for (const n of list) { if (visible(n)) { el = n; break; } }
    if (!el && list.length) return {ok: false, error: 'The element matching selector ' + selector + ' is not visible.'};
    if (!el) return {ok: false, error: 'No element matches selector ' + selector + '.'};
  } else {
    const want = needle.toLowerCase();
    const nodes = document.querySelectorAll('a, button, input, textarea, select, summary, label, [role="button"], ' +
      '[role="link"], [role="checkbox"], [role="tab"], [role="menuitem"], [role="option"], [onclick], [tabindex]');
    let best = -1;
    for (const n of nodes) {
      if (!visible(n)) continue;
      const low = labelOf(n).toLowerCase();
      if (!low || !low.includes(want)) continue;
      const score = low === want ? 3 : (low.startsWith(want) ? 2 : 1);
      if (score > best) { best = score; el = n; }
      if (score === 3) break;
    }
    if (!el) return {ok: false, error: 'No visible clickable element contains the text "' + needle + '". Try browser_read or a screenshot to find it, or click by x and y.'};
  }
  try { el.scrollIntoView({block: 'center', inline: 'center'}); } catch (e) { el.scrollIntoView(); }
  const r = el.getBoundingClientRect();
  const label = (el.innerText || el.getAttribute('aria-label') || el.getAttribute('placeholder') || el.value ||
                 el.getAttribute('title') || '').replace(/\s+/g, ' ').trim().slice(0, 80);
  return {ok: true, x: r.left + r.width / 2, y: r.top + r.height / 2, tag: (el.tagName || '').toLowerCase(), label: label};
})())JS";
        return eval_json(script, Clock::now() + 4s);
    }

    // Waits for the page to settle; if the action started a navigation, waits for it to finish.
    void settle_after_action(UINT64 before_nav, int min_ms, int nav_ms) {
        const auto min_end = Clock::now() + std::chrono::milliseconds(min_ms);
        while (Clock::now() < min_end && !cancelled && !crashed && !closed_by_user && !blocked) {
            process_remote_requests();
            pump(30ms);
        }
        if (nav_id != before_nav || !completed) {
            const auto end = Clock::now() + std::chrono::milliseconds(nav_ms);
            while (!completed && !blocked && !crashed && !cancelled && !closed_by_user && Clock::now() < end) {
                process_remote_requests();
                pump(40ms);
            }
            const auto extra = Clock::now() + 300ms;
            while (Clock::now() < extra && !cancelled && !crashed && !closed_by_user && !blocked) {
                process_remote_requests();
                pump(30ms);
            }
        }
    }

    static std::string point_text(double x, double y) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "(%.0f, %.0f)", x, y);
        return buf;
    }

    static std::string element_text(const nlohmann::json & found) {
        const std::string tag = found.is_object() ? found.value("tag", "") : std::string();
        const std::string label = found.is_object() ? found.value("label", "") : std::string();
        std::string out = tag.empty() ? "element" : tag;
        if (!label.empty()) out += " \"" + label + "\"";
        return out;
    }

    BrowserActionResult run_action(const BrowserAction & a) {
        BrowserActionResult out;
        if (!live_browse || !view || crashed) {
            out.error = "No live browser session is open. Call browser_open(url) first.";
            return out;
        }
        if (closed_by_user) {
            out.error = "The live browser was closed. Call browser_open(url) first.";
            return out;
        }
        int vw = 1280, vh = 720;
        current_viewport(vw, vh);
        const UINT64 before_nav = nav_id;
        double x = a.x, y = a.y;
        nlohmann::json found;
        const bool wants_element = !a.has_point && (!a.selector.empty() ||
                                                    (a.kind == BrowserActionKind::Click && !a.text.empty()));
        if (wants_element) {
            found = locate_element(a.selector, a.kind == BrowserActionKind::Click ? a.text : std::string());
            if (found.is_discarded() || !found.is_object()) {
                out.error = "Could not look up the target element (the page may still be loading).";
                return out;
            }
            if (!found.value("ok", false)) {
                out.error = found.value("error", "The target element was not found.");
                return out;
            }
            x = found.value("x", 0.0);
            y = found.value("y", 0.0);
            pump(80ms); // let the scroll into view finish
            current_viewport(vw, vh);
        }
        const bool clicks = a.kind == BrowserActionKind::Click ||
                            (a.kind == BrowserActionKind::Type && (a.has_point || !a.selector.empty()));
        if (clicks || (a.kind == BrowserActionKind::Scroll && a.has_point)) {
            if (!std::isfinite(x) || !std::isfinite(y) || x < 0.0 || y < 0.0 || x > vw || y > vh) {
                out.error = "The target point " + point_text(x, y) + " is outside the viewport (" +
                            std::to_string(vw) + " x " + std::to_string(vh) + " CSS px).";
                return out;
            }
        }

        if (a.kind == BrowserActionKind::Click) {
            send_click(x, y, a.button, a.double_click);
            out.summary = std::string(a.double_click ? "Double-clicked " : "Clicked ") +
                          (a.button == "left" ? std::string() : a.button + " button on ") +
                          (wants_element ? element_text(found) : std::string("the page")) + " at " + point_text(x, y) + ".";
            settle_after_action(before_nav, 500, 2500);
        } else if (a.kind == BrowserActionKind::Type) {
            std::string what;
            if (clicks) {
                send_click(x, y, "left", false);
                what = "Focused " + (wants_element ? element_text(found) : std::string("the page")) + " at " +
                       point_text(x, y) + ". ";
                pump(100ms);
            }
            if (a.clear) {
                send_select_all();
                send_key("Backspace");
                what += "Cleared the field. ";
            }
            if (a.has_text && !a.text.empty()) {
                send_text(a.text);
                what += "Typed " + nlohmann::json(a.text).dump() + ". ";
            }
            bool navigates = false;
            if (a.press_enter) {
                send_key("Enter");
                what += "Pressed Enter. ";
                navigates = true;
            }
            if (!a.key.empty() && !(a.press_enter && a.key == "Enter")) {
                send_key(a.key);
                what += "Pressed " + a.key + ". ";
                if (a.key == "Enter") navigates = true;
            }
            out.summary = what.empty() ? "No input was sent." : what.substr(0, what.size() - 1);
            settle_after_action(before_nav, navigates ? 500 : 350, navigates ? 2500 : 0);
        } else {
            double dx = 0, dy = 0;
            browser_scroll_deltas(a, dx, dy);
            const double sx = a.has_point ? a.x : vw / 2.0;
            const double sy = a.has_point ? a.y : vh / 2.0;
            RemoteChallengeInput wheel;
            wheel.type = "mouseWheel";
            wheel.x = sx;
            wheel.y = sy;
            wheel.delta_x = dx;
            wheel.delta_y = dy;
            send_input(wheel);
            char buf[160];
            if (a.has_delta) {
                std::snprintf(buf, sizeof buf, "Scrolled by (%.0f, %.0f) px at %s.", dx, dy, point_text(sx, sy).c_str());
            } else {
                std::snprintf(buf, sizeof buf, "Scrolled %s by %d px at %s.", a.direction.c_str(), a.amount,
                              point_text(sx, sy).c_str());
            }
            out.summary = buf;
            settle_after_action(before_nav, 300, 2000);
        }

        if (blocked) {
            out.error = blocked_error();
            return out;
        }
        if (closed_by_user || !live_browse) {
            out.error = "The live browser was closed.";
            return out;
        }
        Snapshot snap = snapshot(Clock::now() + 4s);
        if (snap.valid && !allowed(snap.url)) {
            block(snap.url);
            out.error = blocked_error();
            return out;
        }
        out.url = snap.valid && !snap.url.empty() ? snap.url : com_string(view.get(), &ICoreWebView2::get_Source);
        out.title = snap.valid ? snap.title : std::string();
        update_remote_metadata(out.url, out.title);
        current_viewport(out.viewport_width, out.viewport_height);
        out.screenshot_png = capture_png_sync(Clock::now() + 2s);
        out.ok = true;
        return out;
    }

    BrowserPage run(const std::string & url, int initial) {
        BrowserPage out;
        if (live_browse) {
            stop_remote_session();
            clear_page();
        }
        if (cancelled) {
            out.error = "Web fetch was cancelled.";
            out.final_error = true;
            return out;
        }
        dns.clear();
        blocked = false;
        blocked_url.clear();
        blocked_reason.clear();
        if (!allowed(url)) {
            block(url);
            out.error = blocked_error();
            out.final_error = true;
            return out;
        }
        const auto deadline = Clock::now() + 20s;
        if (!initialize(deadline, out.error)) return out;

        active = true;
        blanking = false;
        completed = false;
        nav_success = false;
        blocked = false;
        closed_by_user = false;
        nav_id = 0;
        status = 0;
        nav_url = url;

        const std::wstring target = wide(url);
        if (FAILED(view->Navigate(target.c_str()))) {
            out.error = "WebView2 could not open the page.";
            clear_page();
            return out;
        }
        while (!completed && !blocked && !crashed && !cancelled && Clock::now() < deadline) pump(50ms);

        Snapshot snap;
        bool interactive = false;
        bool user_closed = false;
        bool interaction_timeout = false;

        if (!blocked && !crashed && !cancelled && completed) {
            // Give automatic JavaScript checks and client-side rendering a short time to finish.
            const auto settle_end = Clock::now() + 4s;
            auto next = Clock::now();
            while (!blocked && !crashed && !cancelled) {
                if (Clock::now() >= next && completed) {
                    Snapshot s = snapshot(settle_end + 1s);
                    if (s.valid) snap = std::move(s);
                    if (snap.valid && snap.ready == "complete" && wall(snap, initial) == BrowserWall::None) {
                        const bool spa = chars(snap.text) < 150 && has(low(snap.html), "<script");
                        if (!spa) break;
                    }
                    next = Clock::now() + 400ms;
                }
                if (Clock::now() >= settle_end) break;
                pump(50ms);
            }

            const BrowserWall detected_wall =
                (!blocked && !crashed && !cancelled && snap.valid) ? wall(snap, initial) : BrowserWall::None;
            if (detected_wall != BrowserWall::None) {
                interactive = true;
                show();
                start_remote_session(snap.url, snap.title, detected_wall == BrowserWall::Login ? "login" : "challenge");
                const auto end = Clock::now() + 120s;
                next = Clock::now() + 1s;
                while (!blocked && !crashed && !cancelled) {
                    process_remote_requests();
                    if (closed_by_user) {
                        user_closed = true;
                        break;
                    }
                    if (Clock::now() >= end) {
                        interaction_timeout = true;
                        break;
                    }
                    if (Clock::now() >= next) {
                        next = Clock::now() + 1s;
                        bool need_first_frame = false;
                        {
                            std::lock_guard<std::mutex> lk(remote_m);
                            need_first_frame = rstate.active && rstate.frame_seq == 0;
                        }
                        if (need_first_frame) request_capture_screenshot();
                        if (completed) {
                            Snapshot s = snapshot(end);
                            if (s.valid) {
                                snap = std::move(s);
                                update_remote_metadata(snap.url, snap.title);
                                if (snap.ready == "complete" && wall(snap, initial) == BrowserWall::None &&
                                    !trim_empty(snap.text)) {
                                    const auto render_end = Clock::now() + 1s;
                                    while (Clock::now() < render_end && !blocked && !crashed && !cancelled &&
                                           !closed_by_user) {
                                        process_remote_requests();
                                        pump(50ms);
                                    }
                                    if (closed_by_user) {
                                        user_closed = true;
                                        break;
                                    }
                                    if (blocked || crashed || cancelled) break;
                                    if (completed) {
                                        Snapshot final_snap = snapshot(Clock::now() + 3s);
                                        if (final_snap.valid) {
                                            snap = std::move(final_snap);
                                            if (snap.ready == "complete" && wall(snap, initial) == BrowserWall::None &&
                                                !trim_empty(snap.text))
                                                break;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    pump(50ms);
                }
                stop_remote_session();
            }

            if (!blocked && !crashed && !cancelled && !interaction_timeout) {
                if (completed) {
                    Snapshot s = snapshot(Clock::now() + 3s);
                    if (s.valid) snap = std::move(s);
                }
            }
        }

        if (cancelled) {
            out.error = "Web fetch was cancelled.";
            out.final_error = true;
        } else if (blocked) {
            out.error = blocked_error();
            out.final_error = true;
        } else if (crashed) {
            out.error = "The WebView2 browser stopped unexpectedly.";
        } else if (interaction_timeout) {
            out.error = "Timed out waiting for the website check or sign-in to be completed.";
            out.final_error = true;
        } else if (user_closed && (!snap.valid || !completed || wall(snap, initial) != BrowserWall::None)) {
            out.error = "The browser window was closed before the website check or sign-in was completed.";
            out.final_error = true;
        } else if (!completed) {
            out.error = "WebView2 timed out while loading the page.";
            if (interactive) out.final_error = true;
        } else if (!snap.valid) {
            out.error = "WebView2 could not read the page.";
        } else if (wall(snap, initial) != BrowserWall::None) {
            out.error = "The website still requires a check or sign-in.";
            out.final_error = interactive;
        } else if (!nav_success && status == 0) {
            out.error = "WebView2 could not load the page.";
        } else if (status >= 400) {
            out.error = "HTTP " + std::to_string(status) + " from " + snap.url;
        } else if (!allowed(snap.url)) {
            block(snap.url);
            out.error = blocked_error();
            out.final_error = true;
        } else {
            out.ok = true;
            out.url = snap.url;
            out.title = snap.title;
            out.html = std::move(snap.html);
            out.text = std::move(snap.text);
        }
        clear_page();
        return out;
    }

    static bool trim_empty(const std::string & s) { return s.find_first_not_of(" \t\r\n") == std::string::npos; }

    void thread_main() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        HINSTANCE instance = GetModuleHandleW(nullptr);
        if (SUCCEEDED(co)) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof wc;
            wc.lpfnWndProc = &Impl::proc;
            wc.hInstance = instance;
            wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
            wc.lpszClassName = kClass;
            RegisterClassExW(&wc);
            hwnd = CreateWindowExW(0, kClass, L"Vocal MOE", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280,
                                   720, nullptr, nullptr, instance, this);
            if (hwnd) {
                int dpi = 96;
                if (HDC dc = GetDC(hwnd)) {
                    const int d = GetDeviceCaps(dc, LOGPIXELSX);
                    if (d > 0) dpi = d;
                    ReleaseDC(hwnd, dc);
                }
                RECT r{0, 0, MulDiv(1280, dpi, 96), MulDiv(720, dpi, 96)};
                AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
                SetWindowPos(hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                ShowWindow(hwnd, SW_HIDE);
            }
        }
        {
            std::lock_guard<std::mutex> lk(m);
            wake = hwnd;
            started = true;
        }
        cv.notify_all();

        if (hwnd) {
            auto next_live_meta = Clock::now();
            for (;;) {
                JobKind kind = JobKind::None;
                std::string url;
                int initial = 0;
                bool want_png = false;
                {
                    std::lock_guard<std::mutex> lk(m);
                    if (quitting) break;
                    if (pending) {
                        pending = false;
                        kind = request_kind;
                        url = request_url;
                        initial = request_status;
                        want_png = request_want_png;
                    }
                }
                if (kind != JobKind::None) {
                    BrowserPage p;
                    std::string png;
                    BrowserActionResult action_result;
                    try {
                        if (kind == JobKind::Fetch) {
                            p = run(url, initial);
                        } else if (kind == JobKind::OpenLive) {
                            p = run_open_live(url);
                            next_live_meta = Clock::now() + 1s;
                        } else if (kind == JobKind::ReadLive) {
                            p = run_read_live(want_png, png);
                        } else if (kind == JobKind::Action) {
                            action_result = run_action(request_action);
                        }
                    } catch (const std::exception & e) {
                        p = BrowserPage{};
                        p.error = std::string("WebView2: ") + e.what();
                        action_result = BrowserActionResult{};
                        action_result.error = p.error;
                        close_browser();
                        active = false;
                        live_browse = false;
                        blanking = false;
                    } catch (...) {
                        p = BrowserPage{};
                        p.error = "WebView2 failed.";
                        action_result = BrowserActionResult{};
                        action_result.error = p.error;
                        close_browser();
                        active = false;
                        live_browse = false;
                        blanking = false;
                    }
                    {
                        std::lock_guard<std::mutex> lk(m);
                        result = std::move(p);
                        result_png = std::move(png);
                        result_action = std::move(action_result);
                        done = true;
                    }
                    cv.notify_all();
                    continue;
                }
                if (live_browse) {
                    process_remote_requests();
                    if (closed_by_user || crashed || cancelled || blocked) {
                        stop_remote_session();
                        clear_page();
                    } else if (Clock::now() >= next_live_meta) {
                        next_live_meta = Clock::now() + 1500ms;
                        bool need_frame = false;
                        {
                            std::lock_guard<std::mutex> lk(remote_m);
                            need_frame = rstate.active && rstate.frame_seq == 0;
                        }
                        if (need_frame) request_capture_screenshot();
                        if (view && !crashed) {
                            const std::string cur = com_string(view.get(), &ICoreWebView2::get_Source);
                            if (!cur.empty() && browser_url_allowed(cur)) {
                                std::lock_guard<std::mutex> lk(remote_m);
                                if (rstate.active) rstate.url = cur;
                            }
                        }
                    }
                    pump(50ms);
                } else {
                    pump(1000ms);
                }
            }
        }

        close_browser();
        {
            std::lock_guard<std::mutex> lk(m);
            wake = nullptr;
        }
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        if (SUCCEEDED(co)) {
            UnregisterClassW(kClass, instance);
            CoUninitialize();
        }
    }

    void notify() {
        // Called with m held, so the window cannot be destroyed concurrently.
        if (wake) PostMessageW(wake, kWake, 0, 0);
    }
};

WebViewFetcher::WebViewFetcher(std::string data_dir) : impl_(std::make_unique<Impl>(std::move(data_dir))) {}

WebViewFetcher::~WebViewFetcher() { shutdown(); }

BrowserPage WebViewFetcher::fetch(const std::string & url, int initial_status) {
    Impl & d = *impl_;
    BrowserPage fail;
    std::unique_lock<std::timed_mutex> serial(d.fetch_m, std::defer_lock);
    const auto queue_end = Clock::now() + 30s;
    while (!serial.try_lock_for(100ms)) {
        if (d.cancelled || Clock::now() >= queue_end) {
            fail.error = d.cancelled ? "Web fetch was cancelled." : "The WebView2 browser is busy with another page.";
            fail.final_error = true;
            return fail;
        }
    }
    if (d.cancelled) {
        fail.error = "Web fetch was cancelled.";
        fail.final_error = true;
        return fail;
    }
    if (!d.worker.joinable()) {
        {
            std::lock_guard<std::mutex> lk(d.m);
            d.started = false;
            d.quitting = false;
        }
        d.worker = std::thread([&d] { d.thread_main(); });
        std::unique_lock<std::mutex> lk(d.m);
        d.cv.wait(lk, [&] { return d.started; });
    }
    std::unique_lock<std::mutex> lk(d.m);
    if (!d.wake) {
        lk.unlock();
        d.worker.join();
        fail.error = "WebView2 is not available.";
        return fail;
    }
    d.request_kind = Impl::JobKind::Fetch;
    d.request_url = url;
    d.request_status = initial_status;
    d.request_want_png = false;
    d.done = false;
    d.pending = true;
    d.notify();
    d.cv.wait(lk, [&] { return d.done; });
    return std::move(d.result);
}

BrowserPage WebViewFetcher::open_live(const std::string & url) {
    Impl & d = *impl_;
    BrowserPage fail;
    std::unique_lock<std::timed_mutex> serial(d.fetch_m, std::defer_lock);
    const auto queue_end = Clock::now() + 15s;
    while (!serial.try_lock_for(100ms)) {
        if (d.cancelled || Clock::now() >= queue_end) {
            fail.error = d.cancelled ? "Browser session was cancelled." : "The WebView2 browser is busy with another page.";
            return fail;
        }
    }
    if (!d.worker.joinable()) {
        {
            std::lock_guard<std::mutex> lk(d.m);
            d.started = false;
            d.quitting = false;
        }
        d.worker = std::thread([&d] { d.thread_main(); });
        std::unique_lock<std::mutex> lk(d.m);
        d.cv.wait(lk, [&] { return d.started; });
    }
    std::unique_lock<std::mutex> lk(d.m);
    if (!d.wake) {
        lk.unlock();
        d.worker.join();
        fail.error = "WebView2 is not available.";
        return fail;
    }
    d.request_kind = Impl::JobKind::OpenLive;
    d.request_url = url;
    d.request_status = 0;
    d.request_want_png = false;
    d.done = false;
    d.pending = true;
    d.notify();
    d.cv.wait(lk, [&] { return d.done; });
    return std::move(d.result);
}

BrowserPage WebViewFetcher::read_live(std::string * out_screenshot_png) {
    Impl & d = *impl_;
    BrowserPage fail;
    std::unique_lock<std::timed_mutex> serial(d.fetch_m, std::defer_lock);
    if (!serial.try_lock_for(5s)) {
        fail.error = "The WebView2 browser is busy right now.";
        return fail;
    }
    std::unique_lock<std::mutex> lk(d.m);
    if (!d.wake) {
        fail.error = "No live browser session is open. Call browser_open first.";
        return fail;
    }
    d.request_kind = Impl::JobKind::ReadLive;
    d.request_url.clear();
    d.request_status = 0;
    d.request_want_png = out_screenshot_png != nullptr;
    d.done = false;
    d.pending = true;
    d.notify();
    d.cv.wait(lk, [&] { return d.done; });
    if (out_screenshot_png) *out_screenshot_png = std::move(d.result_png);
    return std::move(d.result);
}

BrowserActionResult WebViewFetcher::act_live(const BrowserAction & action) {
    Impl & d = *impl_;
    BrowserActionResult fail;
    std::unique_lock<std::timed_mutex> serial(d.fetch_m, std::defer_lock);
    if (!serial.try_lock_for(5s)) {
        fail.error = "The WebView2 browser is busy right now.";
        return fail;
    }
    std::unique_lock<std::mutex> lk(d.m);
    if (!d.wake) {
        fail.error = "No live browser session is open. Call browser_open(url) first.";
        return fail;
    }
    d.request_kind = Impl::JobKind::Action;
    d.request_url.clear();
    d.request_status = 0;
    d.request_want_png = false;
    d.request_action = action;
    d.done = false;
    d.pending = true;
    d.notify();
    d.cv.wait(lk, [&] { return d.done; });
    return std::move(d.result_action);
}

void WebViewFetcher::resume() { impl_->cancelled = false; }

void WebViewFetcher::cancel() {
    impl_->cancelled = true;
    std::lock_guard<std::mutex> lk(impl_->m);
    impl_->notify();
}

void WebViewFetcher::shutdown() {
    Impl & d = *impl_;
    cancel();
    std::lock_guard<std::timed_mutex> serial(d.fetch_m);
    if (d.worker.joinable()) {
        {
            std::lock_guard<std::mutex> lk(d.m);
            d.quitting = true;
            d.notify();
        }
        d.worker.join();
    }
}

RemoteChallengeState WebViewFetcher::remote_state() const {
    const Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.remote_m);
    return d.rstate;
}

RemoteChallengeFrame WebViewFetcher::remote_frame(uint64_t after_seq, int wait_ms) const {
    const Impl & d = *impl_;
    const int clamped_wait = std::clamp(wait_ms, 0, 3000);
    std::unique_lock<std::mutex> lk(d.remote_m);
    if (!d.rstate.active) {
        RemoteChallengeFrame out;
        out.active = false;
        return out;
    }
    if (after_seq > 0 && d.rstate.frame_seq <= after_seq && clamped_wait > 0) {
        d.remote_cv.wait_for(lk, std::chrono::milliseconds(clamped_wait),
                             [&] { return !d.rstate.active || d.rstate.frame_seq > after_seq; });
    }
    if (!d.rstate.active) {
        RemoteChallengeFrame out;
        out.active = false;
        return out;
    }
    if (!d.rframe.ok || (after_seq > 0 && d.rframe.seq <= after_seq)) {
        RemoteChallengeFrame out;
        out.active = true;
        out.session_id = d.rstate.session_id;
        out.seq = d.rstate.frame_seq;
        out.width = d.rstate.viewport_width;
        out.height = d.rstate.viewport_height;
        return out;
    }
    return d.rframe;
}

bool WebViewFetcher::remote_input(const RemoteChallengeInput & input, std::string & error) {
    std::string method, params;
    if (!build_cdp_input_command(input, method, params, error)) return false;
    Impl & d = *impl_;
    {
        std::lock_guard<std::mutex> lk(d.remote_m);
        if (!d.rstate.active) {
            error = "No WebView2 challenge is currently active.";
            return false;
        }
        if (d.pending_inputs.size() >= 64) {
            d.pending_inputs.pop_front();
        }
        d.pending_inputs.push_back(input);
    }
    {
        std::lock_guard<std::mutex> lk(d.m);
        d.notify();
    }
    return true;
}

bool WebViewFetcher::remote_close(std::string & error) {
    (void) error;
    Impl & d = *impl_;
    bool was_active = false;
    {
        std::lock_guard<std::mutex> lk(d.remote_m);
        was_active = d.rstate.active;
        if (was_active) {
            d.remote_close_requested = true;
        }
    }
    if (was_active) {
        std::lock_guard<std::mutex> lk(d.m);
        d.notify();
    }
    return was_active;
}

#else

struct WebViewFetcher::Impl {
    explicit Impl(std::string) {}
};

WebViewFetcher::WebViewFetcher(std::string data_dir) : impl_(std::make_unique<Impl>(std::move(data_dir))) {}
WebViewFetcher::~WebViewFetcher() = default;

BrowserPage WebViewFetcher::fetch(const std::string &, int) {
    BrowserPage p;
    p.error = "WebView2 is not available on this platform.";
    return p;
}
BrowserPage WebViewFetcher::open_live(const std::string &) {
    BrowserPage p;
    p.error = "WebView2 is not available on this platform.";
    return p;
}
BrowserPage WebViewFetcher::read_live(std::string *) {
    BrowserPage p;
    p.error = "WebView2 is not available on this platform.";
    return p;
}
BrowserActionResult WebViewFetcher::act_live(const BrowserAction &) {
    BrowserActionResult r;
    r.error = "WebView2 is not available on this platform.";
    return r;
}
void WebViewFetcher::resume() {}
void WebViewFetcher::cancel() {}
void WebViewFetcher::shutdown() {}

RemoteChallengeState WebViewFetcher::remote_state() const { return RemoteChallengeState{}; }
RemoteChallengeFrame WebViewFetcher::remote_frame(uint64_t, int) const { return RemoteChallengeFrame{}; }
bool WebViewFetcher::remote_input(const RemoteChallengeInput & input, std::string & error) {
    std::string method, params;
    if (!build_cdp_input_command(input, method, params, error)) return false;
    error = "No WebView2 challenge is currently active.";
    return false;
}
bool WebViewFetcher::remote_close(std::string &) { return false; }

#endif

} // namespace bmoe::desktop::tools
