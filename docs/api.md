# API Reference

## Parser Gateway — port 8080

Base URL: `http://localhost:8080`

Optional authentication: `X-API-Key: <GATEWAY_API_KEY>` header (when `GATEWAY_API_KEY` is set).

### Health

#### `GET /health/live`

Liveness probe.

```json
{ "status": "alive", "service": "parser-gateway" }
```

#### `GET /health/ready`

Readiness probe — checks registered runtimes.

```json
{
  "status": "ready",
  "healthy_runtimes": 1,
  "total_runtimes": 1,
  "checks": [{ "url": "http://runtime:8000", "healthy": true }]
}
```

---

### Parse

#### `POST /parse`

Synchronous parse. Proxies to the runtime selected by `project_id`.

**Request body** (see `schemas/parse_request.json`):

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

**Response:** Full parse envelope plus gateway fields:

```json
{
  "metadata": { ... },
  "index": { ... },
  "results": [ ... ],
  "delivery": { ... },
  "runtime_url": "http://runtime:8000",
  "routed_by": "explicit"
}
```

#### `POST /parse?async=true`

Submit an async parse job. Returns immediately with `status: "queued"`.

```json
{
  "job_id": "uuid",
  "project_id": "default",
  "status": "queued",
  "runtime_url": "http://runtime:8000",
  "routed_by": "explicit"
}
```

#### `GET /parse/jobs/{job_id}`

Poll async job status.

```json
{
  "job_id": "uuid",
  "status": "completed",
  "result": { "metadata": { ... }, "results": [ ... ] },
  "error": null
}
```

Statuses: `queued` → `running` → `completed` | `failed`

---

### Project

#### `GET /projects/{project_id}/status`

Proxies runtime status with gateway routing info.

```json
{
  "project_id": "default",
  "state": "WARM_READY",
  "ast_cache_count": 12,
  "gateway": { "runtime_url": "http://runtime:8000", "routed_by": "explicit" }
}
```

---

### Workflow (recommended)

#### `POST /projects/{project_id}/cache/warm`

Phase A — compile and persist `.ast` cache without CFG extraction.

```json
{
  "project_path": "/input/fixtures/sample/sample.cpp",
  "files": null,
  "force_cold": false
}
```

```json
{
  "project_id": "default",
  "warm_cold_state": "WARM_READY",
  "ast_files": [
    { "source": "/input/fixtures/sample/sample.cpp", "ast_path": "...", "cache_valid": true }
  ],
  "runtime_url": "http://runtime:8000",
  "routed_by": "explicit"
}
```

#### `POST /projects/{project_id}/cfg`

Phase B — load cached AST and return CFG for one function. Requires warm cache (returns `409` on cache miss).

```json
{
  "project_path": "/input/fixtures/sample/sample.cpp",
  "func": "distance",
  "cfg_engine": "custom",
  "cfg_coverage": "branch"
}
```

```json
{
  "job_id": "uuid",
  "function": "distance",
  "function_stable_id": "...",
  "cfg": { "cfg_engine": "custom", "nodes": [], "edges": [] },
  "runtime_url": "http://runtime:8000",
  "routed_by": "explicit"
}
```

`cfg_engine`: `custom` (default on `/cfg`) or `clang`.  
`cfg_coverage`: `branch` (default) or `mcdc` — only applies to `custom`.

---

### Legacy CFG

#### `POST /api/cfg?project_id=default`

Backward-compatible single-function CFG endpoint.

```json
{ "file_path": "/input/fixtures/sample/sample.cpp", "func_name": "distance" }
```

---

### Admin

#### `GET /admin/runtimes`

List registered runtimes and router state. Requires API key when configured.

#### `POST /admin/runtimes/register`

Register a runtime pod.

```json
{
  "url": "http://runtime:8000",
  "project_id": "default",
  "healthy": true
}
```

#### `POST /admin/runtimes/heartbeat`

Refresh runtime liveness.

---

## Parser Runtime — port 8000

Base URL: `http://runtime:8000` (internal) or `http://localhost:8000` (dev)

### Health

#### `GET /health/live`

```json
{ "status": "alive", "project_id": "default" }
```

#### `GET /health/ready`

```json
{
  "status": "ready",
  "project_id": "default",
  "warm_cold_state": "WARM_READY",
  "parser_binary_exists": true
}
```

---

### Status

#### `GET /status`

```json
{
  "project_id": "default",
  "state": "WARM_READY",
  "cache_root": "/cache/default",
  "vol_root": "/input",
  "ast_cache_count": 5,
  "compile_db_path": "/input/myproject/build/compile_commands.json",
  "pch_path": "/cache/default/pch/vendor.pch",
  "pch_hash": "abc123",
  "art_backend": "s3",
  "parser_binary": "/app/clang_parser",
  "schema_version": "1.0"
}
```

---

### Workflow

#### `POST /cache/warm`

Internal counterpart to gateway `POST /projects/{id}/cache/warm`.

#### `POST /cfg`

Internal counterpart to gateway `POST /projects/{id}/cfg`. Returns `409` when AST cache is missing.

---

### Parse

#### `POST /parse`

Same request body as gateway. Returns `ParseResponse`:

```json
{
  "job_id": "uuid",
  "metadata": { ... },
  "delivery": { "mode": "inline", "size_bytes": 4096, "backend": "local" },
  "index": { ... },
  "results": [ ... ]
}
```

---

### Legacy CFG

#### `POST /api/cfg`

```json
{ "file_path": "/input/fixtures/sample/sample.cpp", "func_name": "distance" }
```

Returns the CFG object directly (not the full envelope).

---

## Error Responses

| HTTP | Cause |
|------|-------|
| 400 | Invalid `project_id`, sandbox violation (`project_path` outside `VOL_ROOT`) |
| 401 | Missing or invalid `X-API-Key` |
| 404 | Unknown `project_id`, runtime, job, or function |
| 409 | CFG requested before AST cache warm |
| 503 | No healthy runtime, runtime unreachable |