// Clean-room Stage 1 ambient noise gate + structural anchor compactor for large context
// (large pasted prompts, attached text/PDF files, and big workspace read_file outputs).
// Written from scratch; no third-party code.
//
// Only activates above k_salience_threshold_bytes. Below that, and whenever the text holds no
// sustained high-entropy noise, the input is returned byte-for-byte unchanged.
#pragma once

#include <cstddef>
#include <string>

namespace bmoe::server {

// Inputs of this size or smaller are never touched.
inline constexpr size_t k_salience_threshold_bytes = 8 * 1024;

struct SalienceResult {
    std::string text;
    int dropped_blocks = 0;
    bool changed = false;
};

// True when a block of text is mostly high-entropy junk: sustained random/base64/hex/hash runs,
// rows of a hex dump, or a minified single-line JS/CSS bundle.
bool is_noisy_block(const std::string & text);

// Compacts oversized text by dropping sustained noisy blocks (grouped into runs), keeping the
// clean body and the recency tail verbatim, and adding a short "Anchors:" line of structural
// anchors (definitions, headings, labeled values) that were lost with dropped blocks, plus a
// "[compacted: dropped N noisy blocks]" note. Returns the input unchanged when it is at or below
// the threshold, holds no noise, or is entirely noise.
SalienceResult compact_context(const std::string & text, size_t threshold = k_salience_threshold_bytes);

} // namespace bmoe::server
