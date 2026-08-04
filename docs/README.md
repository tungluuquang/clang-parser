# Clang Parser Documentation

C++ program analysis stack built on **LLVM 18 LibTooling**, with a layered gateway/runtime architecture for production parsing at scale.

| Version | Value |
|---------|-------|
| Parser | `1.4.0` |
| Schema | `1.0` |
| LLVM | 18 |

## Documentation Index

| Document | Description |
|----------|-------------|
| [**Features & cách chạy**](features-and-usage.md) | Tổng hợp tính năng đã implement + lệnh chạy |
| [Building](building.md) | Compile the C++ binary, Docker images, and run tests |
| [Architecture](architecture.md) | System design, implementation phases, and module map |
| [**Báo cáo Parser (presentation)**](bao-cao-parser.md) | Tài liệu đầy đủ để báo cáo/bảo vệ phần Parser với giảng viên |
| [**Script thuyết trình Parser**](script-thuyet-trinh-parser.md) | 2 script: tổng quan 7 bước + chi tiết ①–⑰ (Clang, output chuẩn) |
| [Usage](usage.md) | CLI, batch mode, Docker Compose, and API workflows |
| [API Reference](api.md) | Gateway and Runtime HTTP endpoints |
| [Configuration](configuration.md) | Environment variables, cache layout, and schemas |
| [Entity Identification](entity-identification-guide.md) | How nodes are classified; `stable_id`, `usr`, `node_id` |
| [CFG Testdata Format](cfg-testdata-format.md) | Mock-friendly CFG JSON for testcase generation |

## Quick Start

```bash
# Build images
docker compose build

# Start full stack (gateway + runtime + redis + minio)
docker compose up gateway runtime redis minio

# Parse via gateway
curl -X POST http://localhost:8080/parse \
  -H "Content-Type: application/json" \
  -d '{"project_id":"default","project_path":"/input/fixtures/sample/sample.cpp","func":"distance"}'
```

## Repository Layout

```
clang-setup/
├── src/                  # C++ parser core (clang_parser)
├── parser_runtime/       # Per-project runtime daemon (Phase 2)
├── parser_gateway/       # Ingress router (Phase 1)
├── schemas/              # JSON API contracts (Phase 0)
├── tests/                # CTest + shell integration tests
├── fixtures/sample/      # Golden test fixture
├── docs/                 # This documentation
├── Dockerfile            # builder + runtime stages
├── docker-compose.yml    # Production services
└── entrypoint.sh         # Batch / runtime / gateway entry
```

## Implementation Status

| Phase | Feature | Status |
|-------|---------|--------|
| 0 | JSON schemas & contracts | Done |
| 1 | Parser Gateway (router, registry, async jobs) | Done |
| 2 | Runtime daemon (warm/cold, local NVMe cache) | Done |
| 3 | PCH layer + ART storage (S3/MinIO) | Done |
| 4 | Extractor plugins (cursor, includes, macros, diags) | Done |
| 5+ | Java consumer, full lifecycle ops | Planned |