# Báo cáo kỹ thuật — Clang Parser Layer

**Dự án:** Clang Parser (clang-setup)  
**Phiên bản parser:** `1.4.0`  
**Schema:** `1.0`  
**Nền tảng compiler:** LLVM / Clang **18** (LibTooling)  
**Mục đích tài liệu:** Hỗ trợ trình bày / bảo vệ phần **Parser** với giảng viên — mô tả bài toán, kiến trúc, cách trích AST, chỗ gọi Clang API, luồng chạy, và bằng chứng hiện thực.

---

## Mục lục

1. [Tóm tắt điều hành](#1-tóm-tắt-điều-hành)
2. [Bài toán và phạm vi](#2-bài-toán-và-phạm-vi)
3. [Kiến trúc tổng thể](#3-kiến-trúc-tổng-thể)
4. [Ba khái niệm “AST” cần phân biệt](#4-ba-khái-niệm-ast-cần-phân-biệt)
5. [Cách trích xuất AST từ một project](#5-cách-trích-xuất-ast-từ-một-project)
6. [Sử dụng Clang như thế nào](#6-sử-dụng-clang-như-thế-nào)
7. [Code map — Clang API nằm ở đâu](#7-code-map--clang-api-nằm-ở-đâu)
8. [Luồng chạy chi tiết (activity flow)](#8-luồng-chạy-chi-tiết-activity-flow)
9. [Warm / Cold và invalidation](#9-warm--cold-và-invalidation)
10. [PCH và ART storage](#10-pch-và-art-storage)
11. [Extractor plugins](#11-extractor-plugins)
12. [Hợp đồng dữ liệu (API & schema)](#12-hợp-đồng-dữ-liệu-api--schema)
13. [Cấu trúc thư mục và module](#13-cấu-trúc-thư-mục-và-module)
14. [Demo thực thi](#14-demo-thực-thi)
15. [Trạng thái triển khai](#15-trạng-thái-triển-khai)
16. [Điểm mạnh, giới hạn, hướng phát triển](#16-điểm-mạnh-giới-hạn-hướng-phát-triển)
17. [Gợi ý trình bày trước giảng viên](#17-gợi-ý-trình-bày-trước-giảng-viên)
18. [Câu hỏi thường gặp (FAQ)](#18-câu-hỏi-thường-gặp-faq)
19. [Phụ lục](#19-phụ-lục)

---

## 1. Tóm tắt điều hành

Hệ thống **Clang Parser** phân tích mã nguồn C/C++ ở mức **semantic** (hàm, class, include, macro, diagnostic, CFG…) bằng **LLVM/Clang LibTooling**, rồi xuất ra **JSON envelope** chuẩn để các hệ thống phía sau (ví dụ core Java) tiêu thụ.

Thiết kế tách rõ ba lớp:

| Lớp | Công nghệ | Vai trò |
|-----|-----------|---------|
| **Parser Gateway** | Python / FastAPI | Ingress HTTP, route theo `project_id`, health, job async |
| **Parser Runtime** | Python / FastAPI | Daemon theo project: warm/cold, PCH, cache local, gọi binary, delivery S3 |
| **clang_parser (core)** | C++ / LibTooling | **Nơi duy nhất gọi Clang API** để materialize AST và trích thông tin |

**Luồng cốt lõi (2 pha Clang):**

1. **Materialize AST (cold):** compile source → file binary `.ast` (có thể kèm PCH).  
2. **Consume AST (mọi lần parse):** load `.ast` → `ASTContext` → extractors walk tree → JSON.

**Runtime không thay thế Clang:** Python **không** import libclang; chỉ `subprocess` chạy `clang_parser` và (tùy chọn) `clang++` để build PCH.

---

## 2. Bài toán và phạm vi

### 2.1. Bài toán

Trong môi trường phân tích / kiểm chứng mã C/C++ quy mô project:

- Cần **parse đúng ngữ cảnh compile** (include path, macro `-D`, standard, flags từ build system).
- Cần **tái sử dụng** kết quả parse (không cold-compile lại mỗi request).
- Cần **tách service** (HTTP, multi-project, storage) khỏi logic compiler.
- Cần **hợp đồng JSON ổn định** cho consumer phía sau.

### 2.2. Trong phạm vi Parser

- Đọc source + `compile_commands.json` (hoặc flags CLI).
- Sinh / tái sử dụng **AST binary cache** (`.ast`).
- Trích entities, includes, macros, diagnostics, CFG (theo cấu hình).
- Xuất JSON + metadata + delivery (`inline` / `s3_uri`).
- Gateway/runtime cho vận hành production-like.

### 2.3. Ngoài phạm vi (hoặc planned)

- Consumer Java dựng full **INode tree** semantic (Phase 5+ — planned).
- Phân tích interprocedural toàn program nâng cao ngoài extractors hiện có.
- Thay thế hoàn toàn IDE/clangd; đây là **batch/service parser**, không phải language server.

---

## 3. Kiến trúc tổng thể

### 3.1. Sơ đồ lớp (high-level)

```mermaid
flowchart TD
    subgraph L0["L0 — Project Storage VOL NFS/EFS"]
        SRC["Source .cpp / .h"]
        COMPDB["compile_commands.json"]
    end

    subgraph L1["L1 — Parser Gateway :8080"]
        GW["Ingress API"]
        RTR["Router / Registry\nconsistent hash project_id"]
        JQ["Async Job Queue"]
    end

    subgraph L2["L2 — Project Runtime :8000"]
        WCM["Warm/Cold Manager"]
        PCH["PCH Builder clang++"]
        DRV["clang_parser C++"]
        EXT["Extractor Plugins"]
        LC[("Local cache /cache")]
    end

    subgraph L3["L3 — ART Storage MinIO/S3"]
        S3A[("ast-snapshots")]
        S3R[("parse-results")]
    end

    SRC --> GW
    COMPDB -.-> DRV
    GW --> RTR --> WCM
    WCM --> PCH --> DRV
    DRV --> EXT --> LC
    LC -.->|async| S3A
    LC -->|JSON nhỏ| GW
    LC -->|JSON lớn| S3R --> GW
```

### 3.2. Ai gọi Clang?

```text
Client
  │ HTTP
  ▼
Gateway (Python)          ❌ không gọi Clang API
  │ HTTP proxy
  ▼
Runtime (Python)          ❌ không gọi LibTooling
  │ subprocess
  │   ├─ clang++-18       ✅ chỉ build PCH (CLI compiler)
  │   └─ clang_parser     ✅ LibTooling + AST APIs
  ▼
LLVM/Clang libraries
```

**Điểm then chốt khi bảo vệ:**  
> “Gọi Clang API” = code **C++** trong `src/`.  
> Runtime = **orchestration + cache + HTTP**, không phải binding Clang trong Python.

### 3.3. Ba chế độ entry (`entrypoint.sh`)

| Env | Mode | Lệnh chính |
|-----|------|------------|
| `GATEWAY_MODE=daemon` | Gateway | `uvicorn parser_gateway.gateway_server:app` |
| `RUNTIME_MODE=daemon` | Runtime | `uvicorn parser_runtime.runtime_server:app` |
| (mặc định) | Batch | `clang_parser <files> [flags]` |

---

## 4. Ba khái niệm “AST” cần phân biệt

Rất dễ nhầm khi nói “trích AST”. Trong project có **ba lớp**:

| # | Khái niệm | Hình thức | Ai tạo | Dùng để |
|---|-----------|-----------|--------|---------|
| 1 | **AST binary cache** | File `*.ast` (+ `*.ast.meta`) trên disk | Pha cold: `-emit-ast` / `GeneratePCHAction` | Tái sử dụng, upload ART |
| 2 | **AST in-memory** | `clang::ASTContext` + Translation Unit | Pha load: `ASTFrontendAction` | Walk / extract |
| 3 | **Kết quả semantic JSON** | `results[]` trong envelope | Extractors | Consumer phía sau |

**Hệ thống không dump toàn bộ cây AST dạng text/JSON đầy đủ** (quá lớn, ít dùng cho integration).  
Sản phẩm giao tiếp chính là **JSON semantic** + **cache `.ast`** để parse lại nhanh.

---

## 5. Cách trích xuất AST từ một project

### 5.1. Input cần có

```text
Project
├── src/**/*.cpp, *.h, ...
└── build/compile_commands.json   ← khuyến nghị (CMake -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
```

`compile_commands.json` cho Clang biết **mỗi file compile với flags nào** (`-I`, `-std`, `-D`, …).  
Không có compile DB: truyền flags sau `--` (phù hợp fixture nhỏ).

### 5.2. Cách 1 — CLI `clang_parser` (hiểu core)

```bash
# Có compilation database
./build/clang_parser \
  -p /path/to/project/build \
  -cache-dir=./output/ast \
  -index-out=./output \
  -func=MyClass::method \
  /path/to/project/src/file.cpp

# Không có compile_db
./build/clang_parser \
  -cache-dir=./output/ast \
  fixtures/sample/sample.cpp \
  -- -std=c++17 -Ifixtures/sample
```

**Sau khi chạy:**

| Đường dẫn | Nội dung |
|-----------|----------|
| `output/ast/*.ast` | Binary AST |
| `output/ast/*.ast.meta` | Metadata invalidation |
| **stdout** | JSON envelope đầy đủ |
| `output/index.json` (nếu `-index-out`) | Index tóm tắt |
| `output/cfg/*.json` (nếu CFG) | CFG theo hàm |

### 5.3. Cách 2 — Parse từ `.ast` đã có (fast path)

```bash
clang_parser /path/to/cache/sample_xxx.ast -func=distance -cfg-out=./output/cfg
```

Bỏ qua compile source; chỉ load AST binary và extract.

### 5.4. Cách 3 — Runtime / Gateway (luồng service)

```bash
docker compose up gateway runtime redis minio

curl -s -X POST http://localhost:8080/parse \
  -H "Content-Type: application/json" \
  -d '{
    "project_id": "default",
    "project_path": "/input/fixtures/sample/sample.cpp",
    "func": "distance"
  }'
```

Pipeline tương đương CLI, thêm: routing, warm/cold state, PCH orchestration, delivery S3, registry.

### 5.5. Pipeline logic (tóm tắt thuật toán)

```text
for each source_file in project:
    compile_args = resolve from compile_commands (or CLI --)
    if AST cache valid (mtime, command_hash, pch_hash, parser_version):
        use existing .ast                          # WARM
    else:
        ClangTool: compile with -emit-ast → .ast   # COLD
        write .ast.meta

ClangTool: load all .ast files
    → ASTFrontendAction
    → HandleTranslationUnit(ASTContext)
    → each extractor walks / hooks → merge JSON

serialize envelope → stdout (và file results khi qua Runtime)
```

---

## 6. Sử dụng Clang như thế nào

### 6.1. Lựa chọn công nghệ

| Lựa chọn | Lý do |
|----------|-------|
| **LibTooling** (C++) | Cùng stack với compiler; đúng compile flags; FrontendAction/AST full fidelity |
| Không dùng Python libclang cho core | Tránh dual-stack; extractors phức tạp (CFG, PCH, emit-ast) ổn định hơn ở C++ |
| LLVM **18** | Khớp Docker/`clang++-18`, resource-dir, tooling APIs |

Link CMake (rút gọn): `clangTooling`, `clangAST`, `clangFrontend`, …

### 6.2. Hai pha Clang chi tiết

#### Pha 1 — Materialize (cold): source → `.ast`

| Thành phần | Chi tiết |
|------------|----------|
| API | `clang::tooling::ClangTool` |
| Action | `clang::GeneratePCHAction` (factory LibTooling) |
| Flags inject | `-emit-ast`, `-o <path.ast>`, optional `-include-pch`, `-resource-dir`, strip `-c`/`-o` gốc |
| Nguồn flags | `CompilationDatabase` từ `-p` / `compile_commands.json` |
| Kết quả | File binary `.ast` + `.meta` |

**Ý nghĩa:** “Đóng băng” Translation Unit đã parse/semantical-analyze để lần sau không recompile source.

#### Pha 2 — Consume: `.ast` → `ASTContext` → JSON

| Thành phần | Chi tiết |
|------------|----------|
| API | `ClangTool` với list file `.ast` |
| Action | Custom `ParseAction` extends `ASTFrontendAction` |
| Consumer | `ParseConsumer::HandleTranslationUnit(ASTContext &)` |
| Extract | `IExtractor::on_translation_unit` / `on_begin_source_file` |
| Kết quả | `context.results` → JSON stdout |

### 6.3. PCH (bổ trợ pha 1)

Runtime (Python) có thể prebuild:

```text
clang++-18 -x c++-header vendor_pch.h -o vendor.pch [flags -I ...]
```

Sau đó `clang_parser -pch-file=vendor.pch` → inject `-include-pch` khi emit AST, giảm chi phí header hệ thống.

### 6.4. Những gì Clang **không** làm trong Gateway/Runtime Python

- Không `CXTranslationUnit` (libclang C API) từ Python.
- Không parse source bằng regex.
- Không giữ long-lived `CompilerInstance` trong Python process.

Mỗi request parse (qua runtime) thường = **một subprocess `clang_parser`**, tận dụng cache **trên filesystem** (`.ast`, PCH), không nhất thiết giữ AST trong RAM giữa các request.

---

## 7. Code map — Clang API nằm ở đâu

### 7.1. Bảng tra cứu nhanh

| File | Vai trò | Clang / LLVM API chính |
|------|---------|-------------------------|
| `src/main.cpp` | Entry CLI | `clang::tooling::CommonOptionsParser` |
| `src/CLI.cpp` / `CLI.h` | Flags `-cache-dir`, `-func`, `-extractors`… | LLVM `cl::opt` |
| `src/CompilationService.cpp` | **Pipeline emit + load AST** | `ClangTool`, `GeneratePCHAction`, ArgumentsAdjuster |
| `src/ASTCache.cpp` | Valid cache / meta / failed | Filesystem + hash metadata |
| `src/ASTExtractor.cpp` | **Cầu nối ASTContext** | `ASTFrontendAction`, `ASTConsumer` |
| `src/CursorExtractor.cpp` | Entities | `RecursiveASTVisitor`, `TranslationUnitDecl` |
| `src/IncludeExtractor.cpp` | Includes / deps | `PPCallbacks` |
| `src/MacroExtractor.cpp` | Macros | `PPCallbacks` + preprocessor |
| `src/DiagExtractor.cpp` | Diagnostics | `DiagnosticConsumer` |
| `src/CFGBuilder.cpp`, `CustomCfgBuilder.cpp` | Control-flow graph | Walk `Stmt` / `Expr` |
| `src/JSONSerializer.cpp`, `OutputIndex.cpp` | Envelope / index | `llvm::json` |
| `src/ClangResource.cpp` | resource-dir builtins | Detect Clang resource |
| `parser_runtime/parser_runner.py` | Spawn binary | `subprocess` — **không** Clang API |
| `parser_runtime/pch_manager.py` | Build PCH | `subprocess clang++` |
| `parser_runtime/warm_cold.py` | State machine | State file JSON |
| `parser_runtime/art_storage.py` | S3/local ART | boto/local I/O |
| `parser_gateway/*` | Route / proxy / jobs | HTTP only |

### 7.2. Đoạn logic then chốt (tham chiếu code)

**Entry:**

```text
main.cpp
  CommonOptionsParser::create(argc, argv)
  CompilationService::run(options_parser)
  serialize metadata + results → stdout JSON
```

**Cold emit AST** (`CompilationService::ensure_ast_cache`):

```text
resolve_compile_args(compilations, source)
if is_cache_valid(...): return true
ClangTool(compilations, [source])
  + ArgumentsAdjuster: -emit-ast -o ast_path [-include-pch] [-resource-dir]
  run(GeneratePCHAction)
write .ast.meta
```

**Load + extract** (`parse_ast_files` + `ASTExtractor`):

```text
ClangTool(dummy_db, ast_files)
  run(ParseActionFactory → ParseAction)
ParseAction::CreateASTConsumer → ParseConsumer
ParseConsumer::HandleTranslationUnit(ASTContext &ctx)
  for extractor: on_translation_unit(ctx)
  merge_into(file JSON) → context.results
```

**Cursor walk:**

```text
CursorExtractor::on_translation_unit
  ParseVisitor.TraverseDecl(ctx.getTranslationUnitDecl())
  → functions, classes, enums, namespaces, typedefs, templates, variables
```

### 7.3. Interface extractor (mở rộng được)

```cpp
// src/IExtractor.h (ý tưởng)
class IExtractor {
  virtual std::string name() const = 0;
  virtual void on_begin_source_file(clang::CompilerInstance &ci);
  virtual void on_translation_unit(clang::ASTContext &ctx);
  virtual void merge_into(llvm::json::Object &file_result) = 0;
};
```

Đăng ký qua `-extractors=cursor,includes,macros,diags` (mặc định bật đủ).

---

## 8. Luồng chạy chi tiết (activity flow)

### 8.1. Bảng 12 bước end-to-end (qua Gateway)

| Bước | Component | Việc làm | Dùng Clang? |
|------|-----------|----------|-------------|
| 1 | Client | `POST /parse` | Không |
| 2 | Gateway Ingress | Nhận/validate body | Không |
| 3 | Sandbox | Restrict path trong `VOL_ROOT` | Không |
| 4 | Router + Registry | `project_id` → runtime URL | Không |
| 5 | Proxy | Forward HTTP tới Runtime | Không |
| 6 | WarmColdManager | `COLD_BOOTING` / `WARM_READY` / … | Không (chỉ state) |
| 7 | PCH Manager | Build/reuse `vendor.pch` | **Có — `clang++` CLI** |
| 8 | `parser_runner` | Build argv, `subprocess` `clang_parser` | Gián tiếp |
| 9a | `CompilationService` cold | `-emit-ast` → `.ast` | **Có — LibTooling** |
| 9b | Cache warm | Reuse `.ast` valid | Có (validate; không recompile) |
| 10 | `ASTExtractor` + plugins | Load `.ast`, walk `ASTContext` | **Có — LibTooling** |
| 11 | Local cache + ART | Ghi results; async upload `.ast`/JSON lớn | Không |
| 12 | Delivery | `inline` nếu ≤ 5MB; else `s3_uri` | Không |

### 8.2. Sequence diagram — 1 request parse

```mermaid
sequenceDiagram
    participant C as Client
    participant G as Gateway :8080
    participant R as Runtime :8000
    participant P as clang_parser C++
    participant CL as Clang LibTooling
    participant D as Disk cache .ast
    participant S3 as ART S3/MinIO

    C->>G: POST /parse {project_id, project_path, ...}
    G->>G: sandbox + route(project_id)
    G->>R: proxy POST /parse
    R->>R: WarmCold + optional PCH (clang++)
    R->>P: subprocess clang_parser ...

    loop mỗi source
        P->>D: check .ast.meta
        alt Cold miss
            P->>CL: ClangTool + GeneratePCHAction (-emit-ast)
            CL-->>D: write *.ast
        else Warm hit
            P->>D: reuse *.ast
        end
    end

    P->>CL: ClangTool load *.ast + ASTFrontendAction
    CL-->>P: ASTContext
    P->>P: Extractors → JSON envelope
    P-->>R: stdout JSON
    R->>D: write parse_result_{job}.json
    opt size > INLINE_THRESHOLD
        R->>S3: upload parse-results
    end
    opt success
        R->>S3: async upload ast-snapshots
    end
    R-->>G: ParseResponse + delivery
    G-->>C: JSON envelope
```

### 8.3. Flow diagram — zoom vùng Clang (dùng khi giảng viên hỏi sâu)

```mermaid
flowchart TB
    classDef py fill:#E8EAF6,stroke:#3949AB
    classDef clang fill:#FFF3E0,stroke:#EF6C00,stroke-width:2px
    classDef disk fill:#FFF8E1,stroke:#FFB300
    classDef out fill:#E8F5E9,stroke:#43A047

    subgraph PY["Python Runtime — orchestration"]
        PR["parser_runner.py\nsubprocess"]:::py
        PM["pch_manager.py\nclang++ → vendor.pch"]:::py
    end

    subgraph CPP["C++ clang_parser — Clang API"]
        M["main.cpp\nCommonOptionsParser"]:::clang
        CS["CompilationService::run"]:::clang
        V{"AST cache valid?"}
        E["ensure_ast_cache\n-emit-ast\nGeneratePCHAction"]:::clang
        L["parse_ast_files\nClangTool(*.ast)"]:::clang
        A["ParseAction / ParseConsumer\nHandleTranslationUnit"]:::clang
        X["Extractors walk AST"]:::clang
        J["JSON stdout"]:::out
    end

    AST[(".ast + .meta")]:::disk

    PR --> M
    PM -.->| -pch-file | E
    M --> CS --> V
    V -->|No| E --> AST
    V -->|Yes| AST
    AST --> L --> A --> X --> J
```

### 8.4. Sơ đồ kiến trúc đầy đủ (có nhãn Clang từng vùng)

```mermaid
flowchart TD
    classDef external fill:#ECEFF1,stroke:#607D8B
    classDef gateway fill:#E8EAF6,stroke:#3949AB
    classDef runtime fill:#E3F2FD,stroke:#1E88E5
    classDef clang fill:#FFF3E0,stroke:#EF6C00,stroke-width:2px
    classDef cache fill:#FFF8E1,stroke:#FFB300
    classDef s3 fill:#FFE0B2,stroke:#F57C00
    classDef noClang fill:#F5F5F5,stroke:#9E9E9E,stroke-dasharray: 4 3
    classDef planned fill:#FCE4EC,stroke:#E53935,stroke-dasharray: 5 5

    subgraph VOL["① VOL Storage"]
        SRC["Source + compile_commands"]
    end
    class VOL external

    subgraph GW["②–⑤ Gateway — ❌ không Clang"]
        API["Ingress /parse"]
        RTR["Router + Registry"]
    end
    class GW gateway
    class API,RTR noClang

    subgraph RT["Runtime"]
        WCM["⑥ Warm/Cold — ❌"]:::noClang
        PCH["⑦ PCH clang++ — ✅ CLI"]:::clang
        CP["⑧–⑩ clang_parser LibTooling — ✅"]:::clang
        EXT["⑪ Extractors — ✅ AST APIs"]:::clang
        LC[("⑫ Local /cache")]:::cache
    end
    class RT runtime

    S3A[("⑬ ast-snapshots")]:::s3
    DEL["⑭ Delivery inline/s3_uri — ❌"]:::noClang
    JAVA["⑮ Java consumer — Planned"]:::planned

    SRC --> API --> RTR --> WCM
    WCM --> PCH --> CP --> EXT --> LC
    SRC -.-> CP
    LC -.-> S3A
    LC --> DEL --> API
    API --> JAVA
```

---

## 9. Warm / Cold và invalidation

### 9.1. State machine Runtime

```mermaid
stateDiagram-v2
    [*] --> COLD_BOOTING: init / force_cold / no .ast
    COLD_BOOTING --> WARM_READY: parse OK + ast cached
    WARM_READY --> COLD_BOOTING: force_cold / cần rebuild
    WARM_READY --> STALE: thiếu compile_commands
    COLD_BOOTING --> FAILED: parse error
    WARM_READY --> FAILED: parse error
    FAILED --> COLD_BOOTING: retry
```

Implement: `parser_runtime/warm_cold.py`  
States: `COLD_BOOTING`, `WARM_READY`, `STALE`, `FAILED`.

### 9.2. Ý nghĩa vận hành

| Path | Hành vi | Chi phí |
|------|---------|---------|
| **Cold** | Compile source → `.ast`, rồi extract | Cao (Clang frontend full) |
| **Warm** | Load `.ast` hợp lệ → extract | Thấp hơn rõ (không recompile source) |

**Lưu ý trình bày:** Warm **không** có nghĩa “trả ngay `ParseResult.json` cũ bỏ qua extract”. Warm = **AST binary cache hit** bên trong `clang_parser`.

### 9.3. Điều kiện invalidation `.ast`

Cache miss / rebuild khi một trong các yếu tố đổi:

| Yếu tố | Ý nghĩa |
|--------|---------|
| Source mtime | File nguồn đã sửa |
| Command hash | Flags compile đổi |
| PCH hash | Precompiled header đổi |
| Parser version | Binary/parser đổi → AST format/logic có thể lệch |

File liên quan: `src/ASTCache.cpp`, meta `*.ast.meta`.

### 9.4. Layout cache runtime

```text
/cache/{project_id}/
├── ast/                 # *.ast, *.ast.meta, *.ast.failed
├── cfg/                 # CFG JSON theo hàm
├── results/             # parse_result_{job_id}.json, index.json
├── pch/                 # vendor.pch, vendor_pch.h, meta
├── art/                 # fallback local khi không có S3
└── runtime_state.json   # warm/cold state
```

---

## 10. PCH và ART storage

### 10.1. PCH (Phase 3)

| Mục | Chi tiết |
|-----|----------|
| Mục tiêu | Giảm thời gian cold khi header hệ thống/vendor nặng |
| Binary | `CLANG_BINARY` (mặc định `clang++-18`) |
| Output | `/cache/{id}/pch/vendor.pch` |
| Tích hợp | `clang_parser -pch-file=...` → `-include-pch` lúc emit AST |
| Tắt | `ENABLE_PCH=false` |

### 10.2. ART (Artifact storage)

| Bucket / đích | Nội dung | Khi nào |
|---------------|----------|---------|
| `ast-snapshots` | `{project_id}/{cache_key}.ast` | Sau cold thành công (async) |
| `parse-results` | JSON kết quả lớn | Khi size > `INLINE_THRESHOLD_BYTES` (default **5MB**) |

Backend:

- **S3/MinIO** nếu set `S3_ENDPOINT_URL`
- **Local** `file://` dưới `/cache/.../art/` nếu không

Delivery response:

```json
"delivery": {
  "mode": "inline | s3_uri",
  "size_bytes": 12345,
  "inline_threshold_bytes": 5242880
}
```

---

## 11. Extractor plugins

### 11.1. Danh sách

| Plugin | Flag name | Cơ chế Clang | Output chính |
|--------|-----------|--------------|--------------|
| Cursor | `cursor` | `RecursiveASTVisitor` | `functions`, `classes`, `enums`, `namespaces`, `typedefs`, `templates`, `variables` |
| Includes | `includes` | `PPCallbacks` | `includes`, `deps` |
| Macros | `macros` | `PPCallbacks` | `macros.definitions`, `macros.expansions` |
| Diagnostics | `diags` | `DiagnosticConsumer` | `diagnostics` |
| CFG | (flags `-func` / `-cfg-all`) | Walk AST statements | CFG JSON / field `cfg` |

### 11.2. Ví dụ bật/tắt

```bash
# Chỉ entities
clang_parser -extractors=cursor fixtures/sample/sample.cpp -- -std=c++17

# Đầy đủ (mặc định)
clang_parser -extractors=cursor,includes,macros,diags ...
```

### 11.3. Vì sao plugin hóa?

- Tách concern: include/macro cần preprocessor hooks; entity cần AST visitor.
- Có thể tắt plugin nặng khi chỉ cần subset.
- Dễ mở rộng extractor mới implement `IExtractor`.

---

## 12. Hợp đồng dữ liệu (API & schema)

### 12.1. Schemas (Phase 0)

| File | Mục đích |
|------|----------|
| `schemas/parse_request.json` | Body request parse |
| `schemas/parse_response.json` | Envelope response |
| `schemas/events.json` | Tên sự kiện runtime |
| `schemas/gateway_routes.json` | Catalog route gateway |
| `schemas/openapi.yaml` | OpenAPI |

### 12.2. Request (Gateway/Runtime)

```json
{
  "project_id": "default",
  "project_path": "/input/fixtures/sample/sample.cpp",
  "files": null,
  "func": "distance",
  "cfg_all": false,
  "force_cold": false,
  "include_anonymous": false,
  "compiler_flags": null
}
```

### 12.3. Response envelope (rút gọn)

```json
{
  "metadata": {
    "parser_version": "1.4.0",
    "schema_version": "1.0",
    "project_id": "default",
    "llvm_version": "...",
    "timestamp": "...",
    "duration_ms": 0,
    "files_parsed": 1,
    "warm_cold_state": "WARM_READY"
  },
  "delivery": {
    "mode": "inline",
    "size_bytes": 1234,
    "inline_threshold_bytes": 5242880
  },
  "index": { "files": [], "functions": [] },
  "results": [
    {
      "file": "...",
      "extractors": ["cursor", "includes", "macros", "diags"],
      "functions": [],
      "classes": [],
      "includes": [],
      "macros": {},
      "diagnostics": []
    }
  ]
}
```

Gateway có thể thêm: `runtime_url`, `routed_by`.

### 12.4. Endpoints chính

**Gateway `:8080`**

| Method | Path | Mô tả |
|--------|------|-------|
| GET | `/health/live` | Liveness |
| GET | `/health/ready` | Ready + check runtimes |
| POST | `/parse` | Parse sync |
| POST | `/parse?async=true` | Queue job |

**Runtime `:8000`**

| Method | Path | Mô tả |
|--------|------|-------|
| POST | `/parse` | Parse project |
| (warm/cfg endpoints) | xem `docs/api.md` | Warm cache, lấy CFG |

Chi tiết đầy đủ: [`docs/api.md`](api.md).

---

## 13. Cấu trúc thư mục và module

```text
clang-setup/
├── src/                      # C++ clang_parser (LibTooling)
│   ├── main.cpp
│   ├── CompilationService.*  # emit/load AST pipeline
│   ├── ASTCache.*
│   ├── ASTExtractor.*        # FrontendAction bridge
│   ├── *Extractor.*          # plugins
│   ├── CFGBuilder.* / CustomCfgBuilder.*
│   └── ...
├── parser_runtime/           # Runtime daemon Python
│   ├── runtime_server.py
│   ├── parser_runner.py
│   ├── warm_cold.py
│   ├── pch_manager.py
│   └── art_storage.py
├── parser_gateway/           # Gateway Python
│   ├── gateway_server.py
│   ├── router.py
│   ├── registry.py
│   ├── proxy.py
│   ├── job_queue.py
│   └── sandbox.py
├── schemas/                  # JSON contracts
├── tests/                    # unit + integration scripts
├── fixtures/sample/          # sample source
├── docs/                     # tài liệu
├── Dockerfile
├── docker-compose.yml
├── entrypoint.sh
└── CMakeLists.txt
```

### Module C++ (nhóm chức năng)

| Nhóm | File tiêu biểu |
|------|----------------|
| CLI / context | `CLI`, `ParserContext`, `main` |
| Compilation / cache | `CompilationService`, `ASTCache` |
| AST bridge | `ASTExtractor` |
| Extractors | `Cursor*`, `Include*`, `Macro*`, `Diag*` |
| CFG | `CFGBuilder`, `CustomCfgBuilder` |
| Output | `JSONSerializer`, `OutputIndex` |
| Utils | `PathUtils`, `SourceUtils`, `ClangResource`, `Errors` |

---

## 14. Demo thực thi

### 14.1. Build binary local

```bash
# Yêu cầu: LLVM/Clang dev packages phù hợp version 18 (môi trường dev)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### 14.2. Parse fixture mẫu

```bash
./build/clang_parser \
  -cache-dir=./output/ast \
  -cfg-out=./output/cfg \
  -index-out=./output \
  -func=distance \
  fixtures/sample/sample.cpp \
  -- -std=c++17 -Ifixtures/sample
```

Quan sát:

1. Lần 1: log compile AST cache (cold).  
2. Xuất hiện `output/ast/*.ast`.  
3. Lần 2: tái sử dụng cache (warm hơn).  
4. stdout: JSON có `results`, `metadata`.

### 14.3. Full stack Docker

```bash
cp .env.example .env
docker compose build
docker compose up gateway runtime redis minio

curl -s -X POST http://localhost:8080/parse \
  -H "Content-Type: application/json" \
  -d '{
    "project_id": "default",
    "project_path": "/input/fixtures/sample/sample.cpp",
    "func": "distance"
  }' | head -c 2000
```

### 14.4. Tests liên quan parser

```bash
# Xem scripts trong tests/
./tests/run_golden_test.sh
./tests/run_runtime_test.sh
./tests/run_gateway_test.sh
./tests/run_pch_test.sh
./tests/run_art_test.sh
```

(Chạy theo hướng dẫn môi trường trong `docs/building.md`.)

---

## 15. Trạng thái triển khai

| Phase | Hạng mục | Trạng thái |
|-------|----------|-----------|
| 0 | JSON schemas & contracts | **Done** |
| 1 | Parser Gateway (router, registry, async jobs) | **Done** |
| 2 | Runtime daemon (warm/cold, local cache) | **Done** |
| 3 | PCH + ART (S3/MinIO) | **Done** |
| 4 | Extractor plugins (cursor, includes, macros, diags) | **Done** |
| 5+ | Java consumer / full lifecycle ops | **Planned** |

---

## 16. Điểm mạnh, giới hạn, hướng phát triển

### 16.1. Điểm mạnh

- Parse **đúng ngữ cảnh compile** nhờ compilation database.  
- **Tách lớp** rõ: HTTP orchestration vs compiler core.  
- **AST binary cache** + PCH + ART → tối ưu cold/warm và durability.  
- **Plugin extractors** mở rộng được.  
- Hợp đồng JSON + delivery lớn/nhỏ rõ ràng.

### 16.2. Giới hạn / trade-off

- Cold path vẫn đắt (bản chất Clang frontend).  
- Mỗi job runtime thường là **subprocess** mới (đơn giản, cô lập; chưa pool CompilerInstance in-process).  
- JSON là **projection** của AST, không phải full dump.  
- Phụ thuộc version LLVM/Clang (hiện 18).  
- Java consumer chưa nằm trong repo phase hiện tại.

### 16.3. Hướng phát triển gợi ý

- Consumer Java: deserialize envelope → INode tree.  
- Tinh chỉnh lifecycle multi-runtime, autoscaling theo project.  
- Thêm extractor (call graph nâng cao, type-use, …).  
- Metrics latency cold vs warm cho dashboard.

---

## 17. Gợi ý trình bày trước giảng viên

### 17.1. Cấu trúc thời gian ~10–12 phút

| Phút | Nội dung | Slide / hình |
|------|----------|--------------|
| 0–1 | Bài toán: parse C++ đúng flags, scale service | Problem |
| 1–3 | Kiến trúc 3 lớp Gateway / Runtime / clang_parser | Diagram high-level §3.1 |
| 3–6 | **Trọng tâm:** 2 pha Clang + “API nằm ở C++” | Diagram §8.3 + bảng §7.1 |
| 6–8 | Warm/Cold + cache invalidation | State machine §9 |
| 8–9 | Output JSON + delivery | Envelope mẫu §12 |
| 9–11 | Demo CLI hoặc curl (nếu cho phép) | §14 |
| 11–12 | Status phase + Q&A | §15–18 |

### 17.2. Câu “chốt” nên nói

1. **“Clang API chỉ chạy trong process `clang_parser` (LibTooling).”**  
2. **“Runtime Python không bind libclang; nó spawn binary và quản lý cache/HTTP.”**  
3. **“Cold: `-emit-ast` ra file `.ast`. Warm: load `.ast`. Extract: walk `ASTContext` ra JSON.”**  
4. **“Gateway chỉ route theo `project_id`.”**

### 17.3. Hình nên in / chiếu

1. High-level architecture (§3.1)  
2. Sequence 1 request (§8.2)  
3. Zoom Clang API code path (§8.3)  
4. Bảng 12 bước (§8.1)  
5. (Phụ lục) Full diagram có nhãn Clang (§8.4)

### 17.4. Bằng chứng mang theo

- File `.ast` sinh ra sau cold.  
- Đoạn JSON `metadata` + `results[0].functions`.  
- Chỉ path code: `CompilationService.cpp`, `ASTExtractor.cpp`, `parser_runner.py`.  
- Bảng phase Done/Planned.

---

## 18. Câu hỏi thường gặp (FAQ)

**Q1. Có phải chỉ cần gọi Clang API trong code rồi chạy là xong Runtime?**  
A: Phần **core** thì gần đúng (`clang_parser`). **Runtime** là daemon HTTP + warm/cold + PCH + cache + delivery — bọc ngoài binary, không thay thế việc gọi API Clang.

**Q2. Dùng libclang (C API) hay LibTooling?**  
A: Core dùng **LibTooling / FrontendAction / ASTContext** (C++). PCH dùng CLI `clang++`. Không dùng Python libclang cho pipeline chính.

**Q3. Output có phải full AST tree không?**  
A: Không. Có **binary `.ast`** (full TU serialized của Clang) và **JSON semantic** (projection qua extractors).

**Q4. `compile_commands.json` bắt buộc?**  
A: Không bắt buộc với fixture nhỏ (flags sau `--`), nhưng **bắt buộc thực dụng** với project thật để flags khớp build.

**Q5. Warm path có bỏ qua Clang không?**  
A: Không. Vẫn load `.ast` bằng LibTooling và chạy extractors. Chỉ **bỏ recompile source**.

**Q6. Java consumer nằm đâu?**  
A: Phase 5+ planned — nhận JSON/`s3_uri`, không tham gia emit AST.

**Q7. Multi-file project xử lý ra sao?**  
A: Runtime collect sources (hoặc list `files`); `CompilationService` đảm bảo `.ast` từng file rồi parse list `.ast`.

**Q8. Lỗi compile được xử lý thế nào?**  
A: Có cache failure `*.ast.failed`; diagnostics qua `DiagExtractor`; metadata `errors`; state runtime có thể `FAILED`.

---

## 19. Phụ lục

### 19.1. Thuật ngữ

| Thuật ngữ | Nghĩa trong project |
|-----------|---------------------|
| LibTooling | Thư viện Clang để viết tool dựa trên compiler frontend |
| Compilation database | `compile_commands.json` — map file → command line compile |
| `.ast` | File binary AST/PCH-style emit của Clang (`-emit-ast`) |
| PCH | Precompiled header (`vendor.pch`) |
| Warm/Cold | Trạng thái cache AST sẵn sàng hay cần boot compile |
| ART | Artifact storage (S3/MinIO hoặc local) |
| Envelope | JSON bọc `metadata` + `index` + `results` + `delivery` |
| Extractor | Plugin walk AST/PP để lấy một class thông tin |
| VOL | Volume project (NFS/EFS) mount read-only vào container |
| Consistent hashing | Map `project_id` → runtime node trong pool |

### 19.2. Biến môi trường quan trọng

| Biến | Mặc định / ý nghĩa |
|------|---------------------|
| `VOL_ROOT` | `/input` — gốc project |
| `CACHE_ROOT` | `/cache/{PROJECT_ID}` |
| `PARSER_BINARY` | `/app/clang_parser` |
| `ENABLE_PCH` | `true` |
| `INLINE_THRESHOLD_BYTES` | `5242880` (5MB) |
| `S3_ENDPOINT_URL` | MinIO/S3; trống = ART local |
| `GATEWAY_MODE` / `RUNTIME_MODE` | `daemon` để bật service |

Chi tiết: [`docs/configuration.md`](configuration.md).

### 19.3. Tài liệu liên quan trong repo

| Tài liệu | Nội dung |
|----------|----------|
| [`docs/architecture.md`](architecture.md) | Architecture ngắn gọn |
| [`docs/api.md`](api.md) | API Gateway/Runtime |
| [`docs/usage.md`](usage.md) | CLI & Docker usage |
| [`docs/building.md`](building.md) | Build & test |
| [`docs/entity-identification-guide.md`](entity-identification-guide.md) | `stable_id`, USR, node id |
| [`docs/output-cfg-format.md`](output-cfg-format.md) | Format CFG |

### 19.4. Checklist trước buổi báo cáo

- [ ] Nhớ rõ 3 lớp và “Clang API chỉ ở C++”  
- [ ] Vẽ/chiếu được 2 pha: emit `.ast` → load → extract  
- [ ] Chỉ được file: `CompilationService.cpp`, `ASTExtractor.cpp`, `parser_runner.py`  
- [ ] Phân biệt `.ast` binary vs JSON results  
- [ ] Giải thích warm/cold + invalidation  
- [ ] Nêu phase Done vs Planned (Java)  
- [ ] Có lệnh demo CLI hoặc curl sẵn  
- [ ] Có 1 JSON mẫu (rút gọn) trong slide  

### 19.5. Lệnh “một dòng” để nhớ pipeline

```text
Source + compile_commands
  → [optional PCH: clang++]
  → clang_parser
       → (cold) ClangTool -emit-ast → *.ast
       → (always) load *.ast → ASTContext
       → Extractors → JSON envelope
  → Runtime delivery inline | s3_uri
  → (planned) Java INode consumer
```

---

## Kết luận

Phần **Parser** của dự án là một **cổng phân tích C/C++** dựa trên **Clang 18 LibTooling**, được đóng gói thành:

1. **Core C++** — materialize và consume AST, trích semantic JSON.  
2. **Runtime Python** — giữ cache, PCH, gọi binary, HTTP.  
3. **Gateway Python** — định tuyến multi-project.

Hiểu đúng luồng là hiểu đúng chỗ “chạm Clang”: **không phải toàn bộ stack**, mà tập trung ở **`CompilationService` + `ASTExtractor` + extractors** trong process `clang_parser`.

---

*Tài liệu sinh từ codebase `clang-setup` (parser 1.4.0). Có thể render Mermaid trên GitHub, GitLab, VS Code (Markdown Preview Mermaid), hoặc copy diagram sang slide.*
