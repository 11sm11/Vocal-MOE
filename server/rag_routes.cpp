#include "routes.h"

#include "http_reply.h"
#include "rag_store.h"

#include <unordered_set>
#include <vector>

namespace bmoe::server {

namespace {

constexpr size_t kMaxModelUploadBytes = 256ull * 1024ull * 1024ull;
constexpr size_t kMaxVocabUploadBytes = 16ull * 1024ull * 1024ull;

} // namespace

void register_rag_routes(httplib::Server & svr, App & app) {
    svr.Get("/api/rag/documents", [&app](const httplib::Request &, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        send_json(res, json{{"documents", app.rag->list_documents()}, {"model", app.rag->model_status()}});
    });

    svr.Post("/api/rag/documents", [&app](const httplib::Request & req, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        json body;
        if (!parse_body(req, res, body)) return;
        if (!body.contains("document") || !body.contains("chunks"))
            return send_error(res, 400, "document and chunks are required", "invalid_request");
        std::string err;
        if (!app.rag->put_document(body["document"], body["chunks"], err))
            return send_error(res, 400, err, "invalid_request");
        send_json(res, json{{"ok", true}, {"documents", app.rag->list_documents()}});
    });

    svr.Delete(R"(/api/rag/documents/([^/]+))", [&app](const httplib::Request & req, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        const std::string id = req.matches[1].str();
        if (!RagStore::valid_id(id)) return send_error(res, 400, "invalid document id", "invalid_request");
        std::string err;
        const bool removed = app.rag->remove_document(id, err);
        if (!err.empty()) return send_error(res, 500, err, "failed");
        send_json(res, json{{"ok", true}, {"removed", removed}});
    });

    svr.Post("/api/rag/search", [&app](const httplib::Request & req, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        json body;
        if (!parse_body(req, res, body)) return;
        if (!body.contains("vector") || !body["vector"].is_array())
            return send_error(res, 400, "vector must be a numeric array", "invalid_request");
        std::vector<float> vec;
        vec.reserve(body["vector"].size());
        for (const json & v : body["vector"]) {
            if (!v.is_number()) return send_error(res, 400, "vector elements must be numbers", "invalid_request");
            vec.push_back(v.get<float>());
        }
        int top_k = body.value("topK", 4);
        if (top_k < 1) top_k = 1;
        if (top_k > 50) top_k = 50;
        const float min_score = body.value("minScore", 0.2f);

        bool has_doc_filter = false;
        std::unordered_set<std::string> doc_ids;
        if (body.contains("docIds") && !body["docIds"].is_null()) {
            if (!body["docIds"].is_array())
                return send_error(res, 400, "docIds must be an array of strings", "invalid_request");
            has_doc_filter = true;
            for (const json & id : body["docIds"]) {
                if (id.is_string()) doc_ids.insert(id.get<std::string>());
            }
        }
        const json hits = app.rag->search(vec, top_k, min_score, has_doc_filter, doc_ids);
        send_json(res, json{{"hits", hits}});
    });

    svr.Get("/api/rag/model/status", [&app](const httplib::Request &, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        send_json(res, app.rag->model_status());
    });

    svr.Post("/api/rag/model", [&app](const httplib::Request & req, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        if (req.body.empty()) return send_error(res, 400, "model body is empty", "invalid_request");
        if (req.body.size() > kMaxModelUploadBytes)
            return send_error(res, 413, "model file exceeds 256 MiB limit", "too_large");
        const std::string name = req.has_param("name") ? req.get_param_value("name") : "model.onnx";
        std::string err;
        if (!app.rag->save_model(req.body, name, err)) return send_error(res, 500, err, "failed");
        send_json(res, json{{"ok", true}, {"model", app.rag->model_status()}});
    });

    svr.Get("/api/rag/model", [&app](const httplib::Request &, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        std::string bytes;
        if (!app.rag->read_model(bytes)) return send_error(res, 404, "no embedding model hosted", "not_found");
        res.set_content(bytes, "application/octet-stream");
    });

    svr.Post("/api/rag/vocab", [&app](const httplib::Request & req, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        if (req.body.empty()) return send_error(res, 400, "vocab body is empty", "invalid_request");
        if (req.body.size() > kMaxVocabUploadBytes)
            return send_error(res, 413, "vocab file exceeds 16 MiB limit", "too_large");
        const std::string name = req.has_param("name") ? req.get_param_value("name") : "vocab.txt";
        std::string err;
        if (!app.rag->save_vocab(req.body, name, err)) return send_error(res, 500, err, "failed");
        send_json(res, json{{"ok", true}, {"model", app.rag->model_status()}});
    });

    svr.Get("/api/rag/vocab", [&app](const httplib::Request &, httplib::Response & res) {
        if (!app.rag) return send_error(res, 503, "RAG store unavailable", "unavailable");
        std::string bytes;
        if (!app.rag->read_vocab(bytes)) return send_error(res, 404, "no vocab file hosted", "not_found");
        res.set_content(bytes, "text/plain; charset=utf-8");
    });
}

} // namespace bmoe::server
