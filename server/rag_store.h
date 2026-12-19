// Host-shared RAG document store (DarkProof): keeps indexed documents, quantized int8 chunk
// vectors, and the uploaded ONNX embedding model + vocab on bmoe-server's data directory so both
// the desktop window and remote browsers share the exact same document library.
#pragma once

#include "json_util.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace bmoe::server {

class RagStore {
public:
    explicit RagStore(std::string dir);

    // Document metadata list (newest first).
    json list_documents() const;

    // Status of the hosted ONNX embedding model and vocab.txt.
    json model_status() const;

    // Save or replace one indexed document and its chunks. Returns false with err on invalid input
    // or disk failure.
    bool put_document(const json & doc, const json & chunks, std::string & err);

    // Remove a document and its chunks. Returns true if it existed and was removed.
    bool remove_document(const std::string & id, std::string & err);

    // Exact cosine search over stored quantized int8 vectors.
    // If has_doc_filter is true, only chunks whose documentId is in doc_ids are considered (an
    // empty set returns no hits).
    json search(const std::vector<float> & query,
                int top_k,
                float min_score,
                bool has_doc_filter,
                const std::unordered_set<std::string> & doc_ids) const;

    // Save/read hosted embedding model (model.onnx) and vocab (vocab.txt).
    bool save_model(const std::string & bytes, const std::string & name, std::string & err);
    bool save_vocab(const std::string & bytes, const std::string & name, std::string & err);
    bool read_model(std::string & out) const;
    bool read_vocab(std::string & out) const;

    static bool valid_id(const std::string & id);
    static bool decode_base64(const std::string & in, std::vector<int8_t> & out);
    static std::string encode_base64(const int8_t * data, size_t len);

private:
    struct Chunk {
        std::string id;
        std::string document_id;
        int chunk_index = 0;
        std::string text;
        std::string source_file_name;
        std::string source_type;
        json page_number = nullptr;
        json start_line = nullptr;
        json end_line = nullptr;
        std::string citation_anchor;
        std::vector<int8_t> vec;
        float scale = 1.0f;
        float norm = 0.0f;
    };

    void load_from_disk();
    bool save_index_locked(std::string & err) const;
    bool save_model_meta_locked(std::string & err) const;
    std::string index_path() const;
    std::string doc_path(const std::string & id) const;
    std::string model_dir() const;
    std::string model_meta_path() const;
    std::string model_file_path() const;
    std::string vocab_file_path() const;

    std::string dir_;
    mutable std::mutex m_;
    std::vector<json> docs_;
    std::vector<Chunk> chunks_;
    json model_meta_ = json::object();
};

} // namespace bmoe::server
