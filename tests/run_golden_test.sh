#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
SAMPLE_FILE="${2:?sample file required}"
GOLDEN_DIR="${3:?golden dir required}"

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
  -func=distance \
  "$SAMPLE_FILE" \
  -- -std=c++17 -I"$(dirname "$SAMPLE_FILE")" \
  > "$OUTPUT_JSON"

python3 - "$OUTPUT_JSON" "$GOLDEN_DIR" "$INDEX_DIR" <<'PY'
import json
import pathlib
import sys

output_path, golden_dir, index_dir = sys.argv[1:4]
with open(output_path, encoding="utf-8") as f:
    payload = json.load(f)

assert "metadata" in payload
assert payload["metadata"]["parser_version"] == "1.4.0"
assert payload["metadata"].get("schema_version") == "1.0"
assert payload["metadata"]["llvm_version"]
assert payload["metadata"]["timestamp"]
assert "duration_ms" in payload["metadata"]
assert "index" in payload

results = payload["results"]
assert isinstance(results, list) and len(results) == 1

entry = results[0]
for key in (
    "functions", "classes", "enums", "namespaces", "typedefs", "templates",
    "variables", "includes", "deps", "macros", "diagnostics", "extractors",
):
    assert key in entry

assert "edges" in entry["deps"]
assert "definitions" in entry["macros"]
assert isinstance(entry["diagnostics"], list)
assert entry["extractors"] == ["cursor", "includes", "macros", "diags"]

function_names = {fn["name"] for fn in entry["functions"]}
for expected in ("distance", "Circle::area", "clamp"):
    assert expected in function_names, f"missing function: {expected}"

class_names = {cls["name"] for cls in entry["classes"]}
for expected in ("Shape", "Circle", "Point"):
    assert expected in class_names, f"missing class: {expected}"

circle = next(cls for cls in entry["classes"] if cls["name"] == "Circle")
assert "usr" in circle and circle["usr"].startswith("c:")
assert circle["fields"][0]["usr"].startswith("c:")

enum_names = {enum["name"] for enum in entry["enums"]}
assert "Color" in enum_names

distance = next(fn for fn in entry["functions"] if fn["name"] == "distance")
assert "node_id" in distance
assert "usr" in distance and distance["usr"].startswith("c:")
assert distance.get("stable_id") == distance["usr"]
assert "location" in distance and "line" in distance["location"]
assert "kind" in distance and distance["kind"] == "function"
assert "cfg" in distance
assert "blocks" in distance["cfg"]
assert distance["cfg"].get("function_usr") == distance["usr"]
assert distance["cfg"].get("function_stable_id") == distance["usr"]
assert distance["cfg"]["entry_block_id"] >= 0

first_block_with_stmt = next(
    b for b in distance["cfg"]["blocks"] if b.get("statements")
)
stmt = first_block_with_stmt["statements"][0]
assert isinstance(stmt, dict)
assert "node_id" in stmt and "kind" in stmt and "location" in stmt
assert "stable_id" in stmt and stmt["stable_id"].startswith(stmt["kind"] + "|")

circle_area = next(fn for fn in entry["functions"] if fn["name"] == "Circle::area")
assert "usr" in circle_area and circle_area["usr"].startswith("c:")
assert circle_area["kind"] == "virtual_method"
assert "override" in circle_area.get("attributes", [])

clamp = next(fn for fn in entry["functions"] if fn["name"] == "clamp")
assert clamp.get("is_template") is True

index_file = pathlib.Path(index_dir) / "index.json"
assert index_file.exists()
with open(index_file, encoding="utf-8") as f:
    index = json.load(f)
assert index["files"][0]["functions"]

with open(f"{golden_dir}/sample_manifest.json", encoding="utf-8") as f:
    manifest = json.load(f)

for name in manifest["required_functions"]:
    assert name in function_names
for name in manifest["required_classes"]:
    assert name in class_names

print("golden_sample_test: passed")
PY