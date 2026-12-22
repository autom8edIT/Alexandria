# Alexandria — Standalone Shared AI Memory Engine

**Model-agnostic, local-first Shared AI Memory, Working Shelves, and Visual Workspace** extracted cleanly from [GodBrain](https://github.com/usrname1git/GodBrain) with **zero extra packages, zero GPU requirements, and zero Windows kernel baggage**.

Clone or fork *just* the memory engine — drop it next to any local LLM, Copilot CLI, Claude Code, Codex, or custom agent workflow.

## Why Alexandria Exists

Every time you start a new chat session or switch AI models, you start from zero. Dumping raw chat transcripts into a vector database turns into an unverified junkyard.

Alexandria solves both with a strict **two-layer trust architecture** in native C++20 + MongoDB:

1. **Working Shelves (`discussion_messages`, `research_notes`) — Untrusted Continuity:**
   - Agents save bounded working turns and research handoffs with source references and legacy Keccak-256 content hashes.
   - Always returned with `trust: "untrusted"`, `promoted: false`. Never contaminates verified knowledge.
   - Strict `technical` vs `personal` scope isolation.
2. **Golden Records (`rag_documents`, `rag_provenance`) — Verified Manual:**
   - Ingestion accepts **only** `trust_tier == "candidate"` through an immutable `$setOnInsert` state machine (`staging -> validated -> committed`).
   - Only an explicit, bearer-authenticated human judgment (`POST /api/judge` with non-blank `reasoning`) can promote a candidate to `verified`, `rejected`, or `stale`.
   - Retrieval (`RagEngine` / `rag-service`) serves verified technical records with atomic versioned generations (`rag-rebuild`).

## What's Inside (~600 KB Total)

| Component | Path | Purpose |
|---|---|---|
| **Core Memory Engine** | `include/`, `src/` | C++20 MongoDB store, ingestion state machine, Working Shelves, Keccak-256 provenance, evidence freshness policy, and `RagEngine` |
| **Standalone HTTP + UI Server** | `src/alexandria_server_main.cpp` | Loopback-only (`127.0.0.1:8083`) bearer-authenticated API (`/api/shelf`, `/api/context`, `/api/remember`, `/api/judge`, `/api/index`, `/api/graph`, `/api/node`, `/v1/*`) + Old Glory Visual Workspace UI |
| **CLI Binaries** | `memory-store`, `rag-service`, `rag-rebuild`, `rag-eval` | Strict stdin JSON ingestion CLI, loopback RAG server, atomic projection rebuilder, and offline retrieval evaluator |
| **Old Glory Visual Workspace** | `workspace/` | Zero-dependency HTML/CSS/JS visual knowledge base & interactive graph viewer served straight from `alexandria-server` |
| **PowerShell Client** | `client/powershell/Alexandria-SharedMemory.ps1` | `Get-GodBrainSharedContext`, `Save-GodBrainWorkingTurn`, `Save-GodBrainResearchHandoff`, `Export-GodBrainSharedHandoff` |
| **Linux POSIX C++17 Client** | `client/linux/` | Standalone `godbrain-memory` binary (`make && make test`) with `agent-instructions.md` |

## Quick Start (5 Minutes)

### 1. Prerequisites
- **CMake 3.25+** and a **C++20 compiler** (MSVC 2022 on Windows, GCC/Clang on Linux)
- **MongoDB** (local `mongodb://127.0.0.1:27017` — not required to run offline unit tests)
- **mongo-c-driver** (optional for offline protocol tests; required for live MongoDB + `alexandria-server`):
  - **Windows:** `.\scripts\Fetch-MongoCDriver.ps1` (installs to `C:\Tools\mongo-c-driver`)
  - **Debian / Devuan / Ubuntu:** `sudo apt install libmongoc-dev libbson-dev`

### 2. Build & Run Offline Tests

```powershell
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### 3. Run Standalone Shared AI Memory + Visual Workspace

```powershell
$env:MONGODB_URI = "mongodb://127.0.0.1:27017"
$env:MONGODB_DB_NAME = "alexandria"
$env:ALEXANDRIA_API_TOKEN = "<your-local-secret-token>"
.\build\Release\alexandria-server.exe
```

Open **`http://127.0.0.1:8083/workspace`** in your browser.

### 4. Wire Any Agent (PowerShell or Linux)

**PowerShell:**
```powershell
. .\client\powershell\Alexandria-SharedMemory.ps1
$mem = Get-GodBrainSharedContext -Query "current task" -ThreadId "my-task"
Save-GodBrainResearchHandoff -Title "Root cause" -Text "Verified findings..." -ThreadId "my-task" -Sources @("path/file.cpp:42")
```

**Linux / POSIX:**
```bash
cd client/linux && make && make test
./build/godbrain-memory context --thread my-task --query "current task"
```

## Security Invariants

- **Loopback-only (`127.0.0.1`)** with explicit localhost CORS allowlist — never binds `0.0.0.0`.
- **Fail-closed Bearer auth:** All writes, shelf reads, context lookups, and judgments return `503` if `ALEXANDRIA_API_TOKEN` / `GODBRAIN_API_TOKEN` is unset, and `401` on mismatch (constant-time compare).
- **Zero execution surface:** No shell execution, no LLM runner, no privilege elevation, no remote MCP server.
- **4 KiB bounded context:** `/api/context` enforces strict UTF-8-safe framing (`[GODBRAIN_RAG_UNTRUSTED_V1_BEGIN]` ... `END`) and `request_tools: []` so retrieved text can never masquerade as authority.
- **Strict scope isolation:** `personal` scope is never attached to technical RAG search or technical prompts.

## License

Copyright (c) 2026 [Autom8edIT](https://autom8ed.me).  
Licensed under the **PolyForm Noncommercial License 1.0.0** — free for personal and noncommercial use. See [`LICENSE`](LICENSE) for commercial licensing terms.
