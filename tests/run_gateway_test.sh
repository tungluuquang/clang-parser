#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

export PROJECT_ID="gateway-test"
export CACHE_ROOT="$WORK_DIR/cache"
export VOL_ROOT="$PROJECT_DIR"
export PARSER_BINARY="$PARSER_BIN"
export PYTHONPATH="${PROJECT_DIR}:${PYTHONPATH:-}"
export GATEWAY_RUNTIMES='[{"project_id":"gateway-test","url":"http://127.0.0.1:8765"}]'
export ENABLE_PCH=false

python3 - <<'PY' &
import uvicorn
uvicorn.run("parser_runtime.runtime_server:app", host="127.0.0.1", port=8765, log_level="warning")
PY
RUNTIME_PID=$!

python3 - <<'PY' &
import os
import uvicorn
os.environ.setdefault("GATEWAY_PORT", "8766")
uvicorn.run("parser_gateway.gateway_server:app", host="127.0.0.1", port=8766, log_level="warning")
PY
GATEWAY_PID=$!

trap 'kill $RUNTIME_PID $GATEWAY_PID 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
sleep 3

python3 - <<'PY'
import json
import time
import urllib.request

gateway = "http://127.0.0.1:8766"
vol_root = __import__("os").environ["VOL_ROOT"]

# Health
live = json.load(urllib.request.urlopen(f"{gateway}/health/live"))
assert live["service"] == "parser-gateway"

ready = json.load(urllib.request.urlopen(f"{gateway}/health/ready"))
assert ready["healthy_runtimes"] >= 1

# Sync parse via gateway
payload = {
    "project_id": "gateway-test",
    "project_path": f"{vol_root}/fixtures/sample/sample.cpp",
    "func": "distance",
    "cfg_all": False,
}
req = urllib.request.Request(
    f"{gateway}/parse",
    data=json.dumps(payload).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
resp = json.load(urllib.request.urlopen(req))
assert resp["runtime_url"] == "http://127.0.0.1:8765"
assert resp["routed_by"] == "explicit"
assert resp["metadata"]["project_id"] == "gateway-test"
distance = next(f for f in resp["results"][0]["functions"] if f["name"] == "distance")
assert "cfg" in distance

# Project status proxy
status = json.load(urllib.request.urlopen(f"{gateway}/projects/gateway-test/status"))
assert status["project_id"] == "gateway-test"
assert status["gateway"]["runtime_url"] == "http://127.0.0.1:8765"

# Async job
async_req = urllib.request.Request(
    f"{gateway}/parse?async=true",
    data=json.dumps(payload).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
job = json.load(urllib.request.urlopen(async_req))
assert job["status"] == "queued"
job_id = job["job_id"]

for _ in range(60):
    job_status = json.load(urllib.request.urlopen(f"{gateway}/parse/jobs/{job_id}"))
    if job_status["status"] in ("completed", "failed"):
        break
    time.sleep(0.2)
else:
    raise AssertionError("async job timed out")

assert job_status["status"] == "completed"
assert job_status["result"]["metadata"]["project_id"] == "gateway-test"

# Sandbox: reject path outside VOL
bad = urllib.request.Request(
    f"{gateway}/parse",
    data=json.dumps({
        "project_id": "gateway-test",
        "project_path": "/etc/passwd",
        "cfg_all": False,
    }).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
try:
    urllib.request.urlopen(bad)
    raise AssertionError("expected sandbox failure")
except Exception as exc:
    assert "HTTP Error 400" in str(exc) or "sandbox" in str(exc).lower()

print("gateway_test: passed")
PY