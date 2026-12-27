// LoRA adapters applied to the model a run loads (RunConfig::lora).
#pragma once

#include <string>
#include <vector>

namespace bmoe {

struct LoraEntry {
    std::string file;
    float scale = 1.0f;
};

// Low-rank deltas for some of a model's weights, in a gguf of their own. The base weights stay as
// they are and are still streamed: the graph adds the delta beside each multiplication, so any model
// and any quantization llama.cpp applies an adapter to works here, its routed experts included.
struct LoraConfig {
    static constexpr float scale_max = 10.0f;
    static constexpr float scale_min = -10.0f;

    std::string file;   // empty: no adapter
    float scale = 1.0f; // how strongly it is applied; 1 is what it was trained at, 0 leaves the model as it is
    std::vector<LoraEntry> scaled; // further adapters (--lora-scaled), applied after the single one above

    bool enabled() const { return !file.empty() || !scaled.empty(); }

    std::vector<LoraEntry> entries() const {
        std::vector<LoraEntry> out;
        if (!file.empty()) out.push_back({file, scale});
        out.insert(out.end(), scaled.begin(), scaled.end());
        return out;
    }
};

// FNAME:SCALE,... : the scale follows the last colon, so a Windows drive letter stays in the path.
// Without a scale the adapter is applied at 1. Commas in a path are kept by quoting the entry.
bool parse_lora_scaled(const std::string & text, std::vector<LoraEntry> & out, std::string & err);
std::string format_lora_entry(const LoraEntry & entry);
std::string format_lora_scaled(const std::vector<LoraEntry> & entries);

} // namespace bmoe
