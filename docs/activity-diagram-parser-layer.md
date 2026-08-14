# Activity Diagram — Parser Layer (Runtime + clang engine)

Rendered from the actual code: `parser_runtime/` and `src/` (C++ `clang_parser` core). *Gateway removed.*

```mermaid
flowchart TB
    classDef runtime fill:#E3F2FD,stroke:#1E88E5,color:#0D47A1
    classDef clang  fill:#FFF3E0,stroke:#EF6C00,stroke-width:2px,color:#E65100
    classDef cache  fill:#FFF8E1,stroke:#FFB300,color:#8D6E00
    classDef out    fill:#E8F5E9,stroke:#43A047,color:#1B5E20
    classDef s3     fill:#FFE0B2,stroke:#F57C00,color:#B33E00
    classDef err    fill:#FFEBEE,stroke:#E53935,color:#B71C1C

    START(("Client sends parse request\n(source files, target function)")):::runtime
    DONE(("Client receives final parse result")):::runtime

    %% ───────────────────────── RUNTIME ─────────────────────────
    subgraph R["Parser Runtime (Python / FastAPI) — :8000"]
        direction TB
        WC["Put pipeline in 'parsing' state"]:::runtime
        PCH{"Use a shared prebuilt header ?"}:::runtime
        BUILDPCH["Build precompiled header (clang++)"]:::runtime
        SRC["Discover C/C++ source files to parse"]:::runtime
        CMD["Compose parser command\n(cache, CFG, output flags + compile DB)"]:::runtime
        SUB["Run clang_parser\n(with CPU/memory limits & timeout)"]:::runtime
        RC{"Parse succeeded ?"}:::runtime
        ASSEMBLE["Collect results into JSON envelope\n(symbols, CFG, diagnostics, includes, macros)"]:::runtime
        SIZE{"Store results off-box ?"}:::runtime
        UPLOAD["Upload results to artifact storage (S3)"]:::s3
        STORE["Keep results inline\n(write manifest)"]:::out
        ASTUPL["Back up AST snapshots to storage (async)"]:::s3
        FAIL["Record parse failure"]:::err
        WARMOK["Mark pipeline warm / ready"]:::runtime
    end

    %% ───────────────────────── C++ CORE ─────────────────────────
    subgraph C["clang_parser (C++ / LibTooling) — Clang API"]
        direction TB
        M["Bootstrap C++ tool\n(load CLI options into ParserContext)"]:::clang
        CS["Drive per-file parse pipeline"]:::clang
        RESOLVE["Resolve the real compile command\n(from compile DB or CLI flags)"]:::clang
        CH{"Reusable AST cache available ?"}:::cache
        FAILCACHE{"Was a similar failure already cached ?"}:::cache
        STUB{"Is it a compiler-generated stub ?"}:::cache
        SKIPERR["Record error & skip this file"]:::err
        COLD["Compile source → serialized AST (cold)\n(Clang -emit-ast)"]:::clang
        ASTD[("Serialized AST cache\n(.ast + .meta)")]:::cache
        LOAD["Load serialized AST(s)"]:::clang
        ACTION["Rebuild AST context\n(Translation Unit)"]:::clang
        EXT["Extract semantics per feature\n(entities, includes, macros, diagnostics)"]:::clang
        PUSH["Accumulate per-file extract result"]:::clang
        OUT{"Output mode ?"}:::clang
        SEPARATE["Write one file per concern\n(symbols, CFG, diagnostics, index)"]:::out
        STATUS["Emit status summary"]:::out
        ENVOUT["Emit single JSON envelope\n(metadata + index + results)"]:::out
    end

    %% ───────────────────────── EDGES (data on connections) ─────────────────────────
    START -- "parse request (paths, files, target function, flags)" --> SRC
    SRC -- "discovered source file paths" --> WC
    WC -- "cache dir + project path" --> PCH
    PCH -- "no: skip PCH" --> CMD
    PCH -- "yes: build it" --> BUILDPCH
    BUILDPCH -- "prebuilt header ready" --> CMD
    CMD -- "command line + env + resource limits" --> SUB
    SUB -- "exit status + stdout + stderr" --> RC
    RC -- "ok: result artifacts (symbols, CFG, diagnostics, ...)" --> ASSEMBLE
    RC -- "failed: error info" --> FAIL
    ASSEMBLE -- "results envelope + size" --> SIZE
    SIZE -- "large: upload out of box" --> UPLOAD
    SIZE -- "small: keep inline" --> STORE
    UPLOAD -- "results stored" --> ASTUPL
    STORE -- "results kept" --> ASTUPL
    ASTUPL -- "AST snapshots backed up" --> WARMOK
    WARMOK -- "final result (metadata, delivery, index, results)" --> DONE
    FAIL -- "final result with error info" --> DONE

    SUB -- "launch child process → options in → JSON out" --> M
    M -- "configured tool options (cache, flags, features)" --> CS
    CS -- "source file paths" --> RESOLVE
    RESOLVE -- "resolved compile command" --> CH
    CH -- "warm hit: cached AST path" --> ASTD
    CH -- "miss: continue checking" --> FAILCACHE
    FAILCACHE -- "yes: prior failure found" --> SKIPERR
    FAILCACHE -- "no: next check" --> STUB
    STUB -- "yes: auto-generated stub" --> SKIPERR
    STUB -- "no: compile from source" --> COLD
    COLD -- "serialized AST (.ast + .meta)" --> ASTD
    ASTD -- "list of AST files" --> LOAD
    LOAD -- "AST context ready" --> ACTION
    ACTION -- "translation unit" --> EXT
    EXT -- "extracted features (entities, includes, macros, diagnostics)" --> PUSH
    PUSH -- "accumulated results" --> OUT
    OUT -- "yes: one file per concern" --> SEPARATE
    OUT -- "no: single envelope" --> ENVOUT
    SEPARATE -- "per-concern files written" --> STATUS
```
