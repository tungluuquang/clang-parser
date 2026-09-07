#!/usr/bin/env python3
"""Export parser CFG JSON into a mock-friendly testdata format."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

SCHEMA_VERSION = "1.0"
SCHEMA_VERSION_TYPED = "1.1"

TYPE_KEYS = (
    "type",
    "effective_type",
    "canonical_type",
    "value_kind",
    "opcode",
    "operand_types",
    "arg_types",
    "callee_name",
    "callee_usr",
    "ref_name",
    "ref_type",
    "ref_usr",
    "member_name",
    "member_usr",
    "base_type",
    "is_arrow",
    "value",
)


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


def typed_stmt(stmt: dict[str, Any] | None, *, max_child_depth: int = 2) -> dict[str, Any] | None:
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

    for key in TYPE_KEYS:
        if key in stmt:
            out[key] = stmt[key]

    if max_child_depth > 0:
        children = stmt.get("children")
        if isinstance(children, list) and children:
            typed_children: list[dict[str, Any]] = []
            for child in children:
                if not isinstance(child, dict):
                    continue
                if child.get("kind") == "VarDecl":
                    var_out: dict[str, Any] = {
                        "kind": "VarDecl",
                        "name": child.get("name"),
                        "type": child.get("type"),
                    }
                    for key in ("stable_id", "usr"):
                        if child.get(key):
                            var_out[key] = child[key]
                    init = child.get("init")
                    if isinstance(init, dict):
                        typed_init = typed_stmt(init, max_child_depth=max_child_depth - 1)
                        if typed_init:
                            var_out["init"] = typed_init
                    typed_children.append(var_out)
                else:
                    typed_child = typed_stmt(child, max_child_depth=max_child_depth - 1)
                    if typed_child:
                        typed_children.append(typed_child)
            if typed_children:
                out["children"] = typed_children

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


def build_signature(func: dict[str, Any] | None) -> dict[str, Any]:
    if not func:
        return {"return_type": "", "parameters": []}
    parameters: list[dict[str, Any]] = []
    for param in func.get("parameters", []):
        if not isinstance(param, dict):
            continue
        entry: dict[str, Any] = {
            "name": param.get("name", ""),
            "type": param.get("type", ""),
        }
        for key in (
            "usr",
            "stable_id",
            "default_value",
            "effective_type",
            "canonical_type",
            "type_kind",
            "template_args",
            "autogen",
        ):
            if param.get(key) is not None:
                entry[key] = param[key]
        parameters.append(entry)
    out: dict[str, Any] = {
        "return_type": func.get("return_type", ""),
        "parameters": parameters,
    }
    if func.get("return_effective_type"):
        out["return_effective_type"] = func["return_effective_type"]
    return out


def extract_symbols(func: dict[str, Any] | None, cfg: dict[str, Any]) -> list[dict[str, Any]]:
    symbols: list[dict[str, Any]] = []
    seen: set[tuple[str, str, str]] = set()

    def add_symbol(name: str | None, type_name: str | None, role: str, **extra: Any) -> None:
        if not name or not type_name:
            return
        key = (name, type_name, role)
        if key in seen:
            return
        seen.add(key)
        entry: dict[str, Any] = {
            "name": name,
            "type": type_name,
            "role": role,
        }
        # Carry through C++/AST-derived hints (canonical/effective type,
        # type_kind, autogen) when present; the consumer falls back to
        # heuristics otherwise.
        for field in (
            "stable_id",
            "usr",
            "effective_type",
            "canonical_type",
            "type_kind",
            "autogen",
        ):
            if extra.get(field) is not None:
                entry[field] = extra[field]
        symbols.append(entry)

    if func:
        for param in func.get("parameters", []):
            if isinstance(param, dict):
                add_symbol(
                    param.get("name"),
                    param.get("type"),
                    "parameter",
                    stable_id=param.get("stable_id"),
                    usr=param.get("usr"),
                    effective_type=param.get("effective_type"),
                    canonical_type=param.get("canonical_type"),
                    type_kind=param.get("type_kind"),
                    autogen=param.get("autogen"),
                )

    for block in cfg.get("blocks", []):
        for stmt in block.get("statements", []):
            _collect_symbols_from_stmt(stmt, add_symbol)
        terminator = block.get("terminator")
        if isinstance(terminator, dict):
            _collect_symbols_from_stmt(terminator, add_symbol)

    symbols.sort(key=lambda item: (item["role"], item["name"]))
    return symbols


def _collect_symbols_from_stmt(
    stmt: dict[str, Any] | None,
    add_symbol,
) -> None:
    if not isinstance(stmt, dict):
        return
    for child in stmt.get("children", []):
        if isinstance(child, dict) and child.get("kind") == "VarDecl":
            add_symbol(
                child.get("name"),
                child.get("type"),
                "local",
                stable_id=child.get("stable_id"),
                usr=child.get("usr"),
                effective_type=child.get("effective_type"),
                canonical_type=child.get("canonical_type"),
                type_kind=child.get("type_kind"),
                autogen=child.get("autogen"),
            )
        elif isinstance(child, dict):
            _collect_symbols_from_stmt(child, add_symbol)


def extract_constraints(cfg: dict[str, Any]) -> list[dict[str, Any]]:
    constraints: list[dict[str, Any]] = []
    seen: set[str] = set()

    for block in cfg.get("blocks", []):
        block_id = block.get("id")
        candidates: list[dict[str, Any]] = []
        terminator = block.get("terminator")
        if isinstance(terminator, dict):
            candidates.append(terminator)
            for child in terminator.get("children", []):
                if isinstance(child, dict):
                    candidates.append(child)

        for stmt in candidates:
            if not isinstance(stmt, dict):
                continue
            if stmt.get("kind") not in {"IfStmt", "BinaryOperator", "UnaryOperator", "ConditionalOperator"}:
                continue
            stable_id = stmt.get("stable_id")
            if stable_id and stable_id in seen:
                continue
            if stable_id:
                seen.add(stable_id)

            entry: dict[str, Any] = {
                "block_id": block_id,
                "expr_text": stmt.get("text", ""),
                "kind": stmt.get("kind"),
            }
            if stmt.get("type"):
                entry["expr_type"] = stmt["type"]
            if stmt.get("opcode"):
                entry["opcode"] = stmt["opcode"]
            if stmt.get("operand_types"):
                entry["operand_types"] = stmt["operand_types"]
            if stable_id:
                entry["stable_id"] = stable_id
            constraints.append(entry)

    return constraints


def export_cfg_testdata(
    cfg: dict[str, Any],
    *,
    function_name: str | None = None,
    function_location: dict[str, Any] | None = None,
    source_file: str | None = None,
    func_meta: dict[str, Any] | None = None,
    with_types: bool = False,
) -> dict[str, Any]:
    fn_name = function_name or cfg.get("function", "")
    fn_stable = cfg.get("function_stable_id") or cfg.get("function_usr") or fn_name
    stmt_fn = typed_stmt if with_types else slim_stmt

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
                    stmt for s in block.get("statements", []) if (stmt := stmt_fn(s))
                ],
                "terminator": stmt_fn(block.get("terminator")),
            }
        )

    edges = build_edges(blocks_out)

    function_obj: dict[str, Any] = {
        "name": fn_name,
        "stable_id": fn_stable,
        "usr": cfg.get("function_usr"),
        "location": slim_location(function_location),
    }
    if with_types:
        function_obj["signature"] = build_signature(func_meta)

    out: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION_TYPED if with_types else SCHEMA_VERSION,
        "function": function_obj,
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
    if with_types:
        out["symbols"] = extract_symbols(func_meta, cfg)
        out["constraints"] = extract_constraints(cfg)
    return out


def find_function_cfg(
    payload: dict[str, Any],
    function_name: str | None,
    *,
    function_usr: str | None = None,
) -> tuple[dict[str, Any], dict[str, Any] | None, str | None]:
    matches: list[tuple[dict[str, Any], dict[str, Any], str | None]] = []
    for entry in payload.get("results", []):
        source_file = entry.get("file")
        for func in entry.get("functions", []):
            if function_name and func.get("name") != function_name:
                continue
            if function_usr and func.get("usr") != function_usr:
                continue
            cfg = func.get("cfg")
            if cfg:
                matches.append((cfg, func, source_file))

    if not matches:
        target = function_name or "(first with cfg)"
        if function_usr:
            target = f"{target} usr={function_usr}"
        raise ValueError(f"No CFG found for function: {target}")

    return matches[0]


def load_cfg_from_path(path: Path) -> dict[str, Any]:
    data = json.loads(path.read_text(encoding="utf-8"))
    if "cfg" in data and "function" in data:
        return data["cfg"] if "blocks" in data["cfg"] else data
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
    parser.add_argument(
        "--usr",
        help="Clang USR to disambiguate overloads (matches function.usr)",
    )
    parser.add_argument(
        "--with-types",
        action="store_true",
        help="Export schema 1.1 with expression types, symbols, and constraints",
    )
    args = parser.parse_args()

    data = json.loads(args.input.read_text(encoding="utf-8"))
    source_file = None
    function_location = None
    func_meta = None

    if "results" in data:
        cfg, func_meta, source_file = find_function_cfg(
            data,
            args.function,
            function_usr=args.usr,
        )
        function_location = func_meta.get("location") if func_meta else None
        function_name = func_meta.get("name") if func_meta else None
        if func_meta and func_meta.get("location", {}).get("file"):
            source_file = func_meta["location"]["file"]
    else:
        cfg = load_cfg_from_path(args.input)
        function_name = cfg.get("function")
        if isinstance(data.get("function"), dict):
            func_meta = data["function"]

    exported = export_cfg_testdata(
        cfg,
        function_name=function_name,
        function_location=function_location,
        source_file=source_file,
        func_meta=func_meta,
        with_types=args.with_types,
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