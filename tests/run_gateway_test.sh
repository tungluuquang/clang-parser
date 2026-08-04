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
uvicorn.run("parser_runtime.runtime_server:app", host="127.0.0.1", port=8765, log_level="info")
PY
RUNTIME_PID=$!

python3 - <<'PY' &
import os
import uvicorn
os.environ.setdefault("GATEWAY_PORT", "8766")
uvicorn.run("parser_gateway.gateway_server:app", host="127.0.0.1", port=8766, log_level="info")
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
# symbols is a list of per-file objects; find distance function across all files
all_functions = [f for item in (resp["symbols"] or []) for f in item.get("functions", [])]
distance = next(f for f in all_functions if f["name"] == "distance")
# cfg is now a separate dict keyed by stable_id; function object must NOT have embedded cfg
assert "cfg" not in distance
assert resp["cfg"] is not None

# Project status proxy
status = json.load(urllib.request.urlopen(f"{gateway}/projects/gateway-test/status"))
assert status["project_id"] == "gateway-test"
assert status["gateway"]["runtime_url"] == "http://127.0.0.1:8765"

# Two-phase workflow: warm cache then cfg
sample_path = f"{vol_root}/fixtures/sample/sample.cpp"
warm_req = urllib.request.Request(
    f"{gateway}/projects/gateway-test/cache/warm",
    data=json.dumps({"project_path": sample_path}).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
warm = json.load(urllib.request.urlopen(warm_req))
assert warm["warm_cold_state"] == "WARM_READY"
assert len(warm["ast_files"]) >= 1

cfg_req = urllib.request.Request(
    f"{gateway}/projects/gateway-test/cfg",
    data=json.dumps({
        "project_path": sample_path,
        "func": "distance",
        "cfg_engine": "custom",
        "cfg_coverage": "branch",
    }).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
cfg = json.load(urllib.request.urlopen(cfg_req))
assert cfg["function"] == "distance"
assert "nodes" in cfg["cfg"] or "blocks" in cfg["cfg"]

# Async job
async_req = urllib.request.Request(
    f"{gateway}/parse?async=true",
    data=json.dumps(payload).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
job = json.load(urllib.request.urlopen(async_req))
assert job["status"] in ("submitted", "queued")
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
assert "symbols" in job_status["result"]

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

# ── GET /projects/{id}/symbols/{stable_id} via Gateway ──────────────────────
distance_stable_id = distance.get("stable_id") or distance.get("usr")
assert distance_stable_id, "distance function must have a stable_id"

import urllib.parse
quoted_id = urllib.parse.quote(distance_stable_id, safe='')

sym_resp = json.load(urllib.request.urlopen(f"{gateway}/projects/gateway-test/symbols/{quoted_id}"))
assert sym_resp["stable_id"] == distance_stable_id
assert sym_resp["name"] == "distance"
assert sym_resp["symbol"]["name"] == "distance"

# ── GET /projects/{id}/cfg/{stable_id} via Gateway ──────────────────────────
cfg_by_id = json.load(urllib.request.urlopen(f"{gateway}/projects/gateway-test/cfg/{quoted_id}"))
assert cfg_by_id["stable_id"] == distance_stable_id
assert "cfg" in cfg_by_id
assert "nodes" in cfg_by_id["cfg"] or "blocks" in cfg_by_id["cfg"]

print("gateway_test: passed")
PY