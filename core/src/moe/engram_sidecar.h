// Engram sidecars: a Qwen4 model's per-layer n-gram table (`per_layer_token_embd.weight`) can ship
// as its own GGUF beside the model (`*engram*.gguf_file`, in the model's folder or an `engram/`
// subfolder), or renamed to the split convention (`...-00002-of-00002.gguf`). llama.cpp loads such a
// PLE-only file only when it is handed over as an extra shard (llama_model_load_from_splits, as
// `--ple` does); loaded from the model path alone, the model fails with
// "check_tensor_dims: tensor 'per_layer_token_embd.weight' not found".
#pragma once

#include <string>
#include <vector>

struct llama_model;
struct llama_model_params;

namespace bmoe {

// The Engram sidecar that belongs beside `model_path`: a file holding exactly one tensor,
// `per_layer_token_embd.weight`. Empty when the model already carries that tensor itself, or when
// no such file sits in the model's folder or its `engram/` subfolder.
std::string find_engram_sidecar(const std::string & model_path);

// The paths to hand llama_model_load_from_splits for `model_path`: the model, then its sidecar.
// Empty when there is no sidecar, and the caller loads from the model path alone as before.
std::vector<std::string> model_load_paths(const std::string & model_path);

// llama_model_load_from_file, or llama_model_load_from_splits with the sidecar when one is found.
llama_model * load_model_file(const std::string & model_path, const llama_model_params & params);

} // namespace bmoe
