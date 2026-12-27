#include "bmoe/config/lora.h"

#include "params_rows.h"

#include <cctype>
#include <cmath>

namespace bmoe {

bool parse_lora_scaled(const std::string & text, std::vector<LoraEntry> & out, std::string & err) {
    std::vector<LoraEntry> parsed;
    if (text.empty()) {
        out.clear();
        return true;
    }
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            if (!quoted && !field.empty()) {
                field += c;
            } else if (quoted && i + 1 < text.size() && text[i + 1] == '"') {
                field += '"';
                ++i;
            } else {
                quoted = !quoted;
            }
        } else if (c == ',' && !quoted) {
            fields.push_back(field);
            field.clear();
        } else {
            field += c;
        }
    }
    if (quoted) {
        err = "expects FNAME:SCALE: unclosed quote";
        return false;
    }
    fields.push_back(field);

    for (const std::string & item : fields) {
        LoraEntry e;
        const size_t colon = item.find_last_of(':');
        const bool drive = colon == 1 && std::isalpha((unsigned char) item[0]);
        if (colon == std::string::npos || drive) {
            e.file = item;
        } else {
            e.file = item.substr(0, colon);
            const std::string s = item.substr(colon + 1);
            std::string why;
            if (!param_rows::parse_float(s, e.scale, why) || !std::isfinite(e.scale) ||
                e.scale < LoraConfig::scale_min || e.scale > LoraConfig::scale_max) {
                err = "expects FNAME:SCALE with a strength between -10 and 10, got '" + item + "'";
                return false;
            }
        }
        if (e.file.empty()) {
            err = "expects FNAME:SCALE, got '" + item + "'";
            return false;
        }
        parsed.push_back(std::move(e));
    }
    out = std::move(parsed);
    return true;
}

std::string format_lora_entry(const LoraEntry & entry) {
    const std::string item = entry.file + ":" + param_rows::format_float(entry.scale);
    if (item.find(',') == std::string::npos && item.find('"') == std::string::npos) return item;
    std::string quoted = "\"";
    for (char c : item) {
        if (c == '"') quoted += '"';
        quoted += c;
    }
    quoted += '"';
    return quoted;
}

std::string format_lora_scaled(const std::vector<LoraEntry> & entries) {
    std::string out;
    for (const LoraEntry & e : entries) {
        if (!out.empty()) out += ',';
        out += format_lora_entry(e);
    }
    return out;
}

} // namespace bmoe
