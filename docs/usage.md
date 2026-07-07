# Usage

## CLI (clang_parser)

### Basic parse

```bash
./build/clang_parser \
  -cache-dir=./output/ast \
  -cfg-out=./output/cfg \
  -index-out=./output \
  -func=distance \
  fixtures/sample/sample.cpp \
  -- -std=c++17 -Isample
```

Output is a JSON envelope written to **stdout**.

### With compile_commands.json

```bash
./build/clang_parser \
  -p /path/to/project/build \
  -cache-dir=./output/ast \
  -func=MyClass::method \
  /path/to/project/src/file.cpp
```

When `-p` is set, do **not** append extra compiler flags after `--`.

### CLI flags

| Flag | Description | Default |
|------|-------------|---------|
| `-func=<name>` | Build CFG for one function (fully qualified) | all (if `-cfg-all=1`) |
| `-cfg-all=<0\|1>` | CFG for all functions | `1` |
| `-cfg-out=<dir>` | Write per-function CFG JSON files | none |
| `-index-out=<dir>` | Write `index.json` | none |
| `-cache-dir=<dir>` | AST cache directory | `./output/ast` |
| `-project-id=<id>` | Project identifier in metadata | none |
| `-pch-file=<path>` | Precompiled header for AST builds | none |
| `-extractors=<list>` | Comma-separated plugins | `cursor,includes,macros,diags` |
| `-path-remap=FROM:TO` | Remap source paths | `$PARSER_PATH_REMAP` |
| `-include-anonymous` | Include unnamed entities | off |
| `-p <dir>` | Compilation database directory | none |

### Selective extractors

```bash
# AST entities only — skip includes, macros, diagnostics
clang_parser -extractors=cursor fixtures/sample/sample.cpp -- -std=c++17 -Ifixtures/sample
```

### Parse from cached AST (fast path)

```bash
clang_parser /output/ast/sample_abc123.ast -func=distance -cfg-out=./output/cfg
```

Typical response time: ~1 second including container startup.

---

## Docker Batch Mode

One-shot parse via the `parser` Compose service:

```bash
docker compose run --rm parser /input/my_project -func=my_namespace::my_function
```

With absolute-path mount (required for `compile_commands.json`):

```bash
docker run --rm \
  -v /home/user/myproject:/home/user/myproject:ro \
  -v $(pwd)/output:/output \
  clang-parser:runtime \
  /home/user/myproject \
  -func=main::run
```

---

## Docker Compose Stack

```bash
cp .env.example .env
docker compose up gateway runtime redis minio
```

| Service | Port | URL |
|---------|------|-----|
| Gateway | 8080 | http://localhost:8080 |
| Runtime | 8000 (internal) | http://runtime:8000 |
| MinIO | 9000 / 9001 | http://localhost:9000 |
| Redis | 6379 | localhost:6379 |

### Parse via gateway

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

### Async parse

```bash
# Submit job
curl -X POST "http://localhost:8080/parse?async=true" \
  -H "Content-Type: application/json" \
  -d '{"project_id":"default","project_path":"/input/fixtures/sample/sample.cpp","func":"distance"}'

# Poll status
curl http://localhost:8080/parse/jobs/{job_id}
```

### Project status

```bash
curl http://localhost:8080/projects/default/status
```

---

## Output Structure

### Top-level envelope

```json
{
  "metadata": {
    "parser_version": "1.4.0",
    "schema_version": "1.0",
    "project_id": "default",
    "enabled_extractors": ["cursor", "includes", "macros", "diags"],
    "duration_ms": 42,
    "files_parsed": 1
  },
  "index": {
    "files": [{ "path": "...", "functions": ["distance"] }],
    "functions": [{ "name": "distance", "file": "...", "node_id": 1 }]
  },
  "results": [
    {
      "file": "/input/fixtures/sample/sample.cpp",
      "extractors": ["cursor", "includes", "macros", "diags"],
      "functions": [
        {
          "node_id": 1,
          "name": "distance",
          "kind": "function",
          "location": { "file": "...", "line": 33, "column": 1 },
          "parameters": [...],
          "calls": [...],
          "cfg": { "entry_block_id": 0, "blocks": [...] }
        }
      ],
      "classes": [...],
      "enums": [...],
      "includes": [{ "path": "string", "line": 1, "kind": "system" }],
      "deps": { "nodes": [...], "edges": [...] },
      "macros": { "definitions": [...], "expansions": [...] },
      "diagnostics": [{ "severity": "warning", "message": "...", "line": 5 }]
    }
  ],
  "delivery": {
    "mode": "inline",
    "size_bytes": 12345,
    "backend": "local"
  }
}
```

### Delivery modes

| Mode | When | Response |
|------|------|----------|
| `inline` | Result ≤ `INLINE_THRESHOLD_BYTES` (5 MB default) | Full JSON in response body |
| `s3_uri` | Result > threshold | URIs in `delivery.parse_result_uri` |

---

## Warm / Cold Behavior

| State | Meaning |
|-------|---------|
| `COLD_BOOTING` | No valid cache; compiling AST from source |
| `WARM_READY` | Valid `.ast` cache; fast parse |
| `STALE` | `compile_commands.json` missing or outdated |
| `FAILED` | Last parse failed |

Force cold rebuild:

```bash
curl -X POST http://localhost:8080/parse \
  -H "Content-Type: application/json" \
  -d '{"project_id":"default","project_path":"/input/fixtures/sample/sample.cpp","force_cold":true}'
```