#include "engram_sidecar.h"

#include "bmoe/log.h"

#include "gguf.h"
#include "llama.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace bmoe {

namespace {

namespace fs = std::filesystem;

std::string lower(std::string s) {
    for (char & ch : s) ch = (char) std::tolower((unsigned char) ch);
    return s;
}

bool ends_with(const std::string & s, const char * tail) {
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// A file holding exactly one tensor, `per_layer_token_embd.weight`: llama.cpp's own test for a
// PLE-only GGUF. Reads the header only.
bool is_ple_only(const fs::path & p) {
    gguf_init_params gp{};
    gp.no_alloc = true;
    gp.ctx = nullptr;
    gguf_context * g = gguf_init_from_file(p.string().c_str(), gp);
    if (!g) return false;
    const bool ple = gguf_get_n_tensors(g) == 1 && std::strcmp(gguf_get_tensor_name(g, 0), "per_layer_token_embd.weight") == 0;
    gguf_free(g);
    return ple;
}

bool has_ple(const std::string & path) {
    gguf_init_params gp{};
    gp.no_alloc = true;
    gp.ctx = nullptr;
    gguf_context * g = gguf_init_from_file(path.c_str(), gp);
    if (!g) return false;
    const bool has = gguf_find_tensor(g, "per_layer_token_embd.weight") >= 0;
    gguf_free(g);
    return has;
}

void collect(const fs::path & dir, std::vector<fs::path> & out) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (!it->is_regular_file(fec)) continue;
        const std::string name = lower(it->path().filename().string());
        // A sidecar keeps its own extension, or was renamed to a split shard's (`.gguf`).
        if (ends_with(name, ".gguf_file") || ends_with(name, ".gguf"))
            out.push_back(it->path());
    }
}

} // namespace

std::string find_engram_sidecar(const std::string & model_path) {
    if (model_path.empty()) return {};
    const fs::path model(model_path);
    const fs::path dir = model.has_parent_path() ? model.parent_path() : fs::path(".");
    std::vector<fs::path> candidates;
    collect(dir, candidates);
    collect(dir / "engram", candidates);
    // A sidecar renamed to the next shard of a split set (`...-00002-of-00002.gguf`).
    {
        const std::string name = model.filename().string();
        static const size_t tail_len = 5 + 4 + 5 + 5;
        if (name.size() > tail_len + 1) {
            const size_t tail = name.size() - tail_len;
            const std::string low = lower(name);
            if (low[tail - 1] == '-' && low.compare(tail + 5, 4, "-of-") == 0 && low.compare(tail + 14, 5, ".gguf") == 0 &&
                name.substr(tail, 5) == "00001") {
                const int count = std::atoi(name.substr(tail + 9, 5).c_str());
                for (int no = 2; no <= count; ++no) {
                    char t[32];
                    std::snprintf(t, sizeof(t), "-%05d-of-%05d.gguf", no, count);
                    candidates.push_back(dir / (name.substr(0, tail - 1) + t));
                }
            }
        }
    }
    // Prefer a file that says it is an Engram, then the model's own folder.
    std::stable_sort(candidates.begin(), candidates.end(), [](const fs::path & a, const fs::path & b) {
        return (lower(a.filename().string()).find("engram") != std::string::npos) >
               (lower(b.filename().string()).find("engram") != std::string::npos);
    });
    std::error_code ec;
    const fs::path model_canon = fs::weakly_canonical(model, ec);
    std::string found;
    for (const fs::path & c : candidates) {
        if (fs::weakly_canonical(c, ec) == model_canon) continue;
        if (!fs::is_regular_file(c, ec)) continue;
        if (is_ple_only(c)) {
            found = c.string();
            break;
        }
    }
    if (found.empty()) return {};
    // A model that carries the table itself needs no sidecar.
    if (has_ple(model_path)) return {};
    return found;
}

std::vector<std::string> model_load_paths(const std::string & model_path) {
    const std::string side = find_engram_sidecar(model_path);
    if (side.empty()) return {};
    return {model_path, side};
}

llama_model * load_model_file(const std::string & model_path, const llama_model_params & params) {
    const std::vector<std::string> paths = model_load_paths(model_path);
    if (paths.empty()) return llama_model_load_from_file(model_path.c_str(), params);
    log_printf(LogLevel::Info, "engram sidecar: %s", paths[1].c_str());
    const char * c_paths[2] = {paths[0].c_str(), paths[1].c_str()};
    return llama_model_load_from_splits(c_paths, 2, params);
}

} // namespace bmoe
