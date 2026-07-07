#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

OUTPUT_JSON="$WORK_DIR/parse_result.json"
AST_DIR="$WORK_DIR/ast"
CFG_DIR="$WORK_DIR/cfg"
INDEX_DIR="$WORK_DIR/index"
mkdir -p "$AST_DIR" "$CFG_DIR" "$INDEX_DIR"

"$PARSER_BIN" \
  -cache-dir="$AST_DIR" \
  -cfg-out="$CFG_DIR" \
  -index-out="$INDEX_DIR" \
  "$PROJECT_DIR/fixtures/sample/sample.cpp" \
  -- -std=c++17 -I"$PROJECT_DIR/sample" \
  > "$OUTPUT_JSON"

python3 - "$OUTPUT_JSON" "$AST_DIR" "$CFG_DIR" "$INDEX_DIR" <<'PY'
import json
import pathlib
import sys

output_path, ast_dir, cfg_dir, index_dir = sys.argv[1:5]
with open(output_path, encoding="utf-8") as f:
    payload = json.load(f)

assert payload["metadata"]["parser_version"] == "1.4.0"
assert payload["metadata"].get("schema_version") == "1.0"
assert payload["metadata"]["llvm_version"]
assert payload["metadata"]["compile_args"]
assert len(payload["results"]) == 1
assert "index" in payload

ast_files = list(pathlib.Path(ast_dir).glob("*.ast"))
assert len(ast_files) == 1
meta_files = list(pathlib.Path(ast_dir).glob("*.ast.meta"))
assert len(meta_files) == 1

cfg_files = list(pathlib.Path(cfg_dir).glob("*.json"))
assert len(cfg_files) >= 2

index_file = pathlib.Path(index_dir) / "index.json"
assert index_file.exists()

funcs = payload["results"][0]["functions"]
funcs_with_cfg = [fn for fn in funcs if "cfg" in fn]
assert len(funcs_with_cfg) >= 2

print("integration_test: passed")
PY