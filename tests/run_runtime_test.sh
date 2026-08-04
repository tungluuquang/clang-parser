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
assert resp["symbols"] is not None
assert len(resp["symbols"]) == 1

all_functions = [f for item in resp["symbols"] for f in item.get("functions", [])]
distance = next(f for f in all_functions if f["name"] == "distance")
# cfg is separated out — must NOT be embedded in function object
assert "cfg" not in distance
assert resp["cfg"] is not None

sample_path = f"{__import__('os').environ['VOL_ROOT']}/fixtures/sample/sample.cpp"
warm_req = urllib.request.Request(
    f"{base}/cache/warm",
    data=json.dumps({"project_path": sample_path}).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
warm = json.load(urllib.request.urlopen(warm_req))
assert warm["warm_cold_state"] == "WARM_READY"

cfg_req = urllib.request.Request(
    f"{base}/cfg",
    data=json.dumps({
        "project_path": sample_path,
        "func": "distance",
        "cfg_engine": "custom",
    }).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
cfg = json.load(urllib.request.urlopen(cfg_req))
assert cfg["function"] == "distance"
assert "cfg" in cfg

# ── GET /symbols/{stable_id} ────────────────────────────────────────────────
# stable_id of distance function was in the parse response
distance_stable_id = distance.get("stable_id") or distance.get("usr")
assert distance_stable_id, "distance function must have a stable_id"

import urllib.parse
quoted_id = urllib.parse.quote(distance_stable_id, safe='')

sym_resp = json.load(urllib.request.urlopen(f"{base}/symbols/{quoted_id}"))
assert sym_resp["stable_id"] == distance_stable_id
assert sym_resp["name"] == "distance"
assert "symbol" in sym_resp
assert sym_resp["symbol"]["name"] == "distance"
assert "cfg" not in sym_resp["symbol"]   # cfg must NOT be embedded in symbol

# ── GET /cfg/{stable_id} ────────────────────────────────────────────────────
cfg_by_id = json.load(urllib.request.urlopen(f"{base}/cfg/{quoted_id}"))
assert cfg_by_id["stable_id"] == distance_stable_id
assert "cfg" in cfg_by_id
# CFG structure must have nodes or blocks
assert "nodes" in cfg_by_id["cfg"] or "blocks" in cfg_by_id["cfg"]

print("runtime_test: passed")
PY