#include "rag_store.h"

#include "atomic_file.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace bmoe::server {

namespace {

int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

bool read_file_bytes(const std::string & path, std::string & out) {
    std::ifstream f(fs::u8path(path), std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return f.good() || f.eof();
}

std::string sanitize_filename(const std::string & name, const std::string & fallback) {
    if (name.empty()) return fallback;
    size_t pos = name.find_last_of("/\\");
    std::string base = pos == std::string::npos ? name : name.substr(pos + 1);
    if (base.empty() || base.size() > 200) return fallback;
    for (char c : base) {
        if (static_cast<unsigned char>(c) < 0x20) return fallback;
    }
    return base;
}

float vec_norm(const std::vector<int8_t> & v) {
    double s = 0.0;
    for (int8_t x : v) {
        const double d = static_cast<double>(x);
        s += d * d;
    }
    return static_cast<float>(std::sqrt(s));
}

} // namespace

bool RagStore::valid_id(const std::string & id) {
    if (id.empty() || id.size() > 128) return false;
    if (id.find("..") != std::string::npos) return false;
    for (unsigned char c : id) {
        const bool ok = std::isalnum(c) || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

std::string RagStore::encode_base64(const int8_t * data, size_t len) {
    static const char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        const uint32_t a = static_cast<uint8_t>(data[i]);
        const uint32_t b = (i + 1 < len) ? static_cast<uint8_t>(data[i + 1]) : 0u;
        const uint32_t c = (i + 2 < len) ? static_cast<uint8_t>(data[i + 2]) : 0u;
        const uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(kTab[(triple >> 18) & 0x3Fu]);
        out.push_back(kTab[(triple >> 12) & 0x3Fu]);
        out.push_back((i + 1 < len) ? kTab[(triple >> 6) & 0x3Fu] : '=');
        out.push_back((i + 2 < len) ? kTab[triple & 0x3Fu] : '=');
    }
    return out;
}

bool RagStore::decode_base64(const std::string & in, std::vector<int8_t> & out) {
    out.clear();
    if (in.empty()) return true;
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.reserve((in.size() * 3) / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (unsigned char c : in) {
        if (std::isspace(c)) continue;
        if (c == '=') break;
        const int v = val(c);
        if (v < 0) return false;
        buf = (buf << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<int8_t>((buf >> bits) & 0xFFu));
        }
    }
    return true;
}

RagStore::RagStore(std::string dir) : dir_(std::move(dir)) {
    load_from_disk();
}

std::string RagStore::index_path() const {
    return (fs::u8path(dir_) / "documents.json").u8string();
}

std::string RagStore::doc_path(const std::string & id) const {
    return (fs::u8path(dir_) / "docs" / (id + ".json")).u8string();
}

std::string RagStore::model_dir() const {
    return (fs::u8path(dir_) / "model").u8string();
}

std::string RagStore::model_meta_path() const {
    return (fs::u8path(dir_) / "model" / "meta.json").u8string();
}

std::string RagStore::model_file_path() const {
    return (fs::u8path(dir_) / "model" / "model.onnx").u8string();
}

std::string RagStore::vocab_file_path() const {
    return (fs::u8path(dir_) / "model" / "vocab.txt").u8string();
}

void RagStore::load_from_disk() {
    std::lock_guard<std::mutex> lk(m_);
    docs_.clear();
    chunks_.clear();
    model_meta_ = json::object();

    std::string raw;
    if (read_file_bytes(model_meta_path(), raw)) {
        json parsed = json::parse(raw, nullptr, false);
        if (parsed.is_object()) model_meta_ = std::move(parsed);
    }

    if (!read_file_bytes(index_path(), raw)) return;
    json idx = json::parse(raw, nullptr, false);
    if (!idx.is_object() || !idx.contains("documents") || !idx["documents"].is_array()) return;

    for (const json & d : idx["documents"]) {
        if (!d.is_object()) continue;
        const std::string id = d.value("id", "");
        if (!valid_id(id)) continue;
        docs_.push_back(d);

        std::string doc_raw;
        if (!read_file_bytes(doc_path(id), doc_raw)) continue;
        json df = json::parse(doc_raw, nullptr, false);
        if (!df.is_object() || !df.contains("chunks") || !df["chunks"].is_array()) continue;
        for (const json & c : df["chunks"]) {
            if (!c.is_object()) continue;
            Chunk ch;
            ch.id = c.value("id", "");
            ch.document_id = c.value("documentId", id);
            ch.chunk_index = c.value("chunkIndex", 0);
            ch.text = c.value("text", "");
            ch.source_file_name = c.value("sourceFileName", d.value("fileName", ""));
            ch.source_type = c.value("sourceType", d.value("sourceType", "TEXT"));
            ch.page_number = c.contains("pageNumber") ? c["pageNumber"] : json(nullptr);
            ch.start_line = c.contains("startLine") ? c["startLine"] : json(nullptr);
            ch.end_line = c.contains("endLine") ? c["endLine"] : json(nullptr);
            ch.citation_anchor = c.value("citationAnchor", "");
            ch.scale = c.value("scale", 1.0f);
            const std::string b64 = c.value("vectorB64", "");
            if (!decode_base64(b64, ch.vec) || ch.vec.empty()) continue;
            ch.norm = vec_norm(ch.vec);
            chunks_.push_back(std::move(ch));
        }
    }
    std::sort(docs_.begin(), docs_.end(), [](const json & a, const json & b) {
        return a.value("createdAt", int64_t{0}) > b.value("createdAt", int64_t{0});
    });
}

bool RagStore::save_index_locked(std::string & err) const {
    json out{{"version", 1}, {"documents", docs_}};
    return write_file_atomic(index_path(), out.dump(), false, err);
}

bool RagStore::save_model_meta_locked(std::string & err) const {
    return write_file_atomic(model_meta_path(), model_meta_.dump(), false, err);
}

json RagStore::list_documents() const {
    std::lock_guard<std::mutex> lk(m_);
    json arr = json::array();
    for (const json & d : docs_) arr.push_back(d);
    return arr;
}

json RagStore::model_status() const {
    std::lock_guard<std::mutex> lk(m_);
    std::error_code ec1, ec2;
    const bool has_model = fs::is_regular_file(fs::u8path(model_file_path()), ec1);
    const bool has_vocab = fs::is_regular_file(fs::u8path(vocab_file_path()), ec2);
    const uintmax_t msize = has_model ? fs::file_size(fs::u8path(model_file_path()), ec1) : 0;
    const uintmax_t vsize = has_vocab ? fs::file_size(fs::u8path(vocab_file_path()), ec2) : 0;
    return json{
        {"hasModel", has_model},
        {"modelName", has_model ? model_meta_.value("modelName", std::string("model.onnx")) : std::string()},
        {"modelSize", static_cast<int64_t>(msize)},
        {"modelUpdatedAt", has_model ? model_meta_.value("modelUpdatedAt", int64_t{0}) : int64_t{0}},
        {"hasVocab", has_vocab},
        {"vocabName", has_vocab ? model_meta_.value("vocabName", std::string("vocab.txt")) : std::string()},
        {"vocabSize", static_cast<int64_t>(vsize)},
        {"vocabUpdatedAt", has_vocab ? model_meta_.value("vocabUpdatedAt", int64_t{0}) : int64_t{0}},
    };
}

bool RagStore::put_document(const json & doc, const json & chunks, std::string & err) {
    if (!doc.is_object() || !chunks.is_array()) {
        err = "document must be an object and chunks must be an array";
        return false;
    }
    const std::string id = doc.value("id", "");
    if (!valid_id(id)) {
        err = "invalid document id";
        return false;
    }
    const std::string file_name = doc.value("fileName", "");
    if (file_name.empty()) {
        err = "fileName is required";
        return false;
    }
    const std::string source_type = doc.value("sourceType", "TEXT");
    const int64_t created_at = doc.value("createdAt", now_ms());

    std::vector<Chunk> parsed_chunks;
    parsed_chunks.reserve(chunks.size());
    json stored_chunks = json::array();

    for (const json & c : chunks) {
        if (!c.is_object()) {
            err = "each chunk must be an object";
            return false;
        }
        Chunk ch;
        ch.id = c.value("id", "");
        ch.document_id = id;
        ch.chunk_index = c.value("chunkIndex", static_cast<int>(parsed_chunks.size()));
        ch.text = c.value("text", "");
        ch.source_file_name = c.value("sourceFileName", file_name);
        ch.source_type = c.value("sourceType", source_type);
        ch.page_number = c.contains("pageNumber") ? c["pageNumber"] : json(nullptr);
        ch.start_line = c.contains("startLine") ? c["startLine"] : json(nullptr);
        ch.end_line = c.contains("endLine") ? c["endLine"] : json(nullptr);
        ch.citation_anchor = c.value("citationAnchor", "");
        ch.scale = c.value("scale", 1.0f);

        std::string b64;
        if (c.contains("vectorB64") && c["vectorB64"].is_string()) {
            b64 = c["vectorB64"].get<std::string>();
            if (!decode_base64(b64, ch.vec) || ch.vec.empty()) {
                err = "invalid base64 vector in chunk";
                return false;
            }
        } else if (c.contains("vector") && c["vector"].is_array()) {
            ch.vec.reserve(c["vector"].size());
            for (const json & x : c["vector"]) {
                if (!x.is_number()) {
                    err = "vector elements must be numbers";
                    return false;
                }
                int v = x.get<int>();
                if (v < -128) v = -128;
                if (v > 127) v = 127;
                ch.vec.push_back(static_cast<int8_t>(v));
            }
            if (ch.vec.empty()) {
                err = "chunk vector must not be empty";
                return false;
            }
            b64 = encode_base64(ch.vec.data(), ch.vec.size());
        } else {
            err = "chunk must include vectorB64 or vector";
            return false;
        }
        ch.norm = vec_norm(ch.vec);

        stored_chunks.push_back(json{
            {"id", ch.id},
            {"documentId", ch.document_id},
            {"chunkIndex", ch.chunk_index},
            {"text", ch.text},
            {"sourceFileName", ch.source_file_name},
            {"sourceType", ch.source_type},
            {"pageNumber", ch.page_number},
            {"startLine", ch.start_line},
            {"endLine", ch.end_line},
            {"citationAnchor", ch.citation_anchor},
            {"vectorB64", b64},
            {"scale", ch.scale},
        });
        parsed_chunks.push_back(std::move(ch));
    }

    json clean_doc{
        {"id", id},
        {"fileName", file_name},
        {"sourceType", source_type},
        {"chunkCount", static_cast<int>(parsed_chunks.size())},
        {"createdAt", created_at},
    };

    json doc_file{{"document", clean_doc}, {"chunks", stored_chunks}};
    if (!write_file_atomic(doc_path(id), doc_file.dump(), false, err)) return false;

    std::lock_guard<std::mutex> lk(m_);
    docs_.erase(std::remove_if(docs_.begin(), docs_.end(),
                               [&](const json & d) { return d.value("id", "") == id; }),
                docs_.end());
    docs_.push_back(clean_doc);
    std::sort(docs_.begin(), docs_.end(), [](const json & a, const json & b) {
        return a.value("createdAt", int64_t{0}) > b.value("createdAt", int64_t{0});
    });

    chunks_.erase(std::remove_if(chunks_.begin(), chunks_.end(),
                                 [&](const Chunk & ch) { return ch.document_id == id; }),
                  chunks_.end());
    for (Chunk & ch : parsed_chunks) chunks_.push_back(std::move(ch));

    return save_index_locked(err);
}

bool RagStore::remove_document(const std::string & id, std::string & err) {
    if (!valid_id(id)) {
        err = "invalid document id";
        return false;
    }
    std::lock_guard<std::mutex> lk(m_);
    const size_t before = docs_.size();
    docs_.erase(std::remove_if(docs_.begin(), docs_.end(),
                               [&](const json & d) { return d.value("id", "") == id; }),
                docs_.end());
    chunks_.erase(std::remove_if(chunks_.begin(), chunks_.end(),
                                 [&](const Chunk & ch) { return ch.document_id == id; }),
                  chunks_.end());

    std::error_code ec;
    fs::remove(fs::u8path(doc_path(id)), ec);
    if (docs_.size() == before) return false;
    return save_index_locked(err);
}

json RagStore::search(const std::vector<float> & query,
                      int top_k,
                      float min_score,
                      bool has_doc_filter,
                      const std::unordered_set<std::string> & doc_ids) const {
    if (query.empty() || top_k <= 0) return json::array();
    if (has_doc_filter && doc_ids.empty()) return json::array();

    double q_sum_sq = 0.0;
    for (float v : query) q_sum_sq += static_cast<double>(v) * static_cast<double>(v);
    const double q_norm = std::sqrt(q_sum_sq);
    if (q_norm <= 1e-12) return json::array();

    std::vector<float> qn(query.size());
    const float inv = static_cast<float>(1.0 / q_norm);
    for (size_t i = 0; i < query.size(); ++i) qn[i] = query[i] * inv;

    struct Scored {
        const Chunk * chunk;
        float score;
    };
    std::vector<Scored> scored;

    std::lock_guard<std::mutex> lk(m_);
    scored.reserve(chunks_.size());
    for (const Chunk & ch : chunks_) {
        if (has_doc_filter && doc_ids.count(ch.document_id) == 0) continue;
        if (ch.norm <= 0.0f) continue;
        const size_t n = std::min(qn.size(), ch.vec.size());
        float dot = 0.0f;
        for (size_t i = 0; i < n; ++i) dot += qn[i] * static_cast<float>(ch.vec[i]);
        const float score = dot / ch.norm;
        if (score >= min_score) scored.push_back({&ch, score});
    }

    const size_t k = std::min(scored.size(), static_cast<size_t>(top_k));
    if (k < scored.size()) {
        std::partial_sort(scored.begin(), scored.begin() + static_cast<ptrdiff_t>(k), scored.end(),
                          [](const Scored & a, const Scored & b) { return a.score > b.score; });
        scored.resize(k);
    } else {
        std::sort(scored.begin(), scored.end(),
                  [](const Scored & a, const Scored & b) { return a.score > b.score; });
    }

    json hits = json::array();
    for (const Scored & s : scored) {
        const Chunk & ch = *s.chunk;
        hits.push_back(json{
            {"id", ch.id},
            {"documentId", ch.document_id},
            {"text", ch.text},
            {"sourceFileName", ch.source_file_name},
            {"sourceType", ch.source_type},
            {"pageNumber", ch.page_number},
            {"startLine", ch.start_line},
            {"endLine", ch.end_line},
            {"citationAnchor", ch.citation_anchor},
            {"score", s.score},
        });
    }
    return hits;
}

bool RagStore::save_model(const std::string & bytes, const std::string & name, std::string & err) {
    if (bytes.empty()) {
        err = "model file is empty";
        return false;
    }
    if (!write_file_atomic(model_file_path(), bytes, false, err)) return false;
    std::lock_guard<std::mutex> lk(m_);
    model_meta_["modelName"] = sanitize_filename(name, "model.onnx");
    model_meta_["modelSize"] = static_cast<int64_t>(bytes.size());
    model_meta_["modelUpdatedAt"] = now_ms();
    return save_model_meta_locked(err);
}

bool RagStore::save_vocab(const std::string & bytes, const std::string & name, std::string & err) {
    if (bytes.empty()) {
        err = "vocab file is empty";
        return false;
    }
    if (!write_file_atomic(vocab_file_path(), bytes, false, err)) return false;
    std::lock_guard<std::mutex> lk(m_);
    model_meta_["vocabName"] = sanitize_filename(name, "vocab.txt");
    model_meta_["vocabSize"] = static_cast<int64_t>(bytes.size());
    model_meta_["vocabUpdatedAt"] = now_ms();
    return save_model_meta_locked(err);
}

bool RagStore::read_model(std::string & out) const {
    return read_file_bytes(model_file_path(), out);
}

bool RagStore::read_vocab(std::string & out) const {
    return read_file_bytes(vocab_file_path(), out);
}

} // namespace bmoe::server
