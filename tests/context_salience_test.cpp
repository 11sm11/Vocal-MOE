// Clean-room Stage 1 noise gate + structural anchor compactor (server/context_salience.*).
// Checks are explicit (not <cassert>): Release builds define NDEBUG.

#include "context_salience.h"

#include <cstdio>
#include <string>

using namespace bmoe::server;

static int failures = 0;

static void check(bool ok, const std::string & what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures;
}

static std::string rnd(size_t n, const std::string & alphabet, unsigned seed) {
    unsigned s = seed;
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        out += alphabet[(s >> 16) % alphabet.size()];
    }
    return out;
}

static const std::string B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const std::string HEX = "0123456789abcdef";

static std::string repeat(const std::string & s, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) out += s;
    return out;
}

static std::string wrap(const std::string & s, size_t w) {
    std::string out;
    for (size_t i = 0; i < s.size(); i += w) out += s.substr(i, w) + "\n";
    return out;
}

static std::string prose() {
    return repeat("The quick brown fox jumps over the lazy dog while the sun sets behind the hills.\n", 12);
}

static std::string code() {
    return repeat("export function compute(opts) {\n  const total = opts.size * 2;\n  return total;\n}\n\n", 8);
}

static std::string lockfile() {
    std::string out;
    for (int i = 0; i < 6; ++i)
        out += "    \"node_modules/pkg" + std::to_string(i) + "\": {\n      \"version\": \"1.2.0\",\n      \"integrity\": \"sha512-" +
               rnd(86, B64, i + 1) + "==\"\n    },\n";
    return out;
}

static std::string hexdump() {
    std::string out;
    for (int i = 0; i < 20; ++i) {
        char off[16];
        std::snprintf(off, sizeof off, "%08x", i * 16);
        std::string row = rnd(32, HEX, i + 3);
        out += std::string(off) + "  ";
        for (size_t k = 0; k < row.size(); k += 2) out += row.substr(k, 2) + " ";
        out += " |................|\n";
    }
    return out;
}

static std::string pad_over_threshold(const std::string & s) {
    std::string out = s;
    while (out.size() <= k_salience_threshold_bytes) out += prose();
    return out;
}

int main() {
    // Noise detection
    check(is_noisy_block(lockfile()), "lockfile hashes are noise");
    check(is_noisy_block(wrap(rnd(600, B64, 7), 64)), "base64 blob is noise");
    check(is_noisy_block(hexdump()), "hex dump is noise");
    check(is_noisy_block(rnd(600, HEX, 5)), "long hex run is noise");
    check(is_noisy_block("!function(e,t){\"object\"==typeof exports&&\"undefined\"!=typeof module?t(exports):t(e.Lib={})}(this,function(e){" +
                             repeat("var n=function(e,t){return e.map(function(n){return n*t})};", 12) + "});"),
          "minified JS bundle is noise");
    check(!is_noisy_block(prose()), "prose is not noise");
    check(!is_noisy_block(code()), "clean code is not noise");
    check(!is_noisy_block("# Title\n\nSome markdown text with a list:\n\n- one\n- two\n\n| a | b |\n|---|---|\n| 1 | 2 |\n" + prose()),
          "markdown is not noise");
    check(!is_noisy_block(code() + "const API_KEY = \"550e8400-e29b-41d4-a716-446655440000\";\n"),
          "code with a single UUID constant is not noise");

    // Threshold: small inputs untouched even if noisy
    {
        const std::string small = wrap(rnd(600, B64, 7), 64) + lockfile();
        const SalienceResult r = compact_context(small);
        check(!r.changed && r.text == small, "inputs at or below 8 KB are unchanged");
    }

    // Clean large inputs untouched
    {
        const std::string big = pad_over_threshold(code() + "const API_KEY = \"550e8400-e29b-41d4-a716-446655440000\";\n");
        const SalienceResult r = compact_context(big);
        check(!r.changed && r.text == big, "large clean code stays verbatim");
        const std::string bigp = pad_over_threshold(prose());
        check(compact_context(bigp).text == bigp, "large clean prose stays verbatim");
    }

    // Large input with noise: noise dropped, body + tail kept, note added
    {
        const std::string head = "# Build report\n\nexport function runBuild() {\n}\n\n" + prose();
        const std::string tail = "\n## Conclusion\n\nThe final recency tail sentence stays.\n";
        const std::string big = pad_over_threshold(head) + "\n" + wrap(rnd(1500, B64, 3), 64) + "\n" + prose() + "\n" + lockfile() + tail;
        const SalienceResult r = compact_context(big);
        check(r.changed && r.dropped_blocks == 2, "two noisy blocks dropped");
        check(r.text.find("The final recency tail sentence stays.") != std::string::npos, "recency tail kept");
        check(r.text.find("export function runBuild") != std::string::npos, "clean body kept");
        check(r.text.find(rnd(1500, B64, 3).substr(0, 64)) == std::string::npos, "base64 blob removed");
        check(r.text.find("sha512-") == std::string::npos, "lockfile hashes removed");
        check(r.text.find("[compacted: dropped 2 noisy blocks]") != std::string::npos, "compaction note added");
        check(r.text.size() < big.size(), "compacted text is smaller");
    }

    // Anchors lost with a dropped block are preserved
    {
        const std::string noisy_with_def = "def decode_payload_block(data):\n" + wrap(rnd(1500, B64, 9), 64);
        const std::string big = pad_over_threshold(prose()) + "\n" + noisy_with_def + "\nTail line.\n";
        const SalienceResult r = compact_context(big);
        check(r.changed, "noisy block with a definition dropped");
        check(r.text.find("def decode_payload_block(data):") != std::string::npos, "lost definition preserved as anchor");
    }

    // Numbered read_file output ("N→text")
    {
        std::string numbered;
        int n = 1;
        std::string body = pad_over_threshold(code()) + "\n" + hexdump() + "\nint main() { return 0; }\n";
        size_t i = 0;
        while (i < body.size()) {
            size_t nl = body.find('\n', i);
            std::string line = body.substr(i, nl == std::string::npos ? std::string::npos : nl - i);
            numbered += std::to_string(n++) + "\xE2\x86\x92" + line + "\n";
            if (nl == std::string::npos) break;
            i = nl + 1;
        }
        const SalienceResult r = compact_context(numbered);
        check(r.changed && r.text.find("|................|") == std::string::npos, "hex dump dropped from numbered read_file output");
        check(r.text.find("1\xE2\x86\x92") == 0, "line numbering preserved");
    }

    // Entirely noisy large input is kept
    {
        const std::string all = wrap(rnd(20000, B64, 2), 64);
        const SalienceResult r = compact_context(all);
        check(!r.changed && r.text == all, "all-noise input is kept unchanged");
    }

    std::printf("%s\n", failures ? "FAILED" : "OK");
    return failures ? 1 : 0;
}
