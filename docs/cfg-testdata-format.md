# CFG Testdata Format

Mock-friendly CFG export for testcase / testdata generation.

**Schema:** [`schemas/cfg_testdata.json`](../schemas/cfg_testdata.json)

**Examples:**
- [`fixtures/cfg/distance.cfg.json`](../fixtures/cfg/distance.cfg.json) — small sample
- [`fixtures/cfg/fmt_file_dup2.cfg.json`](../fixtures/cfg/fmt_file_dup2.cfg.json) — real project (fmt)

---

## Why this format?

Raw parser CFG includes deep AST `children` trees and temporary `node_id` values. Testdata mocks need:

| Need | Testdata field |
|------|----------------|
| Stable primary key | `stable_id` on function, block, statement |
| Readable graph | `blocks[]` + flat `edges[]` |
| Source-like text | `text` per statement |
| No parse-session noise | No `node_id`, no deep `children` |

---

## Top-level shape

```json
{
  "schema_version": "1.0",
  "source_file": "/path/to/source.cpp",
  "function": {
    "name": "distance",
    "stable_id": "c:@F@distance#...",
    "usr": "c:@F@distance#...",
    "location": { "file": "...", "line": 33, "column": 1 }
  },
  "cfg": {
    "entry_block_id": 2,
    "exit_block_id": 0,
    "block_count": 3,
    "edge_count": 2,
    "blocks": [ ... ],
    "edges": [ { "from": 2, "to": 1, "kind": "successor" } ]
  }
}
```

---

## Stable IDs

| Entity | `stable_id` rule |
|--------|------------------|
| Function | Clang USR (= `usr`) |
| Basic block | `block\|{function_stable_id}\|{block_id}` |
| Statement | `kind\|file\|line\|column\|offset` |

Use **`stable_id`** as DB / mock key. Ignore `node_id` from raw parser output.

---

## Block

```json
{
  "id": 1,
  "stable_id": "block|c:@F@distance#...|1",
  "predecessors": [2],
  "successors": [0],
  "statements": [
    {
      "stable_id": "DeclStmt|/path/sample.cpp|34|5|527",
      "kind": "DeclStmt",
      "text": "float dx = a.x - b.x;",
      "location": { "file": "...", "line": 34, "column": 5, "offset": 527 }
    }
  ],
  "terminator": null
}
```

- `entry_block_id` — first executable block
- `exit_block_id` — synthetic exit block (usually `0`)
- `terminator` — branch/switch/goto at block end (`IfStmt`, `CXXTryStmt`, …) or `null`

---

## Export from parser output

```bash
# From full parse_result.json
python3 scripts/export_cfg_testdata.py \
  output/parse_result.json \
  -f distance \
  -o fixtures/cfg/distance.cfg.json

# From fmt parse
python3 scripts/export_cfg_testdata.py \
  output/fmt_dup2.json \
  -f fmt::file::dup2 \
  -o fixtures/cfg/fmt_file_dup2.cfg.json

# From standalone cfg file (output/cfg/*.json)
python3 scripts/export_cfg_testdata.py \
  output/cfg/fmt__file__dup2.json \
  -o fixtures/cfg/fmt_file_dup2.cfg.json
```

---

## Mocking tips

1. **Graph traversal** — use `edges[]` or `blocks[].successors`
2. **Path constraints** — walk from `entry_block_id` to `exit_block_id`
3. **Statement targets** — match `stable_id` or `text` + `location.line`
4. **Function lookup** — match `function.stable_id` (USR)

---

## Bundle for sharing

```bash
zip cfg-testdata-bundle.zip \
  docs/cfg-testdata-format.md \
  schemas/cfg_testdata.json \
  fixtures/cfg/distance.cfg.json \
  fixtures/cfg/fmt_file_dup2.cfg.json
```