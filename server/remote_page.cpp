#include "remote_page.h"

#include "sha256.h"

#include <array>
#include <cstdint>

namespace bmoe::server {

namespace detail {
extern const unsigned char k_remote_page_html[];
extern const std::size_t k_remote_page_html_size;
} // namespace detail

namespace {

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string base64_encode(const uint8_t * data, size_t len) {
    static constexpr char k_tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        const uint32_t a = data[i];
        const uint32_t b = i + 1 < len ? data[i + 1] : 0;
        const uint32_t c = i + 2 < len ? data[i + 2] : 0;
        const uint32_t v = (a << 16) | (b << 8) | c;
        out.push_back(k_tbl[(v >> 18) & 0x3F]);
        out.push_back(k_tbl[(v >> 12) & 0x3F]);
        out.push_back(i + 1 < len ? k_tbl[(v >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < len ? k_tbl[v & 0x3F] : '=');
    }
    return out;
}

std::string hex_to_base64(const std::string & hex) {
    std::array<uint8_t, 32> bytes{};
    for (size_t i = 0; i < bytes.size() && i * 2 + 1 < hex.size(); ++i) {
        const int hi = hex_nibble(hex[i * 2]);
        const int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) break;
        bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return base64_encode(bytes.data(), bytes.size());
}

std::string sha256_csp_source(std::string_view content) {
    Sha256 h;
    h.update(content.data(), content.size());
    return "'sha256-" + hex_to_base64(h.hex_digest()) + "'";
}

std::string collect_tag_hashes(std::string_view html, std::string_view open_tag, std::string_view close_tag) {
    std::string out;
    size_t pos = 0;
    while ((pos = html.find(open_tag, pos)) != std::string_view::npos) {
        const size_t start = pos + open_tag.size();
        const size_t end = html.find(close_tag, start);
        if (end == std::string_view::npos) break;
        if (!out.empty()) out.push_back(' ');
        out += sha256_csp_source(html.substr(start, end - start));
        pos = end + close_tag.size();
    }
    return out;
}

} // namespace

std::string_view remote_page_html() {
    return {reinterpret_cast<const char *>(detail::k_remote_page_html), detail::k_remote_page_html_size};
}

const std::vector<std::pair<std::string, std::string>> & remote_security_headers() {
    static const std::vector<std::pair<std::string, std::string>> h = [] {
        const std::string_view html = remote_page_html();
        const std::string style_hashes = collect_tag_hashes(html, "<style>", "</style>");
        const std::string script_hashes = collect_tag_hashes(html, "<script>", "</script>");
        const std::string script_src = script_hashes.empty() ? "'none'" : script_hashes + " 'self'";
        const std::string style_src = style_hashes.empty() ? "'none'" : style_hashes;
        const std::string csp = "default-src 'none'; script-src " + script_src + "; style-src " + style_src +
                                "; img-src 'self' data: blob:; connect-src 'self'; worker-src 'self'; manifest-src data:; "
                                "object-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
        return std::vector<std::pair<std::string, std::string>>{
            {"Content-Security-Policy", csp},
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "no-referrer"},
            {"X-Frame-Options", "DENY"},
        };
    }();
    return h;
}

} // namespace bmoe::server
