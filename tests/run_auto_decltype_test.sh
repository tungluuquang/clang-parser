#!/usr/bin/env bash
# Validate `auto` / `decltype(expr)` type handling end-to-end:
#   - `type`/`return_type` keep the as-written spelling
#   - `effective_type` / `return_effective_type` carry the resolved form
#   - template arguments of `Wrap<decltype(0)>` resolve to ["int"]
#   - typedefs inside a decltype survive (no full canonicalisation)
#   - plain types (`std::string`, deduced `auto`) emit no extra field
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
SAMPLE_FILE="${2:?sample file required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

mkdir -p "$WORK_DIR/ast" "$WORK_DIR/cfg" "$WORK_DIR/index"

"$PARSER_BIN" \
  -cache-dir="$WORK_DIR/ast" \
  -cfg-out="$WORK_DIR/cfg" \
  -index-out="$WORK_DIR/index" \
  -output-dir="$WORK_DIR" \
  -extractors=cursor \
  --cfg-all \
  --extra-arg=-std=c++20 \
  "$SAMPLE_FILE" \
  > "$WORK_DIR/parse_result.json"

python3 - "$WORK_DIR" <<'PY'
import json
import pathlib
import sys

work_dir = pathlib.Path(sys.argv[1])

symbols = json.loads((work_dir / "symbols.json").read_text(encoding="utf-8"))
assert len(symbols) == 1
entry = symbols[0]

functions = {fn["name"]: fn for fn in entry.get("functions", [])}

# --- return types ---------------------------------------------------------
ret_decl = functions["ret_decl"]
assert ret_decl["return_type"] == "decltype(0)"
assert ret_decl["return_effective_type"] == "int"
assert ret_decl["return_canonical_type"] == "int"

rdecl = functions["rdecl"]
assert rdecl["return_type"] == "decltype(MyInt())"
assert rdecl["return_effective_type"] == "MyInt", rdecl.get("return_effective_type")
assert rdecl["return_canonical_type"] == "int"

# --- parameters -----------------------------------------------------------
h = functions["h"]
params = {p["name"]: p for p in h["parameters"]}

p = params["p"]
assert p["type"] == "Wrap<decltype(0)>"
assert p["effective_type"] == "Wrap<int>"
assert p["template_args"] == ["int"], p.get("template_args")

q = params["q"]
assert q["type"] == "decltype(0) *"
assert q["effective_type"] == "int *"

r = params["r"]
assert r["effective_type"] == "const Box &", r.get("effective_type")
assert r["canonical_type"] == "const Box &", r.get("canonical_type")  # sạch, không `struct`

s = params["s"]
assert "effective_type" not in s  # std::string has no placeholder

# --- local VarDecl in the CFG ---------------------------------------------
# CFGs are written to the separate cfg.json artifact (keyed by function USR),
# not embedded in symbols.json.
cfg_json = json.loads((work_dir / "cfg.json").read_text(encoding="utf-8"))
var_decls = {}
for fn_cfg in cfg_json.values():
    for block in fn_cfg.get("blocks", []):
        for stmt in block.get("statements", []):
            for child in stmt.get("children", []):
                if child.get("kind") == "VarDecl":
                    var_decls[child.get("name")] = child

local = var_decls["local"]
assert local["type"] == "decltype(0)"
assert local["effective_type"] == "int"

size = var_decls["size"]
assert "effective_type" not in size  # auto already deduced -> no placeholder

# --- struct fields + record layout (ASTRecordLayout) ----------------------
classes = {c["name"]: c for c in entry.get("classes", [])}
holder = classes["Holder"]
assert holder.get("size_bytes") == 16, holder.get("size_bytes")
assert holder.get("align_bytes") == 8, holder.get("align_bytes")
fields = {f["name"]: f for f in holder.get("fields", [])}
assert fields["g"]["effective_type"] == "Box"
assert fields["g"]["offset_bits"] == 0
assert fields["p"]["type"] == "decltype(0) *"
assert fields["p"]["effective_type"] == "int *"
assert fields["p"]["offset_bits"] == 64

# --- global variable ------------------------------------------------------
gvars = {v["name"]: v for v in entry.get("variables", [])}
gw = gvars["gw"]
assert gw["type"] == "Wrap<decltype(make_box())>"
assert gw["effective_type"] == "Wrap<Box>"

# --- param_role (từ qualifier — không cần CFG) -----------------------------
roles = functions["roles"]
rparams = {p["name"]: p for p in roles["parameters"]}
assert rparams["by_val"]["param_role"] == "input"
assert rparams["in_out"]["param_role"] == "in_out"
assert rparams["in_const"]["param_role"] == "input"
assert rparams["out_ptr"]["param_role"] == "out"
assert rparams["in_ptr"]["param_role"] == "input"

# --- has_default / default_value (fold qua getIntegerConstantExpr) ---------
dparams = {p["name"]: p for p in functions["defaults"]["parameters"]}
assert dparams["retries"]["has_default"] is True
assert dparams["retries"]["default_value"] == "3"  # fold từ AST, không phải text
assert dparams["scale"]["default_value"] == "0.5"  # float: fallback printPretty
assert dparams["name"]["default_value"] == '"abc"'
assert "has_default" not in rparams["by_val"]

# --- type_constraint (`C auto`, C++20) --------------------------------------
cparams = {p["name"]: p for p in functions["constrained"]["parameters"]}
assert cparams["v"].get("type_constraint") == "MyIntegral", cparams["v"]
assert "MyIntegral auto" in cparams["v"]["type"]
# auto chưa deduce -> không có effective_type, constraint là gợi ý duy nhất
assert "effective_type" not in cparams["v"]

print("auto_decltype_test: passed")
PY