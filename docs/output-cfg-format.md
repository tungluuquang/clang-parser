# Parser Output CFG Format

Raw CFG files written by `-cfg-out=<dir>` (one JSON per function).

**Example file:** `output/cfg/fmt__file__dup2.json`

---

## Top-level fields

| Field | Description |
|-------|-------------|
| `function` | Qualified function name |
| `function_usr` | Clang USR (stable) |
| `function_stable_id` | Same as `function_usr` — use for DB key |
| `function_node_id` | Temporary — **do not persist** |
| `entry_block_id` | CFG entry basic block |
| `exit_block_id` | CFG exit block (usually `0`) |
| `blocks` | Array of basic blocks |

---

## Block

```json
{
  "id": 1,
  "predecessors": [2],
  "successors": [0],
  "statements": [ { "kind": "...", "text": "...", "stable_id": "...", "location": {...}, "children": [...] } ],
  "terminator": null
}
```

| Field | Stable? | Notes |
|-------|---------|-------|
| `stable_id` (on stmt) | Yes | `kind\|file\|line\|column\|offset` |
| `node_id` | No | Changes every parse |
| `children` | — | Nested AST — use for deep analysis, optional for mocks |
| `text` | — | Pretty-printed source-like statement text |

---

## `fmt__file__dup2.json` specifics

- **Source:** `fmt/src/os.cc`, function `fmt::file::dup2`
- **USR:** `c:@N@fmt@N@v12@S@file@F@dup2#I#&$@N@std@S@error_code#`
- **Note:** fmt has two `dup2` overloads; `-cfg-out` filename is sanitized from name only, so the last-written overload wins in `fmt__file__dup2.json`. Check `function_stable_id` to know which one you have.
- **Verified:** 10 blocks, 15 statements, graph valid, parse errors 0

---

## Regenerate

```bash
docker run --rm \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -v $(pwd)/output:/output \
  clang-parser:builder \
  /src/build/clang_parser \
  -p /home/quang-tung/IdeaProjects/fmt/build \
  -cache-dir=/output/ast_fmt \
  -cfg-out=/output/cfg \
  -func=fmt::file::dup2 \
  /home/quang-tung/IdeaProjects/fmt/src/os.cc
```

Output: `output/cfg/fmt__file__dup2.json`