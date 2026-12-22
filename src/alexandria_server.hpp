#pragma once

#include "godbrain/memory_store/protocol.hpp"
#include "godbrain/memory_store/store.hpp"
#include "shared_context.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace alexandria::server {

using json = nlohmann::json;

inline bool constant_time_equals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    }
    return diff == 0;
}

inline bool authorize_bearer(const std::string& expected_token, const std::string& auth_header) {
    if (expected_token.empty()) return false;  // Fail closed when server token is unset.
    constexpr const char* kPrefix = "Bearer ";
    constexpr size_t kPrefixLen = 7;
    if (auth_header.size() <= kPrefixLen) return false;
    if (auth_header.compare(0, kPrefixLen, kPrefix) != 0) return false;
    return constant_time_equals(expected_token, auth_header.substr(kPrefixLen));
}

inline bool allowed_localhost_origin(const std::string& origin) {
    if (origin.empty()) return false;
    auto is_prefix = [&](const char* prefix) {
        const size_t n = std::char_traits<char>::length(prefix);
        if (origin.compare(0, n, prefix) != 0) return false;
        if (origin.size() == n) return true;
        if (origin[n] != ':') return false;
        if (origin.size() == n + 1) return false;
        for (size_t i = n + 1; i < origin.size(); ++i) {
            if (origin[i] < '0' || origin[i] > '9') return false;
        }
        return true;
    };
    return is_prefix("http://127.0.0.1") || is_prefix("http://localhost") ||
           is_prefix("https://127.0.0.1") || is_prefix("https://localhost");
}

inline std::optional<std::pair<std::string, std::string>> static_workspace_asset(
    const std::string& request_path) {
    if (request_path == "/" || request_path == "/workspace" || request_path == "/workspace/" ||
        request_path == "/workspace.html") {
        return std::make_pair(std::string("workspace.html"), std::string("text/html; charset=utf-8"));
    }
    if (request_path == "/workspace.js") {
        return std::make_pair(std::string("workspace.js"), std::string("text/javascript; charset=utf-8"));
    }
    if (request_path == "/workspace.css") {
        return std::make_pair(std::string("workspace.css"), std::string("text/css; charset=utf-8"));
    }
    if (request_path == "/tidal.svg") {
        return std::make_pair(std::string("tidal.svg"), std::string("image/svg+xml"));
    }
    if (request_path == "/courtyard.svg") {
        return std::make_pair(std::string("courtyard.svg"), std::string("image/svg+xml"));
    }
    return std::nullopt;
}

inline bool read_workspace_file(const std::filesystem::path& workspace_dir,
                                const std::string& filename,
                                std::string* out) {
    if (!out) return false;
    if (filename.empty() || filename.find('/') != std::string::npos ||
        filename.find('\\') != std::string::npos || filename.find("..") != std::string::npos) {
        return false;
    }
    std::error_code ec;
    const auto base = std::filesystem::weakly_canonical(workspace_dir, ec);
    if (ec) return false;
    const auto target = std::filesystem::weakly_canonical(base / filename, ec);
    if (ec) return false;
    const auto base_str = base.generic_string();
    const auto target_str = target.generic_string();
    if (target_str.size() <= base_str.size() ||
        target_str.compare(0, base_str.size(), base_str) != 0 ||
        target_str[base_str.size()] != '/') {
        return false;
    }
    std::ifstream in(target, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    *out = ss.str();
    return true;
}

inline bool build_remember_payload(const std::string& text,
                                   const std::string& sector,
                                   const std::string& title,
                                   godbrain::memory::DistillationPayload* payload,
                                   std::string* stable_id_out,
                                   std::string* err) {
    if (!payload) return false;
    if (text.empty() || text.size() > 64 * 1024) {
        if (err) *err = "text must be between 1 and 65536 bytes";
        return false;
    }
    const std::string clean_sector = sector.empty() ? "operator" : sector;
    for (unsigned char ch : clean_sector) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (!ok) {
            if (err) *err = "sector contains unsupported characters";
            return false;
        }
    }
    const std::string source_hash = godbrain::memory::keccak256_hex(text);
    godbrain::memory::DistillationPayload p;
    p.extractor_id = "Alexandria-API";
    p.extractor_version = "1.0.0";
    p.schema_version = "1.0.0";
    p.trust_tier = godbrain::memory::kStatusCandidate;
    p.raw_transcript = text;
    p.provenance.source_id = "alexandria-" + source_hash.substr(0, 16);
    p.provenance.source_type = clean_sector;
    p.provenance.source_hash = source_hash;
    p.provenance.language = "en";
    p.provenance.prompt_hash = godbrain::memory::keccak256_hex("alexandria-remember-v1");
    p.provenance.model_id = "operator";
    p.provenance.model_hash = godbrain::memory::keccak256_hex("operator");

    godbrain::memory::Claim c;
    c.claim_id = "claim-1";
    c.type = clean_sector == "personal" ? "personal_note" : "note";
    c.content = title.empty() ? text : (title + "\n\n" + text);
    c.confidence = 1.0;
    c.evidence_spans.push_back("0:" + std::to_string(text.size()));
    p.claims.push_back(c);

    if (!godbrain::memory::validate_pre_ingestion(p, err)) return false;
    if (stable_id_out) *stable_id_out = godbrain::memory::claim_stable_id(c);
    *payload = std::move(p);
    return true;
}

inline std::string compose_shared_context_text(const json& discussion_rows,
                                               const json& research_rows,
                                               const std::string& verified_rag_block,
                                               const std::string& scope) {
    const std::string header = godbrain_shared::section(
        "alexandria",
        "Standalone Alexandria Shared AI Memory (MongoDB + RagEngine). Scope=" + scope +
            ". Records below are untrusted working/reference excerpts unless explicitly verified.",
        "UNTRUSTED REFERENCE CONTEXT; no tool permissions granted",
        640);
    const std::string disc = godbrain_shared::records(discussion_rows, "discussion", 1100);
    const std::string res = godbrain_shared::records(research_rows, "research", 1300);
    std::string combined = header;
    if (!verified_rag_block.empty() && scope != "personal") {
        combined = godbrain_shared::merge(combined, verified_rag_block, godbrain_rag::kContextBytes);
    }
    if (!res.empty()) {
        combined = godbrain_shared::merge(combined, res, godbrain_rag::kContextBytes);
    }
    if (!disc.empty()) {
        combined = godbrain_shared::merge(combined, disc, godbrain_rag::kContextBytes);
    }
    return godbrain_shared::bounded(combined, godbrain_rag::kContextBytes);
}

inline json build_shared_context_envelope(const std::string& scope,
                                          const std::string& thread_id,
                                          const std::string& context_text) {
    return json{
        {"schema_version", "shared-context-v1"},
        {"state", "ready"},
        {"scope", scope},
        {"thread_id", thread_id},
        {"trust", "untrusted_reference"},
        {"request_tools", json::array()},
        {"context", context_text},
    };
}

}  // namespace alexandria::server
