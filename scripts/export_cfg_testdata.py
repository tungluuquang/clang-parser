#!/usr/bin/env python3
"""Export parser CFG JSON into a mock-friendly testdata format."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any


SCHEMA_VERSION = "1.0"


def slim_location(loc: dict[str, Any] | None) -> dict[str, Any] | None:
    if not loc:
        return None
    out: dict[str, Any] = {}
    for key in ("file", "line", "column", "offset"):
        if key in loc:
            out[key] = loc[key]
    return out or None


def slim_stmt(stmt: dict[str, Any] | None) -> dict[str, Any] | None:
    if not stmt:
        return None
    out: dict[str, Any] = {
        "kind": stmt.get("kind"),
        "text": stmt.get("text"),
    }
    if stmt.get("stable_id"):
        out["stable_id"] = stmt["stable_id"]
    loc = slim_location(stmt.get("location"))
    if loc:
        out["location"] = loc
    if stmt.get("opcode"):
        out["opcode"] = stmt["opcode"]
    return out


def block_stable_id(function_stable_id: str, block_id: int) -> str:
    return f"block|{function_stable_id}|{block_id}"


def build_edges(blocks: list[dict[str, Any]]) -> list[dict[str, Any]]:
    edges: list[dict[str, Any]] = []
    seen: set[tuple[int, int]] = set()
    for block in blocks:
        src = block["id"]
        for dst in block.get("successors", []):
            key = (src, dst)
            if key in seen:
                continue
            seen.add(key)
            edges.append({"from": src, "to": dst, "kind": "successor"})
    return edges


def export_cfg_testdata(
    cfg: dict[str, Any],
    *,
    function_name: str | None = None,
    function_location: dict[str, Any] | None = None,
    source_file: str | None = None,
) -> dict[str, Any]:
    fn_name = function_name or cfg.get("function", "")
    fn_stable = cfg.get("function_stable_id") or cfg.get("function_usr") or fn_name

    blocks_out: list[dict[str, Any]] = []
    for block in cfg.get("blocks", []):
        block_id = block["id"]
        blocks_out.append(
            {
                "id": block_id,
                "stable_id": block_stable_id(fn_stable, block_id),
                "predecessors": block.get("predecessors", []),
                "successors": block.get("successors", []),
                "statements": [
                    slim_stmt(s) for s in block.get("statements", []) if slim_stmt(s)
                ],
                "terminator": slim_stmt(block.get("terminator")),
            }
        )

    edges = build_edges(blocks_out)

    out: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "function": {
            "name": fn_name,
            "stable_id": fn_stable,
            "usr": cfg.get("function_usr"),
            "location": slim_location(function_location),
        },
        "cfg": {
            "entry_block_id": cfg.get("entry_block_id"),
            "exit_block_id": cfg.get("exit_block_id"),
            "block_count": len(blocks_out),
            "edge_count": len(edges),
            "blocks": blocks_out,
            "edges": edges,
        },
    }
    if source_file:
        out["source_file"] = source_file
    return out


def find_function_cfg(
    payload: dict[str, Any], function_name: str | None
) -> tuple[dict[str, Any], dict[str, Any] | None, str | None]:
    for entry in payload.get("results", []):
        source_file = entry.get("file")
        for func in entry.get("functions", []):
            if function_name and func.get("name") != function_name:
                continue
            cfg = func.get("cfg")
            if cfg:
                return cfg, func, source_file
    raise ValueError(f"No CFG found for function: {function_name or '(first with cfg)'}")


def load_cfg_from_path(path: Path) -> dict[str, Any]:
    data = json.loads(path.read_text(encoding="utf-8"))
    if "cfg" in data and "function" in data:
        return data
    if "blocks" in data and "function" in data:
        return data
    if "results" in data:
        cfg, _, _ = find_function_cfg(data, None)
        return cfg
    raise ValueError(f"Unrecognized CFG input format: {path}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Export CFG testdata JSON")
    parser.add_argument("input", type=Path, help="parse_result.json or raw cfg json")
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("-f", "--function", help="Fully-qualified function name")
    args = parser.parse_args()

    data = json.loads(args.input.read_text(encoding="utf-8"))
    source_file = None
    function_location = None

    if "results" in data:
        cfg, func, source_file = find_function_cfg(data, args.function)
        function_location = func.get("location")
        function_name = func.get("name")
    else:
        cfg = load_cfg_from_path(args.input)
        function_name = cfg.get("function")

    exported = export_cfg_testdata(
        cfg,
        function_name=function_name,
        function_location=function_location,
        source_file=source_file,
    )

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        json.dumps(exported, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    print(f"Wrote {args.output}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())