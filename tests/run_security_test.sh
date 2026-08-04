#!/usr/bin/env bash
set -euo pipefail

PARSER_BIN="${1:?parser binary required}"
PROJECT_DIR="${2:?project dir required}"

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

export PROJECT_ID="project-a"
export CACHE_ROOT="$WORK_DIR/cache"
export VOL_ROOT="$PROJECT_DIR"
export PARSER_BINARY="$PARSER_BIN"
export PYTHONPATH="${PROJECT_DIR}:${PYTHONPATH:-}"
export ENABLE_PCH=false

# Start runtime daemon
python3 - <<'PY' &
import uvicorn
uvicorn.run("parser_runtime.runtime_server:app", host="127.0.0.1", port=9765, log_level="warning")
PY
RUNTIME_PID=$!

# Start gateway with rate limits disabled initially
export GATEWAY_PORT="9766"
export GATEWAY_API_KEY="global-key"
export GATEWAY_PROJECT_KEYS='{"project-a": "key-a", "project-b": "key-b"}'
export GATEWAY_RUNTIMES='[{"project_id":"project-a","url":"http://127.0.0.1:9765"}]'
export ENABLE_RATE_LIMIT="false"

python3 - <<'PY' &
import uvicorn
uvicorn.run("parser_gateway.gateway_server:app", host="127.0.0.1", port=9766, log_level="warning")
PY
GATEWAY_PID=$!

trap 'kill $RUNTIME_PID $GATEWAY_PID 2>/dev/null || true; rm -rf "$WORK_DIR"' EXIT
sleep 3

python3 - <<'PY'
import json
import urllib.request
import urllib.error
import time

gateway = "http://127.0.0.1:9766"

def request(url, headers=None, data=None):
    req = urllib.request.Request(url, headers=headers or {}, data=data)
    try:
        with urllib.request.urlopen(req) as resp:
            return resp.status, resp.read().decode()
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode()

# 1. Per-project Authentication
print("Testing Project Authentication (Rate Limiting Disabled)...")

# Authorized access to project-a using correct key-a
code, body = request(f"{gateway}/projects/project-a/status", headers={"X-API-Key": "key-a"})
assert code in (200, 503), f"Expected status 200/503 for authorized project key, got {code}: {body}"

# Unauthorized access using invalid key
code, body = request(f"{gateway}/projects/project-a/status", headers={"X-API-Key": "wrong-key"})
assert code == 401, f"Expected 401 for wrong project key, got {code}: {body}"

# Unauthorized access using key for another project
code, body = request(f"{gateway}/projects/project-a/status", headers={"X-API-Key": "key-b"})
assert code == 401, f"Expected 401 for mismatched project key, got {code}: {body}"

# Forbidden access to unconfigured project
code, body = request(f"{gateway}/projects/project-c/status", headers={"X-API-Key": "key-a"})
assert code == 403, f"Expected 403 for unconfigured project, got {code}: {body}"

print("Project Authentication passed!")
PY

# 2. Rate Limiting
# Kill the gateway and restart with rate limits enabled
kill $GATEWAY_PID 2>/dev/null || true
export ENABLE_RATE_LIMIT="true"
export RATE_LIMIT_TOKENS_PER_SEC="1.0"
export RATE_LIMIT_BURST_CAPACITY="2.0"

python3 - <<'PY' &
import uvicorn
uvicorn.run("parser_gateway.gateway_server:app", host="127.0.0.1", port=9766, log_level="warning")
PY
GATEWAY_PID=$!
sleep 2

python3 - <<'PY'
import json
import urllib.request
import urllib.error
import time

gateway = "http://127.0.0.1:9766"

def request(url, headers=None, data=None):
    req = urllib.request.Request(url, headers=headers or {}, data=data)
    try:
        with urllib.request.urlopen(req) as resp:
            return resp.status, resp.read().decode()
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode()

print("Testing Rate Limiting...")
success_count = 0
exceeded = False

for i in range(10):
    code, body = request(f"{gateway}/health/live")
    if code == 200:
        success_count += 1
    elif code == 429:
        exceeded = True
        break
    time.sleep(0.05)

assert exceeded, f"Rate limit not triggered, all requests returned 200 (allowed {success_count})"
print("Rate Limiting passed!")
PY

# 3. Resource limits (ulimit)
# Kill old runtime and start a new one with extremely low memory limit (10MB)
kill $RUNTIME_PID 2>/dev/null || true
export PARSER_MAX_MEMORY_BYTES="10000000" # 10MB
python3 - <<'PY' &
import uvicorn
uvicorn.run("parser_runtime.runtime_server:app", host="127.0.0.1", port=9765, log_level="warning")
PY
RUNTIME_PID=$!
sleep 2

python3 - <<'PY'
import json
import urllib.request
import urllib.error

gateway = "http://127.0.0.1:9766"
vol_root = __import__("os").environ["VOL_ROOT"]

print("Testing Resource Limits (ulimit memory termination)...")
payload = {
    "project_id": "project-a",
    "project_path": f"{vol_root}/fixtures/sample/sample.cpp",
    "cfg_all": False,
}
req = urllib.request.Request(
    f"{gateway}/parse",
    data=json.dumps(payload).encode(),
    headers={"Content-Type": "application/json", "X-API-Key": "key-a"},
    method="POST",
)
try:
    with urllib.request.urlopen(req) as resp:
        body = resp.read().decode()
        raise AssertionError(f"Expected compile limit termination error, got 200: {body}")
except urllib.error.HTTPError as exc:
    body = exc.read().decode()
    assert exc.code == 500, f"Expected status 500, got {exc.code}: {body}"
    assert "resource_limit_exceeded" in body, f"Expected resource_limit_exceeded error, got: {body}"

print("Resource Limits test passed!")
PY

echo "Security & Resource Isolation Suite: ALL PASSED"
