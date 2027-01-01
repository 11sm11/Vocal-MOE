// Unit tests for the Engram sidecar lookup (core/src/moe/engram_sidecar.h): a Qwen4 model whose
// per-layer n-gram table ships as its own GGUF beside it. Tiny synthetic GGUFs are written here.
//
// Checks are explicit (not <cassert>): the Release build defines NDEBUG, which compiles assert out.

#include "engram_sidecar.h"
#include "gguf_offsets.h"

#include "ggml.h"
#include "gguf.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace bmoe;
namespace fs = std::filesystem;

static int failures = 0;

static void check(bool ok, const std::string & what) {
    if (!ok) ++failures;
    std::printf("%-72s %s\n", what.c_str(), ok ? "ok" : "FAIL");
}

// Writes a GGUF holding `tensors` (each a small F32 tensor).
static void write_gguf(const fs::path & p, const std::vector<std::string> & tensors) {
    fs::create_directories(p.parent_path());
    ggml_init_params ip{/*mem_size=*/ggml_tensor_overhead() * (tensors.size() + 1) + 4096, nullptr, false};
    ggml_context * ctx = ggml_init(ip);
    gguf_context * g = gguf_init_empty();
    for (const std::string & n : tensors) {
        ggml_tensor * t = ggml_new_tensor_2d(ctx, GGML_TYPE_F32, 4, 4);
        ggml_set_name(t, n.c_str());
        gguf_add_tensor(g, t);
    }
    gguf_write_to_file(g, p.string().c_str(), false);
    gguf_free(g);
    ggml_free(ctx);
}

int main() {
    const fs::path root = fs::temp_directory_path() / "bmoe_engram_sidecar_test";
    fs::remove_all(root);

    // The model as published: one file, no table of its own, the sidecar beside it.
    {
        const fs::path d = root / "beside";
        write_gguf(d / "Golden-Q4.gguf", {"token_embd.weight", "blk.0.attn_q.weight"});
        write_gguf(d / "Qwen4-engram-IQ4_NL.gguf_file", {"per_layer_token_embd.weight"});
        write_gguf(d / "mmproj-BF16.gguf", {"v.weight"});
        write_gguf(d / "other.gguf_file", {"something.weight"});
        const std::string got = find_engram_sidecar((d / "Golden-Q4.gguf").string());
        check(fs::path(got).filename().string() == "Qwen4-engram-IQ4_NL.gguf_file", "finds a sibling *engram*.gguf_file");
        const std::vector<std::string> paths = model_load_paths((d / "Golden-Q4.gguf").string());
        check(paths.size() == 2 && paths[0] == (d / "Golden-Q4.gguf").string() && paths[1] == got,
              "load paths are the model, then the sidecar");
    }
    // The sidecar in an engram/ subfolder.
    {
        const fs::path d = root / "sub";
        write_gguf(d / "Golden-Q4.gguf", {"token_embd.weight"});
        write_gguf(d / "engram" / "Qwen4-35B-A3B-engram-IQ4_NL.gguf_file", {"per_layer_token_embd.weight"});
        check(fs::path(find_engram_sidecar((d / "Golden-Q4.gguf").string())).filename() ==
                  "Qwen4-35B-A3B-engram-IQ4_NL.gguf_file",
              "finds the sidecar in an engram/ subfolder");
    }
    // The model renamed to -00001-of-00002 and the sidecar renamed to -00002-of-00002.
    {
        const fs::path d = root / "renamed";
        write_gguf(d / "Golden-Q4-00001-of-00002.gguf", {"token_embd.weight"});
        write_gguf(d / "Golden-Q4-00002-of-00002.gguf", {"per_layer_token_embd.weight"});
        check(fs::path(find_engram_sidecar((d / "Golden-Q4-00001-of-00002.gguf").string())).filename() ==
                  "Golden-Q4-00002-of-00002.gguf",
              "finds a sidecar renamed to the second shard");
    }
    // The model renamed to -00001-of-00002, the sidecar kept under its own name: offsets still read.
    {
        const fs::path d = root / "renamed-model";
        write_gguf(d / "Golden-Q4-00001-of-00002.gguf", {"token_embd.weight"});
        write_gguf(d / "Qwen4-engram-IQ4_NL.gguf_file", {"per_layer_token_embd.weight"});
        check(!find_engram_sidecar((d / "Golden-Q4-00001-of-00002.gguf").string()).empty(),
              "renamed model with the sidecar under its own name: sidecar found");
        check(read_gguf_offsets((d / "Golden-Q4-00001-of-00002.gguf").string().c_str()).ok,
              "renamed model with the sidecar under its own name: offsets read");
    }
    // Unrelated files only: nothing found.
    {
        const fs::path d = root / "none";
        write_gguf(d / "Golden-Q4.gguf", {"token_embd.weight"});
        write_gguf(d / "mmproj-BF16.gguf", {"v.weight"});
        write_gguf(d / "other.gguf_file", {"something.weight"});
        write_gguf(d / "two.gguf_file", {"per_layer_token_embd.weight", "extra.weight"});
        check(find_engram_sidecar((d / "Golden-Q4.gguf").string()).empty(), "skips unrelated files");
        check(model_load_paths((d / "Golden-Q4.gguf").string()).empty(), "no sidecar: load from the model path alone");
        // A real split whose second shard is missing and has no sidecar stays an error.
        const fs::path e = root / "split-missing";
        write_gguf(e / "Real-00001-of-00002.gguf", {"token_embd.weight"});
        check(!read_gguf_offsets((e / "Real-00001-of-00002.gguf").string().c_str()).ok,
              "a split missing its second shard, with no sidecar, still fails");
    }
    // A model that carries the table itself needs no sidecar.
    {
        const fs::path d = root / "inside";
        write_gguf(d / "Full.gguf", {"token_embd.weight", "per_layer_token_embd.weight"});
        write_gguf(d / "Qwen4-engram-IQ4_NL.gguf_file", {"per_layer_token_embd.weight"});
        check(find_engram_sidecar((d / "Full.gguf").string()).empty(), "a model holding the table itself gets no sidecar");
    }

    fs::remove_all(root);
    if (failures) {
        std::printf("\n%d check(s) FAILED\n", failures);
        return 1;
    }
    std::printf("\nall engram sidecar checks passed\n");
    return 0;
}
