# Configuration

## Environment Variables

Copy `.env.example` to `.env` for Docker Compose.

### Core

| Variable | Default | Description |
|----------|---------|-------------|
| `PROJECT_ID` | `default` | Cache partition and routing key |
| `VOL_ROOT` | `/input` | Read-only project mount root |
| `CACHE_ROOT` | `/cache/{PROJECT_ID}` | Writable local cache root |
| `PARSER_BINARY` | `/app/clang_parser` | Path to parser binary |
| `OUTPUT_FILE` | `/output/parse_result.json` | Batch mode output path |
| `PARSER_PATH_REMAP` | — | Path remap `FROM:TO` for compile DB |

### Gateway

| Variable | Default | Description |
|----------|---------|-------------|
| `GATEWAY_MODE` | — | Set to `daemon` to start gateway |
| `GATEWAY_PORT` | `8080` | Gateway listen port |
| `GATEWAY_API_KEY` | — | Optional `X-API-Key` auth |
| `GATEWAY_RUNTIMES` | `[{"project_id":"default","url":"http://runtime:8000"}]` | Static runtime registry |
| `REDIS_URL` | — | Redis registry (`redis://redis:6379/0`) |

### Runtime

| Variable | Default | Description |
|----------|---------|-------------|
| `RUNTIME_MODE` | — | Set to `daemon` to start runtime |
| `RUNTIME_PORT` | `8000` | Runtime listen port |
| `RUNTIME_PUBLIC_URL` | `http://runtime:8000` | URL registered with gateway |
| `GATEWAY_URL` | — | Auto-register with gateway on startup |
| `INLINE_THRESHOLD_BYTES` | `5242880` (5 MB) | Inline vs S3 delivery threshold |
| `PARSER_TIMEOUT_SEC` | `3600` | Subprocess timeout |

### PCH (Phase 3)

| Variable | Default | Description |
|----------|---------|-------------|
| `ENABLE_PCH` | `true` | Build and use `vendor.pch` |
| `CLANG_BINARY` | `/usr/bin/clang++-18` | Compiler for PCH builds |
| `CLANG_RESOURCE_DIR` | `/app/clang-resource` | Clang builtin headers |
| `PCH_BUILD_TIMEOUT_SEC` | `600` | PCH compile timeout |

### ART / S3 (Phase 3)

| Variable | Default | Description |
|----------|---------|-------------|
| `S3_ENDPOINT_URL` | — | MinIO/S3 endpoint (omit for local ART) |
| `S3_ACCESS_KEY` | — | S3 access key |
| `S3_SECRET_KEY` | — | S3 secret key |
| `S3_REGION` | `us-east-1` | S3 region |
| `S3_AST_BUCKET` | `ast-snapshots` | AST snapshot bucket |
| `S3_RESULTS_BUCKET` | `parse-results` | Large parse result bucket |
| `ART_LOCAL_ROOT` | `/cache/{PROJECT_ID}/art` | Local ART fallback directory |

### NFS / Permissions

| Variable | Default | Description |
|----------|---------|-------------|
| `NFS_SERVER` | `192.168.1.100` | NFS server address |
| `NFS_PATH` | `/exports/projects` | NFS export path |
| `PARSER_UID` | `1000` | Container user UID |
| `PARSER_GID` | `1000` | Container group GID |
| `CACHE_DIR` | `./cache` | Host cache bind mount |
| `OUTPUT_DIR` | `./output` | Host output bind mount |

---

## Cache Directory Layout

```
/cache/{project_id}/
├── ast/
│   ├── foo_a1b2c3d4e5f6_abc123def456.ast
│   ├── foo_a1b2c3d4e5f6_abc123def456.ast.meta
│   └── bar_x.ast.failed
├── cfg/
│   └── MyClass::method.json
├── results/
│   ├── parse_result_{job_id}.json
│   └── index.json
├── pch/
│   ├── vendor_pch.h
│   ├── vendor.pch
│   └── vendor.pch.meta
├── art/
│   ├── ast-snapshots/{project_id}/{cache_key}.ast
│   └── parse-results/{project_id}/{job_id}/parse_result.json
└── runtime_state.json
```

### `.meta` file format

```json
{
  "source": "/input/src/foo.cpp",
  "source_mtime": 1710000000000000000,
  "command_hash": "abc123def456",
  "pch_hash": "fedcba987654",
  "parser_version": "1.4.0"
}
```

---

## JSON Schemas

Located in `schemas/`:

| File | Validates |
|------|-----------|
| `parse_request.json` | `POST /parse` request body |
| `parse_response.json` | Parse response envelope |
| `events.json` | Runtime event names |
| `gateway_routes.json` | Gateway route catalog |

### Event names

```
runtime.init_started
runtime.init_completed
parse.started
parse.completed
parse.failed
cache.hit
cache.miss
container.cold_boot
pch.build_started
pch.build_completed
art.upload_started
art.upload_completed
```

---

## Python Package Layout

### `parser_gateway/`

| Module | Role |
|--------|------|
| `gateway_server.py` | FastAPI app, route handlers |
| `router.py` | Consistent-hash + explicit routing |
| `registry.py` | Runtime pool (memory or Redis) |
| `proxy.py` | HTTP client to runtime pods |
| `job_queue.py` | In-process async job queue |
| `sandbox.py` | Path validation under `VOL_ROOT` |
| `config.py` | `GatewayConfig.from_env()` |

### `parser_runtime/`

| Module | Role |
|--------|------|
| `runtime_server.py` | FastAPI app, lifecycle hooks |
| `parser_runner.py` | Subprocess orchestration, delivery |
| `warm_cold.py` | Warm/cold state machine |
| `pch_manager.py` | Vendor PCH build and cache |
| `art_storage.py` | S3/local artifact upload |
| `config.py` | `RuntimeConfig.from_env()` |
| `models.py` | Pydantic request/response models |