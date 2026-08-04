#!/bin/bash
# entrypoint.sh — Wrapper chạy clang_parser hoặc runtime daemon
# Usage:
#   RUNTIME_MODE=daemon entrypoint.sh          # long-lived runtime API
#   entrypoint.sh [PROJECT_PATH] [flags...]    # one-shot batch parse

set -euo pipefail

if [ "${GATEWAY_MODE:-}" = "daemon" ]; then
    GATEWAY_PORT="${GATEWAY_PORT:-8080}"
    echo "=== Parser Gateway ===" >&2
    echo "  Port: ${GATEWAY_PORT}" >&2
    export PYTHONPATH="/app:${PYTHONPATH:-}"
    cd /app
    exec uvicorn parser_gateway.gateway_server:app --host 0.0.0.0 --port "${GATEWAY_PORT}"
fi

if [ "${RUNTIME_MODE:-}" = "daemon" ] || [ "${START_SERVER:-false}" = "true" ]; then
    PROJECT_ID="${PROJECT_ID:-default}"
    CACHE_ROOT="${CACHE_ROOT:-/cache/${PROJECT_ID}}"
    VOL_ROOT="${VOL_ROOT:-/input}"
    RUNTIME_PORT="${RUNTIME_PORT:-8000}"

    mkdir -p "${CACHE_ROOT}/ast" "${CACHE_ROOT}/results" "${CACHE_ROOT}/cfg" "${CACHE_ROOT}/pch"

    echo "=== Parser Runtime Daemon ===" >&2
    echo "  PROJECT_ID:  ${PROJECT_ID}" >&2
    echo "  CACHE_ROOT:  ${CACHE_ROOT}" >&2
    echo "  VOL_ROOT:    ${VOL_ROOT}" >&2
    echo "  Port:        ${RUNTIME_PORT}" >&2
    echo "" >&2

    export PROJECT_ID CACHE_ROOT VOL_ROOT
    export PYTHONPATH="/app:${PYTHONPATH:-}"
    cd /app
    exec uvicorn parser_runtime.runtime_server:app --host 0.0.0.0 --port "${RUNTIME_PORT}"
fi

PROJECT_PATH="${1:-/input}"
shift 2>/dev/null || true
EXTRA_FLAGS=("$@")
OUTPUT_FILE="${OUTPUT_FILE:-/output/parse_result.json}"
OUTPUT_DIR=$(dirname "$OUTPUT_FILE")

TOOL_FLAGS=()
COMPILER_FLAGS=()
HAS_CFG_OUT=false
for arg in "${EXTRA_FLAGS[@]}"; do
    if [[ "$arg" == -func=* || "$arg" == --func=* ]]; then
        TOOL_FLAGS+=("$arg")
    elif [[ "$arg" == -cfg-out=* || "$arg" == --cfg-out=* ]]; then
        TOOL_FLAGS+=("$arg")
        HAS_CFG_OUT=true
    elif [[ "$arg" == -path-remap=* || "$arg" == --path-remap=* ]]; then
        TOOL_FLAGS+=("$arg")
    elif [[ "$arg" == -index-out=* || "$arg" == --index-out=* ]]; then
        TOOL_FLAGS+=("$arg")
    elif [[ "$arg" == -project-id=* || "$arg" == --project-id=* ]]; then
        TOOL_FLAGS+=("$arg")
    else
        COMPILER_FLAGS+=("$arg")
    fi
done

if [ "$HAS_CFG_OUT" = false ]; then
    TOOL_FLAGS+=("-cfg-out=$OUTPUT_DIR/cfg")
fi
TOOL_FLAGS+=("-index-out=$OUTPUT_DIR")

if [ -n "${PROJECT_ID:-}" ]; then
    TOOL_FLAGS+=("-project-id=${PROJECT_ID}")
fi

if [ ! -e "$PROJECT_PATH" ]; then
    echo "ERROR: Project path not found: $PROJECT_PATH" >&2
    echo "       Kiểm tra NFS mount có đúng không." >&2
    exit 1
fi

mkdir -p "$OUTPUT_DIR"

echo "=== Clang Parser ===" >&2
echo "  Source:  $PROJECT_PATH" >&2
echo "  Output:  $OUTPUT_FILE" >&2
if [ -n "${PARSER_PATH_REMAP:-}" ]; then
    echo "  Path remap: $PARSER_PATH_REMAP" >&2
fi
if [ ${#TOOL_FLAGS[@]} -gt 0 ]; then
    echo "  Tool flags:  ${TOOL_FLAGS[*]}" >&2
fi
if [ ${#COMPILER_FLAGS[@]} -gt 0 ]; then
    echo "  Compiler flags: ${COMPILER_FLAGS[*]}" >&2
fi
echo "  Started: $(date -u +%Y-%m-%dT%H:%M:%SZ)" >&2
echo "" >&2

collect_smart_include_dirs() {
    local root="$1"
    local -a dirs=()

    for name in include inc src public headers; do
        if [ -d "$root/$name" ]; then
            dirs+=("$root/$name")
        fi
    done

    while IFS= read -r header_dir; do
        dirs+=("$header_dir")
    done < <(find "$root" -type f \( -name '*.h' -o -name '*.hpp' \) \
        -not -path '*/build/*' \
        -not -path '*/.git/*' 2>/dev/null \
        | xargs -I{} dirname "{}" \
        | sort -u | head -n 64)

    if [ ${#dirs[@]} -eq 0 ]; then
        dirs+=("$root")
    fi

    printf '%s\n' "${dirs[@]}" | sort -u
}

collect_files_from_compile_db() {
    local compile_db_dir="$1"
    local project_root="$2"
    python3 - "$compile_db_dir/compile_commands.json" "$project_root" <<'PY'
import json
import sys
from pathlib import Path

db_path = Path(sys.argv[1])
project_root = Path(sys.argv[2]).resolve()
entries = json.loads(db_path.read_text())
files = set()
for entry in entries:
    source = entry.get("file")
    if not source:
        continue
    path = Path(source).resolve()
    try:
        path.relative_to(project_root)
    except ValueError:
        continue
    if path.suffix.lower() not in {".c", ".cc", ".cpp", ".cxx"}:
        continue
    files.add(str(path))

for path in sorted(files):
    print(path)
PY
}

if [ -d "$PROJECT_PATH" ]; then
    PROJECT_DIR="$PROJECT_PATH"
    COMPILE_COMMANDS_DIR=""
    if [ -f "$PROJECT_DIR/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$PROJECT_DIR"
    elif [ -f "$PROJECT_DIR/build/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$PROJECT_DIR/build"
    elif [ -f "$(dirname "$PROJECT_DIR")/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$(dirname "$PROJECT_DIR")"
    elif [ -f "$(dirname "$PROJECT_DIR")/build/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$(dirname "$PROJECT_DIR")/build"
    fi

    if [ -n "$COMPILE_COMMANDS_DIR" ]; then
        mapfile -t FILES < <(collect_files_from_compile_db "$COMPILE_COMMANDS_DIR" "$PROJECT_DIR")
    else
        mapfile -t FILES < <(find "$PROJECT_PATH" \
            -type f \( -name "*.cpp" -o -name "*.cc" -o -name "*.cxx" \
                       -o -name "*.c" -o -name "*.h" -o -name "*.hpp" \) \
            -not -path "*/build/*" \
            -not -path "*/.git/*" \
            -not -name "CMakeCCompilerId.c" \
            -not -name "CMakeCXXCompilerId.cpp" \
            | sort)
    fi
    mapfile -t INC_DIRS < <(collect_smart_include_dirs "$PROJECT_DIR")
else
    FILES=("$PROJECT_PATH")
    PROJECT_DIR=$(dirname "$PROJECT_PATH")
    INC_DIRS=("$PROJECT_DIR")
fi

if [ ${#FILES[@]} -eq 0 ]; then
    echo "WARNING: Không tìm thấy file C/C++ trong $PROJECT_PATH" >&2
    exit 0
fi

echo "  Files found: ${#FILES[@]}" >&2
echo "  Include dirs: ${#INC_DIRS[@]}" >&2
echo "" >&2

INC_FLAGS=()
for dir in "${INC_DIRS[@]}"; do
    INC_FLAGS+=("-I$dir")
done

if [ -z "${COMPILE_COMMANDS_DIR:-}" ]; then
    COMPILE_COMMANDS_DIR=""
    if [ -f "$PROJECT_DIR/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$PROJECT_DIR"
    elif [ -f "$PROJECT_DIR/build/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$PROJECT_DIR/build"
    elif [ -f "$(dirname "$PROJECT_DIR")/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$(dirname "$PROJECT_DIR")"
    elif [ -f "$(dirname "$PROJECT_DIR")/build/compile_commands.json" ]; then
        COMPILE_COMMANDS_DIR="$(dirname "$PROJECT_DIR")/build"
    fi
fi

set +e
if [ -n "$COMPILE_COMMANDS_DIR" ]; then
    echo "  Found compile_commands.json in $COMPILE_COMMANDS_DIR" >&2
    /app/clang_parser -p "$COMPILE_COMMANDS_DIR" -cache-dir="$OUTPUT_DIR/ast" "${TOOL_FLAGS[@]}" "${FILES[@]}" > "$OUTPUT_FILE"
else
    echo "  compile_commands.json not found. Using smart include paths." >&2
    /app/clang_parser -cache-dir="$OUTPUT_DIR/ast" "${TOOL_FLAGS[@]}" "${FILES[@]}" -- \
        -std=c++17 \
        "${INC_FLAGS[@]}" \
        "${COMPILER_FLAGS[@]}" \
        > "$OUTPUT_FILE"
fi
EXIT_CODE=$?
set -e

if [ $EXIT_CODE -ne 0 ]; then
    echo "WARNING: Một số file gặp lỗi biên dịch trong quá trình parse." >&2
fi

echo "" >&2
echo "=== Done. Output: $OUTPUT_FILE ===" >&2