# Features đã implement & Cách chạy

Tài liệu tổng hợp các tính năng hiện có trong repo **clang-setup** (Parser `1.4.0`, Schema `1.0`, LLVM 18) và lệnh chạy thực tế.

| Phiên bản | Giá trị |
|-----------|---------|
| Parser | `1.4.0` |
| Schema output | `1.0` |
| CFG testdata slim | `1.0` |
| CFG testdata typed | `1.1` |
| LLVM | 18 |

---

## 1. Tổng quan kiến trúc

```mermaid
flowchart LR
  SRC[Source + compile_commands] --> GW[Gateway :8080]
  GW --> RT[Runtime :8000]
  RT --> CP[clang_parser C++]
  CP --> OUT[JSON envelope]
  RT --> CACHE[(Local cache /cache)]
  RT --> S3[(MinIO / S3 ART)]
```

| Layer | Thành phần | Vai trò |
|-------|------------|---------|
| L0 | Source trên VOL/NFS/bind mount | `.cpp`, `compile_commands.json` |
| L1 | `parser_gateway` | Route theo `project_id`, async jobs, registry |
| L2 | `parser_runtime` | Warm/cold, PCH, gọi `clang_parser`, ART delivery |
| Core | `clang_parser` (C++) | AST cache, extractors, CFG |
| L3 | MinIO / local ART | Backup AST & parse result lớn |

**Trạng thái phase (tóm tắt):**

| Phase | Nội dung | Status |
|-------|----------|--------|
| 0 | JSON schemas & contracts | Done |
| 1 | Parser Gateway | Done |
| 2 | Runtime daemon (warm/cold) | Done |
| 3 | PCH + ART (S3/MinIO) | Done |
| 4 | Extractor plugins | Done |
| 5+ | Java consumer, full ops | Planned |

Chi tiết: [architecture.md](architecture.md)

---

## 2. C++ Parser Core (`clang_parser`)

**Vị trí:** `src/`

### 2.1 Module chính

| Module | Chức năng |
|--------|-----------|
| `CompilationService` | Build/load AST cache, `compile_commands.json`, PCH |
| `ASTCache` | File `.ast`, `.meta`, `.failed`, invalidation |
| `CursorExtractor` | Functions, classes, enums, calls, templates, variables |
| `IncludeExtractor` | `#include` graph |
| `MacroExtractor` | Macro definitions / expansions |
| `DiagExtractor` | Compiler diagnostics |
| `CFGBuilder` | CFG engine `clang` (basic blocks) |
| `CustomCfgBuilder` | CFG engine `custom` (nodes/edges, MC/DC) |
| `StmtSerializer` | Serialize statement + **expression types** |
| `JSONSerializer` | Output envelope `metadata` + `index` + `results` |

### 2.2 Extractors (Phase 4)

Mặc định: `cursor,includes,macros,diags`

```bash
# Chỉ lấy AST entities, bỏ include/macro/diag
clang_parser -extractors=cursor ...
```

### 2.3 AST cache

- Mỗi source file → `.ast` + `.meta` (hash command line, mtime, parser version)
- **Parser tự emit-ast** qua `GeneratePCHAction` (tương đương `clang -emit-ast`); không cần
  bước sinh `.ast` thủ công.
- `-cache-dir` được **canonical về absolute** trước khi ghi `.ast` — frontend `-o` với
  đường dẫn tương đối không ghi file qua `ClangTool`, nên canonical là bắt buộc.
- Compile fail → `.ast.failed` (skip lần sau nếu source không đổi)
- **Fast path:** parse trực tiếp từ file `.ast` đã cache (cache hit không compile lại)

**Lưu ý:** Load `.ast` vẫn cần **source gốc** cùng absolute path lúc build cache.

### 2.4 Output envelope

```json
{
  "metadata": { "parser_version", "schema_version", "cfg_engine", ... },
  "index": { "files": [...], "functions": [...] },
  "results": [
    {
      "file": "...",
      "functions": [...],
      "classes": [...],
      "includes": [...],
      "macros": {...},
      "diagnostics": [...],
      "deps": { "nodes", "edges" }
    }
  ]
}
```

---

## 3. CFG — Hai engine

### 3.1 `clang` (basic blocks) — mặc định CLI

| Field | Mô tả |
|-------|--------|
| `cfg_engine` | `"clang"` |
| `blocks[]` | Basic block + `statements[]` + `terminator` |
| `entry_block_id` / `exit_block_id` | Entry/exit |
| Statement | `kind`, `text`, `stable_id`, `type`, `children`, … |

**Typed expressions** (StmtSerializer): `type`, `value_kind`, `operand_types`, `ref_name`, `arg_types`, `value`, …

```bash
-cfg-engine=clang    # mặc định CLI
```

### 3.2 `custom` (coverage CFG) — mặc định API `/cfg`

| Field | Mô tả |
|-------|--------|
| `cfg_engine` | `"custom"` |
| `coverage_kind` | `branch` hoặc `mcdc` |
| `nodes[]` | `BeginFlag`, `Simple`, `ConditionIf`, … + `content` (text) |
| `edges[]` | `true` / `false` / `unconditional` / `case` |

```bash
-cfg-engine=custom -cfg-coverage=branch   # hoặc mcdc
```

| Mục đích | Engine khuyên dùng |
|----------|-------------------|
| Testdata + type expr + export `--with-types` | **clang** |
| MC/DC, true/false path (CUSTOM) | **custom** |

---

## 4. CLI — `clang_parser`

### 4.1 Build

```bash
# Docker (khuyên dùng)
docker compose build
# hoặc
docker build --target builder -t clang-parser:builder .
docker build --target runtime -t clang-parser:runtime .

# Native
cmake -B build -G Ninja \
  -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 \
  -DLLVM_DIR=/usr/lib/llvm-18/lib/cmake/llvm \
  -DClang_DIR=/usr/lib/llvm-18/lib/cmake/clang
cmake --build build
```

Incremental rebuild (mount source):

```bash
docker run --rm \
  -v "$(pwd)/src:/src/src" \
  -v "$(pwd)/build:/src/build" \
  clang-parser:builder \
  bash -c 'cd /src/build && cmake --build .'
```

### 4.2 Flags

| Flag | Mô tả | Default |
|------|--------|---------|
| `-func=<name>` | CFG cho 1 hàm (qualified name) | — |
| `-cfg-all=<0\|1>` | CFG tất cả hàm | `1` |
| `-cfg-engine=clang\|custom` | Engine CFG | `clang` |
| `-cfg-coverage=branch\|mcdc` | Chỉ `custom` | `branch` |
| `-cfg-out=<dir>` | Ghi CFG từng file | — |
| `-index-out=<dir>` | Ghi `index.json` | — |
| `-cache-dir=<dir>` | Thư mục `.ast` | `./output/ast` |
| `-p <dir>` | Thư mục chứa `compile_commands.json` | — |
| `-extractors=<list>` | Plugin list | `cursor,includes,macros,diags` |
| `-pch-file=<path>` | PCH khi build AST | — |
| `-project-id=<id>` | Metadata | — |
| `-path-remap=FROM:TO` | Remap path | env `PARSER_PATH_REMAP` |
| `-include-anonymous` | Anonymous entities | off |
| `-full-ast` | Serialize **toàn bộ body AST** của hàm vào `functions[].body` (không giới hạn depth) | off |

> `-full-ast` áp dụng cho các hàm khớp `-func` (hoặc **tất cả** nếu không đặt `-func` —
> cẩn thận vì output rất lớn). Kèm `metadata.full_ast=true` trong envelope.

### 4.3 Ví dụ chạy

**Fixture mẫu:**

```bash
./build/clang_parser \
  -cache-dir=./output/ast \
  -index-out=./output \
  -func=distance \
  fixtures/sample/sample.cpp \
  -- -std=c++17 -Ifixtures/sample \
  > output/parse_result.json
```

**Với `compile_commands.json`:**

```bash
./build/clang_parser \
  -p /path/to/project/build \
  -cache-dir=./output/ast \
  -func=MyClass::method \
  /path/to/project/src/file.cpp
```

**Không ghi thư mục `cfg/`** — CFG vẫn nằm inline trong JSON (`results[].functions[].cfg`).

**Parse từ cache `.ast`:**

```bash
clang_parser /output/ast/os_xxx.ast \
  -func=fmt::file::dup2 \
  -cache-dir=./output/ast
```

Cần mount source gốc đúng path.

**Full AST body của 1 hàm (`-full-ast`):**

```bash
# Serialize toàn bộ body AST (không cắt depth) vào functions[].body
./build/clang_parser \
  -p /path/to/project/build \
  -func=fmt::file::dup2 \
  -full-ast \
  /path/to/project/src/os.cc > output/full_ast.json
```

`functions[].body` = cây JSON hoàn chỉnh: `kind`, `text`, `location`, `stable_id`,
`node_id`, `type`/`effective_type`/`canonical_type`, `value_kind`, `opcode`, `operand_types`,
`callee_usr`/`ref_usr`, `value`, `children[]`. (`effective_type` chỉ xuất hiện khi khai
báo dùng `auto`/`decltype(...)` — là kiểu đã resolve, giữ nguyên typedef; xem
`fixtures/auto_decltype.cpp`.) (Mặc định CFG statements cắt ở depth 3;
`-full-ast` bỏ giới hạn này.)

---

## 5. Docker Batch (`entrypoint.sh`)

### 5.1 One-shot parse

```bash
docker run --rm --user $(id -u):$(id -g) \
  -v /home/user/project:/home/user/project:ro \
  -v $(pwd)/output:/output \
  -e OUTPUT_FILE=/output/result.json \
  clang-parser:runtime \
  /home/user/project/src/file.cc \
  -func=my::func \
  -cfg-out=
```

| Arg | Ý nghĩa |
|-----|---------|
| `-cfg-out=` | Không tạo `output/cfg/` |
| `-cfg-all=0` | Không build CFG |
| path thư mục | Parse theo `compile_commands.json` (chỉ `.c/.cc/.cpp/.cxx`) |
| path file đơn | Parse 1 translation unit |

**Quan trọng với `compile_commands.json`:** mount project tại **đúng absolute path** như trong DB.

### 5.2 Compose service `parser`

```bash
docker compose run --rm parser /input/path/to/project -func=my::func
```

### 5.3 Compose stack (production-like)

```bash
cp .env.example .env
docker compose up gateway runtime redis minio
```

| Service | Port |
|---------|------|
| Gateway | 8080 |
| Runtime | 8000 (internal) |
| MinIO | 9000 / 9001 |
| Redis | 6379 |

**Dev local:** thay volume NFS bằng bind mount:

```yaml
volumes:
  - /home/user/project:/home/user/project:ro
```

---

## 6. Parser Gateway (`:8080`)

Base: `http://localhost:8080` — Auth: header `X-API-Key` (nếu `GATEWAY_API_KEY` set).

| Endpoint | Mô tả |
|----------|--------|
| `GET /health/live` | Liveness |
| `GET /health/ready` | Readiness + runtime health |
| `POST /parse` | Parse sync → proxy runtime |
| `POST /parse?async=true` | Parse async |
| `GET /parse/jobs/{job_id}` | Poll job |
| `GET /projects/{id}/status` | Warm/cold status |
| `POST /projects/{id}/cache/warm` | Phase A — chỉ build AST |
| `POST /projects/{id}/cfg` | Phase B — CFG 1 hàm (cache warm) |
| `POST /api/cfg` | Legacy CFG endpoint |
| `GET/POST /admin/runtimes/*` | Registry |

**Parse sync:**

```bash
curl -X POST http://localhost:8080/parse \
  -H "Content-Type: application/json" \
  -d '{
    "project_id": "default",
    "project_path": "/input/fixtures/sample/sample.cpp",
    "func": "distance",
    "cfg_all": false
  }'
```

**Workflow warm → cfg (custom):**

```bash
# A: warm cache
curl -X POST http://localhost:8080/projects/default/cache/warm \
  -H "Content-Type: application/json" \
  -d '{"project_path": "/input/fixtures/sample/sample.cpp"}'

# B: CFG một hàm
curl -X POST http://localhost:8080/projects/default/cfg \
  -H "Content-Type: application/json" \
  -d '{
    "project_path": "/input/fixtures/sample/sample.cpp",
    "func": "distance",
    "cfg_engine": "custom",
    "cfg_coverage": "branch"
  }'
```

Chi tiết: [api.md](api.md), `schemas/parse_request.json`

---

## 7. Parser Runtime (`:8000`)

| Endpoint | Mô tả |
|----------|--------|
| `GET /health/live` | Liveness |
| `GET /health/ready` | Readiness |
| `GET /status` | `WARM_READY` / `COLD_BOOTING` / `STALE` / `FAILED` |
| `POST /cache/warm` | Build AST cache |
| `POST /cfg` | CFG từ warm cache (`409` nếu cache miss) |
| `POST /parse` | Full parse |
| `POST /api/cfg` | Legacy |

### Warm / Cold

| State | Ý nghĩa |
|-------|---------|
| `COLD_BOOTING` | Chưa có cache hợp lệ |
| `WARM_READY` | Có `.ast`, parse/cfg nhanh |
| `STALE` | Thiếu / lỗi `compile_commands.json` |
| `FAILED` | Lần parse trước fail |

### Delivery

| Mode | Điều kiện |
|------|-----------|
| `inline` | JSON ≤ 5 MB (mặc định) |
| `s3_uri` | JSON lớn → MinIO `parse-results` |

### PCH (Phase 3)

`ENABLE_PCH=true` → build `vendor.pch` từ headers project, reuse khi compile AST.

### ART storage

Backup `.ast` / kết quả lớn lên MinIO (`ast-snapshots`, `parse-results`) hoặc local `art/`.

Config: [configuration.md](configuration.md)

---

## 8. Export CFG Testdata

Script: `scripts/export_cfg_testdata.py`

### 8.1 Slim (schema 1.0) — mock graph

```bash
python3 scripts/export_cfg_testdata.py output/dup2.json \
  -f fmt::file::dup2 \
  --usr 'c:@N@fmt@N@v12@S@file@F@dup2#I#' \
  -o output/dup2.cfg.json
```

Output: `blocks[]`, `edges[]`, `function` — không `children` sâu.

### 8.2 Typed (schema 1.1) — auto-gen giá trị test

```bash
python3 scripts/export_cfg_testdata.py output/dup2.json \
  -f fmt::file::dup2 \
  --usr 'c:@N@fmt@N@v12@S@file@F@dup2#I#' \
  --with-types \
  -o output/dup2.typed.cfg.json
```

Thêm: `function.signature`, `symbols[]`, `constraints[]`, statement types trong CFG.

**Yêu cầu:** parse với `-cfg-engine=clang` (mặc định CLI). **Chưa hỗ trợ** export từ `custom` `nodes[]`.
Schema: `schemas/cfg_testdata.json`, `schemas/cfg_testdata_typed.json`  
Format: [cfg-testdata-format.md](cfg-testdata-format.md)

### 8.3 Bundle (schema 2.0) — execution testcase (clang + custom + paths)

Script: `scripts/export_test_bundle.py`

```bash
# Cần 2 envelope: clang engine + custom engine (cùng hàm)
python3 scripts/export_test_bundle.py \
  --clang output/dup2.json \
  --custom output/dup2_custom.json \
  -f fmt::file::dup2 \
  --usr 'c:@N@fmt@N@v12@S@file@F@dup2#I#' \
  --autogen --paths \
  -o output/dup2.test_bundle.json
```

Gộp **cả 2 view CFG** (clang + custom) + `symbols[]` + `constraints[]` (kèm
`operands`, `custom_node_id`, `true_path_hint`/`false_path_hint`) + `paths[]`
(execution testcase stubs) + `autogen` (gợi ý giá trị theo type).

> **Lưu ý:** schema gốc `schemas/test_bundle.json` ghi `cfg_views.akautauto`, nhưng
> script sinh `cfg_views.custom` (khớp engine `custom` của parser). Bản copy trong
> `output/send/docs/schemas/test_bundle.json` đã patch `cfg_views` → `custom` để
> validate đúng.

Schema: `schemas/test_bundle.json`  \
Format: [cfg-testdata-format.md](cfg-testdata-format.md)

### 8.4 `cfg/` (raw) vs `testdata/` (distilled)

| | `cfg/` | `testdata/` |
|---|---|---|
| Nguồn | Output **trực tiếp** từ `clang_parser` | Qua scripts `export_cfg_testdata.py` / `export_test_bundle.py` |
| Role | Raw engine output — debug/inspect | Mock-friendly testdata — sinh testcase/test driver |
| Schema | Không | Có (`cfg_testdata.json`, `test_bundle.json`) + validate |
| Phạm vi | 1 file / 1 engine | Bundle gộp cả 2 view |
| Trường | Giữ `node_id` (session-noise) | `stable_id` bền, bỏ `node_id`, thêm `symbols`/`constraints`/`paths`/`autogen` |

Tóm tắt: **`cfg/` = dữ liệu gốc, `testdata/` = thành phẩm sạch cho consumer.**

---

## 9. Ví dụ thực tế

### 9.1 Sample fixture (`distance`)

```bash
docker run --rm \
  -v $(pwd)/build/clang_parser:/src/build/clang_parser:ro \
  -v $(pwd)/fixtures/sample:/input/sample:ro \
  -e LD_LIBRARY_PATH=/usr/lib/llvm-18/lib \
  clang-parser:builder \
  /src/build/clang_parser \
  -func=distance \
  /input/sample/sample.cpp \
  -- -std=c++17 -I/input/sample \
  > output/sample.json
```

### 9.2 Project fmt + `compile_commands.json`

**1 hàm (ổn định):**

```bash
docker run --rm --user $(id -u):$(id -g) \
  -v $(pwd)/build/clang_parser:/app/clang_parser:ro \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -v $(pwd)/output:/output \
  --entrypoint /app/clang_parser \
  clang-parser:runtime \
  -p /home/quang-tung/IdeaProjects/fmt/build \
  -cache-dir=/output/ast \
  -func=fmt::file::dup2 \
  /home/quang-tung/IdeaProjects/fmt/src/os.cc \
  > output/dup2.json
```

**Cả thư viện `src/` (3 file TU):**

```bash
docker run --rm --user $(id -u):$(id -g) \
  -v $(pwd)/entrypoint.sh:/app/entrypoint.sh:ro \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -v $(pwd)/output:/output \
  -e OUTPUT_FILE=/output/fmt_src.json \
  clang-parser:runtime \
  /home/quang-tung/IdeaProjects/fmt/src \
  -cfg-out=
```

**CUSTOM CFG:**

```bash
docker run --rm \
  -v $(pwd)/build/clang_parser:/src/build/clang_parser:ro \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -e LD_LIBRARY_PATH=/usr/lib/llvm-18/lib \
  clang-parser:builder \
  /src/build/clang_parser \
  -p /home/quang-tung/IdeaProjects/fmt/build \
  -func=fmt::file::dup2 \
  -cfg-engine=custom \
  -cfg-coverage=branch \
  /home/quang-tung/IdeaProjects/fmt/src/os.cc \
  > output/dup2_aka.json
```

---

## 10. Tests

```bash
# Toàn bộ CTest (trong builder image)
docker run --rm clang-parser:builder \
  bash -c 'cd /src/build && ctest --output-on-failure'

# Export script unit test
python3 tests/test_export_cfg_testdata.py -v
```

| Test | Kiểm tra |
|------|----------|
| `ast_cache_test` | Cache key, meta, failed |
| `golden_sample_test` | Golden output `fixtures/sample` |
| `integration_test` | E2E parse + cache + CFG |
| `runtime_api_test` | Runtime HTTP + warm/cfg |
| `gateway_api_test` | Gateway route + async |
| `pch_layer_test` | PCH build/reuse |
| `art_storage_test` | ART local/S3 |
| `extractor_plugin_test` | Selective extractors |

---

## 11. Schemas & OpenAPI

| File | Mô tả |
|------|--------|
| `schemas/parse_request.json` | Body parse |
| `schemas/parse_response.json` | Envelope output |
| `schemas/cfg_testdata.json` | CFG mock slim v1.0 |
| `schemas/cfg_testdata_typed.json` | CFG typed v1.1 |
| `schemas/openapi.yaml` | Gateway + workflow |
| `schemas/parser-layer.openapi.yaml` | Runtime layer |

---

## 12. Hạn chế đã biết

| Vấn đề | Ghi chú |
|--------|---------|
| Parse cả `fmt/` gồm `test/` | Có thể segfault (~file 13+); dùng `fmt/src` |
| `entrypoint` mặc định thêm `-cfg-out` | Dùng `-cfg-out=` để tắt |
| `custom` ≠ export testdata | Cần exporter riêng cho `nodes[]` |
| Load `.ast` without source | Fail — cần mount source đúng path |
| `deps` đôi khi rỗng | Tùy parse path / extractors |
| Parse từ `.ast` trong batch | `includes` có thể = 0 |
| Docker không `--user` | `output/` owned by root |
| CLI default `cfg_engine` | `clang`; API `/cfg` default `custom` |

---

## 13. Tài liệu liên quan

| Doc | Nội dung |
|-----|----------|
| [building.md](building.md) | Build chi tiết |
| [usage.md](usage.md) | CLI & compose |
| [api.md](api.md) | HTTP API |
| [configuration.md](configuration.md) | Env vars |
| [architecture.md](architecture.md) | Thiết kế |
| [cfg-testdata-format.md](cfg-testdata-format.md) | Format testdata |
| [entity-identification-guide.md](entity-identification-guide.md) | `stable_id`, USR |
| [bao-cao-parser.md](bao-cao-parser.md) | Tài liệu báo cáo |

---

## 14. Cheat sheet nhanh

```bash
# Build
docker compose build

# Batch 1 file
docker run --rm --user $(id -u):$(id -g) \
  -v $PROJECT:$PROJECT:ro -v $(pwd)/output:/output \
  -e OUTPUT_FILE=/output/out.json \
  clang-parser:runtime $PROJECT/src/foo.cc -func=ns::bar -cfg-out=

# Full stack API
docker compose up gateway runtime redis minio

# Export typed testdata
python3 scripts/export_cfg_testdata.py output/out.json -f ns::bar --with-types -o output/bar.typed.cfg.json

# Export full AST body của 1 hàm
clang_parser -p build -func=ns::bar -full-ast src/bar.cc > output/bar.full_ast.json

# Export execution test bundle (cần 2 envelope: clang + custom)
python3 scripts/export_test_bundle.py \
  --clang output/bar.json --custom output/bar_custom.json \
  -f ns::bar --autogen --paths -o output/bar.test_bundle.json

# Tests
docker run --rm clang-parser:builder bash -c 'cd /src/build && ctest --output-on-failure'
```