// The engine's one use of llama.cpp's LoRA API: adapters loaded beside a model and put on every
// context that computes with that model's weights.
#pragma once

#include "bmoe/config/lora.h"

#include "llama.h"

#include <string>
#include <vector>

namespace bmoe::detail {

// Loads the adapters cfg names for model, or leaves out empty where it names none. False with the
// reason when a file is missing or is not an adapter of this model; nothing stays loaded then. Must run
// before any context of model is created: llama.cpp sizes the graph with the adapters the model has.
// The model owns what is loaded and frees it with itself.
bool load_lora_adapters(llama_model * model, const LoraConfig & cfg, std::vector<llama_adapter_lora *> & out,
                        std::string & err);

// Puts the adapters on ctx, a context of the model they were loaded for, each at its own strength.
void apply_lora_adapters(llama_context * ctx, const std::vector<llama_adapter_lora *> & adapters, const LoraConfig & cfg);

} // namespace bmoe::detail
