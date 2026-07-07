#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

OUTPUT_JSON="$WORK_DIR/parse_result.json"
MACRO_FILE="$PROJECT_DIR/tests/extractor/macro_sample.cpp"
SAMPLE_FILE="$PROJECT_DIR/fixtures/sample/sample.cpp"

"$PARSER_BIN" \
  -cache-dir="$WORK_DIR/ast" \
  -extractors=cursor,includes,macros,diags \
  "$MACRO_FILE" \
  -- -std=c++17 \
  > "$OUTPUT_JSON"

python3 - "$OUTPUT_JSON" "$SAMPLE_FILE" "$PARSER_BIN" "$WORK_DIR" <<'PY'
import json
import pathlib
import subprocess
import sys

output_path, sample_file, parser_bin, work_dir = sys.argv[1:5]
with open(output_path, encoding="utf-8") as f:
    payload = json.load(f)

assert payload["metadata"]["parser_version"] == "1.4.0"
extractors = payload["metadata"]["enabled_extractors"]
assert extractors == ["cursor", "includes", "macros", "diags"]

entry = payload["results"][0]
assert entry["extractors"] == ["cursor", "includes", "macros", "diags"]
assert "deps" in entry and "edges" in entry["deps"]
assert "macros" in entry
macro_names = {item["name"] for item in entry["macros"]["definitions"]}
assert "MAX" in macro_names, macro_names
assert "GREETING" in macro_names, macro_names
for macro in entry["macros"]["definitions"]:
    assert "stable_id" in macro, macro
for expansion in entry["macros"]["expansions"]:
    assert expansion["stable_id"].startswith("macro_expand|"), expansion
assert isinstance(entry["macros"]["expansions"], list)
assert "diagnostics" in entry
assert isinstance(entry["diagnostics"], list)

cursor_only = pathlib.Path(work_dir) / "cursor_only.json"
subprocess.run(
    [
        parser_bin,
        f"-cache-dir={work_dir}/ast2",
        "-extractors=cursor",
        sample_file,
        "--",
        "-std=c++17",
        f"-I{pathlib.Path(sample_file).parent}",
    ],
    check=True,
    stdout=open(cursor_only, "w", encoding="utf-8"),
)

with open(cursor_only, encoding="utf-8") as f:
    cursor_payload = json.load(f)

cursor_entry = cursor_payload["results"][0]
assert cursor_entry["extractors"] == ["cursor"]
assert "includes" not in cursor_entry
assert "deps" not in cursor_entry
assert "macros" not in cursor_entry
assert "functions" in cursor_entry
print("extractor_test: passed")
PY