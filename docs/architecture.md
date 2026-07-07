# Architecture

## Overview

```mermaid
flowchart TD
    subgraph L0["L0 — Project Storage (VOL)"]
        SRC[Source files + compile_commands.json]
    end

    subgraph L1["L1 — Parser Gateway :8080"]
        GW[Ingress API]
        RTR[Router / Registry]
        JQ[Async Job Queue]
    end

    subgraph L2["L2 — Project Runtime :8000"]
        WCM[Warm/Cold Manager]
        PCH[PCH Builder]
        DRV[clang_parser C++]
        EXT[Extractor Plugins]
        LC[(Local Cache /cache)]
    end

    subgraph L3["L3 — ART Storage"]
        S3A[(ast-snapshots)]
        S3R[(parse-results)]
    end

    SRC --> GW
    GW --> RTR --> WCM
    WCM --> PCH --> DRV
    DRV --> EXT --> LC
    LC -.->|async| S3A
    LC -->|small JSON| GW
    LC -->|large JSON| S3R --> GW
```

The C++ `clang_parser` binary is the AST driver. Python layers handle routing, lifecycle, PCH orchestration, and artifact storage — they do not replace LibTooling.

---

## Phase 0 — Contracts

**Location:** `schemas/`

| Schema | Purpose |
|--------|---------|
| `parse_request.json` | Gateway/runtime parse request body |
| `parse_response.json` | Unified output envelope |
| `events.json` | Runtime event names |
| `gateway_routes.json` | Gateway route catalog |

Output envelope:

```json
{
  "metadata": { "parser_version": "1.4.0", "schema_version": "1.0", ... },
  "index": { "files": [...], "functions": [...] },
  "results": [ { "file": "...", "functions": [...], ... } ],
  "delivery": { "mode": "inline | s3_uri", ... }
}
```

---

## C++ Parser Core

**Location:** `src/`

### Module map

| Module | Files | Role |
|--------|-------|------|
| CLI | `CLI.cpp`, `CLI.h` | Command-line flags |
| Compilation | `CompilationService.cpp` | AST cache build, compile DB, PCH-aware compile |
| AST Cache | `ASTCache.cpp` | `.ast` / `.meta` / `.failed` invalidation |
| Extractors | `*Extractor.cpp`, `IExtractor.h` | Pluggable analysis plugins (Phase 4) |
| CFG | `CFGBuilder.cpp` | Structured control-flow graphs |
| AST | `CursorExtractor.cpp` | Functions, classes, enums, calls, templates |
| Output | `OutputIndex.cpp`, `JSONSerializer.cpp` | Index + stdout envelope |
| Resources | `ClangResource.cpp`, `PathUtils.cpp` | Resource dir, path remap |

### Parse pipeline

```
Source files / .ast cache
        │
        ▼
CompilationService::ensure_ast_cache()   ← cold: compile .ast
        │                                  ← warm: reuse valid .ast
        ▼
CompilationService::parse_ast_files()    ← load .ast, run extractors
        │
        ▼
JSON envelope → stdout
```

### AST cache

Cache files live under `-cache-dir` (default `./output/ast/`):

```
sample_a1b2c3d4e5f6.ast        # Serialized AST
sample_a1b2c3d4e5f6.ast.meta   # {source, source_mtime, command_hash, pch_hash, parser_version}
sample_x.ast.failed            # Cached compile failure
```

Invalidation: source mtime change, compile-command hash change, PCH hash change, parser version change.

### Extractor plugins (Phase 4)

Registered via `-extractors=cursor,includes,macros,diags` (all enabled by default).

| Plugin | Output fields | Mechanism |
|--------|--------------|-----------|
| `cursor` | `functions`, `classes`, `enums`, `namespaces`, `typedefs`, `templates`, `variables` | `RecursiveASTVisitor` |
| `includes` | `includes`, `deps` (nodes + edges) | `PPCallbacks` |
| `macros` | `macros.definitions`, `macros.expansions` | `PPCallbacks` + preprocessor fallback |
| `diags` | `diagnostics` | Chained `DiagnosticConsumer` |

Interface:

```cpp
class IExtractor {
  virtual std::string name() const = 0;
  virtual void on_begin_source_file(clang::CompilerInstance &ci);
  virtual void on_translation_unit(clang::ASTContext &ctx);
  virtual void merge_into(llvm::json::Object &file_result) = 0;
};
```

---

## Phase 1 — Parser Gateway

**Location:** `parser_gateway/`

| Component | File | Role |
|-----------|------|------|
| Ingress | `gateway_server.py` | FastAPI app on port 8080 |
| Router | `router.py` | Consistent hashing + explicit project routing |
| Registry | `registry.py` | In-memory or Redis-backed runtime pool |
| Proxy | `proxy.py` | HTTP forward to runtime pods |
| Jobs | `job_queue.py` | Async parse job queue |
| Sandbox | `sandbox.py` | Restrict `project_path` to `VOL_ROOT` |

Routing: `project_id` → explicit mapping (config/Redis) or consistent hash fallback.

---

## Phase 2 — Runtime Daemon

**Location:** `parser_runtime/`

| Component | File | Role |
|-----------|------|------|
| Server | `runtime_server.py` | FastAPI app on port 8000 |
| Runner | `parser_runner.py` | Subprocess `clang_parser`, envelope assembly |
| Warm/Cold | `warm_cold.py` | State machine: `COLD_BOOTING`, `WARM_READY`, `STALE`, `FAILED` |

### Cache layout (per project)

```
/cache/{project_id}/
├── ast/              # .ast binary cache
├── cfg/              # Per-function CFG JSON files
├── results/          # parse_result_{job_id}.json
├── pch/              # vendor.pch + vendor_pch.h
├── art/              # Local ART fallback (no S3)
└── runtime_state.json
```

---

## Phase 3 — PCH + ART

### PCH layer

**Location:** `parser_runtime/pch_manager.py`

On first parse per project:
1. Generate `vendor_pch.h` from system + project headers
2. Compile to `/cache/{project_id}/pch/vendor.pch` via `clang++-18`
3. Pass `-pch-file=...` to `clang_parser`
4. AST compiles use `-include-pch` automatically

Disable with `ENABLE_PCH=false`.

### ART storage

**Location:** `parser_runtime/art_storage.py`

| Bucket | Content | Trigger |
|--------|---------|---------|
| `ast-snapshots` | `{project_id}/{cache_key}.ast` | After successful cold compile (async) |
| `parse-results` | `{project_id}/{job_id}/parse_result.json` | Result size > `INLINE_THRESHOLD_BYTES` |

Backends:
- **S3/MinIO** when `S3_ENDPOINT_URL` is set
- **Local** `file://` URIs under `/cache/{project_id}/art/` otherwise

---

## Phase 4 — Extractor Plugins

See [C++ Parser Core → Extractor plugins](#extractor-plugins-phase-4) above.

Each per-file result includes an `extractors` array listing which plugins contributed data.

---

## Entrypoint Modes

`entrypoint.sh` selects mode by environment variable:

| Env | Mode | Command |
|-----|------|---------|
| `GATEWAY_MODE=daemon` | Gateway | `uvicorn parser_gateway.gateway_server:app` |
| `RUNTIME_MODE=daemon` | Runtime | `uvicorn parser_runtime.runtime_server:app` |
| (default) | Batch | `clang_parser <files> [flags]` |