// Clean-room Stage 1 ambient noise gate + structural anchor compactor. See context_salience.h.

#include "context_salience.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <regex>
#include <set>
#include <vector>

namespace bmoe::server {

namespace {

constexpr size_t k_min_noise_check_chars = 200; // shorter blocks are never noise
constexpr size_t k_min_noisy_run_chars = 200;   // a noisy run must be sustained to be dropped
constexpr size_t k_max_anchors = 24;
constexpr size_t k_max_anchor_chars = 160;
constexpr size_t k_max_anchor_line_chars = 1200;
const char * k_arrow = "\xE2\x86\x92"; // "→" in "N→text" read_file numbering

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }
bool is_alnum(char c) { return std::isalnum((unsigned char) c) != 0; }
bool is_alpha(char c) { return std::isalpha((unsigned char) c) != 0; }
bool is_digit(char c) { return std::isdigit((unsigned char) c) != 0; }
bool is_hex(char c) { return std::isxdigit((unsigned char) c) != 0; }
char lower(char c) { return (char) std::tolower((unsigned char) c); }

std::string trim(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space(s[a])) ++a;
    while (b > a && is_space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split_ws(const std::string & s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && is_space(s[i])) ++i;
        size_t j = i;
        while (j < s.size() && !is_space(s[j])) ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

// Removes a "N→" read_file line-number prefix, if present.
std::string strip_loc(const std::string & line) {
    size_t i = 0;
    while (i < line.size() && is_digit(line[i])) ++i;
    if (i > 0 && line.compare(i, 3, k_arrow) == 0) return line.substr(i + 3);
    return line;
}

double shannon_entropy(const std::string & text) {
    if (text.empty()) return 0.0;
    std::map<char, size_t> counts;
    for (char c : text) ++counts[c];
    double h = 0.0;
    for (const auto & kv : counts) {
        const double p = (double) kv.second / (double) text.size();
        h -= p * std::log2(p);
    }
    return h;
}

// "sha512-", "sha256-", "md5:", "integrity=" ... prefix length, or 0.
size_t hash_prefix_len(const std::string & tok) {
    std::string l;
    for (char c : tok.substr(0, 12)) l += lower(c);
    static const char * names[] = {"sha512", "sha384", "sha256", "sha1", "md5", "blake2b", "blake2", "integrity"};
    for (const char * n : names) {
        const size_t len = std::char_traits<char>::length(n);
        if (l.compare(0, len, n) == 0 && tok.size() > len &&
            (tok[len] == '-' || tok[len] == ':' || tok[len] == '='))
            return len + 1;
    }
    return 0;
}

std::string strip_wrapping(const std::string & raw) {
    size_t a = 0, b = raw.size();
    auto lead = [](char c) { return c == '"' || c == '\'' || c == '[' || c == '(' || c == '{' || c == '<'; };
    auto tail = [](char c) {
        return c == '"' || c == '\'' || c == ']' || c == ')' || c == '}' || c == '>' || c == '.' || c == ',' || c == ';';
    };
    while (a < b && lead(raw[a])) ++a;
    while (b > a && tail(raw[b - 1])) --b;
    return raw.substr(a, b - a);
}

bool all_of(const std::string & s, bool (*pred)(char)) {
    for (char c : s)
        if (!pred(c)) return false;
    return true;
}

bool base64ish(const std::string & s) {
    for (char c : s)
        if (!(is_alnum(c) || c == '+' || c == '/' || c == '=' || c == '_' || c == '-')) return false;
    return true;
}

bool all_of_alnum(const std::string & s) { return all_of(s, is_alnum); }

bool has_vowel(const std::string & s) {
    for (char c : s) {
        const char l = lower(c);
        if (l == 'a' || l == 'e' || l == 'i' || l == 'o' || l == 'u' || l == 'y') return true;
    }
    return false;
}

// Readable identifiers: words joined by "_"/"-", or camelCase words, with few digits.
bool looks_readable(const std::string & body) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : body) {
        if (c == '_' || c == '-') {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    if (parts.size() >= 2) {
        bool ok = true;
        size_t words = 0;
        for (const std::string & p : parts) {
            size_t letters = 0, digits = 0;
            for (char c : p) (is_digit(c) ? digits : letters)++;
            const bool word_digits = letters > 0 && digits <= 3 && all_of_alnum(p);
            const bool digits_only = all_of(p, is_digit);
            if (!word_digits && !digits_only) ok = false;
            if (all_of(p, is_alpha) && p.size() >= 3 && has_vowel(p)) ++words;
        }
        if (ok && words >= 1 && words + 1 >= parts.size()) return true;
    }
    size_t digits = 0;
    for (char c : body)
        if (is_digit(c)) ++digits;
    size_t trailing_digits = 0;
    while (trailing_digits < body.size() && is_digit(body[body.size() - 1 - trailing_digits])) ++trailing_digits;
    const std::string head = body.substr(0, body.size() - trailing_digits);
    if (trailing_digits <= 3 && digits * 10 < body.size() && !head.empty() && all_of(head, is_alpha)) {
        // camelCase / PascalCase words of 2+ lowercase letters
        size_t words = 0, covered = 0, i = 0;
        while (i < head.size()) {
            size_t j = i;
            if (std::isupper((unsigned char) head[j])) ++j;
            size_t k = j;
            while (k < head.size() && std::islower((unsigned char) head[k])) ++k;
            if (k - j >= 2) {
                ++words;
                covered += k - i;
            }
            i = k > i ? k : i + 1;
        }
        if (words >= 2 && covered * 10 >= head.size() * 8) return true;
    }
    return false;
}

struct TokenStats {
    size_t non_space = 0;
    size_t long_chars = 0;
    size_t random_chars = 0;
    size_t hex_chars = 0;
    size_t word_chars = 0;
    size_t hash_tokens = 0;
    size_t hash_chars = 0;
};

TokenStats classify_tokens(const std::string & text) {
    TokenStats s;
    for (const std::string & raw : split_ws(text)) {
        const std::string tok = strip_wrapping(raw);
        if (tok.empty()) continue;
        s.non_space += tok.size();
        if (tok.size() <= 24 && is_alpha(tok[0])) {
            bool word = true;
            for (char c : tok)
                if (!(is_alpha(c) || c == '\'' || c == '-')) word = false;
            if (word) s.word_chars += tok.size();
        }
        if (tok.size() < 24) continue;
        s.long_chars += tok.size();
        const size_t plen = hash_prefix_len(tok);
        if (plen && tok.size() >= 24) {
            ++s.hash_tokens;
            s.hash_chars += tok.size();
        }
        const std::string body = tok.substr(plen);
        if (body.size() >= 16 && all_of(body, is_hex)) {
            s.hex_chars += tok.size();
            s.random_chars += tok.size();
            continue;
        }
        bool digit = false, letter = false;
        for (char c : body) {
            digit = digit || is_digit(c);
            letter = letter || is_alpha(c);
        }
        if (base64ish(body) && digit && letter && !looks_readable(body)) s.random_chars += tok.size();
        else if (base64ish(body) && plen && body.size() >= 16) s.random_chars += tok.size();
    }
    return s;
}

size_t count_checksum_values(const std::string & t) {
    static const std::regex re(R"(checksum\s*=\s*"[0-9a-fA-F]{32,}")");
    return (size_t) std::distance(std::sregex_iterator(t.begin(), t.end(), re), std::sregex_iterator());
}

struct Line {
    std::string text; // with its line ending
    bool blank = false;
};

std::vector<Line> split_lines(const std::string & text) {
    std::vector<Line> out;
    size_t i = 0;
    while (i < text.size()) {
        const size_t nl = text.find('\n', i);
        const size_t end = nl == std::string::npos ? text.size() : nl + 1;
        Line l;
        l.text = text.substr(i, end - i);
        l.blank = trim(strip_loc(l.text)).empty();
        out.push_back(std::move(l));
        i = end;
    }
    return out;
}

std::string content_of(const std::vector<Line> & lines, size_t a, size_t b) {
    std::string out;
    for (size_t i = a; i < b; ++i) {
        out += strip_loc(lines[i].text);
    }
    return out;
}

// --- structural anchors -------------------------------------------------------------------

std::string collapse_ws(const std::string & s) {
    std::string out;
    bool space = false;
    for (char c : trim(s)) {
        if (is_space(c)) {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

// Cuts at a UTF-8 boundary.
std::string clip_anchor(const std::string & s) {
    std::string one = collapse_ws(s);
    if (one.size() <= k_max_anchor_chars) return one;
    size_t cut = k_max_anchor_chars - 3;
    while (cut > 0 && ((unsigned char) one[cut] & 0xC0) == 0x80) --cut;
    return one.substr(0, cut) + "\xE2\x80\xA6";
}

const std::vector<std::regex> & def_patterns() {
    static const std::vector<std::regex> pats = {
        std::regex(R"(^\s*(export\s+)?(default\s+)?(async\s+)?function\s*\*?\s*[A-Za-z_$][\w$]*)"),
        std::regex(R"(^\s*(export\s+)?(default\s+)?(abstract\s+)?class\s+[A-Za-z_$][\w$]*)"),
        std::regex(R"(^\s*(export\s+)?(declare\s+)?(interface|type|enum|namespace)\s+[A-Za-z_$][\w$]*)"),
        std::regex(R"(^(export\s+)?(const|let|var)\s+[A-Za-z_$][\w$]*\s*(:[^=]+)?=)"),
        std::regex(R"(^\s*(export\s+)?const\s+[A-Z][A-Z0-9_]{2,}\s*(:[^=]+)?=)"),
        std::regex(R"(^\s*(async\s+)?def\s+[A-Za-z_]\w*\s*\()"),
        std::regex(R"(^[A-Z][A-Z0-9_]{2,}\s*(:[^=]+)?=[^=])"),
        std::regex(R"(^\s*(pub(\([^)]*\))?\s+)?(async\s+)?(unsafe\s+)?fn\s+[A-Za-z_]\w*)"),
        std::regex(R"(^\s*(pub(\([^)]*\))?\s+)?(struct|enum|trait|impl|mod)\b)"),
        std::regex(R"(^\s*(pub(\([^)]*\))?\s+)?(const|static)\s+[A-Za-z_]\w*\s*:)"),
        std::regex(R"(^func\s+(\([^)]*\)\s*)?[A-Za-z_]\w*\s*\()"),
        std::regex(R"(^type\s+[A-Za-z_]\w*\s+(struct|interface)\b)"),
        std::regex(R"(^\s*#\s*define\s+[A-Za-z_]\w*)"),
        std::regex(R"(^\s*(template\s*<[^>]*>\s*)?(struct|enum( class)?)\s+[A-Za-z_]\w*)"),
        std::regex(R"(^\s*([A-Za-z_][\w:<>,*&\s]*\s+)?[*&]?[A-Za-z_][\w:]*\s*\([^;]*\)\s*(const\s*)?(noexcept\s*)?\{\s*$)"),
    };
    return pats;
}

bool is_control(const std::string & t) {
    static const std::regex re(R"(^(if|for|while|switch|return|else|catch|sizeof)\b)");
    return std::regex_search(t, re);
}

std::vector<std::string> extract_anchors(const std::string & text) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    const std::vector<Line> lines = split_lines(text);
    static const std::regex md(R"(^\s{0,3}#{1,6}\s+(\S.*?)\s*#*\s*$)");
    static const std::regex setext(R"(^\s{0,3}(=+|-{3,})\s*$)");
    static const std::regex bullet(R"(^\s*[-*+]\s)");
    static const std::regex label(R"(^\s*([A-Z][A-Za-z][A-Za-z /_-]{1,40}?)\s*:\s+(\S.{0,120})$)");
    auto push = [&](const std::string & v) {
        const std::string t = clip_anchor(v);
        if (t.empty() || !seen.insert(t).second) return;
        out.push_back(t);
    };
    for (size_t i = 0; i < lines.size() && out.size() < k_max_anchors; ++i) {
        std::string line = strip_loc(lines[i].text);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (trim(line).empty() || line.size() > 400) continue;
        std::smatch m;
        if (std::regex_match(line, m, md)) {
            push(m[1].str());
            continue;
        }
        if (i + 1 < lines.size() && std::regex_match(trim(strip_loc(lines[i + 1].text)), setext) &&
            std::any_of(line.begin(), line.end(), is_alpha) && !std::regex_search(line, bullet)) {
            push(line);
            continue;
        }
        if (!is_control(trim(line))) {
            bool def = false;
            for (const std::regex & re : def_patterns())
                if (std::regex_search(line, re)) { def = true; break; }
            if (def) {
                push(line);
                continue;
            }
        }
        if (std::regex_match(line, m, label)) push(m[1].str() + ": " + m[2].str());
    }
    return out;
}

} // namespace

bool is_noisy_block(const std::string & text) {
    const std::string t = trim(text);
    if (t.size() < k_min_noise_check_chars) return false;

    size_t line_count = 0, longest = 0, ws = 0, symbols = 0;
    {
        const std::vector<Line> lines = split_lines(t);
        line_count = std::max<size_t>(1, lines.size());
        for (const Line & l : lines) longest = std::max(longest, trim(l.text).size());
    }
    for (char c : t) {
        if (is_space(c)) ++ws;
        else if (!is_alnum(c)) ++symbols;
    }
    const double ws_ratio = (double) ws / (double) t.size();
    const double symbol_ratio = (double) symbols / (double) t.size();
    if (longest >= 300 && ws_ratio < 0.05 && symbol_ratio >= 0.1 && (double) t.size() / (double) line_count >= 250.0)
        return true;

    const TokenStats st = classify_tokens(t);
    if (st.non_space == 0) return false;
    const double random_ratio = (double) st.random_chars / (double) st.non_space;
    const double long_ratio = (double) st.long_chars / (double) st.non_space;
    const double word_ratio = (double) st.word_chars / (double) st.non_space;
    std::string compact;
    for (char c : t)
        if (!is_space(c)) compact += c;
    const double entropy = shannon_entropy(compact);

    const std::vector<std::string> toks = split_ws(t);
    if (st.hash_tokens >= 3 && (double) st.hash_chars / (double) st.non_space >= 0.3) return true;
    if (count_checksum_values(t) >= 3 && word_ratio < 0.3) return true;

    size_t hex_bytes = 0;
    static const std::regex hex_byte(R"(^(0x)?[0-9a-fA-F]{2,8}:?$)");
    for (const std::string & x : toks)
        if (std::regex_match(x, hex_byte)) ++hex_bytes;
    if (toks.size() >= 40 && (double) hex_bytes / (double) toks.size() >= 0.7 && word_ratio < 0.15) return true;

    if (random_ratio >= 0.5 && long_ratio >= 0.5 && word_ratio < 0.3) {
        const double hex_share = (double) st.hex_chars / (double) std::max<size_t>(1, st.random_chars);
        if (hex_share >= 0.5 ? entropy >= 3.3 : entropy >= 4.5) return true;
    }
    return false;
}

SalienceResult compact_context(const std::string & text, size_t threshold) {
    SalienceResult res;
    res.text = text;
    if (text.size() <= threshold) return res;

    const std::vector<Line> lines = split_lines(text);
    const size_t n = lines.size();

    // Paragraph blocks: runs of non-blank lines.
    struct Block { size_t a, b; bool noisy; };
    std::vector<Block> blocks;
    size_t i = 0;
    while (i < n) {
        if (lines[i].blank) { ++i; continue; }
        size_t j = i;
        while (j < n && !lines[j].blank) ++j;
        blocks.push_back({i, j, is_noisy_block(content_of(lines, i, j))});
        i = j;
    }

    // Single long lines (e.g. a minified bundle or blob between prose lines) inside clean blocks.
    std::vector<bool> drop_line(n, false);
    for (const Block & b : blocks) {
        if (b.noisy) {
            for (size_t k = b.a; k < b.b; ++k) drop_line[k] = true;
            continue;
        }
        for (size_t k = b.a; k < b.b; ++k) {
            const std::string c = strip_loc(lines[k].text);
            if (trim(c).size() >= 300 && is_noisy_block(c)) drop_line[k] = true;
        }
    }

    // Only sustained runs are dropped.
    std::vector<std::pair<size_t, size_t>> runs; // [a, b) line ranges to drop
    i = 0;
    while (i < n) {
        if (!drop_line[i]) { ++i; continue; }
        size_t j = i, chars = 0;
        while (j < n && (drop_line[j] || (lines[j].blank && j + 1 < n && drop_line[j + 1]))) {
            chars += lines[j].text.size();
            ++j;
        }
        if (chars >= k_min_noisy_run_chars) runs.push_back({i, j});
        i = j;
    }
    if (runs.empty()) return res;

    std::vector<bool> dropped(n, false);
    for (const auto & r : runs)
        for (size_t k = r.first; k < r.second; ++k) dropped[k] = true;

    std::string kept, lost;
    for (size_t k = 0; k < n; ++k) (dropped[k] ? lost : kept) += lines[k].text;
    if (trim(kept).empty()) return res; // never drop everything

    // Anchors that were lost with the dropped blocks and are not still present in the kept text.
    std::string anchor_line;
    for (const std::string & a : extract_anchors(lost)) {
        std::string needle = a;
        if (needle.size() >= 3 && needle.compare(needle.size() - 3, 3, "\xE2\x80\xA6") == 0) needle.resize(needle.size() - 3);
        if (kept.find(needle) != std::string::npos) continue;
        const std::string add = (anchor_line.empty() ? "" : " | ") + a;
        if (anchor_line.size() + add.size() > k_max_anchor_line_chars) break;
        anchor_line += add;
    }

    std::string out;
    if (!anchor_line.empty()) out += "[anchors from compacted sections] " + anchor_line + "\n";
    out += kept;
    if (!out.empty() && out.back() != '\n') out += '\n';
    out += "[compacted: dropped " + std::to_string(runs.size()) + (runs.size() == 1 ? " noisy block]" : " noisy blocks]");
    if (!text.empty() && text.back() == '\n') out += '\n';

    res.text = std::move(out);
    res.dropped_blocks = (int) runs.size();
    res.changed = true;
    return res;
}

} // namespace bmoe::server
