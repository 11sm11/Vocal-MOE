#include "tools_server.h"
#include "mcp_config.h"
#include "webview_fetch.h"
#include "html_text.h"

#include "bmoe/version.h"

#include <cpp-httplib/httplib.h>

// See server/curl_fetch.cpp: the subprocess header's chdir support is off.
#define SUBPROCESS_HAVE_CWD 0
#include "sheredom/subprocess.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
extern "C" {
#include "../third_party/quickjs/quickjs.h"
}
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace bmoe::desktop::tools {

namespace {

using nlohmann::ordered_json;

constexpr const char * kServerName = "phone"; // the name the Android app gives its tool server
constexpr size_t kMaxBody = 1'000'000;
constexpr size_t kPageLimit = 3'000'000;
constexpr int kMaxRedirects = 5;
constexpr const char * kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/137.0.0.0 Safari/537.36";
constexpr const char * kCatalogUrl =
    "https://raw.githubusercontent.com/actudoran8-source/DarkProof-Intelligence/refs/heads/darkproof/main/darkproof/tools/index.json";
constexpr auto kApprovalTimeout = std::chrono::milliseconds(240'000);

// ---------------------------------------------------------------- files

std::string read_file(const fs::path & p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_file(const fs::path & p, const std::string & s) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    const fs::path tmp = p.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << s;
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(p, ec);
        fs::rename(tmp, p, ec);
    }
    return !ec;
}

std::string lower(std::string s) {
    for (char & c : s) c = (char) std::tolower((unsigned char) c);
    return s;
}

std::string trim(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char) s[a])) ++a;
    while (b > a && std::isspace((unsigned char) s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool starts_with(const std::string & s, const std::string & p) { return s.compare(0, p.size(), p) == 0; }

// ---------------------------------------------------------------- URLs

struct Url {
    std::string scheme, host, port, path;
    bool ok = false;
};

Url parse_url(const std::string & s) {
    Url u;
    const size_t sep = s.find("://");
    if (sep == std::string::npos) return u;
    u.scheme = lower(s.substr(0, sep));
    size_t i = sep + 3;
    size_t end = s.find_first_of("/?#", i);
    if (end == std::string::npos) end = s.size();
    std::string auth = s.substr(i, end - i);
    const size_t at = auth.rfind('@');
    if (at != std::string::npos) auth = auth.substr(at + 1);
    if (!auth.empty() && auth[0] == '[') {
        const size_t close = auth.find(']');
        if (close == std::string::npos) return u;
        u.host = auth.substr(1, close - 1);
        if (close + 1 < auth.size() && auth[close + 1] == ':') u.port = auth.substr(close + 2);
    } else {
        const size_t colon = auth.rfind(':');
        if (colon != std::string::npos) {
            u.host = auth.substr(0, colon);
            u.port = auth.substr(colon + 1);
        } else {
            u.host = auth;
        }
    }
    u.path = end < s.size() ? s.substr(end) : "/";
    u.host = lower(u.host);
    u.ok = !u.host.empty();
    return u;
}

std::string url_encode(const std::string & s) {
    static const char * hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char) c;
        else {
            o += '%';
            o += hex[c >> 4];
            o += hex[c & 15];
        }
    }
    return o;
}

std::string url_decode(const std::string & s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char) s[i + 1]) && std::isxdigit((unsigned char) s[i + 2])) {
            o += (char) std::stoi(s.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else if (s[i] == '+') {
            o += ' ';
        } else {
            o += s[i];
        }
    }
    return o;
}

// Resolves a Location against the URL it came from.
std::string resolve_url(const Url & base, const std::string & loc) {
    if (loc.find("://") != std::string::npos) return loc;
    const std::string origin = base.scheme + "://" + (base.host.find(':') != std::string::npos ? "[" + base.host + "]" : base.host) +
                               (base.port.empty() ? "" : ":" + base.port);
    if (starts_with(loc, "//")) return base.scheme + ":" + loc;
    if (starts_with(loc, "/")) return origin + loc;
    if (starts_with(loc, "?")) return origin + base.path.substr(0, base.path.find('?')) + loc;
    std::string dir = base.path.substr(0, base.path.find('?'));
    const size_t slash = dir.rfind('/');
    dir = slash == std::string::npos ? "/" : dir.substr(0, slash + 1);
    return origin + dir + loc;
}

// Not this device or its local network (Web.isPublicHost).
bool is_public_host(const std::string & host) {
    if (host.empty() || host == "localhost") return false;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo * res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0) return true; // the connect will say it
    bool ok = true;
    for (addrinfo * a = res; a && ok; a = a->ai_next) {
        if (a->ai_family == AF_INET) {
            const auto * s = (const sockaddr_in *) a->ai_addr;
            const unsigned char * b = (const unsigned char *) &s->sin_addr;
            if (b[0] == 127 || b[0] == 0 || b[0] == 10) ok = false;
            else if (b[0] == 169 && b[1] == 254) ok = false;
            else if (b[0] == 172 && (b[1] & 0xf0) == 16) ok = false;
            else if (b[0] == 192 && b[1] == 168) ok = false;
            else if (b[0] >= 224) ok = false;
            else if (b[0] == 100 && (b[1] & 0xc0) == 64) ok = false;
        } else if (a->ai_family == AF_INET6) {
            const auto * s = (const sockaddr_in6 *) a->ai_addr;
            const unsigned char * b = s->sin6_addr.s6_addr;
            bool zero = true;
            for (int i = 0; i < 15; ++i) zero = zero && b[i] == 0;
            if (zero && (b[15] == 1 || b[15] == 0)) ok = false;             // ::1, ::
            else if ((b[0] & 0xfe) == 0xfc) ok = false;                      // fc00::/7
            else if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) ok = false;      // fe80::/10
            else if (b[0] == 0xff) ok = false;                               // multicast
            else if (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0 && b[4] == 0 && b[5] == 0 && b[6] == 0 && b[7] == 0 &&
                     b[8] == 0 && b[9] == 0 && b[10] == 0xff && b[11] == 0xff) { // IPv4-mapped
                if (b[12] == 127 || b[12] == 10 || b[12] == 0 || (b[12] == 192 && b[13] == 168) ||
                    (b[12] == 172 && (b[13] & 0xf0) == 16) || (b[12] == 169 && b[13] == 254))
                    ok = false;
            }
        }
    }
    freeaddrinfo(res);
    return ok;
}

// ---------------------------------------------------------------- HTTP through curl

struct Request {
    std::string url;
    std::string method = "GET";
    std::string body;
    bool has_body = false;
    std::string content_type = "application/json";
    std::vector<std::pair<std::string, std::string>> headers;
    size_t limit = kPageLimit;
    std::string allow_host;                                  // a private host the person named (their SearXNG)
    std::function<bool(const std::string &)> host_allowed;   // a custom tool's approved hosts
    bool browser = false;                                    // an HTML page or search: send browser navigation headers
};

struct Page {
    int code = 0;
    std::string type;
    std::string body;
    std::string url;
};

struct HttpError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string temp_dir() {
    std::error_code ec;
    fs::path d = fs::temp_directory_path(ec) / "vocalmoe-tools";
    fs::create_directories(d, ec);
    return d.string();
}

std::atomic<unsigned> g_seq{0};

// One hop: no redirects followed by curl.
Page curl_once(const std::string & url, const Request & r, std::string & location) {
    const std::string dir = temp_dir();
    const std::string n = std::to_string(g_seq++) + "-" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    const fs::path hdr = fs::u8path(dir) / (n + ".hdr");
    const fs::path out = fs::u8path(dir) / (n + ".body");
    const fs::path req = fs::u8path(dir) / (n + ".req");
    const fs::path in = fs::u8path(dir) / (n + ".in");
    struct Cleanup {
        std::vector<fs::path> f;
        ~Cleanup() {
            std::error_code e;
            for (auto & p : f) fs::remove(p, e);
        }
    } cleanup{{hdr, out, req, in}};

    {
        std::ofstream h(req, std::ios::binary);
        for (const auto & [k, v] : r.headers) h << k << ": " << v << "\n";
        if (r.has_body) h << "Content-Type: " << r.content_type << "\n";
        if (r.browser) {
            auto has = [&](const char * name) {
                for (const auto & [k, v] : r.headers) if (lower(k) == name) return true;
                return false;
            };
            const bool from_form = has("referer");
            if (!has("accept-language")) h << "Accept-Language: en-US,en;q=0.9\n";
            if (!has("upgrade-insecure-requests")) h << "Upgrade-Insecure-Requests: 1\n";
            if (!has("sec-fetch-dest")) h << "Sec-Fetch-Dest: document\n";
            if (!has("sec-fetch-mode")) h << "Sec-Fetch-Mode: navigate\n";
            if (!has("sec-fetch-site")) h << "Sec-Fetch-Site: " << (from_form ? "same-origin" : "none") << "\n";
            if (!has("sec-fetch-user")) h << "Sec-Fetch-User: ?1\n";
        }
    }
    if (r.has_body) {
        std::ofstream b(in, std::ios::binary);
        b << r.body;
    }
    const std::string hdr_arg = "@" + req.string();
    const std::string body_arg = "@" + in.string();
    std::vector<std::string> args = {"curl", "-sS", "--compressed", "--max-time", "20", "--connect-timeout", "10", "--proto", "=http,https",
                                     "-A", kUserAgent,
                                     "-H", "Accept: text/html,application/xhtml+xml,application/json;q=0.9,text/plain;q=0.8,*/*;q=0.5",
                                     "-H", hdr_arg, "-D", hdr.string(), "-o", out.string(), "-w", "%{http_code}"};
    if (r.has_body) {
        args.push_back("-X");
        args.push_back(r.method);
        args.push_back("--data-binary");
        args.push_back(body_arg);
    }
    args.push_back("--");
    args.push_back(url);
    std::vector<const char *> cmd;
    for (auto & a : args) cmd.push_back(a.c_str());
    cmd.push_back(nullptr);
    subprocess_s proc;
    const int opts = subprocess_option_search_user_path | subprocess_option_inherit_environment | subprocess_option_no_window;
    if (subprocess_create(cmd.data(), opts, &proc) != 0) throw HttpError("could not start curl: is it installed?");
    std::string status, errtext;
    char buf[4096];
    unsigned got;
    while ((got = subprocess_read_stdout(&proc, buf, sizeof buf)) > 0) status.append(buf, got);
    FILE * ef = subprocess_stderr(&proc);
    while (ef && (got = (unsigned) std::fread(buf, 1, sizeof buf, ef)) > 0) errtext.append(buf, got);
    int rc = 0;
    subprocess_join(&proc, &rc);
    subprocess_destroy(&proc);
    if (rc != 0) {
        while (!errtext.empty() && std::isspace((unsigned char) errtext.back())) errtext.pop_back();
        throw HttpError(errtext.empty() ? "curl exited with " + std::to_string(rc) : errtext);
    }
    Page p;
    p.code = std::atoi(trim(status).c_str());
    p.url = url;
    const std::string h = read_file(hdr);
    // The last header block (curl may print proxy or 100-continue blocks first).
    std::istringstream hs(h);
    std::string line;
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string l = lower(line);
        if (starts_with(l, "http/")) {
            p.type.clear();
            location.clear();
        } else if (starts_with(l, "content-type:")) {
            p.type = trim(line.substr(13));
        } else if (starts_with(l, "location:")) {
            location = trim(line.substr(9));
        }
    }
    p.body = read_file(out);
    if (p.body.size() > r.limit) p.body.resize(r.limit);
    return p;
}

// Follows redirects itself, refusing any hop to this device or its network (Web.request).
Page http_request(const Request & r) {
    std::string url = r.url;
    Request cur = r;
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        const Url u = parse_url(url);
        if (!u.ok || (u.scheme != "http" && u.scheme != "https")) throw HttpError("only http and https are fetched");
        if (!(r.allow_host.size() && u.host == lower(r.allow_host)) && !is_public_host(u.host))
            throw HttpError(u.host + " is on this device or the local network, which is not read");
        if (r.host_allowed && !r.host_allowed(u.host)) throw HttpError(u.host + " is not an approved host");
        std::string location;
        Page p = curl_once(url, cur, location);
        if (p.code >= 300 && p.code <= 399) {
            if (location.empty()) throw HttpError("HTTP " + std::to_string(p.code) + " without a Location");
            url = resolve_url(u, location);
            if (p.code != 307 && p.code != 308) {
                cur.has_body = false;
                cur.method = "GET";
            }
            continue;
        }
        return p;
    }
    throw HttpError("more than " + std::to_string(kMaxRedirects) + " redirects");
}

// ---------------------------------------------------------------- HTML to text

constexpr std::regex::flag_type kIC = std::regex::ECMAScript | std::regex::icase;
using html_text::utf8_cp;
using html_text::decode_entities;
using html_text::rx_replace;
using html_text::collapse_spaces;
using html_text::inline_text;
using html_text::Text;
using html_text::html_to_text;
using html_text::normalize_page_text;

// ---------------------------------------------------------------- results

struct ToolResult {
    bool ok;
    std::string text;
};

struct Hit {
    std::string title, url, snippet;
};

std::string format_hits(const std::vector<Hit> & hits, const std::string & source, const std::vector<std::string> & notes) {
    std::string o = "Results from " + source;
    if (!notes.empty()) {
        o += " (";
        for (size_t i = 0; i < notes.size(); ++i) o += (i ? "; " : "") + notes[i];
        o += ")";
    }
    o += ":\n";
    for (size_t i = 0; i < hits.size(); ++i) {
        o += std::to_string(i + 1) + ". " + hits[i].title + "\n   " + hits[i].url + "\n";
        if (!hits[i].snippet.empty()) o += "   " + hits[i].snippet + "\n";
    }
    while (!o.empty() && std::isspace((unsigned char) o.back())) o.pop_back();
    return o;
}

std::string ddg_target(const std::string & href) {
    std::string h = starts_with(href, "//") ? "https:" + href : href;
    const size_t q = h.find('?');
    if (q != std::string::npos) {
        std::string query = h.substr(q + 1);
        size_t pos = 0;
        while (pos <= query.size()) {
            size_t amp = query.find('&', pos);
            if (amp == std::string::npos) amp = query.size();
            const std::string pair = query.substr(pos, amp - pos);
            if (starts_with(pair, "uddg=")) {
                std::string u = url_decode(pair.substr(5));
                if (starts_with(u, "http")) return u;
                return {};
            }
            pos = amp + 1;
        }
    }
    if (starts_with(h, "http") && h.find("duckduckgo.com/l/") == std::string::npos) return h;
    return {};
}

std::vector<Hit> parse_duckduckgo(const std::string & html) {
    static const std::regex link_re("<a[^>]+class=\"result__a\"[^>]+href=\"([^\"]+)\"[^>]*>(.*?)</a>", kIC);
    static const std::regex snip_re("class=\"result__snippet\"[^>]*>(.*?)</a>", kIC);
    std::vector<Hit> out;
    // smatch refers to the searched string: keep matches' positions and strings instead.
    struct M { size_t begin, end; std::string href, text; };
    std::vector<M> ms;
    for (auto it = std::sregex_iterator(html.begin(), html.end(), link_re); it != std::sregex_iterator(); ++it)
        ms.push_back({(size_t) it->position(), (size_t) (it->position() + it->length()), (*it)[1].str(), (*it)[2].str()});
    for (size_t i = 0; i < ms.size(); ++i) {
        const size_t end = i + 1 < ms.size() ? ms[i + 1].begin : html.size();
        std::string snippet;
        const std::string rest = html.substr(ms[i].end, end - ms[i].end);
        std::smatch sm;
        if (std::regex_search(rest, sm, snip_re)) snippet = inline_text(sm[1].str());
        const std::string url = ddg_target(decode_entities(ms[i].href));
        if (url.empty() || url.find("duckduckgo.com/y.js") != std::string::npos) continue; // an advert
        if (std::any_of(out.begin(), out.end(), [&](const Hit & h) { return h.url == url; })) continue;
        out.push_back({inline_text(ms[i].text), url, snippet});
    }
    return out;
}

// ---------------------------------------------------------------- more search engines

// Waits so that search requests are 1-6 random seconds apart.
void pace_search() {
    static std::mutex m;
    static bool any = false;
    static std::chrono::steady_clock::time_point last;
    std::lock_guard<std::mutex> lk(m);
    if (any) {
        static std::mt19937 rng(std::random_device{}());
        const auto gap = std::chrono::milliseconds(std::uniform_int_distribution<int>(1000, 6000)(rng));
        const auto elapsed = std::chrono::steady_clock::now() - last;
        if (elapsed < gap) std::this_thread::sleep_for(gap - elapsed);
    }
    last = std::chrono::steady_clock::now();
    any = true;
}

std::string base64url_decode(std::string s) {
    for (char & c : s) {
        if (c == '-') c = '+';
        else if (c == '_') c = '/';
    }
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string o;
    int buf = 0, bits = 0;
    for (char c : s) {
        const int v = val(c);
        if (v < 0) break; // padding or end
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            o += (char) ((buf >> bits) & 0xff);
        }
    }
    return o;
}

// The value of a query parameter in a URL or query string ("" if absent).
std::string query_param(const std::string & s, const std::string & name) {
    const size_t q = s.find('?');
    std::string query = q == std::string::npos ? s : s.substr(q + 1);
    size_t pos = 0;
    while (pos <= query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        const std::string pair = query.substr(pos, amp - pos);
        if (starts_with(pair, name + "=")) return url_decode(pair.substr(name.size() + 1));
        pos = amp + 1;
    }
    return {};
}

void add_hit(std::vector<Hit> & out, std::string title, std::string url, std::string snippet) {
    if (!starts_with(url, "http://") && !starts_with(url, "https://")) return;
    if (title.empty()) return;
    if (std::any_of(out.begin(), out.end(), [&](const Hit & h) { return h.url == url; })) return;
    out.push_back({std::move(title), std::move(url), std::move(snippet)});
}

// Start of the <a ...> tag that contains position `at`.
size_t tag_start(const std::string & html, size_t at) {
    const size_t lt = html.rfind('<', at);
    return lt == std::string::npos ? at : lt;
}

std::string attr_value(const std::string & tag, const std::string & name) {
    const std::regex re("\\s" + name + "\\s*=\\s*(\"[^\"]*\"|'[^']*')", kIC);
    std::smatch m;
    if (!std::regex_search(tag, m, re)) return {};
    const std::string v = m[1].str();
    return v.substr(1, v.size() - 2);
}

std::vector<Hit> parse_duckduckgo_lite(const std::string & html) {
    std::vector<Hit> out;
    struct M { size_t begin, end; std::string href, text; };
    std::vector<M> ms;
    size_t pos = 0;
    while ((pos = html.find("result-link", pos)) != std::string::npos) {
        const size_t a = tag_start(html, pos);
        const size_t gt = html.find('>', pos);
        if (gt == std::string::npos) break;
        const size_t close = html.find("</a>", gt);
        if (close == std::string::npos) break;
        const std::string tag = html.substr(a, gt - a + 1);
        pos = close + 4;
        if (lower(tag.substr(0, 3)) != "<a " && lower(tag.substr(0, 3)) != "<a\t") continue;
        ms.push_back({a, close + 4, attr_value(tag, "href"), html.substr(gt + 1, close - gt - 1)});
    }
    static const std::regex snip_re("class=['\"]result-snippet['\"][^>]*>([\\s\\S]*?)</td>", kIC);
    for (size_t i = 0; i < ms.size(); ++i) {
        std::string url = ddg_target(decode_entities(ms[i].href));
        if (url.empty() || url.find("duckduckgo.com/y.js") != std::string::npos) continue; // an advert
        if (url.find("duckduckgo.com") != std::string::npos) continue;                    // "more info" and the like
        const size_t end = i + 1 < ms.size() ? ms[i + 1].begin : html.size();
        std::string snippet;
        std::smatch sm;
        const std::string rest = html.substr(ms[i].end, end - ms[i].end);
        if (std::regex_search(rest, sm, snip_re)) snippet = inline_text(sm[1].str());
        add_hit(out, inline_text(ms[i].text), url, snippet);
    }
    return out;
}

std::string bing_target(std::string href) {
    href = decode_entities(href);
    if (href.find("bing.com/ck/a") != std::string::npos) {
        std::string u = query_param(href, "u");
        if (starts_with(u, "a1")) u = base64url_decode(u.substr(2));
        return starts_with(u, "http") ? u : std::string();
    }
    if (starts_with(href, "/")) return {};
    return href;
}

std::vector<Hit> parse_bing(const std::string & html) {
    std::vector<Hit> out;
    std::vector<size_t> starts;
    size_t pos = 0;
    while ((pos = html.find("<li class=\"b_algo", pos)) != std::string::npos) {
        starts.push_back(pos);
        pos += 10;
    }
    static const std::regex h2_re("<h2[^>]*>(.*?)</h2>", kIC);
    static const std::regex p_re("<p[^>]*>(.*?)</p>", kIC);
    for (size_t i = 0; i < starts.size(); ++i) {
        size_t end = i + 1 < starts.size() ? starts[i + 1] : html.size();
        const size_t li_end = html.find("</li>", starts[i]);
        if (li_end != std::string::npos && li_end < end) end = li_end;
        const std::string block = html.substr(starts[i], end - starts[i]);
        std::smatch h;
        if (!std::regex_search(block, h, h2_re)) continue;
        const std::string h2 = h[1].str();
        const size_t a = h2.find("<a");
        if (a == std::string::npos) continue;
        const size_t gt = h2.find('>', a);
        if (gt == std::string::npos) continue;
        const std::string url = bing_target(attr_value(h2.substr(a, gt - a + 1), "href"));
        std::string snippet;
        const std::string rest = block.substr((size_t) (h.position() + h.length()));
        std::smatch pm;
        if (std::regex_search(rest, pm, p_re)) snippet = inline_text(pm[1].str());
        add_hit(out, inline_text(h2), url, snippet);
    }
    return out;
}

std::string yahoo_target(std::string href) {
    href = decode_entities(href);
    const size_t ru = href.find("/RU=");
    if (ru != std::string::npos && href.find(".yahoo.com/") != std::string::npos) {
        size_t end = href.find("/RK=", ru);
        if (end == std::string::npos) end = href.find("/RS=", ru);
        if (end == std::string::npos) end = href.size();
        const std::string u = url_decode(href.substr(ru + 4, end - ru - 4));
        return starts_with(u, "http") ? u : std::string();
    }
    return href;
}

std::vector<Hit> parse_yahoo(const std::string & html) {
    std::vector<Hit> out;
    static const std::regex div_re("<div\\s+class=\"([^\"]*)\"", kIC);
    std::vector<size_t> starts;
    for (auto it = std::sregex_iterator(html.begin(), html.end(), div_re); it != std::sregex_iterator(); ++it) {
        std::istringstream cs((*it)[1].str());
        std::string c;
        while (cs >> c) {
            if (c == "algo-sr") {
                starts.push_back((size_t) it->position());
                break;
            }
        }
    }
    static const std::regex h3_re("<h3[^>]*>(.*?)</h3>", kIC);
    static const std::regex p_re("<p[^>]*>(.*?)</p>", kIC);
    for (size_t i = 0; i < starts.size(); ++i) {
        const size_t end = i + 1 < starts.size() ? starts[i + 1] : html.size();
        const std::string block = html.substr(starts[i], end - starts[i]);
        std::smatch h;
        if (!std::regex_search(block, h, h3_re)) continue;
        const size_t a = block.find("<a ");
        if (a == std::string::npos || a > (size_t) h.position()) continue;
        const size_t gt = block.find('>', a);
        if (gt == std::string::npos) continue;
        const std::string url = yahoo_target(attr_value(block.substr(a, gt - a + 1), "href"));
        if (url.find(".yahoo.com/") != std::string::npos && url.find("/RU=") == std::string::npos &&
            url.find("search.yahoo.com") != std::string::npos)
            continue;
        std::string snippet;
        const std::string rest = block.substr((size_t) (h.position() + h.length()));
        std::smatch pm;
        if (std::regex_search(rest, pm, p_re)) snippet = inline_text(pm[1].str());
        add_hit(out, inline_text(h[1].str()), url, snippet);
    }
    return out;
}

// Reads a JSON string literal starting at the opening quote.
std::string json_string_at(const std::string & s, size_t quote) {
    std::string o;
    for (size_t i = quote + 1; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '"') break;
        if (c == '\\' && i + 1 < s.size()) {
            const char e = s[++i];
            if (e == 'u' && i + 4 < s.size()) {
                try {
                    o += utf8_cp((unsigned) std::stoul(s.substr(i + 1, 4), nullptr, 16));
                } catch (...) {
                }
                i += 4;
            } else if (e == 'n' || e == 't' || e == 'r') {
                o += ' ';
            } else if (e == '/') {
                o += '/';
            } else {
                o += e;
            }
        } else {
            o += c;
        }
    }
    return o;
}

std::vector<Hit> parse_startpage(const std::string & html) {
    std::vector<Hit> out;
    // The results page carries them as JSON: {"clickUrl":"...","title":"...","description":"..."}.
    size_t pos = 0;
    while ((pos = html.find("\"clickUrl\":\"", pos)) != std::string::npos) {
        const size_t q = pos + 11;
        const std::string url = json_string_at(html, q);
        const size_t obj_end = html.find("\"clickUrl\":\"", q + 1);
        const size_t limit = obj_end == std::string::npos ? html.size() : obj_end;
        auto field = [&](const char * key) {
            const size_t k = html.find(key, q);
            if (k == std::string::npos || k >= limit) return std::string();
            return json_string_at(html, k + std::string(key).size() - 1);
        };
        add_hit(out, inline_text(field("\"title\":\"")), url, inline_text(field("\"description\":\"")));
        pos = q + 1;
    }
    if (!out.empty()) return out;
    // Older HTML layout.
    static const std::regex link_re("<a[^>]+class=\"[^\"]*result-link[^\"]*\"[^>]*>", kIC);
    std::vector<std::pair<size_t, size_t>> ms; // tag start, tag end
    std::vector<std::string> hrefs;
    for (auto it = std::sregex_iterator(html.begin(), html.end(), link_re); it != std::sregex_iterator(); ++it) {
        ms.push_back({(size_t) it->position(), (size_t) (it->position() + it->length())});
        hrefs.push_back(attr_value(it->str(), "href"));
    }
    static const std::regex desc_re("class=\"[^\"]*w-gl__description[^\"]*\"[^>]*>(.*?)</p>", kIC);
    for (size_t i = 0; i < ms.size(); ++i) {
        const size_t close = html.find("</a>", ms[i].second);
        if (close == std::string::npos) break;
        const size_t end = i + 1 < ms.size() ? ms[i + 1].first : html.size();
        std::string snippet;
        std::smatch dm;
        const std::string rest = html.substr(close, end > close ? end - close : 0);
        if (std::regex_search(rest, dm, desc_re)) snippet = inline_text(dm[1].str());
        add_hit(out, inline_text(html.substr(ms[i].second, close - ms[i].second)), decode_entities(hrefs[i]), snippet);
    }
    return out;
}

std::vector<Hit> parse_brave_web(const std::string & html) {
    std::vector<Hit> out;
    std::vector<size_t> starts;
    size_t pos = 0;
    while ((pos = html.find("data-type=\"web\"", pos)) != std::string::npos) {
        const size_t d = tag_start(html, pos);
        starts.push_back(d);
        pos += 5;
    }
    static const std::regex title_re("class=\"[^\"]*(?:search-snippet-title|title)[^\"]*\"[^>]*>(.*?)</", kIC);
    static const std::regex desc_re("class=\"[^\"]*(?:snippet-description|generic-snippet)[^\"]*\"[^>]*>(.*?)</(?:div|p)>", kIC);
    for (size_t i = 0; i < starts.size(); ++i) {
        const size_t end = i + 1 < starts.size() ? starts[i + 1] : html.size();
        const std::string block = html.substr(starts[i], end - starts[i]);
        const size_t gt = block.find('>');
        if (gt == std::string::npos) continue;
        std::string url;
        const size_t a = block.find("<a ");
        if (a != std::string::npos) {
            const size_t agt = block.find('>', a);
            if (agt != std::string::npos) url = decode_entities(attr_value(block.substr(a, agt - a + 1), "href"));
        }
        if (url.empty()) url = decode_entities(attr_value(block.substr(0, gt + 1), "href"));
        std::smatch tm;
        std::string title;
        if (std::regex_search(block, tm, title_re)) title = inline_text(tm[1].str());
        std::string snippet;
        std::smatch dm;
        if (std::regex_search(block, dm, desc_re)) snippet = inline_text(dm[1].str());
        add_hit(out, title, url, snippet);
    }
    return out;
}

std::string google_target(std::string href) {
    href = decode_entities(href);
    if (starts_with(href, "/url?") || href.find("google.com/url?") != std::string::npos) {
        std::string u = query_param(href, "q");
        if (u.empty()) u = query_param(href, "url");
        return starts_with(u, "http") ? u : std::string();
    }
    if (!starts_with(href, "http")) return {};
    if (href.find("://www.google.") != std::string::npos || href.find("://google.") != std::string::npos ||
        href.find("accounts.google.") != std::string::npos || href.find("support.google.") != std::string::npos ||
        href.find("webcache.googleusercontent.") != std::string::npos)
        return {};
    return href;
}

std::vector<Hit> parse_google(const std::string & html) {
    std::vector<Hit> out;
    static const std::regex a_re("<a\\s[^>]*href=\"([^\"]+)\"[^>]*>", kIC);
    struct M { size_t begin, end; std::string href, title; };
    std::vector<M> ms;
    for (auto it = std::sregex_iterator(html.begin(), html.end(), a_re); it != std::sregex_iterator(); ++it) {
        const size_t b = (size_t) it->position();
        const size_t e = b + (size_t) it->length();
        const size_t close = html.find("</a>", e);
        if (close == std::string::npos) break;
        const std::string inner = html.substr(e, close - e);
        std::string title;
        const size_t h3 = inner.find("<h3");
        if (h3 != std::string::npos) {
            const size_t gt = inner.find('>', h3);
            const size_t h3e = inner.find("</h3>", h3);
            if (gt != std::string::npos && h3e != std::string::npos && h3e > gt) title = inline_text(inner.substr(gt + 1, h3e - gt - 1));
        } else {
            // Mobile layout: the title is in a div/span inside the link.
            static const std::regex role_re("role=\"link\"", kIC);
            std::smatch rm;
            const std::string tag = it->str();
            if (std::regex_search(tag, rm, role_re)) title = inline_text(inner);
        }
        if (title.empty()) continue;
        ms.push_back({b, close + 4, (*it)[1].str(), title});
    }
    for (size_t i = 0; i < ms.size(); ++i) {
        const std::string url = google_target(ms[i].href);
        if (url.empty()) continue;
        const size_t end = i + 1 < ms.size() ? ms[i + 1].begin : html.size();
        std::string snippet;
        if (end > ms[i].end) {
            snippet = inline_text(html.substr(ms[i].end, std::min(end, ms[i].end + 3000) - ms[i].end));
            // Drop leading bits of the displayed URL line is not needed; keep it short.
        }
        add_hit(out, ms[i].title, url, snippet);
    }
    return out;
}

std::string json_str(const json & o, const char * k) {
    return o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string();
}

std::vector<Hit> hits_of(const json & arr, const char * snippet_key) {
    std::vector<Hit> out;
    if (!arr.is_array()) return out;
    for (const json & o : arr) {
        if (!o.is_object()) continue;
        const std::string url = json_str(o, "url");
        if (!starts_with(url, "http")) continue;
        if (std::any_of(out.begin(), out.end(), [&](const Hit & h) { return h.url == url; })) continue;
        std::string sn = inline_text(json_str(o, snippet_key));
        if (sn.size() > 400) sn.resize(400);
        out.push_back({inline_text(json_str(o, "title")), url, sn});
    }
    return out;
}

json parse_json(const std::string & s) {
    return json::parse(s, nullptr, false);
}

std::vector<Hit> brave_search(const std::string & q, int n, const std::string & key) {
    if (trim(key).empty()) throw HttpError("no Brave Search API key in Settings > Tools");
    Request r;
    r.url = "https://api.search.brave.com/res/v1/web/search?count=" + std::to_string(n) + "&q=" + url_encode(q);
    r.headers = {{"Accept", "application/json"}, {"X-Subscription-Token", key}};
    r.limit = 1'000'000;
    Page p = http_request(r);
    if (p.code >= 400) throw HttpError("HTTP " + std::to_string(p.code));
    json j = parse_json(p.body);
    if (j.is_discarded() || !j.is_object()) return {};
    const json web = j.value("web", json::object());
    return hits_of(web.is_object() ? web.value("results", json()) : json(), "description");
}

std::vector<Hit> tavily_search(const std::string & q, int n, const std::string & key) {
    if (trim(key).empty()) throw HttpError("no Tavily API key in Settings > Tools");
    Request r;
    r.url = "https://api.tavily.com/search";
    r.method = "POST";
    r.has_body = true;
    r.body = json{{"query", q}, {"max_results", n}, {"search_depth", "basic"}}.dump();
    r.headers = {{"Authorization", "Bearer " + key}, {"Accept", "application/json"}};
    r.limit = 1'000'000;
    Page p = http_request(r);
    if (p.code >= 400) throw HttpError("HTTP " + std::to_string(p.code));
    json j = parse_json(p.body);
    if (j.is_discarded() || !j.is_object()) return {};
    return hits_of(j.value("results", json()), "content");
}

std::vector<Hit> searx_search(const std::string & q, const std::string & base_in) {
    std::string b = trim(base_in);
    while (!b.empty() && b.back() == '/') b.pop_back();
    if (b.empty()) throw HttpError("no SearXNG address in Settings > Tools");
    const Url u = parse_url(b);
    if (!u.ok) throw HttpError("the SearXNG address is not a URL");
    Request r;
    r.url = b + "/search?format=json&q=" + url_encode(q);
    r.headers = {{"Accept", "application/json"}};
    r.limit = 1'000'000;
    r.allow_host = u.host;
    Page p = http_request(r);
    if (p.code >= 400) throw HttpError("HTTP " + std::to_string(p.code) + " (is format=json enabled on the server?)");
    json j = parse_json(p.body);
    if (j.is_discarded() || !j.is_object()) return {};
    return hits_of(j.value("results", json()), "content");
}

bool blocked(int code) { return code == 202 || code >= 400; }

std::vector<Hit> ddg_search(const std::string & q) {
    Request r;
    r.url = "https://html.duckduckgo.com/html/";
    r.method = "POST";
    r.has_body = true;
    r.content_type = "application/x-www-form-urlencoded";
    r.body = "q=" + url_encode(q) + "&kl=us-en";
    r.headers = {{"Referer", "https://html.duckduckgo.com/"}, {"Origin", "https://html.duckduckgo.com"}};
    r.limit = 1'000'000;
    r.browser = true;
    pace_search();
    std::string why;
    try {
        Page p = http_request(r);
        if (blocked(p.code)) {
            why = "HTTP " + std::to_string(p.code);
        } else {
            std::vector<Hit> hits = parse_duckduckgo(p.body);
            if (!hits.empty()) return hits;
        }
    } catch (const std::exception & e) {
        why = e.what();
    }
    // Blocked or empty: try the lighter Lite page.
    Request l;
    l.url = "https://lite.duckduckgo.com/lite/";
    l.method = "POST";
    l.has_body = true;
    l.content_type = "application/x-www-form-urlencoded";
    l.body = "q=" + url_encode(q);
    l.headers = {{"Referer", "https://lite.duckduckgo.com/"}, {"Origin", "https://lite.duckduckgo.com"}};
    l.limit = 1'000'000;
    l.browser = true;
    pace_search();
    Page p = http_request(l);
    if (blocked(p.code)) throw HttpError("HTTP " + std::to_string(p.code) + (why.empty() ? "" : " (html: " + why + ")"));
    return parse_duckduckgo_lite(p.body);
}

std::vector<Hit> html_search(const std::string & url, std::vector<Hit> (*parse)(const std::string &)) {
    Request r;
    r.url = url;
    r.limit = 1'500'000;
    r.browser = true;
    pace_search();
    Page p = http_request(r);
    if (blocked(p.code)) throw HttpError("HTTP " + std::to_string(p.code));
    return parse(p.body);
}

std::vector<Hit> bing_search(const std::string & q) {
    return html_search("https://www.bing.com/search?q=" + url_encode(q), parse_bing);
}

std::vector<Hit> yahoo_search(const std::string & q) {
    return html_search("https://search.yahoo.com/search?p=" + url_encode(q), parse_yahoo);
}

std::vector<Hit> startpage_search(const std::string & q) {
    Request r;
    r.url = "https://www.startpage.com/sp/search";
    r.method = "POST";
    r.has_body = true;
    r.content_type = "application/x-www-form-urlencoded";
    r.body = "query=" + url_encode(q) + "&cat=web&language=english";
    r.headers = {{"Referer", "https://www.startpage.com/"}, {"Origin", "https://www.startpage.com"}};
    r.limit = 1'500'000;
    r.browser = true;
    pace_search();
    Page p = http_request(r);
    if (blocked(p.code)) throw HttpError("HTTP " + std::to_string(p.code));
    return parse_startpage(p.body);
}

std::vector<Hit> brave_web_search(const std::string & q) {
    return html_search("https://search.brave.com/search?q=" + url_encode(q) + "&source=web", parse_brave_web);
}

std::vector<Hit> google_search(const std::string & q) {
    return html_search("https://www.google.com/search?q=" + url_encode(q) + "&hl=en&gl=us&gbv=1", parse_google);
}

std::string ui_language() {
#ifdef _WIN32
    wchar_t buf[LOCALE_NAME_MAX_LENGTH] = {};
    if (GetUserDefaultLocaleName(buf, LOCALE_NAME_MAX_LENGTH) > 0) {
        std::string s;
        for (wchar_t * p = buf; *p; ++p) s += (char) *p;
        return lower(s.substr(0, 2));
    }
#endif
    return "en";
}

std::vector<Hit> wikipedia_in(const std::string & lang, const std::string & q) {
    Request r;
    r.url = "https://" + lang + ".wikipedia.org/w/api.php?action=query&list=search&format=json&srlimit=8&srsearch=" + url_encode(q);
    r.limit = 500'000;
    json j = parse_json(http_request(r).body);
    std::vector<Hit> out;
    if (j.is_discarded() || !j.is_object() || !j.contains("query") || !j["query"].is_object()) return out;
    const json arr = j["query"].value("search", json::array());
    if (!arr.is_array()) return out;
    for (const json & o : arr) {
        const std::string title = json_str(o, "title");
        std::string slug = title;
        std::replace(slug.begin(), slug.end(), ' ', '_');
        out.push_back({title + " - Wikipedia", "https://" + lang + ".wikipedia.org/wiki/" + url_encode(slug), inline_text(json_str(o, "snippet"))});
    }
    return out;
}

std::vector<Hit> wikipedia_search(const std::string & q) {
    std::vector<Hit> hits = wikipedia_in("en", q);
    const std::string lang = ui_language();
    if (hits.empty() && lang != "en" && lang.size() == 2) hits = wikipedia_in(lang, q);
    return hits;
}

int int_arg(const json & args, const char * k, int def) {
    if (!args.contains(k)) return def;
    const json & v = args[k];
    if (v.is_number()) return (int) v.get<double>();
    if (v.is_string()) {
        try { return std::stoi(v.get<std::string>()); } catch (...) { return def; }
    }
    return def;
}

std::string str_arg(const json & args, const char * k) {
    if (!args.contains(k) || args[k].is_null()) return {};
    if (args[k].is_string()) return args[k].get<std::string>();
    return args[k].dump();
}

bool known_provider(const std::string & p) {
    return p == "duckduckgo" || p == "bing" || p == "yahoo" || p == "startpage" || p == "brave_web" || p == "google" ||
           p == "brave" || p == "tavily" || p == "searxng";
}

struct SearchConfig {
    std::string provider = "duckduckgo", brave_key, tavily_key, searx_url;
};

ToolResult web_search(const std::string & query, int max_results, const SearchConfig & cfg) {
    const std::string q = trim(query);
    if (q.empty()) return {false, "Error: the query is empty."};
    const int n = std::max(1, std::min(10, max_results));
    std::vector<std::string> notes;
    std::vector<std::pair<std::string, std::function<std::vector<Hit>()>>> tries;
    if (cfg.provider == "brave") tries.push_back({"Brave Search", [&] { pace_search(); return brave_search(q, n, cfg.brave_key); }});
    else if (cfg.provider == "tavily") tries.push_back({"Tavily", [&] { pace_search(); return tavily_search(q, n, cfg.tavily_key); }});
    else if (cfg.provider == "searxng") tries.push_back({"SearXNG", [&] { pace_search(); return searx_search(q, cfg.searx_url); }});
    else if (cfg.provider == "bing") tries.push_back({"Bing", [&] { return bing_search(q); }});
    else if (cfg.provider == "yahoo") tries.push_back({"Yahoo", [&] { return yahoo_search(q); }});
    else if (cfg.provider == "brave_web") tries.push_back({"Brave Web", [&] { return brave_web_search(q); }});
    else if (cfg.provider == "startpage") tries.push_back({"Startpage", [&] { return startpage_search(q); }});
    else if (cfg.provider == "google") tries.push_back({"Google", [&] { return google_search(q); }});
    const std::vector<std::pair<std::string, std::pair<std::string, std::function<std::vector<Hit>()>>>> free_web = {
        {"duckduckgo", {"DuckDuckGo", [&] { return ddg_search(q); }}},
        {"bing", {"Bing", [&] { return bing_search(q); }}},
        {"yahoo", {"Yahoo", [&] { return yahoo_search(q); }}},
        {"brave_web", {"Brave Web", [&] { return brave_web_search(q); }}},
        {"startpage", {"Startpage", [&] { return startpage_search(q); }}},
        {"google", {"Google", [&] { return google_search(q); }}},
    };
    for (const auto & [id, t] : free_web)
        if (id != cfg.provider || id == "duckduckgo") tries.push_back(t); // duckduckgo is not pushed above
    tries.push_back({"Wikipedia", [&] { pace_search(); return wikipedia_search(q); }});
    for (auto & [name, run] : tries) {
        std::vector<Hit> hits;
        try {
            hits = run();
        } catch (const std::exception & e) {
            notes.push_back(name + " failed: " + e.what());
            continue;
        }
        if (!hits.empty()) {
            if ((int) hits.size() > n) hits.resize(n);
            return {true, format_hits(hits, name, notes)};
        }
        notes.push_back(name + " found nothing");
    }
    std::string joined;
    for (size_t i = 0; i < notes.size(); ++i) joined += (i ? "; " : "") + notes[i];
    return {false, "No results (" + joined + "). Try other words."};
}

// Cut a UTF-8 string to at most n bytes without splitting a character.
std::string utf8_cut(const std::string & s, size_t n) {
    if (s.size() <= n) return s;
    while (n > 0 && ((unsigned char) s[n] & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

size_t utf8_len(const std::string & s) {
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}

ToolResult web_fetch(const std::string & url_in, int max_chars, WebViewFetcher * browser = nullptr) {
    const std::string url = trim(url_in);
    const Url u = parse_url(url);
    if (!u.ok) return {false, "Error: not a URL: " + url_in};
    if (u.scheme != "http" && u.scheme != "https") return {false, "Error: only http and https pages are read."};
    Request r;
    r.url = url;
    r.browser = true;
    Page p = http_request(r);
    std::string type = lower(p.type);
    std::string title, text;
    size_t first = p.body.find_first_not_of(" \t\r\n");
    bool html = type.find("html") != std::string::npos || (type.empty() && first != std::string::npos && p.body[first] == '<');
    Text extracted;
    if (html && (p.code < 400 || (browser && p.code == 401))) extracted = html_to_text(p.body);
    if (browser && needs_browser_fallback(p.code, p.type, p.body, extracted.body)) {
        BrowserPage b = browser->fetch(p.url.empty() ? url : p.url, p.code);
        if (b.ok) {
            p.code = 200;
            p.type = "text/html";
            p.body = std::move(b.html);
            p.url = std::move(b.url);
            type = p.type;
            html = true;
            const std::string rendered = normalize_page_text(b.text);
            if (!rendered.empty()) {
                extracted.title = std::move(b.title);
                extracted.body = rendered;
            } else {
                extracted = html_to_text(p.body);
                if (extracted.title.empty()) extracted.title = std::move(b.title);
            }
        } else if (b.final_error) {
            return {false, starts_with(b.error, "Error:") ? b.error : "Error: " + b.error};
        }
    }
    if (p.code >= 400) return {false, "Error: HTTP " + std::to_string(p.code) + " from " + p.url};
    if (html) {
        title = std::move(extracted.title);
        text = std::move(extracted.body);
    } else if (starts_with(type, "text/") || type.find("json") != std::string::npos || type.find("xml") != std::string::npos) {
        text = trim(p.body);
    } else {
        return {false, "Error: " + p.url + " is " + (type.empty() ? "not text" : type) + ", which web_fetch does not read."};
    }
    const size_t n = (size_t) std::max(500, std::min(10'000, max_chars));
    std::string cut = text;
    if (utf8_len(text) > n) {
        // cut by characters
        size_t count = 0, i = 0;
        while (i < text.size() && count < n) {
            ++i;
            while (i < text.size() && ((unsigned char) text[i] & 0xC0) == 0x80) ++i;
            ++count;
        }
        cut = text.substr(0, i) + "\n[... cut at " + std::to_string(n) + " of " + std::to_string(utf8_len(text)) + " characters]";
    }
    std::string o;
    if (!title.empty()) o += "Title: " + title + "\n";
    o += "URL: " + p.url + "\n\n" + (cut.empty() ? "(the page has no text)" : cut);
    return {true, o};
}

// ---------------------------------------------------------------- this computer

struct Proc {
    int code = -1;
    std::string out;
};

Proc run_process(std::vector<std::string> args) {
    std::vector<const char *> cmd;
    for (auto & a : args) cmd.push_back(a.c_str());
    cmd.push_back(nullptr);
    subprocess_s proc;
    const int opts = subprocess_option_search_user_path | subprocess_option_inherit_environment | subprocess_option_no_window;
    Proc p;
    if (subprocess_create(cmd.data(), opts, &proc) != 0) return p;
    char buf[4096];
    unsigned got;
    while ((got = subprocess_read_stdout(&proc, buf, sizeof buf)) > 0) p.out.append(buf, got);
    subprocess_join(&proc, &p.code);
    subprocess_destroy(&proc);
    return p;
}

std::string powershell(const std::string & script) {
    // UTF-8 output, so names outside ASCII survive.
    const std::string s = "[Console]::OutputEncoding=[Text.Encoding]::UTF8; " + script;
    return run_process({"powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", s}).out;
}

std::string gb(double bytes) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f GB", bytes / 1e9);
    return b;
}

std::string local_time_text() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char b[128];
    std::strftime(b, sizeof b, "%A %d %B %Y, %H:%M (%Z)", &tm);
    return b;
}

#ifdef _WIN32
std::string wide_to_utf8(const wchar_t * w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string reg_string(HKEY root, const wchar_t * key, const wchar_t * name) {
    wchar_t buf[512];
    DWORD size = sizeof buf;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return wide_to_utf8(buf);
}
#endif

ToolResult device_info() {
    std::string sb;
    auto line = [&](const char * k, const std::string & v) {
        if (!trim(v).empty()) sb += std::string(k) + ": " + v + "\n";
    };
#ifdef _WIN32
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(name, &len)) line("Device name", wide_to_utf8(name));
    const wchar_t * bios = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    line("Model", trim(reg_string(HKEY_LOCAL_MACHINE, bios, L"SystemManufacturer") + " " + reg_string(HKEY_LOCAL_MACHINE, bios, L"SystemProductName")));
    line("Chip", trim(reg_string(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString")));
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    line("CPU cores", std::to_string(si.dwNumberOfProcessors));
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: line("CPU ABI", "x86_64"); break;
    case PROCESSOR_ARCHITECTURE_ARM64: line("CPU ABI", "arm64"); break;
    case PROCESSOR_ARCHITECTURE_INTEL: line("CPU ABI", "x86"); break;
    default: break;
    }
    {
        using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOW *);
        OSVERSIONINFOW vi{};
        vi.dwOSVersionInfoSize = sizeof vi;
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        auto fn = nt ? (RtlGetVersionFn) (void *) GetProcAddress(nt, "RtlGetVersion") : nullptr;
        const wchar_t * cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
        std::string build = reg_string(HKEY_LOCAL_MACHINE, cv, L"CurrentBuildNumber");
        std::string display = reg_string(HKEY_LOCAL_MACHINE, cv, L"DisplayVersion");
        std::string product = reg_string(HKEY_LOCAL_MACHINE, cv, L"ProductName");
        if (fn && fn(&vi) == 0 && build.empty()) build = std::to_string(vi.dwBuildNumber);
        // Windows 11 still says "Windows 10" in ProductName.
        const size_t w10 = product.find("Windows 10");
        if (std::atoi(build.c_str()) >= 22000 && w10 != std::string::npos) product.replace(w10, 10, "Windows 11");
        line("Windows", trim(product + " " + display) + (build.empty() ? "" : " (build " + build + ")"));
    }
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms))
        line("Memory", gb((double) ms.ullTotalPhys) + " total, " + gb((double) ms.ullAvailPhys) + " available");
    wchar_t sysdir[MAX_PATH];
    if (GetSystemDirectoryW(sysdir, MAX_PATH)) {
        std::wstring root = std::wstring(1, sysdir[0]) + L":\\";
        ULARGE_INTEGER avail, total;
        if (GetDiskFreeSpaceExW(root.c_str(), &avail, &total, nullptr))
            line("Storage", gb((double) total.QuadPart) + " total, " + gb((double) avail.QuadPart) + " free");
    }
    SYSTEM_POWER_STATUS ps;
    if (GetSystemPowerStatus(&ps) && ps.BatteryFlag != 128 && ps.BatteryFlag != 255 && ps.BatteryLifePercent != 255) {
        line("Battery", std::to_string(ps.BatteryLifePercent) + "%" + (ps.ACLineStatus == 1 ? ", charging or plugged in" : ", on battery"));
    }
    if (GetSystemPowerStatus(&ps)) line("Power saver", ps.SystemStatusFlag == 1 ? "on" : "off");
    line("Screen", std::to_string(GetSystemMetrics(SM_CXSCREEN)) + " x " + std::to_string(GetSystemMetrics(SM_CYSCREEN)) + " px, " +
                       std::to_string(GetDpiForSystem()) + " dpi");
    {
        wchar_t loc[LOCALE_NAME_MAX_LENGTH];
        if (GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH) > 0) line("Language", wide_to_utf8(loc));
    }
    {
        const unsigned long long m = GetTickCount64() / 60'000;
        line("Up for", m < 60 ? std::to_string(m) + " min" : std::to_string(m / 60) + " h " + std::to_string(m % 60) + " min");
    }
#else
    line("Device", "not Windows");
#endif
    line("Local time", local_time_text());
    line("App", std::string("Vocal MOE ") + bmoe::version());
    while (!sb.empty() && sb.back() == '\n') sb.pop_back();
    return {true, sb};
}

ToolResult read_clipboard() {
#ifdef _WIN32
    std::string text;
    bool opened = false;
    for (int i = 0; i < 10 && !opened; ++i) {
        opened = OpenClipboard(nullptr) != FALSE;
        if (!opened) Sleep(20);
    }
    if (opened) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            if (const wchar_t * w = (const wchar_t *) GlobalLock(h)) {
                text = wide_to_utf8(w);
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    if (trim(text).empty()) return {false, "The clipboard is empty, or it holds no text."};
    const size_t chars = utf8_len(text);
    if (chars > 8000) {
        size_t count = 0, i = 0;
        while (i < text.size() && count < 8000) {
            ++i;
            while (i < text.size() && ((unsigned char) text[i] & 0xC0) == 0x80) ++i;
            ++count;
        }
        text = text.substr(0, i) + "\n[... cut at 8000 of " + std::to_string(chars) + " characters]";
    }
    return {true, text};
#else
    return {false, "The clipboard is not available here."};
#endif
}

ToolResult get_location() {
#ifdef _WIN32
    // Windows' own location service (Windows.Devices.Geolocation), which asks the person the first time.
    const std::string script =
        "try { Add-Type -AssemblyName System.Runtime.WindowsRuntime; "
        "$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | ? { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and "
        "$_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation' + [char]96 + '1' })[0]; "
        "function Await($op, $t) { $task = $asTask.MakeGenericMethod($t).Invoke($null, @($op)); $task.Wait(-1) | Out-Null; $task.Result }; "
        "$a = Await ([Windows.Devices.Geolocation.Geolocator,Windows.Devices.Geolocation,ContentType=WindowsRuntime]::RequestAccessAsync()) "
        "([Windows.Devices.Geolocation.GeolocationAccessStatus,Windows.Devices.Geolocation,ContentType=WindowsRuntime]); "
        "if (\"$a\" -ne 'Allowed') { 'DENIED'; exit }; "
        "$g = New-Object Windows.Devices.Geolocation.Geolocator; "
        "$p = Await ($g.GetGeopositionAsync()) ([Windows.Devices.Geolocation.Geoposition,Windows.Devices.Geolocation,ContentType=WindowsRuntime]); "
        "$c = $p.Coordinate; $inv = [Globalization.CultureInfo]::InvariantCulture; "
        "'OK|' + $c.Point.Position.Latitude.ToString($inv) + '|' + $c.Point.Position.Longitude.ToString($inv) + '|' + $c.Accuracy.ToString($inv) + '|' + "
        "([DateTimeOffset]::Now - $c.Timestamp).TotalMinutes.ToString($inv) } catch { 'ERROR|' + $_.Exception.Message }";
    std::string out = trim(powershell(script));
    if (starts_with(out, "DENIED"))
        return {false, "Error: location is not allowed for desktop apps. The person can allow it in Windows Settings > Privacy & security > Location."};
    if (!starts_with(out, "OK|")) return {false, "Error: this computer could not tell its location just now."};
    std::vector<std::string> f;
    std::stringstream ss(out);
    std::string part;
    while (std::getline(ss, part, '|')) f.push_back(part);
    if (f.size() < 5) return {false, "Error: this computer could not tell its location just now."};
    char b[200];
    const double lat = std::atof(f[1].c_str()), lon = std::atof(f[2].c_str()), acc = std::atof(f[3].c_str());
    const long age = std::lround(std::atof(f[4].c_str()));
    const std::string when = age <= 1 ? "just now" : std::to_string(age) + " minutes ago";
    std::snprintf(b, sizeof b, "Latitude %.4f, longitude %.4f (within about %d m), %s.", lat, lon, (int) acc, when.c_str());
    return {true, b};
#else
    return {false, "Error: location is not available here."};
#endif
}

ToolResult calendar_events(int days_ahead, int days_back, const std::string & query) {
#ifdef _WIN32
    // Windows has no calendar store every PC shares, as Android has: Outlook's calendar, when Outlook is installed.
    const int ahead = std::max(0, std::min(365, days_ahead));
    const int back = std::max(0, std::min(365, days_back));
    const std::string script =
        "$ErrorActionPreference = 'Stop'; try { $ol = New-Object -ComObject Outlook.Application } catch { 'NOOUTLOOK'; exit }; "
        "$cal = $ol.GetNamespace('MAPI').GetDefaultFolder(9); $items = $cal.Items; $items.IncludeRecurrences = $true; $items.Sort('[Start]'); "
        "$from = (Get-Date).Date.AddDays(-" + std::to_string(back) + "); $to = (Get-Date).AddDays(" + std::to_string(ahead) + "); "
        "$f = \"[Start] < '\" + $to.ToString('g') + \"' AND [End] > '\" + $from.ToString('g') + \"'\"; "
        "$r = $items.Restrict($f); $inv = [Globalization.CultureInfo]::InvariantCulture; $n = 0; "
        "foreach ($e in $r) { if ($n -ge 500) { break }; $n++; "
        "$s = $e.Start; $en = $e.End; "
        "if ($e.AllDayEvent) { $w = $s.ToString('ddd d MMM yyyy', $inv) + ' (all day)' } else { $w = $s.ToString('ddd d MMM yyyy HH:mm', $inv) + '-' + $en.ToString('HH:mm', $inv) }; "
        "$l = '- ' + $w + ': ' + $(if ($e.Subject) { $e.Subject } else { '(no title)' }); if ($e.Location) { $l += ' @ ' + $e.Location }; "
        "$l = $l.Replace([string][char]13, ' ').Replace([string][char]10, ' '); "
        "[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($l)) }; "
        "'SPAN|' + $from.ToString('ddd d MMM yyyy', $inv) + '|' + $to.ToString('ddd d MMM yyyy', $inv)";
    const std::string out = powershell(script);
    if (out.find("NOOUTLOOK") != std::string::npos)
        return {false, "Error: the calendar could not be read: it needs Outlook on this computer."};
    auto b64 = [](const std::string & in) {
        static const std::string t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string o;
        int val = 0, bits = -8;
        for (unsigned char c : in) {
            if (c == '=') break;
            const size_t p = t.find((char) c);
            if (p == std::string::npos) continue;
            val = (val << 6) + (int) p;
            bits += 6;
            if (bits >= 0) {
                o += (char) ((val >> bits) & 0xFF);
                bits -= 8;
            }
        }
        return o;
    };
    std::vector<std::string> lines;
    std::string from_s, to_s;
    {
        std::stringstream ss(out);
        std::string l;
        while (std::getline(ss, l)) {
            l = trim(l);
            if (l.empty()) continue;
            if (starts_with(l, "SPAN|")) {
                std::vector<std::string> f;
                std::stringstream ps(l);
                std::string p;
                while (std::getline(ps, p, '|')) f.push_back(p);
                if (f.size() >= 3) { from_s = f[1]; to_s = f[2]; }
                continue;
            }
            lines.push_back(b64(l));
        }
    }
    const std::string q = lower(trim(query));
    std::vector<std::string> kept;
    int total = 0;
    for (const std::string & l : lines) {
        if (!q.empty() && lower(l).find(q) == std::string::npos) continue;
        ++total;
        if (kept.size() < 60) kept.push_back(l);
    }
    const std::string range = from_s.empty() ? "" : "from " + from_s + " to " + to_s;
    if (kept.empty()) return {true, "No events " + range + (q.empty() ? "." : " matching '" + query + "'.")};
    std::string o = "Events " + range + ":\n";
    for (size_t i = 0; i < kept.size(); ++i) o += (i ? "\n" : "") + kept[i];
    if (total > (int) kept.size()) o += "\n(" + std::to_string(total - (int) kept.size()) + " more not shown: narrow the days or the query)";
    return {true, o};
#else
    (void) days_ahead; (void) days_back; (void) query;
    return {false, "Error: the calendar is not available here."};
#endif
}

// ---------------------------------------------------------------- tools the model adds

struct CustomTool {
    std::string name, description;
    json parameters = json::object();
    std::vector<std::string> hosts;
    std::string code;
    int version = 1;
    std::string source;
    bool enabled = true;
    long long added = 0;

    json to_json() const {
        return json{{"name", name}, {"description", description}, {"parameters", parameters}, {"hosts", hosts},
                    {"code", code}, {"version", version}, {"source", source}, {"enabled", enabled}, {"added", added}};
    }
    json schema() const { return json{{"name", name}, {"description", description}, {"inputSchema", parameters}}; }
    bool allows(const std::string & host) const {
        const std::string h = lower(host);
        for (const std::string & a : hosts)
            if (h == a || (h.size() > a.size() && h.compare(h.size() - a.size() - 1, a.size() + 1, "." + a) == 0)) return true;
        return false;
    }
};

struct Invalid : std::runtime_error {
    using std::runtime_error::runtime_error;
};

CustomTool parse_custom(json o, const std::string & source) {
    static const std::regex name_re("^[a-z][a-z0-9_]{2,39}$");
    static const std::regex host_re("^([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\\.)+[a-z]{2,63}$");
    static const std::set<std::string> reserved = {
        "web_search", "web_fetch", "browser_open", "browser_read", "browser_click", "browser_type", "browser_scroll", "browser_save_image", "device_info", "get_location", "calendar_events", "read_clipboard",
        "tool_catalog", "create_tool", "install_tool",
        "read_file", "file_glob_search", "grep_search", "get_info", "write_file", "edit_file", "exec_shell_command", "use_skill"};
    if (!o.is_object()) throw Invalid("the definition is not a JSON object");
    CustomTool t;
    t.name = trim(json_str(o, "name"));
    if (!std::regex_match(t.name, name_re))
        throw Invalid("name must be 3-40 characters: lowercase letters, digits and _, starting with a letter");
    if (reserved.count(t.name)) throw Invalid(t.name + " is the name of a built-in tool: choose another");
    t.description = trim(json_str(o, "description"));
    if (t.description.empty()) throw Invalid("description is empty");
    if (utf8_len(t.description) > 600) throw Invalid("description is longer than 600 characters");
    json params = o.contains("parameters") ? o["parameters"] : json();
    if (params.is_string()) {
        const std::string p = params.get<std::string>();
        if (trim(p).empty()) params = json::object();
        else {
            params = parse_json(p);
            if (params.is_discarded()) throw Invalid("parameters is not a JSON object");
        }
    }
    if (params.is_null()) params = json::object();
    if (!params.is_object()) throw Invalid("parameters must be a JSON Schema object");
    if (!params.contains("type")) params["type"] = "object";
    if (json_str(params, "type") != "object") throw Invalid("parameters must be a JSON Schema of type object");
    if (!params.contains("properties")) params["properties"] = json::object();
    t.parameters = params;
    std::vector<std::string> hosts;
    if (o.contains("hosts") && !o["hosts"].is_null()) {
        const json & h = o["hosts"];
        if (h.is_array()) {
            for (const json & x : h) hosts.push_back(x.is_string() ? x.get<std::string>() : x.dump());
        } else if (h.is_string()) {
            std::string s = h.get<std::string>(), cur;
            for (char c : s) {
                if (c == ',' || c == ' ' || c == '\n') {
                    hosts.push_back(cur);
                    cur.clear();
                } else cur += c;
            }
            hosts.push_back(cur);
        } else {
            throw Invalid("hosts must be a list of host names");
        }
    }
    std::vector<std::string> clean;
    for (std::string h : hosts) {
        h = lower(trim(h));
        if (starts_with(h, "https://")) h = h.substr(8);
        else if (starts_with(h, "http://")) h = h.substr(7);
        h = h.substr(0, h.find('/'));
        if (h.empty()) continue;
        if (std::find(clean.begin(), clean.end(), h) == clean.end()) clean.push_back(h);
    }
    if (clean.size() > 10) throw Invalid("at most 10 hosts");
    for (const std::string & h : clean)
        if (h.size() < 4 || h.size() > 253 || !std::regex_match(h, host_re))
            throw Invalid(h + " is not a host name like api.example.com (no IP addresses, no wildcards)");
    t.hosts = clean;
    t.code = json_str(o, "code");
    if (trim(t.code).empty()) throw Invalid("code is empty");
    if (t.code.size() > 20'000) throw Invalid("code is longer than 20000 characters");
    t.version = o.contains("version") && o["version"].is_number() ? std::max(1, o["version"].get<int>()) : 1;
    t.source = json_str(o, "source").empty() ? source : json_str(o, "source");
    t.enabled = !(o.contains("enabled") && o["enabled"].is_boolean() && !o["enabled"].get<bool>());
    t.added = o.contains("added") && o["added"].is_number() ? o["added"].get<long long>() : 0;
    return t;
}

// Runs a custom tool in QuickJS: no system modules, nothing of this computer but the http object,
// limited to the hosts the person approved (Scripts.kt, in Rhino on the phone).
struct JsRun {
    const CustomTool * tool;
    std::chrono::steady_clock::time_point deadline;
    int requests = 0;
    std::string log;
    bool time_up = false;
};

int js_interrupt(JSRuntime *, void * opaque) {
    auto * r = (JsRun *) opaque;
    if (std::chrono::steady_clock::now() > r->deadline) {
        r->time_up = true;
        return 1;
    }
    return 0;
}

std::string js_to_string(JSContext * ctx, JSValueConst v) {
    size_t len = 0;
    const char * s = JS_ToCStringLen(ctx, &len, v);
    if (!s) return {};
    std::string o(s, len);
    JS_FreeCString(ctx, s);
    return o;
}

std::string js_stringify(JSContext * ctx, JSValueConst v) {
    JSValue s = JS_JSONStringify(ctx, v, JS_UNDEFINED, JS_UNDEFINED);
    if (JS_IsException(s)) {
        JS_FreeValue(ctx, s);
        return {};
    }
    if (JS_IsUndefined(s)) {
        JS_FreeValue(ctx, s);
        return "(no result)";
    }
    std::string o = js_to_string(ctx, s);
    JS_FreeValue(ctx, s);
    return o;
}

std::string js_exception_text(JSContext * ctx) {
    JSValue e = JS_GetException(ctx);
    std::string msg = js_to_string(ctx, e);
    if (JS_IsObject(e)) {
        JSValue m = JS_GetPropertyStr(ctx, e, "message");
        if (JS_IsString(m)) msg = js_to_string(ctx, m);
        JS_FreeValue(ctx, m);
    }
    JS_FreeValue(ctx, e);
    return msg;
}

JSValue js_http(JSContext * ctx, JSValueConst, int argc, JSValueConst * argv, int magic) {
    auto * r = (JsRun *) JS_GetContextOpaque(ctx);
    const bool post = magic == 1;
    auto refuse = [&](const std::string & m) { return JS_ThrowInternalError(ctx, "%s", m.c_str()); };
    if (++r->requests > 8) return refuse("more than 8 requests in one run");
    if (std::chrono::steady_clock::now() > r->deadline) {
        r->time_up = true;
        return JS_ThrowInternalError(ctx, "%s", "the tool ran out of time");
    }
    const std::string url = argc > 0 ? js_to_string(ctx, argv[0]) : std::string();
    const Url u = parse_url(url);
    if (!u.ok) return refuse("not a URL: " + url);
    if (u.scheme != "https" && u.scheme != "http") return refuse("only http and https: " + url);
    if (!r->tool->allows(u.host)) {
        std::string hs;
        for (size_t i = 0; i < r->tool->hosts.size(); ++i) hs += (i ? ", " : "") + r->tool->hosts[i];
        return refuse(u.host + " is not one of this tool's approved hosts (" + hs + ")");
    }
    Request req;
    req.url = url;
    req.limit = 1'000'000;
    const CustomTool * tool = r->tool;
    req.host_allowed = [tool](const std::string & h) { return tool->allows(h); };
    int header_index = 1;
    if (post) {
        req.method = "POST";
        req.has_body = true;
        if (argc > 1 && !JS_IsUndefined(argv[1])) {
            if (JS_IsObject(argv[1])) req.body = js_stringify(ctx, argv[1]);
            else req.body = js_to_string(ctx, argv[1]);
        }
        if (argc > 2 && !JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2])) req.content_type = js_to_string(ctx, argv[2]);
        header_index = 3;
    }
    if (argc > header_index && JS_IsObject(argv[header_index])) {
        JSPropertyEnum * tab = nullptr;
        uint32_t len = 0;
        if (JS_GetOwnPropertyNames(ctx, &tab, &len, argv[header_index], JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
            for (uint32_t i = 0; i < len; ++i) {
                const char * k = JS_AtomToCString(ctx, tab[i].atom);
                JSValue v = JS_GetProperty(ctx, argv[header_index], tab[i].atom);
                const std::string key = k ? k : "";
                if (k) JS_FreeCString(ctx, k);
                if (lower(key) != "host" && lower(key) != "content-length") req.headers.push_back({key, js_to_string(ctx, v)});
                JS_FreeValue(ctx, v);
            }
            js_free(ctx, tab);
        }
    }
    Page p;
    try {
        p = http_request(req);
    } catch (const std::exception & e) {
        return refuse("request to " + u.host + " failed: " + e.what());
    }
    const Url fin = parse_url(p.url);
    if (fin.ok && !tool->allows(fin.host)) return refuse(url + " redirected to " + fin.host + ", which is not an approved host");
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "status", JS_NewInt32(ctx, p.code));
    JS_SetPropertyStr(ctx, o, "ok", JS_NewBool(ctx, p.code >= 200 && p.code <= 299));
    JS_SetPropertyStr(ctx, o, "body", JS_NewStringLen(ctx, p.body.data(), p.body.size()));
    JS_SetPropertyStr(ctx, o, "url", JS_NewString(ctx, p.url.c_str()));
    return o;
}

JSValue js_log(JSContext * ctx, JSValueConst, int argc, JSValueConst * argv) {
    auto * r = (JsRun *) JS_GetContextOpaque(ctx);
    if (r->log.size() < 2'000) {
        for (int i = 0; i < argc; ++i) r->log += (i ? " " : "") + js_to_string(ctx, argv[i]);
        r->log += "\n";
    }
    return JS_UNDEFINED;
}

std::string cap_result(std::string s) {
    if (s.size() > 12'000) s = utf8_cut(s, 12'000) + "\n[... cut at 12000 characters]";
    return s;
}

// Null when the code parses and defines run(args); else why not.
std::string check_script(const std::string & code) {
    JSRuntime * rt = JS_NewRuntime();
    JS_SetMemoryLimit(rt, 64u << 20);
    JSContext * ctx = JS_NewContext(rt);
    std::string why;
    JSValue v = JS_Eval(ctx, code.c_str(), code.size(), "tool", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        why = "the code does not run: " + js_exception_text(ctx);
    } else {
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue run = JS_GetPropertyStr(ctx, g, "run");
        if (!JS_IsFunction(ctx, run)) why = "the code must define function run(args)";
        JS_FreeValue(ctx, run);
        JS_FreeValue(ctx, g);
    }
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return why;
}

ToolResult run_script(const CustomTool & tool, const json & args) {
    JsRun r;
    r.tool = &tool;
    r.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(25'000);
    JSRuntime * rt = JS_NewRuntime();
    JS_SetMemoryLimit(rt, 64u << 20);
    JS_SetMaxStackSize(rt, 2u << 20);
    JS_SetInterruptHandler(rt, js_interrupt, &r);
    JSContext * ctx = JS_NewContext(rt);
    JS_SetContextOpaque(ctx, &r);
    ToolResult result{false, ""};
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue http = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, http, "get", JS_NewCFunctionMagic(ctx, js_http, "get", 2, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, http, "post", JS_NewCFunctionMagic(ctx, js_http, "post", 4, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, g, "http", http);
    JS_SetPropertyStr(ctx, g, "log", JS_NewCFunction(ctx, js_log, "log", 1));
    auto failed = [&](const std::string & why) {
        std::string t = "Error in " + tool.name + ": " + why;
        if (!r.log.empty()) t += "\nLog:\n" + r.log;
        return ToolResult{false, cap_result(t)};
    };
    JSValue v = JS_Eval(ctx, tool.code.c_str(), tool.code.size(), tool.name.c_str(), JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        const std::string why = js_exception_text(ctx);
        result = r.time_up ? ToolResult{false, "Error: the tool ran out of time."} : failed(why);
    } else {
        JSValue run = JS_GetPropertyStr(ctx, g, "run");
        if (!JS_IsFunction(ctx, run)) {
            result = {false, "Error: the tool's code defines no function run(args)."};
        } else {
            const std::string a = args.dump();
            JSValue ja = JS_ParseJSON(ctx, a.c_str(), a.size(), "args");
            JSValue ret = JS_Call(ctx, run, JS_UNDEFINED, 1, &ja);
            JS_FreeValue(ctx, ja);
            if (JS_IsException(ret)) {
                const std::string why = js_exception_text(ctx);
                result = r.time_up ? ToolResult{false, "Error: the tool ran out of time."} : failed(why);
            } else if (JS_IsUndefined(ret) || JS_IsNull(ret)) {
                result = {true, "(the tool returned nothing)"};
            } else if (JS_IsObject(ret)) {
                result = {true, cap_result(js_stringify(ctx, ret))};
            } else {
                result = {true, cap_result(js_to_string(ctx, ret))};
            }
            JS_FreeValue(ctx, ret);
        }
        JS_FreeValue(ctx, run);
    }
    JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return result;
}

// ---------------------------------------------------------------- settings (ToolPrefs)

struct Prefs {
    bool master = true;
    bool web = true;
    bool device = true;
    bool location = false;
    bool calendar = false;
    bool clipboard = false;
    bool custom = true;
    std::string provider = "duckduckgo";
    std::string brave_key, tavily_key, searx_url;

    json to_json() const {
        return json{{"master", master}, {"web", web}, {"device", device}, {"location", location}, {"calendar", calendar},
                    {"clipboard", clipboard}, {"custom", custom}, {"provider", provider}, {"braveKey", brave_key},
                    {"tavilyKey", tavily_key}, {"searxUrl", searx_url}};
    }
    void from_json(const json & j) {
        if (!j.is_object()) return;
        auto b = [&](const char * k, bool & v) { if (j.contains(k) && j[k].is_boolean()) v = j[k].get<bool>(); };
        b("master", master); b("web", web); b("device", device); b("location", location);
        b("calendar", calendar); b("clipboard", clipboard); b("custom", custom);
        const std::string p = json_str(j, "provider");
        if (known_provider(p)) provider = p;
        brave_key = json_str(j, "braveKey");
        tavily_key = json_str(j, "tavilyKey");
        searx_url = json_str(j, "searxUrl");
    }
    bool on(const std::string & key) const {
        if (key == "web") return web;
        if (key == "device") return device;
        if (key == "location") return location;
        if (key == "calendar") return calendar;
        if (key == "clipboard") return clipboard;
        if (key == "custom") return custom;
        return false;
    }
};

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string random_key() {
    std::random_device rd;
    std::string o;
    static const char * hex = "0123456789abcdef";
    for (int i = 0; i < 24; ++i) {
        unsigned v = rd();
        o += hex[(v >> 4) & 15];
        o += hex[v & 15];
    }
    return o;
}

// ---------------------------------------------------------------- the server

struct Ask {
    long long id = 0;
    CustomTool tool;
    bool replaces = false;
    CustomTool old;
    std::string origin;
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    bool yes = false;
};

} // namespace

struct ToolServer::Impl {
    std::string data_dir;
    Notify notify;
    mutable std::mutex m;
    Prefs prefs;
    httplib::Server svr;
    std::thread thread;
    int port = 0;
    std::string key;
    std::atomic<long long> next_ask{0};
    std::shared_ptr<Ask> ask;
    images::ImageGen * image_gen = nullptr;
#ifdef _WIN32
    std::unique_ptr<WebViewFetcher> browser;
#endif

    fs::path prefs_path() const { return fs::u8path(data_dir) / "vocalmoe_tools.json"; }
    fs::path tools_dir() const { return fs::u8path(data_dir) / "vocalmoe_tools"; }
    fs::path mcp_path() const { return fs::u8path(data_dir) / "mcp.json"; }

    void load_prefs() {
        const std::string s = read_file(prefs_path());
        if (!s.empty()) prefs.from_json(parse_json(s));
    }

    std::vector<CustomTool> all_tools() const {
        std::vector<CustomTool> out;
        std::error_code ec;
        if (!fs::is_directory(tools_dir(), ec)) return out;
        for (const auto & e : fs::directory_iterator(tools_dir(), ec)) {
            if (e.path().extension() != ".json") continue;
            try {
                out.push_back(parse_custom(json::parse(read_file(e.path())), ""));
            } catch (...) {
            }
        }
        std::sort(out.begin(), out.end(), [](const CustomTool & a, const CustomTool & b) { return a.name < b.name; });
        return out;
    }

    const CustomTool * find(const std::vector<CustomTool> & all, const std::string & name) const {
        for (const auto & t : all)
            if (t.name == name) return &t;
        return nullptr;
    }

    void save_tool(const CustomTool & t) {
        write_file(tools_dir() / (t.name + ".json"), t.to_json().dump(2));
    }


    json list() {
        json out = json::array();
        std::lock_guard<std::mutex> lk(m);
        auto prop = [](const char * type, const char * d) { return json{{"type", type}, {"description", d}}; };
        auto tool = [](const char * name, const char * d, json props, std::vector<std::string> req) {
            return json{{"name", name}, {"description", d},
                        {"inputSchema", {{"type", "object"}, {"properties", props}, {"required", req}}}};
        };
        // Local image generation has its own switch (Settings > Image generation).
        if (image_gen && image_gen->enabled())
            out.push_back(tool("generate_image",
                               "Generate an image from a text description with the local image model on this computer. "
                               "The image is shown to the person in the chat and saved on this computer; you cannot see it. "
                               "Describe the image in detail in English.",
                               {{"prompt", prop("string", "What the image should show, or how to change the reference image")},
                                {"reference_file", prop("string", "Optional: the bare file name of an image saved earlier "
                                                                  "(img-....png) to edit instead of drawing a new one")}},
                               {"prompt"}));
        if (!prefs.master) return out;
        if (prefs.web) {
            out.push_back(tool("web_search",
                               "Search the web. Returns the top results, each with title, URL and snippet. Read one in full with web_fetch.",
                               {{"query", prop("string", "What to search for")},
                                {"max_results", prop("integer", "How many results, 1 to 10 (default 6)")}},
                               {"query"}));
            out.push_back(tool("web_fetch", "Read a web page as plain text.",
                               {{"url", prop("string", "The page's http or https URL")},
                                {"max_chars", prop("integer", "Most characters to return, 500 to 10000 (default 6000)")}},
                               {"url"}));
            out.push_back(tool(
                "browser_open",
                "Open or navigate the live interactive browser window to a URL so the user can view it, click links, and scroll in chat. Stays open across turns until closed. Then use browser_click, browser_type and browser_scroll to act on the page, and call browser_read whenever the user asks you to look at, see, or read the current browser page. Use browser_save_image to save an image from the page and show it in chat.",
                {{"url", prop("string", "The page's http or https URL")}},
                {"url"}));
            out.push_back(tool(
                "browser_read",
                "Read the currently open interactive browser page (URL, title, viewport size, readable text, and a screenshot when vision is enabled). Call this whenever the user says look, see this, read this, or taps Look. Use browser_click, browser_type and browser_scroll to act on the page, and browser_save_image to save an image from the page and show it in chat. Give selector to read only one element and its links.",
                {{"max_chars", prop("integer", "Most characters of page text to return, 500 to 10000 (default 6000)")},
                 {"selector", prop("string", "Optional CSS selector; read only the first matching element's text and links. Omit to read the whole page.")}},
                {}));
            out.push_back(tool(
                "browser_click",
                "Click in the live interactive browser opened by browser_open. Target an element by CSS selector or visible text, or by x and y in CSS pixels of the viewport. Returns the page URL, title, viewport size and a screenshot when vision is enabled.",
                {{"selector", prop("string", "CSS selector of the element to click")},
                 {"text", prop("string", "Visible text, aria-label or placeholder of the link, button or other clickable element")},
                 {"x", prop("number", "Horizontal CSS pixel coordinate in the viewport")},
                 {"y", prop("number", "Vertical CSS pixel coordinate in the viewport")},
                 {"button", prop("string", "left (default), right or middle")},
                 {"double_click", prop("boolean", "Double-click instead of a single click (default false)")}},
                {}));
            out.push_back(tool(
                "browser_type",
                "Type text or press a key in the live interactive browser opened by browser_open. Optionally focus an element first by CSS selector or x and y. Returns the page URL, title, viewport size and a screenshot when vision is enabled.",
                {{"text", prop("string", "Text to type into the focused element")},
                 {"selector", prop("string", "CSS selector of the element to click and focus first")},
                 {"x", prop("number", "Horizontal CSS pixel coordinate to click and focus first")},
                 {"y", prop("number", "Vertical CSS pixel coordinate to click and focus first")},
                 {"clear", prop("boolean", "Select all and delete the field's current contents before typing (default false)")},
                 {"press_enter", prop("boolean", "Press Enter after typing (default false)")},
                 {"key", prop("string", "Special key to press after typing: Enter, Tab, Escape, Backspace, ArrowDown, ArrowUp, ArrowLeft, ArrowRight or Space")}},
                {}));
            out.push_back(tool(
                "browser_scroll",
                "Scroll the live interactive browser opened by browser_open. Returns the page URL, title, viewport size and a screenshot when vision is enabled.",
                {{"direction", prop("string", "down (default), up, left or right")},
                 {"amount", prop("integer", "Pixels to scroll, 50 to 4000 (default 500)")},
                 {"delta_x", prop("number", "Horizontal scroll in pixels (positive right); overrides direction and amount")},
                 {"delta_y", prop("number", "Vertical scroll in pixels (positive down); overrides direction and amount")},
                 {"x", prop("number", "Horizontal CSS pixel coordinate to scroll at (default viewport center)")},
                 {"y", prop("number", "Vertical CSS pixel coordinate to scroll at (default viewport center)")}},
                {}));
            out.push_back(tool(
                "browser_save_image",
                "Save an image from the live interactive browser opened by browser_open and show it inline in the chat. Target an image by CSS selector, by text or alt (its alt, title, aria-label or nearby caption), or by x and y in CSS pixels of the viewport (an image or background image). If several targets are given, selector is used first, then alt or text, then coordinates. Returns the image dimensions, source and saved path.",
                {{"selector", prop("string", "CSS selector of the image or of an element containing it")},
                 {"text", prop("string", "Text matching the image's alt, title, aria-label or nearby caption")},
                 {"alt", prop("string", "Alternative text or caption describing the image")},
                 {"x", prop("number", "Horizontal CSS pixel coordinate in the viewport")},
                 {"y", prop("number", "Vertical CSS pixel coordinate in the viewport")}},
                {}));
        }
        if (prefs.device)
            out.push_back(tool("device_info",
                               "This computer: model, chip, Windows version, memory, storage, battery, local date and time.",
                               json::object(), {}));
        if (prefs.location)
            out.push_back(tool("get_location", "The computer's current location: coordinates.", json::object(), {}));


        if (prefs.calendar)
            out.push_back(tool("calendar_events", "Events in the computer's calendar (read-only).",
                               {{"days_ahead", prop("integer", "Days from now to include (default 7)")},
                                {"days_back", prop("integer", "Past days to include (default 0)")},
                                {"query", prop("string", "Only events whose title or place contains this")}},
                               {}));
        if (prefs.clipboard) out.push_back(tool("read_clipboard", "The text the person copied last.", json::object(), {}));
        if (prefs.custom) {
            out.push_back(tool("tool_catalog", "List ready-made tools that install_tool can add (weather, currency, market quotes, ...).",
                               {{"query", prop("string", "Words to filter by (optional)")}}, {}));
            out.push_back(tool("install_tool", "Add a tool from the URL of its JSON definition (see tool_catalog). The person approves it first.",
                               {{"url", prop("string", "The tool's JSON URL")}}, {"url"}));


            out.push_back(tool("create_tool",
                               "Write a new tool in JavaScript; the person approves it, then you call it by its name. The code defines "
                               "function run(args) returning a string or object. Only http.get(url, headers) and "
                               "http.post(url, body, contentType, headers) reach the internet, each returning {status, ok, body}; "
                               "JSON.parse the body. No fetch, async, require or DOM.",
                               {{"name", prop("string", "lowercase_with_underscores")},
                                {"description", prop("string", "What it does and returns")},
                                {"parameters", prop("object", "JSON Schema of its arguments")},
                                {"hosts", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Hosts it may call, like api.example.com"}}},
                                {"code", prop("string", "The JavaScript")}},
                               {"name", "description", "code"}));
            for (const CustomTool & t : all_tools())
                if (t.enabled) out.push_back(t.schema());
        }
        return out;
    }


    // Asks the person, through the page, and waits (ToolApprovals). 1 yes, 0 no, -1 no answer in time.
    int ask_person(const CustomTool & t, const CustomTool * old, const std::string & origin) {
        auto a = std::make_shared<Ask>();
        a->id = ++next_ask;
        a->tool = t;
        a->replaces = old != nullptr;
        if (old) a->old = *old;
        a->origin = origin;
        {
            std::lock_guard<std::mutex> lk(m);
            ask = a;
        }
        if (notify) notify();
        int result = -1;
        {
            std::unique_lock<std::mutex> lk(a->m);
            if (a->cv.wait_for(lk, kApprovalTimeout, [&] { return a->done; })) result = a->yes ? 1 : 0;
        }
        {
            std::lock_guard<std::mutex> lk(m);
            if (ask == a) ask.reset();
        }
        if (notify) notify();
        return result;
    }

    ToolResult add_tool(json o, const std::string & origin) {
        CustomTool t;
        try {
            t = parse_custom(o, origin);
        } catch (const std::exception & e) {
            return {false, std::string("Error: ") + e.what() + ". Fix it and try again."};
        }
        const std::string why = check_script(t.code);
        if (!why.empty()) return {false, "Error: " + why + ". Fix it and try again."};
        std::vector<CustomTool> all;
        {
            std::lock_guard<std::mutex> lk(m);
            all = all_tools();
        }
        const CustomTool * old = find(all, t.name);
        if (!old && all.size() >= 50)
            return {false, "Error: there are already 50 tools. The person can delete some in Settings > Tools."};
        const int answer = ask_person(t, old, origin);
        if (answer == 1) {
            t.version = (old ? old->version : 0) + 1;
            t.enabled = true;
            t.added = now_ms();
            t.source = origin;
            std::lock_guard<std::mutex> lk(m);
            save_tool(t);
            return {true, "The person approved it: the tool " + t.name + " is ready. Call it by that name."};
        }
        if (answer == 0) return {false, "The person declined the tool " + t.name + ". Do not add it again; answer without it."};
        return {false, "The person did not answer in time, so the tool " + t.name + " was not added."};
    }


    ToolResult install(const std::string & url_in) {
        const std::string u = trim(url_in);
        if (!starts_with(u, "https://") && !starts_with(u, "http://"))
            return {false, "Error: the url must be an http(s) link to a tool's JSON."};
        Page page;
        try {
            Request r;
            r.url = u;
            r.limit = 200'000;
            page = http_request(r);
        } catch (const std::exception & e) {
            return {false, "Error: could not download " + u + ": " + e.what()};
        }
        if (page.code >= 400) return {false, "Error: HTTP " + std::to_string(page.code) + " from " + u};
        json o = parse_json(page.body);
        if (o.is_discarded() || !o.is_object()) return {false, "Error: " + u + " is not a tool's JSON definition."};
        o.erase("enabled");
        o.erase("added");
        o["source"] = u;
        return add_tool(o, u);
    }

    ToolResult catalog(const std::string & query) {
        Page page;
        try {
            Request r;
            r.url = kCatalogUrl;
            r.limit = 300'000;
            page = http_request(r);
        } catch (const std::exception & e) {
            return {false, std::string("Error: the catalog could not be read: ") + e.what()};
        }
        if (page.code >= 400) return {false, "Error: the catalog answered HTTP " + std::to_string(page.code) + "."};
        json j = parse_json(page.body);
        if (j.is_discarded() || !j.is_object() || !j.contains("tools") || !j["tools"].is_array())
            return {false, "Error: the catalog does not parse."};
        std::vector<std::string> words;
        std::string cur;
        for (char c : lower(query) + " ") {
            if (c == ' ' || c == ',') {
                if (cur.size() > 1) words.push_back(cur);
                cur.clear();
            } else cur += c;
        }
        std::string lines;
        for (const json & o : j["tools"]) {
            if (!o.is_object()) continue;
            const std::string name = json_str(o, "name"), desc = json_str(o, "description");
            bool match = words.empty();
            for (const std::string & w : words)
                if (lower(name).find(w) != std::string::npos || lower(desc).find(w) != std::string::npos) match = true;
            if (!match) continue;
            lines += "- " + name + ": " + desc + "\n  install_tool url: " + json_str(o, "url") + "\n";
        }
        if (lines.empty()) return {true, "No tool in the catalog matches '" + query + "'. You can write one with create_tool."};
        return {true, "Installable tools:\n" + lines.substr(0, lines.size() - 1)};
    }


    ToolResult call(const std::string & name, const json & args) {
        try {
            const json offered = list();
            bool ok = false;
            for (const json & t : offered)
                if (json_str(t, "name") == name) ok = true;
            if (!ok) return {false, "Error: the tool " + name + " is switched off (Settings > Tools) or does not exist."};
            SearchConfig sc;
            {
                std::lock_guard<std::mutex> lk(m);
                sc.provider = prefs.provider;
                sc.brave_key = prefs.brave_key;
                sc.tavily_key = prefs.tavily_key;
                sc.searx_url = prefs.searx_url;
            }
            if (name == "generate_image" && image_gen) {
                // Optional reference_file: a saved image's bare file name, which is then edited.
                std::string temporary;
                std::string reference;
                const std::string ref_file = str_arg(args, "reference_file");
                if (!ref_file.empty()) {
                    try {
                        reference = image_gen->reference(json{{"referenceFile", ref_file}}, temporary);
                    } catch (const std::exception & e) {
                        return {false, std::string("Error: ") + e.what()};
                    }
                }
                const images::Result g = image_gen->generate(str_arg(args, "prompt"), -1, reference);
                images::ImageGen::remove_reference(temporary);
                if (!g.ok) return {false, "Error: " + g.message};
                char secs[32];
                std::snprintf(secs, sizeof secs, "%.0f", g.seconds);
                return {true, "Generated the image in " + std::string(secs) + " s and saved it as " +
                                  (fs::u8path(image_gen->output_dir()) / g.file).u8string() +
                                  ". It is shown to the person in the chat. [[vocalmoe-image:" + g.file + "]]"};
            }
            if (name == "web_search") return web_search(str_arg(args, "query"), int_arg(args, "max_results", 6), sc);
            if (name == "web_fetch") {
#ifdef _WIN32
                return web_fetch(str_arg(args, "url"), int_arg(args, "max_chars", 6000), browser.get());
#else
                return web_fetch(str_arg(args, "url"), int_arg(args, "max_chars", 6000));
#endif
            }
            if (name == "browser_open") {
                if (!browser) return {false, "Error: interactive browser is not available on this platform."};
                std::string url = trim(str_arg(args, "url"));
                if (!url.empty() && url.find("://") == std::string::npos) url = "https://" + url;
                const BrowserPage p = browser->open_live(url);
                if (!p.ok) return {false, "Error: " + p.error};
                std::string msg = "Opened interactive browser at " + p.url;
                if (!p.title.empty()) msg += " (" + p.title + ")";
                msg += ". The user can now click links and scroll in chat; use browser_click, browser_type and browser_scroll to act on the page, and call browser_read when they ask you to look or read the page.";
                return {true, msg};
            }
            if (name == "browser_read") {
                if (!browser) return {false, "Error: interactive browser is not available on this platform."};
                std::string png, selector, why;
                if (args.is_object() && args.contains("selector") && !parse_browser_read(args.dump(), selector, why))
                    return {false, "Error: " + why};
                const BrowserPage p = selector.empty() ? browser->read_live(&png) : browser->read_live(&png, selector);
                if (!p.ok) return {false, "Error: " + p.error};
                const size_t n = (size_t) std::max(500, std::min(10'000, int_arg(args, "max_chars", 6000)));
                std::string text = !selector.empty() ? trim(p.text) : !p.text.empty() ? trim(p.text) : html_to_text(p.html).body;
                if (text.size() > n) text = text.substr(0, n) + "\n...(truncated)";
                std::string out = "URL: " + p.url + "\n";
                if (!p.title.empty()) out += "Title: " + p.title + "\n";
                if (p.viewport_width > 0 && p.viewport_height > 0)
                    out += "Viewport: " + std::to_string(p.viewport_width) + " x " + std::to_string(p.viewport_height) +
                           " CSS px\n";
                out += "\n" + (text.empty() ? std::string("(no readable text on page)") : text);
                if (!png.empty() && !data_dir.empty()) {
                    std::error_code ec;
                    const fs::path img_dir = fs::u8path(data_dir) / "generated_images";
                    fs::create_directories(img_dir, ec);
                    if (!ec) {
                        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::system_clock::now().time_since_epoch())
                                            .count();
                        const std::string fname = "browser-" + std::to_string(ms) + ".png";
                        std::ofstream f(img_dir / fname, std::ios::binary);
                        if (f) {
                            f.write(png.data(), static_cast<std::streamsize>(png.size()));
                            if (f.good()) out += "\n[[vocalmoe-image:" + fname + "]]";
                        }
                    }
                }
                return {true, out};
            }
            if (name == "browser_click" || name == "browser_type" || name == "browser_scroll") {
                if (!browser) return {false, "Error: interactive browser is not available on this platform."};
                const BrowserActionKind kind = name == "browser_click" ? BrowserActionKind::Click
                                               : name == "browser_type" ? BrowserActionKind::Type
                                                                        : BrowserActionKind::Scroll;
                BrowserAction action;
                std::string why;
                if (!parse_browser_action(kind, args.dump(), action, why)) return {false, "Error: " + why};
                const BrowserActionResult a = browser->act_live(action);
                if (!a.ok) return {false, "Error: " + a.error};
                std::string out = a.summary + "\nURL: " + a.url + "\n";
                if (!a.title.empty()) out += "Title: " + a.title + "\n";
                if (a.viewport_width > 0 && a.viewport_height > 0)
                    out += "Viewport: " + std::to_string(a.viewport_width) + " x " + std::to_string(a.viewport_height) +
                           " CSS px\n";
                if (!a.screenshot_png.empty() && !data_dir.empty()) {
                    std::error_code ec;
                    const fs::path img_dir = fs::u8path(data_dir) / "generated_images";
                    fs::create_directories(img_dir, ec);
                    if (!ec) {
                        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::system_clock::now().time_since_epoch())
                                            .count();
                        const std::string fname = "browser-" + std::to_string(ms) + ".png";
                        std::ofstream f(img_dir / fname, std::ios::binary);
                        if (f) {
                            f.write(a.screenshot_png.data(), static_cast<std::streamsize>(a.screenshot_png.size()));
                            if (f.good()) out += "[[vocalmoe-image:" + fname + "]]";
                        }
                    }
                }
                return {true, out};
            }
            if (name == "browser_save_image") {
                if (!browser) return {false, "Error: interactive browser is not available on this platform."};
                BrowserImageRequest request;
                std::string why;
                if (!parse_browser_save_image(args.dump(), request, why)) return {false, "Error: " + why};
                if (data_dir.empty()) return {false, "Error: there is no data folder to save the image in."};
                const BrowserImageResult image = browser->save_image_live(request);
                if (!image.ok) return {false, "Error: " + image.error};
                std::error_code ec;
                const fs::path img_dir = fs::u8path(data_dir) / "generated_images";
                fs::create_directories(img_dir, ec);
                if (ec) return {false, "Error: could not create the folder for saved images."};
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
                std::string fname;
                do {
                    fname = "saved-browser-" + std::to_string(ms++) + ".png";
                } while (fs::exists(img_dir / fname, ec) && !ec);
                const fs::path saved = img_dir / fname;
                std::ofstream f(saved, std::ios::binary);
                if (!f) return {false, "Error: could not save the image."};
                f.write(image.png.data(), static_cast<std::streamsize>(image.png.size()));
                f.close();
                if (!f) {
                    fs::remove(saved, ec);
                    return {false, "Error: could not save the image."};
                }
                // Page-provided text must not introduce another image marker into the chat.
                const auto clean = [](std::string s) {
                    for (char & c : s)
                        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
                    for (size_t at = s.find("[[vocalmoe-image:"); at != std::string::npos;
                         at = s.find("[[vocalmoe-image:", at))
                        s.replace(at, 1, "(");
                    if (s.size() > 2000) {
                        size_t n = 2000;
                        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
                        s = s.substr(0, n) + "...";
                    }
                    return s;
                };
                std::string out = "Saved image (" + std::to_string(image.width) + " x " +
                                  std::to_string(image.height) + " px) from the browser page.\n";
                const std::string prefix = lower(image.url.substr(0, 5));
                out += "Source: " + (prefix == "data:" ? std::string("(embedded data URL)") : clean(image.url)) + "\n";
                if (!image.alt.empty()) out += "Alt/description: " + clean(image.alt) + "\n";
                const auto path = saved.u8string();
                out += "Saved to: " + std::string(path.begin(), path.end()) + "\n";
                out += "[[vocalmoe-image:" + fname + "]]";
                return {true, out};
            }
            if (name == "device_info") return device_info();
            if (name == "get_location") return get_location();
            if (name == "calendar_events")
                return calendar_events(int_arg(args, "days_ahead", 7), int_arg(args, "days_back", 0), str_arg(args, "query"));
            if (name == "read_clipboard") return read_clipboard();
            if (name == "tool_catalog") return catalog(str_arg(args, "query"));
            if (name == "install_tool") return install(str_arg(args, "url"));
            if (name == "create_tool") return add_tool(args, "written by the model in a chat");
            CustomTool t;
            {
                std::lock_guard<std::mutex> lk(m);
                const std::vector<CustomTool> all = all_tools();
                const CustomTool * f = find(all, name);
                if (!f) return {false, "Error: there is no tool " + name};
                t = *f;
            }
            return run_script(t, args);
        } catch (const std::exception & e) {
            return {false, std::string("Error: ") + e.what()};
        }
    }

    json handle(const json & msg) {
        const std::string method = json_str(msg, "method");
        json reply = {{"jsonrpc", "2.0"}, {"id", msg.contains("id") ? msg["id"] : json()}};
        const json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : json::object();
        if (method == "initialize") {
            const std::string pv = json_str(params, "protocolVersion");
            reply["result"] = {{"protocolVersion", pv.empty() ? "2024-11-05" : pv},
                               {"capabilities", {{"tools", json::object()}}},
                               {"serverInfo", {{"name", "vocalmoe-desktop"}, {"version", bmoe::version()}}}};
        } else if (method == "ping") {
            reply["result"] = json::object();
        } else if (method == "tools/list") {
            reply["result"] = {{"tools", list()}};
        } else if (method == "tools/call") {
            const json args = params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : json::object();
            const ToolResult r = call(json_str(params, "name"), args);
            reply["result"] = {{"content", json::array({json{{"type", "text"}, {"text", r.text}}})}, {"isError", !r.ok}};
        } else {
            reply["error"] = {{"code", -32601}, {"message", "method not found: " + method}};
        }
        return reply;
    }


    // Names this server in mcp.json, keeping the other servers the file lists. port 0 removes the entry.
    // Never wipes a malformed mcp.json: delegates to mcp::write_phone_entry which preserves a .bak backup.
    void write_mcp_config(int p) {
        mcp::write_phone_entry(mcp_path(), p, key);
    }

    json state_locked() const {
        json s = prefs.to_json();
        json tools = json::array();
        for (const CustomTool & t : all_tools()) tools.push_back(t.to_json());
        s["tools"] = tools;
        s["approval"] = nullptr;
        if (ask) {
            s["approval"] = {{"id", ask->id}, {"tool", ask->tool.to_json()}, {"origin", ask->origin},
                             {"replaces", ask->replaces ? json(ask->old.version) : json()}};
        }
        std::string mcp_warning;
        s["mcpServers"] = mcp::list_servers(mcp_path(), mcp_warning);
        s["mcpWarning"] = mcp_warning;
        s["hasBackup"] = mcp::has_valid_backup(mcp_path());
        s["running"] = port > 0;
        return s;
    }
};

ToolServer::ToolServer(std::string data_dir, Notify notify, images::ImageGen * image_gen) : impl_(std::make_unique<Impl>()) {
    impl_->data_dir = std::move(data_dir);
#ifdef _WIN32
    impl_->browser = std::make_unique<WebViewFetcher>(impl_->data_dir);
#endif
    impl_->image_gen = image_gen;
    impl_->notify = std::move(notify);
    impl_->load_prefs();
}

ToolServer::~ToolServer() { stop(); }

bool ToolServer::start() {
    Impl & d = *impl_;
    if (d.port > 0) return true;
#ifdef _WIN32
    d.browser->resume();
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    d.key = random_key();
    d.svr.Post("/mcp", [&d](const httplib::Request & req, httplib::Response & res) {
        if (req.get_header_value("Authorization") != "Bearer " + d.key) {
            res.status = 401;
            return;
        }
        if (req.body.size() > kMaxBody) {
            res.status = 413;
            return;
        }
        json msg = parse_json(req.body);
        if (msg.is_discarded() || !msg.is_object()) {
            res.status = 400;
            return;
        }
        if (!msg.contains("id") || msg["id"].is_null()) {
            res.status = 202; // a notification
            return;
        }
        res.set_content(d.handle(msg).dump(), "application/json");
    });
    // Settings > Tools for a browser on the network (bmoe-server's /api/tools/*): the same calls
    // the desktop window's bridge makes, behind the same key as /mcp. Loopback only, as above.
    const auto manage_ok = [&d](const httplib::Request & req, httplib::Response & res) {
        if (req.get_header_value("Authorization") != "Bearer " + d.key) {
            res.status = 401;
            return false;
        }
        return true;
    };
    ToolServer * const owner = this;
    d.svr.Get("/manage/state", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        res.set_content(owner->state().dump(), "application/json");
    });
    // The person's Allow / Decline for a tool the model wants to add (create_tool, install_tool),
    // from a browser: the desktop window answers through its bridge instead.
    d.svr.Post("/manage/answer", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        const json b = parse_json(req.body);
        if (!b.is_object() || !b.contains("id") || !b["id"].is_number_integer() || !b.contains("yes") ||
            !b["yes"].is_boolean()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"message", "expected an id and true or false"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->answer(b["id"].get<long long>(), b["yes"].get<bool>()).dump(), "application/json");
    });
    d.svr.Post("/manage/set", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        try {
            res.set_content(owner->set(parse_json(req.body)).dump(), "application/json");
        } catch (const std::exception & e) {
            res.status = 400;
            res.set_content(json{{"error", e.what()}}.dump(), "application/json");
        }
    });
    d.svr.Post("/manage/import", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (b.is_discarded()) b = json::object();
        const std::string text =
            b.is_object() && b.contains("text") && b["text"].is_string() ? b["text"].get<std::string>() : req.body;
        res.set_content(owner->import_tool(text).dump(), "application/json");
    });
    d.svr.Post("/manage/enable", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (b.is_discarded()) b = json::object();
        if (!b.is_object() || !b.contains("name") || !b["name"].is_string() || !b.contains("on") || !b["on"].is_boolean()) {
            res.status = 400;
            res.set_content(json{{"error", "expected a name and true or false"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->set_enabled(b["name"].get<std::string>(), b["on"].get<bool>()).dump(), "application/json");
    });
    d.svr.Post("/manage/delete", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (b.is_discarded()) b = json::object();
        const std::string name =
            b.is_object() && b.contains("name") && b["name"].is_string() ? b["name"].get<std::string>() : "";
        res.set_content(owner->remove(name).dump(), "application/json");
    });
    d.svr.Post("/manage/code", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (!b.is_object() || !b.contains("name") || !b["name"].is_string() ||
            !b.contains("code") || !b["code"].is_string()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"message", "expected a name and code"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->update_code(b["name"].get<std::string>(), b["code"].get<std::string>()).dump(),
                        "application/json");
    });
    d.svr.Post("/manage/mcp/save", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (b.is_discarded() || !b.is_object()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"message", "expected an MCP server object"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->mcp_save(b).dump(), "application/json");
    });
    d.svr.Post("/manage/mcp/enable", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (!b.is_object() || !b.contains("name") || !b["name"].is_string() ||
            !b.contains("on") || !b["on"].is_boolean()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"message", "expected a name and true or false"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->mcp_enable(b["name"].get<std::string>(), b["on"].get<bool>()).dump(),
                        "application/json");
    });
    d.svr.Post("/manage/mcp/delete", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (!b.is_object() || !b.contains("name") || !b["name"].is_string()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"message", "expected a server name"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->mcp_remove(b["name"].get<std::string>()).dump(), "application/json");
    });
    d.svr.Post("/manage/mcp/upload", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (!b.is_object() || !b.contains("filename") || !b["filename"].is_string() ||
            !b.contains("content") || !b["content"].is_string()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"message", "expected filename and content"}}.dump(), "application/json");
            return;
        }
        res.set_content(owner->mcp_upload_script(b["filename"].get<std::string>(), b["content"].get<std::string>()).dump(),
                        "application/json");
    });
    d.svr.Post("/manage/mcp/open-script", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        const std::string path =
            b.is_object() && b.contains("path") && b["path"].is_string() ? b["path"].get<std::string>() : "";
        res.set_content(owner->mcp_open_script(path).dump(), "application/json");
    });
    d.svr.Get("/manage/mcp", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        res.set_content(owner->mcp_list().dump(), "application/json");
    });
    d.svr.Post("/manage/mcp/restore", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        res.set_content(owner->mcp_restore().dump(), "application/json");
    });
    d.svr.Get("/manage/webview/state", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        res.set_header("Cache-Control", "no-store");
        res.set_content(owner->webview_state().dump(), "application/json");
    });
    d.svr.Get("/manage/webview/frame", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        uint64_t after_seq = 0;
        int wait_ms = 0;
        if (req.has_param("after")) {
            try {
                after_seq = std::stoull(req.get_param_value("after"));
            } catch (...) {
                after_seq = 0;
            }
        }
        if (req.has_param("wait")) {
            try {
                wait_ms = std::stoi(req.get_param_value("wait"));
            } catch (...) {
                wait_ms = 0;
            }
        }
        const RemoteChallengeFrame f = owner->webview_frame(after_seq, wait_ms);
        res.set_header("Cache-Control", "no-store");
        if (!f.active) {
            res.status = 404;
            res.set_content(json{{"active", false}}.dump(), "application/json");
            return;
        }
        if (!f.ok) {
            res.status = 204;
            return;
        }
        res.set_header("X-WebView-Seq", std::to_string(f.seq));
        res.set_header("X-WebView-Session", std::to_string(f.session_id));
        res.set_header("X-WebView-Width", std::to_string(f.width));
        res.set_header("X-WebView-Height", std::to_string(f.height));
        res.set_content(f.bytes, f.content_type);
    });
    d.svr.Post("/manage/webview/input", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (b.is_discarded() || !b.is_object()) {
            res.status = 400;
            res.set_content(json{{"ok", false}, {"error", "expected an input object"}}.dump(), "application/json");
            return;
        }
        json out = owner->webview_input(b);
        if (!out.value("ok", false)) res.status = out.value("status", 400);
        out.erase("status");
        res.set_content(out.dump(), "application/json");
    });
    d.svr.Post("/manage/webview/close", [owner, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        res.set_content(owner->webview_close().dump(), "application/json");
    });
    // /imagine from a client on the network (bmoe-server's POST /api/generated-images/imagine): draws
    // the prompt and keeps the image with the conversation, as the desktop window's /imagine does.
    // Body {conversation, prompt, after, referenceFile?, referenceImage?}; answers {ok, file, seconds, id, after}
    // or {ok: false, message}. With a reference, the image is edited instead of drawn anew (/edit).
    d.svr.Post("/manage/imagine", [&d, manage_ok](const httplib::Request & req, httplib::Response & res) {
        if (!manage_ok(req, res)) return;
        json b = parse_json(req.body);
        if (!b.is_object() || !b.contains("conversation") || !b["conversation"].is_string() ||
            !b.contains("prompt") || !b["prompt"].is_string()) {
            res.status = 400;
            res.set_content(json{{"error", "expected a conversation and a prompt"}}.dump(), "application/json");
            return;
        }
        if (!d.image_gen) {
            res.status = 404;
            res.set_content(json{{"error", "this app has no image generation"}}.dump(), "application/json");
            return;
        }
        const std::string prompt = b["prompt"].get<std::string>();
        // /edit: optional referenceFile or referenceImage names the image to edit (-r).
        std::string temporary;
        std::string reference;
        try {
            reference = d.image_gen->reference(b, temporary);
        } catch (const std::exception & e) {
            res.set_content(json{{"ok", false}, {"message", e.what()}}.dump(), "application/json");
            return;
        }
        const images::Result r = d.image_gen->generate(prompt, -1, reference);
        images::ImageGen::remove_reference(temporary);
        if (!r.ok) {
            res.set_content(json{{"ok", false}, {"message", r.message}}.dump(), "application/json");
            return;
        }
        const json e = d.image_gen->add_chat_image(b["conversation"].get<std::string>(), r.file, prompt,
                                                   b.contains("after") && b["after"].is_string() ? b["after"].get<std::string>() : "");
        res.set_content(json{{"ok", true}, {"file", r.file}, {"seconds", r.seconds}, {"id", e["id"]}, {"after", e["after"]}}.dump(),
                        "application/json");
    });
    d.port = d.svr.bind_to_any_port("127.0.0.1");
    if (d.port <= 0) {
        d.port = 0;
        d.write_mcp_config(0);
        return false;
    }
    d.thread = std::thread([&d] { d.svr.listen_after_bind(); });
    d.svr.wait_until_ready();
    d.write_mcp_config(d.port);
    return true;
}

void ToolServer::stop() {
    Impl & d = *impl_;
    if (d.port <= 0) return;
#ifdef _WIN32
    d.browser->cancel();
#endif
    d.svr.stop();
    if (d.thread.joinable()) d.thread.join();
#ifdef _WIN32
    d.browser->shutdown();
#endif
    d.port = 0;
    d.write_mcp_config(0);
    if (d.ask) {
        std::lock_guard<std::mutex> lk(d.ask->m);
        d.ask->done = true;
        d.ask->yes = false;
        d.ask->cv.notify_all();
    }
}

json ToolServer::state() const {
    std::lock_guard<std::mutex> lk(impl_->m);
    return impl_->state_locked();
}

json ToolServer::set(const json & patch) {
    if (!patch.is_object()) throw std::runtime_error("expected an object of tool settings");
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    Prefs next = d.prefs;
    for (auto it = patch.begin(); it != patch.end(); ++it) {
        const std::string & k = it.key();
        const json & v = it.value();
        bool * b = k == "master" ? &next.master : k == "web" ? &next.web : k == "device" ? &next.device
                 : k == "location" ? &next.location : k == "calendar" ? &next.calendar : k == "clipboard" ? &next.clipboard
                 : k == "custom" ? &next.custom : nullptr;
        if (b) {
            if (!v.is_boolean()) throw std::runtime_error(k + " must be true or false");
            *b = v.get<bool>();
        } else if (k == "provider") {
            const std::string p = v.is_string() ? v.get<std::string>() : "";
            if (p != "duckduckgo" && p != "bing" && p != "yahoo" && p != "startpage" && p != "brave_web" && p != "google" &&
                p != "brave" && p != "tavily" && p != "searxng") throw std::runtime_error("unknown search provider");
            next.provider = p;
        } else if (k == "braveKey" || k == "tavilyKey" || k == "searxUrl") {
            if (!v.is_string()) throw std::runtime_error(k + " must be text");
            (k == "braveKey" ? next.brave_key : k == "tavilyKey" ? next.tavily_key : next.searx_url) = trim(v.get<std::string>());
        }
    }
    d.prefs = next;
    write_file(d.prefs_path(), d.prefs.to_json().dump(2));
    return d.state_locked();
}


json ToolServer::answer(long long id, bool yes) {
    Impl & d = *impl_;
    std::shared_ptr<Ask> a;
    {
        std::lock_guard<std::mutex> lk(d.m);
        a = d.ask;
    }
    if (a && a->id == id) {
        std::lock_guard<std::mutex> lk(a->m);
        a->done = true;
        a->yes = yes;
        a->cv.notify_all();
    }
    return json(true);
}

json ToolServer::import_tool(const std::string & text) {
    Impl & d = *impl_;
    try {
        json o = parse_json(text);
        if (o.is_discarded()) throw Invalid("the file is not a tool's JSON definition");
        CustomTool t = parse_custom(o, "imported from a file");
        const std::string why = check_script(t.code);
        if (!why.empty()) throw Invalid(why);
        if (t.added <= 0) t.added = now_ms();
        std::lock_guard<std::mutex> lk(d.m);
        d.save_tool(t);
        return json{{"ok", true}, {"message", "Imported the tool " + t.name + "."}};
    } catch (const std::exception & e) {
        return json{{"ok", false}, {"message", std::string("Not imported: ") + e.what() + "."}};
    }
}

json ToolServer::set_enabled(const std::string & name, bool on) {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    const std::vector<CustomTool> all = d.all_tools();
    if (const CustomTool * t = d.find(all, name)) {
        CustomTool c = *t;
        c.enabled = on;
        d.save_tool(c);
    }
    return d.state_locked();
}

json ToolServer::remove(const std::string & name) {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    if (!name.empty() && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos) {
        std::error_code ec;
        fs::remove(d.tools_dir() / (name + ".json"), ec);
    }
    return d.state_locked();
}

json ToolServer::update_code(const std::string & name, const std::string & code) {
    Impl & d = *impl_;
    if (trim(code).empty()) return json{{"ok", false}, {"message", "Code cannot be empty."}};
    if (code.size() > 64000) return json{{"ok", false}, {"message", "Code is longer than 64 KB."}};
    const std::string why = check_script(code);
    if (!why.empty()) return json{{"ok", false}, {"message", why}};
    std::lock_guard<std::mutex> lk(d.m);
    const std::vector<CustomTool> all = d.all_tools();
    const CustomTool * found = d.find(all, name);
    if (!found) return json{{"ok", false}, {"message", "No tool named " + name + "."}};
    CustomTool updated = *found;
    updated.code = code;
    updated.version = std::max(1, updated.version) + 1;
    d.save_tool(updated);
    return json{{"ok", true}, {"message", "Saved " + name + "."}, {"state", d.state_locked()}};
}

json ToolServer::mcp_save(const json & req) {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    std::string err;
    if (!mcp::save_server(d.mcp_path(), req, err)) {
        return json{{"ok", false}, {"message", err}, {"state", d.state_locked()}};
    }
    return json{{"ok", true}, {"message", "Saved MCP server."}, {"state", d.state_locked()}};
}

json ToolServer::mcp_enable(const std::string & name, bool on) {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    std::string err;
    if (!mcp::set_server_enabled(d.mcp_path(), name, on, err)) {
        return json{{"ok", false}, {"message", err}, {"state", d.state_locked()}};
    }
    return json{{"ok", true}, {"state", d.state_locked()}};
}

json ToolServer::mcp_remove(const std::string & name) {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    std::string err;
    if (!mcp::delete_server(d.mcp_path(), name, err)) {
        return json{{"ok", false}, {"message", err}, {"state", d.state_locked()}};
    }
    return json{{"ok", true}, {"state", d.state_locked()}};
}

json ToolServer::mcp_list() const {
    const Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    std::string warning;
    json servers = mcp::list_servers(d.mcp_path(), warning);
    return json{{"servers", std::move(servers)}, {"warning", warning}, {"hasBackup", mcp::has_valid_backup(d.mcp_path())}};
}

json ToolServer::mcp_restore() {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    std::string err;
    if (!mcp::restore_backup(d.mcp_path(), err, d.port, d.key)) {
        return json{{"ok", false}, {"message", err}, {"state", d.state_locked()}};
    }
    return json{{"ok", true}, {"message", "Restored previous MCP servers."}, {"state", d.state_locked()}};
}

json ToolServer::webview_state() const {
    const Impl & d = *impl_;
    if (!d.browser) {
        return json{{"active", false}, {"sessionId", 0}, {"url", ""}, {"title", ""},
                    {"reason", ""}, {"viewportWidth", 0}, {"viewportHeight", 0}, {"frameSeq", 0}};
    }
    const RemoteChallengeState s = d.browser->remote_state();
    return json{{"active", s.active},
                {"sessionId", s.session_id},
                {"url", s.url},
                {"title", s.title},
                {"reason", s.reason},
                {"viewportWidth", s.viewport_width},
                {"viewportHeight", s.viewport_height},
                {"frameSeq", s.frame_seq}};
}

RemoteChallengeFrame ToolServer::webview_frame(uint64_t after_seq, int wait_ms) const {
    const Impl & d = *impl_;
    if (!d.browser) return RemoteChallengeFrame{};
    return d.browser->remote_frame(after_seq, wait_ms);
}

json ToolServer::webview_input(const json & req) {
    Impl & d = *impl_;
    if (!d.browser) return json{{"ok", false}, {"status", 404}, {"error", "WebView2 is not available."}};
    RemoteChallengeInput in;
    if (req.contains("type") && req["type"].is_string()) in.type = req["type"].get<std::string>();
    if (req.contains("x") && req["x"].is_number()) in.x = req["x"].get<double>();
    if (req.contains("y") && req["y"].is_number()) in.y = req["y"].get<double>();
    if (req.contains("button") && req["button"].is_string()) in.button = req["button"].get<std::string>();
    if (req.contains("clickCount") && req["clickCount"].is_number_integer()) in.click_count = req["clickCount"].get<int>();
    if (req.contains("deltaX") && req["deltaX"].is_number()) in.delta_x = req["deltaX"].get<double>();
    if (req.contains("deltaY") && req["deltaY"].is_number()) in.delta_y = req["deltaY"].get<double>();
    if (req.contains("width") && req["width"].is_number()) in.width = req["width"].get<double>();
    if (req.contains("height") && req["height"].is_number()) in.height = req["height"].get<double>();
    if (req.contains("text") && req["text"].is_string()) in.text = req["text"].get<std::string>();
    if (req.contains("key") && req["key"].is_string()) in.key = req["key"].get<std::string>();
    if (req.contains("code") && req["code"].is_string()) in.code = req["code"].get<std::string>();
    if (req.contains("windowsVirtualKeyCode") && req["windowsVirtualKeyCode"].is_number_integer()) {
        in.windows_virtual_key_code = req["windowsVirtualKeyCode"].get<int>();
    }
    std::string err;
    if (!d.browser->remote_input(in, err)) {
        const int code = (err.find("active") != std::string::npos) ? 409 : 400;
        return json{{"ok", false}, {"status", code}, {"error", err}};
    }
    return json{{"ok", true}};
}

json ToolServer::webview_close() {
    Impl & d = *impl_;
    if (!d.browser) return json{{"ok", true}, {"wasActive", false}};
    std::string err;
    const bool was_active = d.browser->remote_close(err);
    return json{{"ok", true}, {"wasActive", was_active}};
}

json ToolServer::mcp_upload_script(const std::string & filename, const std::string & content) {
    Impl & d = *impl_;
    std::lock_guard<std::mutex> lk(d.m);
    fs::path saved;
    std::string err;
    if (!mcp::save_uploaded_script(fs::u8path(d.data_dir), filename, content, saved, err)) {
        return json{{"ok", false}, {"message", err}};
    }
    return json{{"ok", true}, {"path", saved.u8string()}, {"message", "Uploaded " + saved.filename().u8string() + "."}};
}

json ToolServer::mcp_open_script(const std::string & path) {
    const std::string p = trim(path);
    if (p.empty()) return json{{"ok", false}, {"message", "No script path specified."}};
    std::error_code ec;
    const fs::path fsp = fs::u8path(p);
    if (!fs::is_regular_file(fsp, ec)) {
        return json{{"ok", false}, {"message", "Script file not found: " + p}};
    }
#ifdef _WIN32
    const std::wstring wpath = fsp.wstring();
    // Use the "edit" verb first so .py / .js / .bat / .ps1 open in an editor instead of executing.
    HINSTANCE r = ShellExecuteW(nullptr, L"edit", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        const std::wstring arg = L"\"" + wpath + L"\"";
        r = ShellExecuteW(nullptr, L"open", L"notepad.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    }
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        return json{{"ok", false}, {"message", "Could not open editor for " + p}};
    }
    return json{{"ok", true}, {"message", "Opened in editor."}};
#else
    return json{{"ok", false}, {"message", "Opening scripts in an external editor is only available on Windows."}};
#endif
}

}
