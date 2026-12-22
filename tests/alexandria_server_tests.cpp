#include "alexandria_server.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void check(bool cond, const char* label) {
    if (!cond) {
        std::cerr << "FAIL: " << label << "\n";
        ++g_failures;
    }
}

void test_bearer_fail_closed() {
    check(!alexandria::server::authorize_bearer("", ""), "empty server token denies empty header");
    check(!alexandria::server::authorize_bearer("", "Bearer anything"), "empty server token fails closed");
    check(!alexandria::server::authorize_bearer("secret-token", ""), "missing header denied");
    check(!alexandria::server::authorize_bearer("secret-token", "Basic secret-token"), "non-Bearer scheme denied");
    check(!alexandria::server::authorize_bearer("secret-token", "Bearer secret-toke"), "truncated token denied");
    check(!alexandria::server::authorize_bearer("secret-token", "Bearer secret-token "), "trailing space denied");
    check(alexandria::server::authorize_bearer("secret-token", "Bearer secret-token"), "exact Bearer token accepted");
}

void test_cors_allowlist() {
    check(alexandria::server::allowed_localhost_origin("http://127.0.0.1"), "loopback http allowed");
    check(alexandria::server::allowed_localhost_origin("http://127.0.0.1:8083"), "loopback port allowed");
    check(alexandria::server::allowed_localhost_origin("http://localhost:3000"), "localhost port allowed");
    check(!alexandria::server::allowed_localhost_origin("http://127.0.0.1.evil.com"), "lookalike domain rejected");
    check(!alexandria::server::allowed_localhost_origin("https://example.com"), "external origin rejected");
    check(!alexandria::server::allowed_localhost_origin("http://localhost:abc"), "non-numeric port rejected");
}

void test_workspace_asset_and_traversal() {
    const auto root = alexandria::server::static_workspace_asset("/");
    check(root.has_value() && root->first == "workspace.html", "root maps to workspace.html");
    const auto ws = alexandria::server::static_workspace_asset("/workspace");
    check(ws.has_value() && ws->first == "workspace.html", "/workspace maps to workspace.html");
    check(!alexandria::server::static_workspace_asset("/../CMakeLists.txt").has_value(), "traversal path rejected");
    check(!alexandria::server::static_workspace_asset("/api/shelf").has_value(), "API path not static");

    std::string out;
    check(!alexandria::server::read_workspace_file(std::filesystem::path(ALEXANDRIA_WORKSPACE_DIR), "../CMakeLists.txt", &out),
          "read_workspace_file blocks parent traversal");
    check(alexandria::server::read_workspace_file(std::filesystem::path(ALEXANDRIA_WORKSPACE_DIR), "workspace.html", &out) &&
              (out.find("<!doctype html>") != std::string::npos || out.find("<!DOCTYPE html>") != std::string::npos),
          "read_workspace_file loads workspace.html");
}

void test_remember_candidate_only() {
    godbrain::memory::DistillationPayload payload;
    std::string stable_id, err;
    check(!alexandria::server::build_remember_payload("", "operator", "", &payload, &stable_id, &err),
          "empty remember text rejected");
    check(!alexandria::server::build_remember_payload("hello", "bad sector!", "", &payload, &stable_id, &err),
          "invalid sector rejected");
    check(alexandria::server::build_remember_payload(
              "Observed DNS failure resolved by flushing Dnscache.", "windows-sre", "DNS Fix",
              &payload, &stable_id, &err),
          "valid remember builds candidate payload");
    check(payload.trust_tier == "candidate", "remember always sets trust_tier=candidate");
    check(payload.provenance.source_hash.size() == 64, "source_hash is 64-hex legacy Keccak-256");
    check(stable_id.size() == 64, "stable_id is 64-hex");
}

void test_shared_context_budget_and_scope_isolation() {
    using json = nlohmann::json;
    const json disc = json::array({json{
        {"_id", std::string(64, 'a')},
        {"created_at", "2026-12-22T16:00:00Z"},
        {"source_hash", std::string(64, 'b')},
        {"text", "Operator asked for bounded context check."},
        {"sources", json::array({"session://test"})},
    }});
    const json res = json::array({json{
        {"_id", std::string(64, 'c')},
        {"created_at", "2026-12-22T16:01:00Z"},
        {"source_hash", std::string(64, 'd')},
        {"title", "Research finding"},
        {"speaker", "agent"},
        {"text", std::string(3000, 'X')},
        {"sources", json::array({"https://example.com/report"})},
    }});
    const std::string tech_ctx = alexandria::server::compose_shared_context_text(
        disc, res, "[GODBRAIN_RAG_UNTRUSTED_V1_BEGIN]\nverified_rag.content=TECH_GOLDEN\n[GODBRAIN_RAG_UNTRUSTED_V1_END]\n",
        "technical");
    check(!tech_ctx.empty() && tech_ctx.size() <= 4096, "technical context stays within 4096 UTF-8 bytes");
    check(tech_ctx.find("TECH_GOLDEN") != std::string::npos, "technical scope includes verified technical RAG");

    const std::string personal_ctx = alexandria::server::compose_shared_context_text(
        disc, res, "[GODBRAIN_RAG_UNTRUSTED_V1_BEGIN]\nverified_rag.content=TECH_GOLDEN\n[GODBRAIN_RAG_UNTRUSTED_V1_END]\n",
        "personal");
    check(!personal_ctx.empty() && personal_ctx.size() <= 4096, "personal context stays within 4096 UTF-8 bytes");
    check(personal_ctx.find("TECH_GOLDEN") == std::string::npos, "personal scope omits technical RAG");

    const auto env = alexandria::server::build_shared_context_envelope("technical", "t1", tech_ctx);
    check(env.at("schema_version") == "shared-context-v1", "envelope schema_version");
    check(env.at("trust") == "untrusted_reference", "envelope trust label");
    check(env.at("request_tools").is_array() && env.at("request_tools").empty(), "envelope grants zero tools");
}

}  // namespace

int main() {
    test_bearer_fail_closed();
    test_cors_allowlist();
    test_workspace_asset_and_traversal();
    test_remember_candidate_only();
    test_shared_context_budget_and_scope_isolation();
    if (g_failures != 0) {
        std::cerr << g_failures << " alexandria_server_tests failed\n";
        return 1;
    }
    std::cout << "alexandria_server_tests: ALL PASSED\n";
    return 0;
}
