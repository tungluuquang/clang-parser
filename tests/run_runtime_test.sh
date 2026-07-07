#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

export PROJECT_ID="test-project"
export CACHE_ROOT="$WORK_DIR/cache"
export VOL_ROOT="$PROJECT_DIR"
export PARSER_BINARY="$PARSER_BIN"
export INLINE_THRESHOLD_BYTES="10485760"
export ENABLE_PCH=false
export PYTHONPATH="${PROJECT_DIR}:${PYTHONPATH:-}"

python3 - <<'PY' &
import os
import uvicorn
uvicorn.run("parser_runtime.runtime_server:app", host="127.0.0.1", port=8765, log_level="warning")
PY
SERVER_PID=$!
trap 'kill $SERVER_PID 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
sleep 2

python3 - <<'PY'
import json
import urllib.request

base = "http://127.0.0.1:8765"

live = json.load(urllib.request.urlopen(f"{base}/health/live"))
assert live["status"] == "alive"

status = json.load(urllib.request.urlopen(f"{base}/status"))
assert status["project_id"] == "test-project"
assert status["schema_version"] == "1.0"

req = urllib.request.Request(
    f"{base}/parse",
    data=json.dumps({
        "project_path": f"{__import__('os').environ['VOL_ROOT']}/fixtures/sample/sample.cpp",
        "func": "distance",
        "cfg_all": False,
    }).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
resp = json.load(urllib.request.urlopen(req))
assert "job_id" in resp
assert resp["metadata"]["schema_version"] == "1.0"
assert resp["metadata"]["project_id"] == "test-project"
assert resp["delivery"]["mode"] == "inline"
assert len(resp["results"]) == 1

distance = next(f for f in resp["results"][0]["functions"] if f["name"] == "distance")
assert "cfg" in distance
print("runtime_test: passed")
PY