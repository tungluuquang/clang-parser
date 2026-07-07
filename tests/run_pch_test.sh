#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

export PROJECT_ID="pch-test"
export CACHE_ROOT="$WORK_DIR/cache"
export VOL_ROOT="$PROJECT_DIR"
export PARSER_BINARY="$PARSER_BIN"
export CLANG_BINARY="${CLANG_BINARY:-clang++-18}"
export CLANG_RESOURCE_DIR="${CLANG_RESOURCE_DIR:-/app/clang-resource}"
export ENABLE_PCH=true
export PYTHONPATH="${PROJECT_DIR}:${PYTHONPATH:-}"

python3 - <<'PY'
import os
from pathlib import Path

from parser_runtime.pch_manager import ensure_project_pch

project = Path(os.environ["VOL_ROOT"]) / "sample" / "sample.cpp"
pch_dir = Path(os.environ["CACHE_ROOT"]) / "pch"

info = ensure_project_pch(project, pch_dir, "1.3.0")
assert info is not None, "expected vendor PCH to be built"
assert info.pch_path.is_file(), "vendor.pch missing"
assert info.meta_path.is_file(), "vendor.pch.meta missing"
assert info.pch_hash, "pch_hash missing"

info2 = ensure_project_pch(project, pch_dir, "1.3.0")
assert info2 is not None
assert info2.pch_hash == info.pch_hash, "PCH should be reused on second call"
print("pch_test: passed")
PY