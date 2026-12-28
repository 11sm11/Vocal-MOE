#pragma once

#include <cctype>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>

namespace bmoe::desktop::tools::html_text {

inline std::string trim(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char) s[a])) ++a;
    while (b > a && std::isspace((unsigned char) s[b - 1])) --b;
    return s.substr(a, b - a);
}

inline std::string lower(std::string s) {
    for (char & c : s) c = (char) std::tolower((unsigned char) c);
    return s;
}

inline std::string utf8_cp(unsigned cp) {
    std::string o;
    if (cp == 0 || cp > 0x10FFFF) return {};
    if (cp < 0x80) o += (char) cp;
    else if (cp < 0x800) {
        o += (char) (0xC0 | (cp >> 6));
        o += (char) (0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        o += (char) (0xE0 | (cp >> 12));
        o += (char) (0x80 | ((cp >> 6) & 0x3F));
        o += (char) (0x80 | (cp & 0x3F));
    } else {
        o += (char) (0xF0 | (cp >> 18));
        o += (char) (0x80 | ((cp >> 12) & 0x3F));
        o += (char) (0x80 | ((cp >> 6) & 0x3F));
        o += (char) (0x80 | (cp & 0x3F));
    }
    return o;
}


inline std::string decode_entities(const std::string & s) {
    static const std::regex re("&(#[0-9]{1,7}|#[xX][0-9a-fA-F]{1,6}|[a-zA-Z]{2,8});");
    static const std::map<std::string, std::string> named = {
        {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}, {"ndash", "–"},
        {"mdash", "—"}, {"hellip", "…"}, {"lsquo", "‘"}, {"rsquo", "’"}, {"ldquo", "“"},
        {"rdquo", "”"}, {"laquo", "«"}, {"raquo", "»"}, {"copy", "©"}, {"reg", "®"},
        {"trade", "™"}, {"deg", "°"}, {"middot", "·"}, {"bull", "•"}, {"euro", "€"},
        {"pound", "£"}, {"times", "×"}, {"eacute", "é"}, {"egrave", "è"}, {"aacute", "á"},
        {"oacute", "ó"}, {"uuml", "ü"}, {"ouml", "ö"}, {"auml", "ä"}};
    std::string o;
    auto last = s.cbegin();
    for (auto it = std::sregex_iterator(s.cbegin(), s.cend(), re); it != std::sregex_iterator(); ++it) {
        o.append(last, (*it)[0].first);
        const std::string e = (*it)[1].str();
        std::string rep = (*it)[0].str();
        try {
            if (e[0] == '#' && (e[1] == 'x' || e[1] == 'X')) {
                std::string u = utf8_cp((unsigned) std::stoul(e.substr(2), nullptr, 16));
                if (!u.empty()) rep = u;
            } else if (e[0] == '#') {
                std::string u = utf8_cp((unsigned) std::stoul(e.substr(1)));
                if (!u.empty()) rep = u;
            } else {
                auto n = named.find(e);
                if (n != named.end()) rep = n->second;
            }
        } catch (...) {
        }
        o += rep;
        last = (*it)[0].second;
    }
    o.append(last, s.cend());
    return o;
}

inline std::string rx_replace(const std::string & s, const std::regex & re, const std::string & with) {
    return std::regex_replace(s, re, with);
}

// Spaces, tabs, nbsp and zero-width spaces collapsed to one space.
inline std::string collapse_spaces(const std::string & s) {
    std::string o;
    bool in = false;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char) s[i];
        size_t len = 1;
        bool space = c == ' ' || c == '\t';
        if (s.compare(i, 2, " ") == 0) { space = true; len = 2; }
        else if (s.compare(i, 3, "​") == 0) { space = true; len = 3; }
        if (space) {
            if (!in) o += ' ';
            in = true;
        } else {
            o.append(s, i, len);
            in = false;
        }
        i += len;
    }
    return o;
}

inline std::string inline_text(const std::string & html) {
    static const std::regex tag("<[^>]+>");
    std::string s = rx_replace(html, tag, "");
    std::string t;
    for (char c : s) t += c == '\n' ? ' ' : c;
    return trim(collapse_spaces(decode_entities(t)));
}

struct Text {
    std::string title, body;
};

struct HtmlTag {
    size_t start = 0, end = 0;
    std::string name;
    bool closing = false, self_closing = false, comment = false;
};

inline bool html_name_char(unsigned char c) {
    return std::isalnum(c) || c == '-' || c == '_' || c == ':';
}

// Finds the next markup token at or after from. A '<' that does not begin markup is plain text.
inline bool next_html_tag(const std::string & s, size_t from, HtmlTag & tag) {
    size_t at = from;
    while ((at = s.find('<', at)) != std::string::npos) {
        tag = HtmlTag{};
        tag.start = at;
        if (s.compare(at, 4, "<!--") == 0) {
            const size_t end = s.find("-->", at + 4);
            tag.comment = true;
            tag.end = end == std::string::npos ? s.size() : end + 3;
            return true;
        }
        size_t i = at + 1;
        if (i < s.size() && s[i] == '/') {
            tag.closing = true;
            ++i;
        }
        const bool declaration = i < s.size() && (s[i] == '!' || s[i] == '?');
        if (!declaration && (i >= s.size() || !std::isalpha((unsigned char) s[i]))) {
            ++at;
            continue;
        }
        const size_t begin = i;
        while (i < s.size() && html_name_char((unsigned char) s[i])) ++i;
        tag.name = lower(s.substr(begin, i - begin));
        char quote = 0;
        bool after_equals = false;
        size_t end = i;
        for (; end < s.size(); ++end) {
            const char c = s[end];
            if (quote) {
                if (c == quote) quote = 0;
                continue;
            }
            if ((c == '"' || c == '\'') && after_equals) {
                quote = c;
                after_equals = false;
            } else if (c == '>') {
                break;
            } else if (c == '=') {
                after_equals = true;
            } else if (!std::isspace((unsigned char) c)) {
                after_equals = false;
            }
        }
        tag.end = end < s.size() ? end + 1 : s.size();
        if (end < s.size() && end > i) {
            size_t last = end - 1;
            while (last > i && std::isspace((unsigned char) s[last])) --last;
            tag.self_closing = s[last] == '/';
        }
        return true;
    }
    return false;
}

inline bool raw_html_tag(const std::string & n) {
    return n == "script" || n == "style" || n == "title";
}

// Finds the end of an element whose opening tag is open. Returns false if it is not closed.
// content_end is the start of the closing tag; end is after it.
inline bool html_element_end(const std::string & s, const HtmlTag & open, size_t & content_end, size_t & end) {
    size_t at = open.end;
    if (raw_html_tag(open.name)) {
        while ((at = s.find('<', at)) != std::string::npos) {
            if (at + 1 < s.size() && s[at + 1] == '/' && at + 2 + open.name.size() <= s.size()) {
                bool same = true;
                for (size_t k = 0; k < open.name.size(); ++k)
                    if ((char) std::tolower((unsigned char) s[at + 2 + k]) != open.name[k]) {
                        same = false;
                        break;
                    }
                const size_t after = at + 2 + open.name.size();
                if (same && (after == s.size() || !html_name_char((unsigned char) s[after]))) {
                    HtmlTag close;
                    if (next_html_tag(s, at, close)) {
                        content_end = at;
                        end = close.end;
                        return true;
                    }
                }
            }
            ++at;
        }
        return false;
    }
    int depth = 1;
    HtmlTag tag;
    while (next_html_tag(s, at, tag)) {
        at = tag.end;
        if (tag.comment) continue;
        if (!tag.closing && !tag.self_closing && raw_html_tag(tag.name) && tag.name != open.name) {
            size_t inner_end = 0, outer_end = 0;
            if (html_element_end(s, tag, inner_end, outer_end)) {
                at = outer_end;
                continue;
            }
            return false;
        }
        if (tag.name != open.name) continue;
        if (tag.closing) {
            if (--depth == 0) {
                content_end = tag.start;
                end = tag.end;
                return true;
            }
        } else if (!tag.self_closing) {
            ++depth;
        }
    }
    return false;
}

inline bool dropped_html_tag(const std::string & n) {
    static const std::set<std::string> names = {"script", "style", "noscript", "svg", "template", "iframe", "head",
                                                "nav", "footer", "aside", "form", "button", "select", "canvas"};
    return names.count(n) != 0;
}

inline std::string strip_html_blocks(const std::string & s) {
    std::string out;
    out.reserve(s.size());
    std::set<std::string> unclosed;
    size_t copied = 0, at = 0;
    HtmlTag tag;
    while (next_html_tag(s, at, tag)) {
        at = tag.end;
        if (tag.comment) {
            out.append(s, copied, tag.start - copied);
            out += ' ';
            copied = tag.end;
            continue;
        }
        if (tag.closing || !dropped_html_tag(tag.name)) continue;
        out.append(s, copied, tag.start - copied);
        out += ' ';
        if (tag.self_closing && tag.name != "script" && tag.name != "style") {
            copied = tag.end;
            continue;
        }
        size_t content_end = 0, end = 0;
        if (!unclosed.count(tag.name) && html_element_end(s, tag, content_end, end)) {
            copied = end;
            at = end;
            continue;
        }
        unclosed.insert(tag.name);
        // Structural wrappers that are not closed end where the body begins (head), or lose only
        // their opening tag so the remaining readable content is kept.
        if (tag.name == "head") {
            size_t body = s.size();
            HtmlTag next;
            size_t p = tag.end;
            while (next_html_tag(s, p, next)) {
                if (!next.comment && !next.closing && next.name == "body") {
                    body = next.start;
                    break;
                }
                p = next.end;
            }
            copied = body;
            at = body;
        } else if (tag.name == "nav" || tag.name == "footer" || tag.name == "aside" || tag.name == "form" ||
                   tag.name == "button" || tag.name == "select") {
            copied = tag.end;
            at = tag.end;
        } else {
            copied = s.size();
            at = s.size();
        }
    }
    if (copied < s.size()) out.append(s, copied, std::string::npos);
    return out;
}

inline std::string normalize_page_text(const std::string & s) {
    std::string out;
    std::istringstream ls(s);
    std::string line;
    int blank = 0;
    while (std::getline(ls, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        line = trim(collapse_spaces(line));
        if (line.empty() || line == "-" || line == "|") {
            ++blank;
            continue;
        }
        if (!out.empty()) out += blank > 1 ? "\n\n" : "\n";
        out += line;
        blank = 0;
    }
    return out;
}

inline Text html_to_text(const std::string & html) {
    Text t;
    {
        size_t at = 0;
        HtmlTag tag;
        while (next_html_tag(html, at, tag)) {
            at = tag.end;
            if (tag.comment || tag.closing) continue;
            if (tag.name == "title" || tag.name == "script" || tag.name == "style" || tag.name == "svg" ||
                tag.name == "template") {
                if (tag.self_closing && !raw_html_tag(tag.name)) continue;
                size_t content_end = 0, end = 0;
                const bool found = html_element_end(html, tag, content_end, end);
                if (tag.name == "title") {
                    const std::string inner = html.substr(tag.end, (found ? content_end : html.size()) - tag.end);
                    std::string plain;
                    size_t p = 0, from = 0;
                    HtmlTag sub;
                    while (next_html_tag(inner, p, sub)) {
                        plain.append(inner, from, sub.start - from);
                        from = p = sub.end;
                    }
                    plain.append(inner, from, std::string::npos);
                    for (char & c : plain)
                        if (c == '\n' || c == '\r') c = ' ';
                    t.title = trim(collapse_spaces(decode_entities(plain)));
                    break;
                }
                if (!found) break;
                at = end;
            }
        }
    }

    // Remove comments, keeping scripts intact until the main content has been selected.
    std::string s;
    s.reserve(html.size());
    {
        size_t at = 0, copied = 0;
        HtmlTag tag;
        while (next_html_tag(html, at, tag)) {
            at = tag.end;
            if (tag.comment) {
                s.append(html, copied, tag.start - copied);
                s += ' ';
                copied = tag.end;
            } else if (!tag.closing && (tag.name == "script" || tag.name == "style")) {
                size_t content_end = 0, end = 0;
                if (html_element_end(html, tag, content_end, end)) at = end;
                else break;
            }
        }
        s.append(html, copied, std::string::npos);
    }

    {
        size_t at = 0;
        HtmlTag tag;
        while (next_html_tag(s, at, tag)) {
            at = tag.end;
            if (tag.closing || tag.comment) continue;
            if (tag.name == "script" || tag.name == "style") {
                size_t content_end = 0, end = 0;
                if (html_element_end(s, tag, content_end, end)) {
                    at = end;
                    continue;
                }
                break;
            }
            if ((tag.name == "main" || tag.name == "article") && !tag.self_closing) {
                size_t content_end = 0, end = 0;
                if (html_element_end(s, tag, content_end, end)) {
                    if (content_end - tag.end > 500) s = s.substr(tag.end, content_end - tag.end);
                    break;
                }
                // An unclosed main or article: use the whole document.
                break;
            }
        }
    }

    s = strip_html_blocks(s);
    std::string out;
    out.reserve(s.size());
    size_t at = 0, copied = 0;
    HtmlTag tag;
    while (next_html_tag(s, at, tag)) {
        out.append(s, copied, tag.start - copied);
        const std::string & n = tag.name;
        if (!tag.closing && n == "br") out += '\n';
        else if (!tag.closing && n == "hr") out += '\n';
        else if (tag.closing && (n == "p" || n == "div" || n == "li" || n == "tr" || n == "section" || n == "article" ||
                                 n == "header" || n == "blockquote" || n == "pre" || n == "table" || n == "ul" ||
                                 n == "ol" || n == "dd" || n == "dt"))
            out += '\n';
        else if (!tag.closing && n == "li") out += "\n- ";
        else if (!tag.closing && n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') out += "\n\n";
        else if (tag.closing && (n == "td" || n == "th")) out += " | ";
        else out += ' ';
        copied = at = tag.end;
    }
    out.append(s, copied, std::string::npos);
    t.body = normalize_page_text(decode_entities(out));
    return t;
}

} // namespace bmoe::desktop::tools::html_text
