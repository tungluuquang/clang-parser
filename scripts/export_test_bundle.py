#!/usr/bin/env python3
"""Merge clang + custom parse outputs into a FunctionTestBundle (schema 2.0)."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

import export_cfg_testdata as clang_exporter  # noqa: E402

SCHEMA_VERSION = "2.0"

PRIMITIVE_TYPES = frozenset(
    {
        "void",
        "bool",
        "_Bool",
        "char",
        "signed char",
        "unsigned char",
        "short",
        "unsigned short",
        "int",
        "unsigned int",
        "long",
        "unsigned long",
        "long long",
        "unsigned long long",
        "float",
        "double",
        "long double",
        "wchar_t",
        "size_t",
        "ssize_t",
        "int8_t",
        "int16_t",
        "int32_t",
        "int64_t",
        "uint8_t",
        "uint16_t",
        "uint32_t",
        "uint64_t",
    }
)

INTEGER_TYPES = frozenset(
    {
        "char",
        "signed char",
        "unsigned char",
        "short",
        "unsigned short",
        "int",
        "unsigned int",
        "long",
        "unsigned long",
        "long long",
        "unsigned long long",
        "size_t",
        "ssize_t",
        "int8_t",
        "int16_t",
        "int32_t",
        "int64_t",
        "uint8_t",
        "uint16_t",
        "uint32_t",
        "uint64_t",
    }
)

CONDITION_NODE_KINDS = frozenset(
    {
        "ConditionIfCfgNode",
        "ConditionForCfgNode",
        "ConditionWhileCfgNode",
        "ConditionDoCfgNode",
        "ConditionElementCfgNode",
    }
)


def classify_type_kind(type_name: str) -> str:
    t = type_name.strip()
    if not t:
        return "unknown"
    if t in PRIMITIVE_TYPES:
        return "primitive"
    if t.endswith("*") or t.endswith(" *") or " *" in t:
        return "pointer"
    if "<" in t and ">" in t:
        return "template"
    if "&" in t:
        return "reference"
    if "(" in t and ")" in t:
        return "function"
    if "::" in t or (t and t[0].isupper()):
        return "class"
    return "unknown"


def autogen_for_type(type_name: str, type_kind: str) -> dict[str, Any] | None:
    if type_kind == "primitive":
        if type_name in ("bool", "_Bool"):
            return {"strategy": "bool_pair", "candidates": [True, False]}
        if type_name in INTEGER_TYPES:
            return {
                "strategy": "integer_boundary",
                "candidates": [0, 1, -1, 2147483647],
            }
        if type_name in ("float", "double", "long double"):
            return {"strategy": "float_samples", "candidates": [0.0, -1.0, 1.0]}
        if type_name == "void":
            return None
        return {"strategy": "primitive_default", "candidates": [0]}
    if type_kind == "pointer":
        return {"strategy": "null_or_valid", "candidates": [None]}
    if type_kind == "reference":
        underlying = type_name.replace("&", "").strip()
        return autogen_for_type(underlying, classify_type_kind(underlying))
    if type_kind == "class":
        return {"strategy": "default_construct", "candidates": []}
    if type_kind == "template":
        return {"strategy": "opaque_mock", "candidates": []}
    if type_kind == "function":
        return {"strategy": "named_mock", "candidates": []}
    return {"strategy": "manual_only", "candidates": []}


def enrich_symbol(symbol: dict[str, Any], *, with_autogen: bool) -> dict[str, Any]:
    out = {**symbol}
    # The as-written type may be a placeholder (`decltype(...)`, `auto`) whose
    # readable resolved form is carried in `effective_type`; heuristics should
    # classify the effective type, not the placeholder spelling.
    effective = out.get("effective_type") or out.get("type", "")
    # Prefer C++/AST-derived classification & candidates (Approach B); fall back
    # to string heuristics only when the parser did not provide them.
    if not out.get("type_kind"):
        out["type_kind"] = classify_type_kind(effective)
    if with_autogen and not out.get("autogen"):
        autogen = autogen_for_type(effective, out["type_kind"])
        if autogen:
            out["autogen"] = autogen
    return out


def enrich_signature(signature: dict[str, Any], *, with_autogen: bool) -> dict[str, Any]:
    params: list[dict[str, Any]] = []
    for param in signature.get("parameters", []):
        if not isinstance(param, dict):
            continue
        entry = {**param}
        effective = entry.get("effective_type") or entry.get("type", "")
        if not entry.get("type_kind"):
            entry["type_kind"] = classify_type_kind(effective)
        if with_autogen and not entry.get("autogen"):
            autogen = autogen_for_type(effective, entry["type_kind"])
            if autogen:
                entry["autogen"] = autogen
        params.append(entry)
    out: dict[str, Any] = {
        "return_type": signature.get("return_type", ""),
        "parameters": params,
    }
    if signature.get("return_effective_type"):
        out["return_effective_type"] = signature["return_effective_type"]
    return out


def normalize_condition(text: str) -> str:
    t = " ".join(text.split()).strip()
    t = re.sub(r"\((\w+)\)", r"\1", t)
    t = re.sub(r"\((-?\d+)\)", r"\1", t)
    return t


def find_custom_node_for_constraint(
    constraint: dict[str, Any],
    custom_nodes: list[dict[str, Any]],
) -> int | None:
    expr = normalize_condition(constraint.get("expr_text", ""))
    if not expr:
        return None

    best_id: int | None = None
    best_score = -1
    for node in custom_nodes:
        if node.get("kind") not in CONDITION_NODE_KINDS:
            continue
        content = normalize_condition(node.get("content", ""))
        if not content:
            continue
        if content == expr:
            return node["id"]
        if expr in content or content in expr:
            score = min(len(expr), len(content))
            if score > best_score:
                best_score = score
                best_id = node["id"]
    return best_id


def extract_operands(constraint: dict[str, Any], symbols: list[dict[str, Any]]) -> list[dict[str, Any]]:
    expr = constraint.get("expr_text", "")
    opcode = constraint.get("opcode", "")
    operand_types = constraint.get("operand_types") or []
    symbol_names = {sym["name"] for sym in symbols if sym.get("name")}

    operands: list[dict[str, Any]] = []
    if opcode in {"==", "!=", "<", ">", "<=", ">=", "&&", "||"} and operand_types:
        parts = re.split(rf"\s*{re.escape(opcode)}\s*", expr, maxsplit=1)
        for idx, part in enumerate(parts[:2]):
            part = part.strip()
            type_name = operand_types[idx] if idx < len(operand_types) else ""
            if part in symbol_names:
                operands.append({"symbol": part, "type": type_name})
            else:
                lit = normalize_condition(part)
                operands.append({"literal": lit, "type": type_name})
        return operands

    for sym in symbols:
        name = sym.get("name")
        if name and re.search(rf"\b{re.escape(name)}\b", expr):
            operands.append({"symbol": name, "type": sym.get("type", "")})
    return operands


def enrich_constraints(
    constraints: list[dict[str, Any]],
    *,
    symbols: list[dict[str, Any]],
    custom_nodes: list[dict[str, Any]],
    custom_edges: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    edges_by_from: dict[int, list[dict[str, Any]]] = {}
    for edge in custom_edges:
        edges_by_from.setdefault(edge["from"], []).append(edge)

    enriched: list[dict[str, Any]] = []
    for idx, constraint in enumerate(constraints, start=1):
        entry: dict[str, Any] = {
            "id": f"c{idx}",
            "expr_text": constraint.get("expr_text", ""),
            "clang_block_id": constraint.get("block_id"),
        }
        for key in ("kind", "expr_type", "opcode", "operand_types", "stable_id"):
            if constraint.get(key) is not None:
                entry[key] = constraint[key]

        operands = extract_operands(constraint, symbols)
        if operands:
            entry["operands"] = operands

        custom_node_id = find_custom_node_for_constraint(constraint, custom_nodes)
        if custom_node_id is not None:
            entry["custom_node_id"] = custom_node_id
            for edge in edges_by_from.get(custom_node_id, []):
                if edge.get("kind") == "true":
                    entry["true_path_hint"] = f"node:{edge['to']}"
                elif edge.get("kind") == "false":
                    entry["false_path_hint"] = f"node:{edge['to']}"

        enriched.append(entry)
    return enriched


def default_stub_value(symbol: dict[str, Any], *, satisfy_true: bool | None = None) -> Any:
    autogen = symbol.get("autogen") or {}
    candidates = autogen.get("candidates") or []
    if candidates:
        if satisfy_true is True and symbol.get("name") == "result":
            for value in candidates:
                if value == -1:
                    return value
        if satisfy_true is False and symbol.get("name") == "result":
            for value in candidates:
                if value not in (-1, None):
                    return value
        return candidates[0]
    type_kind = symbol.get("type_kind", classify_type_kind(symbol.get("type", "")))
    if type_kind == "primitive" and symbol.get("type") in INTEGER_TYPES:
        return 0
    if type_kind == "primitive" and symbol.get("type") in ("bool", "_Bool"):
        return False
    return None


def generate_paths(
    constraints: list[dict[str, Any]],
    symbols: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    if not constraints:
        return []

    stubbable = [sym for sym in symbols if sym.get("role") in {"parameter", "local"}]
    paths: list[dict[str, Any]] = []

    paths.append(
        {
            "id": "baseline",
            "description": "Default stub with constraints unsatisfied where possible",
            "constraint_satisfaction": {c["id"]: False for c in constraints},
            "stub": {
                sym["name"]: default_stub_value(sym, satisfy_true=False)
                for sym in stubbable
                if sym.get("name")
            },
        }
    )

    for constraint in constraints:
        paths.append(
            {
                "id": f"{constraint['id']}_true",
                "description": f"Satisfy {constraint['expr_text']}",
                "constraint_satisfaction": {constraint["id"]: True},
                "stub": {
                    sym["name"]: default_stub_value(sym, satisfy_true=True)
                    for sym in stubbable
                    if sym.get("name")
                },
            }
        )

    return paths


def export_custom_view(cfg: dict[str, Any]) -> dict[str, Any]:
    nodes = cfg.get("nodes", [])
    edges = cfg.get("edges", [])
    return {
        "cfg_engine": cfg.get("cfg_engine", "custom"),
        "coverage_kind": cfg.get("coverage_kind", "branch"),
        "entry_node_id": cfg.get("entry_node_id"),
        "exit_node_id": cfg.get("exit_node_id"),
        "node_count": len(nodes),
        "edge_count": len(edges),
        "nodes": nodes,
        "edges": edges,
    }


def load_function_bundle_inputs(
    path: Path,
    function_name: str | None,
    *,
    function_usr: str | None,
    engine: str,
) -> tuple[dict[str, Any], dict[str, Any] | None, str | None, dict[str, Any]]:
    data = json.loads(path.read_text(encoding="utf-8"))

    if "results" in data:
        cfg, func_meta, source_file = clang_exporter.find_function_cfg(
            data,
            function_name,
            function_usr=function_usr,
        )
        if engine == "custom":
            if cfg.get("cfg_engine") != "custom" and "nodes" not in cfg:
                raise ValueError(f"{path} does not contain custom CFG for {function_name}")
        elif engine == "clang":
            if cfg.get("cfg_engine") == "custom":
                raise ValueError(f"{path} contains custom CFG, expected clang blocks")
        raw: dict[str, Any] = {
            "function": func_meta,
            "classes": _collect_from_results(data, "classes"),
            "variables": _collect_from_results(data, "variables"),
        }
        return cfg, func_meta, source_file, raw

    if engine == "clang" and "cfg" in data and data.get("schema_version") in {"1.0", "1.1"}:
        func_meta = {
            "name": data["function"]["name"],
            "usr": data["function"].get("usr"),
            "stable_id": data["function"]["stable_id"],
            "return_type": data["function"].get("signature", {}).get("return_type", ""),
            "parameters": data["function"].get("signature", {}).get("parameters", []),
            "location": data["function"].get("location"),
        }
        raw: dict[str, Any] = {
            "function": data.get("function"),
            "classes": _collect_from_results(data, "classes"),
            "variables": _collect_from_results(data, "variables"),
        }
        return data["cfg"], func_meta, data.get("source_file"), raw

    if engine == "custom" and data.get("cfg_engine") == "custom" and "nodes" in data:
        return data, None, None, {"function": None, "classes": [], "variables": []}

    if engine == "clang" and "blocks" in data:
        return data, None, None, {"function": None, "classes": [], "variables": []}

    raise ValueError(f"Unrecognized {engine} input format: {path}")


def _collect_from_results(
    data: dict[str, Any], key: str
) -> list[dict[str, Any]]:
    """Collect ``key`` (e.g. ``"classes"`` / ``"variables"``) from all
    entries inside a ``results[]`` envelope.

    Falls back to an empty list when the input does not have a ``results``
    array or when none of the entries carry the requested key.
    """
    out: list[dict[str, Any]] = []
    for entry in data.get("results", []) or []:
        items = entry.get(key)
        if isinstance(items, list):
            out.extend(items)
    return out


def _collect_from_results(
    data: dict[str, Any], key: str
) -> list[dict[str, Any]]:
    """Collect ``key`` (e.g. ``"classes"`` / ``"variables"``) from all
    entries inside a ``results[]`` envelope.

    Falls back to an empty list when the input does not have a ``results``
    array or when none of the entries carry the requested key.
    """
    out: list[dict[str, Any]] = []
    for entry in data.get("results", []) or []:
        items = entry.get(key)
        if isinstance(items, list):
            out.extend(items)
    return out


def _ensure_fields_for_class(cls: dict[str, Any]) -> dict[str, Any]:
    """Normalize a class record so it always has a ``fields`` list.
    
    The C++ CursorExtractor sometimes omits the ``fields`` key when a
    record has no user-declared fields (only compiler-generated ones). We
    still want the key present so schema consumers can rely on it.
    """
    if "fields" not in cls:
        cls = dict(cls)
        cls["fields"] = []
    return cls


def _build_classes_from_raw(
    clang_raw: dict[str, Any], custom_raw: dict[str, Any]
) -> list[dict[str, Any]]:
    """Merge class/struct/union records from the raw parse_result envelopes.

    Prefer the clang-side envelope (richer field metadata). Fields use the
    same shape defined in the ``klass`` / ``field`` schema definitions.
    """
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    for raw in (clang_raw, custom_raw):
        for cls in raw.get("classes", []) or []:
            name = cls.get("name")
            if not name or name in seen:
                continue
            seen.add(name)
            fields: list[dict[str, Any]] = []
            for f in cls.get("fields", []) or []:
                field_entry: dict[str, Any] = {
                    "name": f.get("name", ""),
                    "type": f.get("type", ""),
                }
                for k in ("type_kind", "usr", "stable_id", "access", "offset_bits"):
                    if f.get(k) is not None:
                        field_entry[k] = f[k]
                if f.get("autogen"):
                    field_entry["autogen"] = f["autogen"]
                fields.append(field_entry)
            entry: dict[str, Any] = {
                "name": name,
                "kind": cls.get("kind", "CLASS"),
                "fields": fields,
            }
            for k in ("usr", "stable_id", "location"):
                if cls.get(k) is not None:
                    entry[k] = cls[k]
            out.append(entry)
    return out


def _build_global_symbols_from_raw(
    clang_raw: dict[str, Any], custom_raw: dict[str, Any]
) -> list[dict[str, Any]]:
    """Collect file-scope variables (``storage == "global"``) as symbols.

    Variables may live either at the top level of a raw CFG envelope or inside
    a ``results[]`` array (parse_result envelopes). This helper normalises both
    cases by delegating to ``_collect_from_results`` when a ``results`` array
    is present.
    """
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    for raw in (clang_raw, custom_raw):
        vars_: list[dict[str, Any]] = []
        if "results" in raw:
            vars_ = _collect_from_results(raw, "variables")
        else:
            vars_ = raw.get("variables", []) or []
        for var in vars_:
            storage = var.get("storage", "")
            if storage != "global":
                continue
            name = var.get("name")
            if not name or name in seen:
                continue
            seen.add(name)
            entry: dict[str, Any] = {
                "name": name,
                "type": var.get("type", ""),
                "role": "global",
            }
            for k in ("type_kind", "usr", "stable_id", "effective_type",
                      "canonical_type", "autogen"):
                if var.get(k) is not None:
                    entry[k] = var[k]
            out.append(entry)
    return out


def _build_all_parameters_as_symbols_from_list(
    params: list[dict[str, Any]], with_autogen: bool
) -> list[dict[str, Any]]:
    """Add every function parameter as a symbol (role=parameter).

    The typed extractor only emits symbols for variables that appear in
    branch conditions, so reference/pointer parameters (like ``ec``) that
    never participate in a condition are missing. This helper fills the gap
    using the full parameter list from the signature / func_meta.
    """
    out: list[dict[str, Any]] = []
    seen: set[str] = set()
    for p in params:
        name = p.get("name", "")
        if not name or name in seen:
            continue
        seen.add(name)
        entry: dict[str, Any] = {
            "name": name,
            "type": p.get("type", ""),
            "type_kind": p.get("type_kind", classify_type_kind(p.get("type", ""))),
            "role": "parameter",
            "usr": p.get("usr", ""),
            "stable_id": p.get("stable_id", ""),
        }
        if p.get("usr"):
            entry["stable_id"] = p["usr"]
        if with_autogen and p.get("autogen"):
            entry["autogen"] = p["autogen"]
        elif with_autogen:
            entry["autogen"] = autogen_for_type(
                p.get("type", ""), entry["type_kind"]
            )
        out.append(entry)
    return out


def export_test_bundle(
    clang_cfg: dict[str, Any],
    custom_cfg: dict[str, Any],
    *,
    function_name: str | None = None,
    function_location: dict[str, Any] | None = None,
    source_file: str | None = None,
    func_meta: dict[str, Any] | None = None,
    clang_raw: dict[str, Any] | None = None,
    custom_raw: dict[str, Any] | None = None,
    with_autogen: bool = False,
    with_paths: bool = False,
) -> dict[str, Any]:
    typed = clang_exporter.export_cfg_testdata(
        clang_cfg,
        function_name=function_name,
        function_location=function_location,
        source_file=source_file,
        func_meta=func_meta,
        with_types=True,
    )

    signature = enrich_signature(
        typed["function"].get("signature", clang_exporter.build_signature(func_meta)),
        with_autogen=with_autogen,
    )
    symbols = [
        enrich_symbol(sym, with_autogen=with_autogen) for sym in typed.get("symbols", [])
    ]
    # Ensure every parameter is present as a symbol, even if it never appears
    # in a branch condition (reference/pointer parameters like ``ec``).
    # Use the full parameter list from the *enriched* signature (which pulls
    # from func_meta / typed function metadata) so reference parameters that
    # never participate in a condition still get a symbol entry.
    full_params = signature.get("parameters", [])
    if not full_params:
        full_params = func_meta.get("parameters", []) if func_meta else []
    param_symbols = _build_all_parameters_as_symbols_from_list(
        full_params, with_autogen
    )
    for ps in param_symbols:
        if not any(s.get("name") == ps["name"] and s.get("role") == "parameter"
                   for s in symbols):
            symbols.append(ps)
    # Collect classes + fields from the raw parse_result envelopes.
    raw_classes = _collect_from_results(clang_raw or {}, "classes")
    raw_classes = [_ensure_fields_for_class(c) for c in raw_classes]
    if clang_raw and custom_raw:
        symbols.extend(
            _build_global_symbols_from_raw(clang_raw, custom_raw)
        )
    classes = raw_classes
    if not classes:
        classes = _build_classes_from_raw(
            clang_raw or {}, custom_raw or {}
        )
    custom_view = export_custom_view(custom_cfg)
    constraints = enrich_constraints(
        typed.get("constraints", []),
        symbols=symbols,
        custom_nodes=custom_view["nodes"],
        custom_edges=custom_view["edges"],
    )

    function_obj = {
        "name": typed["function"]["name"],
        "stable_id": typed["function"]["stable_id"],
        "usr": typed["function"].get("usr"),
        "location": typed["function"].get("location"),
        "signature": signature,
    }

    out: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "function": function_obj,
        "symbols": symbols,
        "classes": classes,
        "constraints": constraints,
        "cfg_views": {
            "clang": typed["cfg"],
            "custom": custom_view,
        },
    }
    if source_file:
        out["source_file"] = source_file
    if with_paths or with_autogen:
        out["paths"] = generate_paths(constraints, symbols)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Export FunctionTestBundle JSON (schema 2.0)")
    parser.add_argument("--clang", type=Path, required=True, help="clang parse_result.json")
    parser.add_argument("--custom", type=Path, required=True, help="custom parse_result.json")
    parser.add_argument("-o", "--output", type=Path, required=True)
    parser.add_argument("-f", "--function", help="Fully-qualified function name")
    parser.add_argument("--usr", help="Clang USR to disambiguate overloads")
    parser.add_argument(
        "--autogen",
        action="store_true",
        help="Add type_kind/autogen metadata and sample paths[]",
    )
    parser.add_argument(
        "--paths",
        action="store_true",
        help="Generate paths[] stub samples (implies useful defaults even without --autogen)",
    )
    args = parser.parse_args()

    clang_cfg, func_meta, source_file, clang_raw = load_function_bundle_inputs(
        args.clang,
        args.function,
        function_usr=args.usr,
        engine="clang",
    )
    custom_cfg, custom_func, custom_source, custom_raw = load_function_bundle_inputs(
        args.custom,
        args.function,
        function_usr=args.usr,
        engine="custom",
    )

    if func_meta is None:
        func_meta = custom_func
    if source_file is None:
        source_file = custom_source
    function_location = func_meta.get("location") if func_meta else None
    function_name = func_meta.get("name") if func_meta else args.function

    exported = export_test_bundle(
        clang_cfg,
        custom_cfg,
        function_name=function_name,
        function_location=function_location,
        source_file=source_file,
        func_meta=func_meta,
        clang_raw=clang_raw,
        custom_raw=custom_raw,
        with_autogen=args.autogen,
        with_paths=args.paths or args.autogen,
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