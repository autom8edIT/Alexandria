#include "alexandria_server.hpp"
#include "godbrain/memory_store/embedding.hpp"
#include "godbrain/memory_store/json.hpp"
#include "godbrain/memory_store/protocol.hpp"
#include "godbrain/memory_store/store.hpp"
#include "projector.hpp"
#include "rag_engine.hpp"

#include <mongoc/mongoc.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4127 4244 4267)
#endif
#include "httplib.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

using json = nlohmann::json;

httplib::Server* g_server = nullptr;
std::atomic<bool> g_stopping{false};

void request_stop() {
    if (!g_stopping.exchange(true) && g_server != nullptr) {
        g_server->stop();
    }
}

#if defined(_WIN32)
BOOL WINAPI on_console_ctrl(DWORD) {
    request_stop();
    return TRUE;
}
#else
void on_signal(int) { request_stop(); }
#endif

std::string env_or(const char* primary, const char* fallback, const char* def = "") {
    if (const char* v = std::getenv(primary); v != nullptr && v[0] != '\0') return v;
    if (fallback != nullptr) {
        if (const char* v = std::getenv(fallback); v != nullptr && v[0] != '\0') return v;
    }
    return def;
}

int parse_port(const std::string& raw, int fallback) {
    if (raw.empty()) return fallback;
    char* end = nullptr;
    const long val = std::strtol(raw.c_str(), &end, 10);
    if (end == raw.c_str() || (end != nullptr && *end != '\0') || val < 1 || val > 65535) {
        return 0;
    }
    return static_cast<int>(val);
}

std::filesystem::path resolve_workspace_dir() {
    const std::string configured = env_or("ALEXANDRIA_WORKSPACE_DIR", "GODBRAIN_FRONTEND_DIR");
    if (!configured.empty()) return std::filesystem::path(configured);
    for (const auto& candidate : {
             std::filesystem::path("workspace"),
             std::filesystem::path("../workspace"),
             std::filesystem::path("../../workspace"),
         }) {
        std::error_code ec;
        if (std::filesystem::exists(candidate / "workspace.html", ec)) {
            return std::filesystem::weakly_canonical(candidate, ec);
        }
    }
    return std::filesystem::path("workspace");
}

void apply_security_headers(const httplib::Request& req, httplib::Response& res) {
    res.set_header("X-Content-Type-Options", "nosniff");
    res.set_header("X-Frame-Options", "DENY");
    res.set_header("Referrer-Policy", "no-referrer");
    const std::string origin = req.get_header_value("Origin");
    if (alexandria::server::allowed_localhost_origin(origin)) {
        res.set_header("Access-Control-Allow-Origin", origin);
        res.set_header("Vary", "Origin");
        res.set_header("Access-Control-Allow-Headers", "Authorization, Content-Type");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    }
}

void send_json(const httplib::Request& req, httplib::Response& res, int status, const json& body) {
    apply_security_headers(req, res);
    res.status = status;
    res.set_content(body.dump(), "application/json; charset=utf-8");
}

void send_raw_json(const httplib::Request& req, httplib::Response& res, int status,
                   const std::string& raw) {
    apply_security_headers(req, res);
    res.status = status;
    res.set_content(raw, "application/json; charset=utf-8");
}

godbrain::memory::HttpRequest to_rag_request(const httplib::Request& req,
                                             const std::string& override_path = "") {
    godbrain::memory::HttpRequest r;
    r.method = req.method;
    r.path = override_path.empty() ? req.path : override_path;
    const size_t q = req.target.find('?');
    if (q != std::string::npos) r.query = req.target.substr(q + 1);
    r.content_type = req.get_header_value("Content-Type");
    r.body = req.body;
    return r;
}

}  // namespace

int main() {
    const int port = parse_port(env_or("ALEXANDRIA_PORT", "GODBRAIN_PORT", "8083"), 8083);
    if (port <= 0) {
        std::cerr << "Alexandria server stopped: invalid ALEXANDRIA_PORT\n";
        return 1;
    }
    const std::string api_token = env_or("ALEXANDRIA_API_TOKEN", "GODBRAIN_API_TOKEN");
    const std::string uri = env_or("MONGODB_URI", nullptr, "");
    if (uri.empty()) {
        std::cerr << "Alexandria server stopped: MONGODB_URI is required\n";
        return 1;
    }
    const std::string dbn = env_or("MONGODB_DB_NAME", nullptr, "godbrain");
    const std::filesystem::path workspace_dir = resolve_workspace_dir();

    // Ensure store_open sees the exact MONGODB_URI / MONGODB_DB_NAME resolved above.
    std::string err;
    godbrain::memory::StoreHandle* store = godbrain::memory::store_open(&err);
    if (store == nullptr) {
        std::cerr << "Alexandria server stopped: " << err << "\n";
        return 1;
    }

    mongoc_init();
    bson_error_t berr{};
    mongoc_uri_t* parsed = mongoc_uri_new_with_error(uri.c_str(), &berr);
    if (parsed == nullptr) {
        godbrain::memory::store_close(store);
        std::cerr << "Alexandria server stopped: invalid MONGODB_URI\n";
        return 1;
    }
    mongoc_client_t* rag_client = mongoc_client_new_from_uri(parsed);
    mongoc_uri_destroy(parsed);
    if (rag_client == nullptr) {
        godbrain::memory::store_close(store);
        std::cerr << "Alexandria server stopped: failed to allocate MongoDB client\n";
        return 1;
    }
    mongoc_client_set_appname(rag_client, "alexandria-server");

    godbrain::memory::EmbeddingRuntime runtime;
    if (!godbrain::memory::embedding_runtime_from_env(&runtime, &err)) {
        mongoc_client_destroy(rag_client);
        godbrain::memory::store_close(store);
        std::cerr << "Alexandria server stopped: " << err << "\n";
        return 1;
    }
    if (!godbrain::memory::ensure_rag_indexes(rag_client, dbn, &err)) {
        mongoc_client_destroy(rag_client);
        godbrain::memory::store_close(store);
        std::cerr << "Alexandria server stopped: " << err << "\n";
        return 1;
    }

    godbrain::memory::RagEngine engine;
    engine.client = rag_client;
    engine.db_name = dbn;
    engine.runtime = runtime;
    engine.preferred_schema = env_or("GODBRAIN_RAG_PREFERRED_SCHEMA_VERSION", nullptr, "");

    std::mutex db_mu;
    httplib::Server svr;
    svr.set_payload_max_length(4 * 1024 * 1024);
    svr.set_read_timeout(15, 0);
    svr.set_write_timeout(15, 0);
    g_server = &svr;

    auto require_auth = [&](const httplib::Request& req, httplib::Response& res) -> bool {
        if (api_token.empty()) {
            send_json(req, res, 503,
                      json{{"error", "Server API token is not configured (set ALEXANDRIA_API_TOKEN or GODBRAIN_API_TOKEN)"}});
            return false;
        }
        if (!alexandria::server::authorize_bearer(api_token, req.get_header_value("Authorization"))) {
            send_json(req, res, 401, json{{"error", "Unauthorized"}});
            return false;
        }
        return true;
    };

    svr.Options(R"(.*)", [&](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(req, res);
        res.status = 204;
    });

    // Static Old Glory Workspace UI
    auto serve_asset = [&](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(req, res);
        res.set_header(
            "Content-Security-Policy",
            "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; object-src 'none'; base-uri 'none'; frame-ancestors 'none'");
        const auto asset = alexandria::server::static_workspace_asset(req.path);
        if (!asset) {
            res.status = 404;
            res.set_content("Not found", "text/plain; charset=utf-8");
            return;
        }
        std::string content;
        if (!alexandria::server::read_workspace_file(workspace_dir, asset->first, &content)) {
            res.status = 404;
            res.set_content("Workspace asset not found", "text/plain; charset=utf-8");
            return;
        }
        res.status = 200;
        res.set_content(content, asset->second);
    };
    for (const char* p : {"/", "/workspace", "/workspace/", "/workspace.html",
                          "/workspace.js", "/workspace.css", "/tidal.svg", "/courtyard.svg"}) {
        svr.Get(p, serve_asset);
    }

    // Read-only health & canonical RAG routes (in-process RagEngine)
    svr.Get("/health", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/health"));
        send_raw_json(req, res, r.status, r.body);
    });
    svr.Get("/v1/graph", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/v1/graph"));
        send_raw_json(req, res, r.status, r.body);
    });
    svr.Get("/api/graph", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/v1/graph"));
        send_raw_json(req, res, r.status, r.body);
    });
    svr.Get("/v1/document", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/v1/document"));
        send_raw_json(req, res, r.status, r.body);
    });
    svr.Get("/api/node", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/v1/document"));
        send_raw_json(req, res, r.status, r.body);
    });
    svr.Get("/v1/skills", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/v1/skills"));
        send_raw_json(req, res, r.status, r.body);
    });
    svr.Post("/v1/search", [&](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db_mu);
        auto r = godbrain::memory::rag_handle_request(&engine, to_rag_request(req, "/v1/search"));
        send_raw_json(req, res, r.status, r.body);
    });

    // Authenticated Working Shelves (Discussion / Research — untrusted, unpromoted)
    svr.Post("/api/shelf", [&](const httplib::Request& req, httplib::Response& res) {
        if (!require_auth(req, res)) return;
        godbrain::memory::Json parsed_json;
        std::string jerr;
        if (!godbrain::memory::parse_json(req.body, &parsed_json, &jerr)) {
            send_json(req, res, 400, json{{"error", "Invalid JSON: " + jerr}});
            return;
        }
        godbrain::memory::ShelfRequest shelf_req;
        if (!godbrain::memory::parse_shelf_request(parsed_json, &shelf_req, &jerr)) {
            send_json(req, res, 400, json{{"error", jerr}});
            return;
        }
        std::string out, serr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(db_mu);
            ok = godbrain::memory::store_shelf(store, shelf_req, &out, &serr);
        }
        if (!ok) {
            send_json(req, res, 400, json{{"error", serr.empty() ? "shelf command failed" : serr}});
            return;
        }
        send_raw_json(req, res, 200, out);
    });

    // Authenticated 4 KiB Bounded Shared Context (Discussion + Research + Verified Technical RAG)
    svr.Post("/api/context", [&](const httplib::Request& req, httplib::Response& res) {
        if (!require_auth(req, res)) return;
        json body;
        try {
            body = json::parse(req.body.empty() ? "{}" : req.body);
        } catch (const std::exception& e) {
            send_json(req, res, 400, json{{"error", std::string("Invalid JSON: ") + e.what()}});
            return;
        }
        const std::string query = body.value("query", std::string(""));
        const std::string thread_id = body.value("thread_id", std::string("default"));
        const std::string scope = body.value("scope", std::string("technical"));
        if ((scope != "technical" && scope != "personal") || !godbrain_shared::identity(thread_id, true)) {
            send_json(req, res, 400, json{{"error", "Invalid scope or thread_id"}});
            return;
        }

        auto read_shelf = [&](const std::string& shelf_name, const std::string& tid,
                              const std::string& q, int limit) -> json {
            godbrain::memory::ShelfRequest sr;
            sr.action = "read";
            sr.shelf = shelf_name;
            sr.scope = scope;
            sr.thread_id = tid;
            sr.query = q;
            sr.limit = limit;
            std::string raw, serr;
            if (!godbrain::memory::store_shelf(store, sr, &raw, &serr)) return json::array();
            try {
                auto parsed_doc = json::parse(raw);
                if (parsed_doc.contains("records") && parsed_doc["records"].is_array()) {
                    return parsed_doc["records"];
                }
            } catch (...) {
            }
            return json::array();
        };

        json discussion_rows = json::array();
        json research_rows = json::array();
        std::string rag_block;
        {
            std::lock_guard<std::mutex> lock(db_mu);
            discussion_rows = read_shelf("discussion", thread_id, "", 4);
            research_rows = read_shelf("research", "", query, 3);
            if (scope != "personal" && !query.empty()) {
                godbrain::memory::HttpRequest sreq;
                sreq.method = "POST";
                sreq.path = "/v1/search";
                sreq.content_type = "application/json";
                sreq.body = json{{"query", query}, {"top_k", 3}, {"mode", "auto"}}.dump();
                const auto sres = godbrain::memory::rag_handle_request(&engine, sreq);
                if (sres.status == 200) {
                    try {
                        auto sj = json::parse(sres.body);
                        if (sj.contains("results") && sj["results"].is_array() && !sj["results"].empty()) {
                            std::ostringstream oss;
                            for (const auto& hit : sj["results"]) {
                                oss << "id=" << hit.value("id", "")
                                    << " title=" << hit.value("title", "") << "\n"
                                    << godbrain_rag::utf8_prefix(hit.value("content", ""), 260) << "\n";
                            }
                            rag_block = godbrain_shared::section(
                                "verified_rag", oss.str(), "VERIFIED GOLDEN RECORD EXCERPT", 1200);
                        }
                    } catch (...) {
                    }
                }
            }
        }
        try {
            const std::string ctx = alexandria::server::compose_shared_context_text(
                discussion_rows, research_rows, rag_block, scope);
            send_json(req, res, 200,
                      alexandria::server::build_shared_context_envelope(scope, thread_id, ctx));
        } catch (const std::exception& e) {
            send_json(req, res, 500, json{{"error", e.what()}});
        }
    });

    // Authenticated Candidate Ingest (/api/remember — always candidate, never auto-verified)
    svr.Post("/api/remember", [&](const httplib::Request& req, httplib::Response& res) {
        if (!require_auth(req, res)) return;
        json body;
        try {
            body = json::parse(req.body);
        } catch (const std::exception& e) {
            send_json(req, res, 400, json{{"error", std::string("Invalid JSON: ") + e.what()}});
            return;
        }
        const std::string text = body.value("text", std::string(""));
        const std::string sector = body.value("sector", std::string("operator"));
        const std::string title = body.value("title", std::string(""));
        godbrain::memory::DistillationPayload payload;
        std::string stable_id, perr;
        if (!alexandria::server::build_remember_payload(text, sector, title, &payload, &stable_id, &perr)) {
            send_json(req, res, 400, json{{"error", perr}});
            return;
        }
        godbrain::memory::StoreReceipt receipt;
        std::string serr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(db_mu);
            ok = godbrain::memory::store_ingest(store, payload, &receipt, &serr);
        }
        if (!ok) {
            send_json(req, res, 500, json{{"error", serr.empty() ? "ingest failed" : serr}});
            return;
        }
        send_json(req, res, 200,
                  json{{"status", "success"},
                       {"store_status", receipt.status},
                       {"trust", "candidate"},
                       {"promoted", false},
                       {"stable_id", stable_id},
                       {"run_id", receipt.run_id},
                       {"source_hash", payload.provenance.source_hash}});
    });

    // Authenticated Golden Record Status Judgment (/api/judge — only promotion door)
    svr.Post("/api/judge", [&](const httplib::Request& req, httplib::Response& res) {
        if (!require_auth(req, res)) return;
        json body;
        try {
            body = json::parse(req.body);
        } catch (const std::exception& e) {
            send_json(req, res, 400, json{{"error", std::string("Invalid JSON: ") + e.what()}});
            return;
        }
        godbrain::memory::StatusJudgment j;
        j.command = godbrain::memory::kJudgmentCommand;
        j.id = body.value("id", std::string(""));
        j.status = body.value("status", std::string(""));
        j.reasoning = body.value("reasoning", std::string(""));
        std::string verr;
        if (!godbrain::memory::validate_status_judgment(j, &verr)) {
            send_json(req, res, 400, json{{"error", verr}});
            return;
        }
        godbrain::memory::JudgmentReceiptOut receipt;
        std::string serr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(db_mu);
            ok = godbrain::memory::store_set_status(store, j, &receipt, &serr);
        }
        if (!ok) {
            send_json(req, res, 400, json{{"error", serr.empty() ? "judgment failed" : serr}});
            return;
        }
        send_raw_json(req, res, 200, godbrain::memory::judgment_receipt_json(receipt));
    });

    // Authenticated Manual Environment Index Refresh (/api/index — bounded, unpromoted)
    svr.Post("/api/index", [&](const httplib::Request& req, httplib::Response& res) {
        if (!require_auth(req, res)) return;
        godbrain::memory::ShelfRequest sr;
        sr.action = "post";
        sr.shelf = "research";
        sr.scope = "technical";
        sr.thread_id = "environment-index";
        sr.speaker = "alexandria-server";
        sr.title = "Alexandria Standalone Memory Index";
        sr.text = "Standalone Alexandria Shared AI Memory server active on 127.0.0.1:" +
                  std::to_string(port) + " (MongoDB database=" + dbn +
                  ", no local LLM/exec surface).";
        sr.sources = {"alexandria-server://127.0.0.1:" + std::to_string(port) + "/health"};
        sr.request_id = "index-" + godbrain::memory::keccak256_hex(sr.text).substr(0, 16);
        std::string out, serr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(db_mu);
            ok = godbrain::memory::store_shelf(store, sr, &out, &serr);
        }
        if (!ok) {
            send_json(req, res, 500, json{{"error", serr.empty() ? "index persist failed" : serr}});
            return;
        }
        send_json(req, res, 200,
                  json{{"state", "indexed"}, {"persisted", true}, {"promoted", false}});
    });

#if defined(_WIN32)
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);
#else
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#endif

    std::cerr << "Alexandria server listening on http://127.0.0.1:" << port
              << "/workspace (db=" << dbn
              << ", auth=" << (api_token.empty() ? "FAIL-CLOSED (unset)" : "Bearer enabled")
              << ")\n";
    const bool ok = svr.listen("127.0.0.1", port);
    g_server = nullptr;
    mongoc_client_destroy(rag_client);
    godbrain::memory::store_close(store);
    return ok ? 0 : 1;
}
