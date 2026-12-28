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
#include <condition_variable>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32) && !defined(BMOE_WEBVIEW_FETCH_PORTABLE)
#include <nlohmann/json.hpp>
#endif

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
    bool started = false, pending = false, done = false, quitting = false;
    std::atomic<bool> cancelled{false};
    std::string request_url;
    int request_status = 0;
    BrowserPage result;

    // Everything below belongs to the STA thread.
    HWND hwnd = nullptr;
    webview::detail::mswebview2::loader loader;
    Com<ICoreWebView2Environment> env;
    Com<ICoreWebView2Controller> controller;
    Com<ICoreWebView2> view;
    std::shared_ptr<bool> alive;
    bool active = false, blanking = false, completed = false, nav_success = false;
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
                return 0;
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

    void close_browser() {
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

    BrowserPage run(const std::string & url, int initial) {
        BrowserPage out;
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

            if (!blocked && !crashed && !cancelled && snap.valid && wall(snap, initial) != BrowserWall::None) {
                interactive = true;
                show();
                const auto end = Clock::now() + 120s;
                next = Clock::now() + 1s;
                while (!blocked && !crashed && !cancelled) {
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
                        if (completed) {
                            Snapshot s = snapshot(end);
                            if (s.valid) {
                                snap = std::move(s);
                                if (snap.ready == "complete" && wall(snap, initial) == BrowserWall::None &&
                                    !trim_empty(snap.text)) {
                                    const auto render_end = Clock::now() + 1s;
                                    while (Clock::now() < render_end && !blocked && !crashed && !cancelled &&
                                           !closed_by_user)
                                        pump(50ms);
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
            hwnd = CreateWindowExW(0, kClass, L"Vocal MOE", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1024,
                                   768, nullptr, nullptr, instance, this);
            if (hwnd) ShowWindow(hwnd, SW_HIDE);
        }
        {
            std::lock_guard<std::mutex> lk(m);
            wake = hwnd;
            started = true;
        }
        cv.notify_all();

        if (hwnd) {
            for (;;) {
                std::string url;
                int initial = 0;
                bool job = false;
                {
                    std::lock_guard<std::mutex> lk(m);
                    if (quitting) break;
                    if (pending) {
                        pending = false;
                        job = true;
                        url = request_url;
                        initial = request_status;
                    }
                }
                if (job) {
                    BrowserPage p;
                    try {
                        p = run(url, initial);
                    } catch (const std::exception & e) {
                        p = BrowserPage{};
                        p.error = std::string("WebView2: ") + e.what();
                        close_browser();
                        active = false;
                        blanking = false;
                    } catch (...) {
                        p = BrowserPage{};
                        p.error = "WebView2 failed.";
                        close_browser();
                        active = false;
                        blanking = false;
                    }
                    {
                        std::lock_guard<std::mutex> lk(m);
                        result = std::move(p);
                        done = true;
                    }
                    cv.notify_all();
                    continue;
                }
                pump(1000ms);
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
    d.request_url = url;
    d.request_status = initial_status;
    d.done = false;
    d.pending = true;
    d.notify();
    d.cv.wait(lk, [&] { return d.done; });
    return std::move(d.result);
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
void WebViewFetcher::resume() {}
void WebViewFetcher::cancel() {}
void WebViewFetcher::shutdown() {}

#endif

} // namespace bmoe::desktop::tools
