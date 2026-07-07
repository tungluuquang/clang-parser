#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

export PROJECT_ID="art-test"
export CACHE_ROOT="$WORK_DIR/cache"
export VOL_ROOT="$PROJECT_DIR"
export PARSER_BINARY="$PARSER_BIN"
export INLINE_THRESHOLD_BYTES="1"
export ENABLE_PCH=false
export PYTHONPATH="${PROJECT_DIR}:${PYTHONPATH:-}"

python3 - <<'PY' &
import uvicorn
uvicorn.run("parser_runtime.runtime_server:app", host="127.0.0.1", port=8767, log_level="warning")
PY
SERVER_PID=$!
trap 'kill $SERVER_PID 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
sleep 2

python3 - <<'PY'
import json
import os
import urllib.request
from pathlib import Path

base = "http://127.0.0.1:8767"
vol_root = os.environ["VOL_ROOT"]
cache_root = Path(os.environ["CACHE_ROOT"])

req = urllib.request.Request(
    f"{base}/parse",
    data=json.dumps({
        "project_path": f"{vol_root}/fixtures/sample/sample.cpp",
        "func": "distance",
        "cfg_all": False,
    }).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
resp = json.load(urllib.request.urlopen(req))
assert resp["delivery"]["mode"] == "s3_uri"
assert resp["delivery"]["backend"] == "local"
assert "parse_result_uri" in resp["delivery"]

uri = resp["delivery"]["parse_result_uri"]
assert uri.startswith("file://"), uri
uploaded = Path(uri.replace("file://", "", 1))
assert uploaded.is_file(), f"uploaded artifact missing: {uploaded}"

status = json.load(urllib.request.urlopen(f"{base}/status"))
assert status["art_backend"] == "local"
print("art_test: passed")
PY