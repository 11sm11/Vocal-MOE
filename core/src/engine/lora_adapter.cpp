#include "lora_adapter.h"

#include "llama_log.h"

#include "bmoe/log.h"

#include <cmath>
#include <filesystem>

namespace bmoe::detail {

bool load_lora_adapters(llama_model * model, const LoraConfig & cfg, std::vector<llama_adapter_lora *> & out,
                        std::string & err) {
    out.clear();
    const std::vector<LoraEntry> entries = cfg.entries();
    const auto fail = [&](const std::string & why) {
        for (llama_adapter_lora * a : out) llama_adapter_lora_free(a);
        out.clear();
        err = why;
        return false;
    };
    for (const LoraEntry & e : entries) {
        // dt:open.load.lora
        if (!std::isfinite(e.scale)) return fail("{lora-scaled} has an invalid strength for " + e.file);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::u8path(e.file), ec))
            return fail("{lora-scaled} could not be applied: " + e.file + " was not found or cannot be read");
        LlamaErrorCapture errors;
        llama_adapter_lora * adapter = llama_adapter_lora_init(model, e.file.c_str());
        if (!adapter) {
            const std::string why = errors.first();
            return fail("{lora-scaled} could not be applied: " + e.file +
                        " is not a LoRA adapter made for this model (" +
                        (why.empty() ? std::string("the engine log says what does not match") : why) + ")");
        }
        out.push_back(adapter);
        // Such an adapter is meant to switch on part way through a prompt, at the words it was trained to
        // wait for. Applied from the first token it would answer differently from how it was trained.
        if (llama_adapter_get_alora_n_invocation_tokens(adapter) > 0)
            return fail("{lora-scaled} names an adapter that switches on at a phrase in the prompt, which this engine "
                        "does not do: " + e.file);
        log_printf(LogLevel::Info, "LoRA adapter: %s, scale %g", e.file.c_str(), (double) e.scale);
    }
    return true;
}

void apply_lora_adapters(llama_context * ctx, const std::vector<llama_adapter_lora *> & adapters, const LoraConfig & cfg) {
    if (!ctx || adapters.empty()) return;
    const std::vector<LoraEntry> entries = cfg.entries();
    if (entries.size() != adapters.size()) return;
    std::vector<llama_adapter_lora *> list = adapters;
    std::vector<float> scales;
    for (const LoraEntry & e : entries) scales.push_back(e.scale);
    llama_set_adapters_lora(ctx, list.data(), list.size(), scales.data());
}

} // namespace bmoe::detail
