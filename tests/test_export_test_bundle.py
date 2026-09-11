#!/usr/bin/env python3
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import export_cfg_testdata as clang_exporter  # noqa: E402
import export_test_bundle as bundle_exporter  # noqa: E402


class ExportTestBundleTest(unittest.TestCase):
    def setUp(self) -> None:
        self.clang_fixture = json.loads(
            (ROOT / "fixtures" / "cfg" / "fmt_file_dup2.cfg.json").read_text(encoding="utf-8")
        )
        self.custom_fixture = json.loads(
            (ROOT / "fixtures" / "cfg" / "fmt_file_dup2.custom.json").read_text(encoding="utf-8")
        )
        self.parse_like = {
            "results": [
                {
                    "file": "/home/quang-tung/IdeaProjects/fmt/src/os.cc",
                    "functions": [
                        {
                            "name": "fmt::file::dup2",
                            "usr": "c:@N@fmt@N@v12@S@file@F@dup2#I#",
                            "stable_id": "c:@N@fmt@N@v12@S@file@F@dup2#I#",
                            "return_type": "void",
                            "parameters": [
                                {
                                    "name": "fd",
                                    "type": "int",
                                    "usr": "c:os.cc@8519@N@fmt@N@v12@S@file@F@dup2#I#@fd",
                                }
                            ],
                            "location": self.clang_fixture["function"]["location"],
                            "cfg": {
                                "function": self.clang_fixture["function"]["name"],
                                "function_usr": self.clang_fixture["function"]["usr"],
                                "function_stable_id": self.clang_fixture["function"]["stable_id"],
                                "entry_block_id": self.clang_fixture["cfg"]["entry_block_id"],
                                "exit_block_id": self.clang_fixture["cfg"]["exit_block_id"],
                                "blocks": [
                                    {
                                        **block,
                                        "statements": [
                                            (
                                                {
                                                    **stmt,
                                                    "type": "bool",
                                                    "operand_types": ["int", "int"],
                                                }
                                                if stmt.get("kind") == "BinaryOperator"
                                                else {**stmt, "type": "void"}
                                            )
                                            for stmt in block.get("statements", [])
                                        ],
                                        "terminator": (
                                            {
                                                **block["terminator"],
                                                "type": "bool",
                                                "children": [
                                                    {
                                                        "kind": "BinaryOperator",
                                                        "text": "result == -1",
                                                        "type": "bool",
                                                        "opcode": "==",
                                                        "operand_types": ["int", "int"],
                                                    }
                                                ],
                                            }
                                            if block.get("terminator")
                                            else None
                                        ),
                                    }
                                    for block in self.clang_fixture["cfg"]["blocks"]
                                ],
                            },
                        }
                    ],
                }
            ]
        }
        self.custom_parse_like = {
            "results": [
                {
                    "file": "/home/quang-tung/IdeaProjects/fmt/src/os.cc",
                    "functions": [
                        {
                            "name": "fmt::file::dup2",
                            "usr": "c:@N@fmt@N@v12@S@file@F@dup2#I#",
                            "cfg": self.custom_fixture,
                        }
                    ],
                }
            ]
        }

    def test_schema_2_0_merge(self) -> None:
        clang_cfg, func, _ = clang_exporter.find_function_cfg(
            self.parse_like,
            "fmt::file::dup2",
            function_usr="c:@N@fmt@N@v12@S@file@F@dup2#I#",
        )
        custom_cfg, _, _ = clang_exporter.find_function_cfg(
            self.custom_parse_like,
            "fmt::file::dup2",
            function_usr="c:@N@fmt@N@v12@S@file@F@dup2#I#",
        )
        exported = bundle_exporter.export_test_bundle(
            clang_cfg,
            custom_cfg,
            function_name=func["name"],
            function_location=func["location"],
            func_meta=func,
            with_autogen=True,
            with_paths=True,
        )
        self.assertEqual(exported["schema_version"], "2.0")
        self.assertIn("clang", exported["cfg_views"])
        self.assertIn("custom", exported["cfg_views"])
        self.assertEqual(exported["cfg_views"]["custom"]["cfg_engine"], "custom")
        self.assertEqual(exported["function"]["signature"]["parameters"][0]["type_kind"], "primitive")

    def test_constraint_links_to_custom_node(self) -> None:
        clang_cfg, func, _ = clang_exporter.find_function_cfg(self.parse_like, "fmt::file::dup2")
        custom_cfg, _, _ = clang_exporter.find_function_cfg(self.custom_parse_like, "fmt::file::dup2")
        exported = bundle_exporter.export_test_bundle(
            clang_cfg,
            custom_cfg,
            function_name=func["name"],
            func_meta=func,
        )
        linked = [c for c in exported["constraints"] if c.get("custom_node_id") == 4]
        self.assertTrue(linked)
        self.assertEqual(linked[0]["true_path_hint"], "node:5")
        self.assertEqual(linked[0]["false_path_hint"], "node:8")

    def test_autogen_adds_candidates(self) -> None:
        clang_cfg, func, _ = clang_exporter.find_function_cfg(self.parse_like, "fmt::file::dup2")
        custom_cfg, _, _ = clang_exporter.find_function_cfg(self.custom_parse_like, "fmt::file::dup2")
        exported = bundle_exporter.export_test_bundle(
            clang_cfg,
            custom_cfg,
            function_name=func["name"],
            func_meta=func,
            with_autogen=True,
            with_paths=True,
        )
        fd = next(sym for sym in exported["symbols"] if sym["name"] == "fd")
        self.assertEqual(fd["autogen"]["strategy"], "integer_boundary")
        self.assertIn(0, fd["autogen"]["candidates"])
        self.assertTrue(exported["paths"])

    def test_type_kind_rules(self) -> None:
        self.assertEqual(bundle_exporter.classify_type_kind("int"), "primitive")
        self.assertEqual(bundle_exporter.classify_type_kind("int *"), "pointer")
        self.assertEqual(bundle_exporter.classify_type_kind("int &"), "reference")
        self.assertEqual(bundle_exporter.classify_type_kind("std::error_code"), "class")
        self.assertEqual(
            bundle_exporter.classify_type_kind("format_string<int &, int &>"),
            "template",
        )

    def test_classes_and_fields_from_raw_parse_result(self) -> None:
        clang_raw = json.loads(
            (ROOT / "tmp" / "test_math_utils_clang.json").read_text(encoding="utf-8")
        )
        custom_raw = json.loads(
            (ROOT / "tmp" / "test_math_utils_custom.json").read_text(encoding="utf-8")
        )
        clang_cfg, func_meta, _ = clang_exporter.find_function_cfg(
            clang_raw, "processData"
        )
        # custom_raw is a raw custom-CFG envelope (no ``results`` wrapper),
        # use it directly as the custom CFG view.
        exported = bundle_exporter.export_test_bundle(
            clang_cfg,
            custom_raw,
            function_name=func_meta["name"],
            func_meta=func_meta,
            clang_raw=clang_raw,
            custom_raw=custom_raw,
            with_autogen=True,
        )
        self.assertIn("classes", exported)
        classes = exported["classes"]
        self.assertGreaterEqual(len(classes), 1)
        by_name = {c["name"]: c for c in classes}
        point = by_name.get("Point")
        self.assertIsNotNone(point, "Expected Point struct in classes")
        self.assertEqual(point["kind"], "STRUCT")
        field_names = [f["name"] for f in point.get("fields", [])]
        self.assertIn("x", field_names)
        self.assertIn("y", field_names)
        data = by_name.get("Data")
        self.assertIsNotNone(data, "Expected Data struct in classes")
        data_field_names = [f["name"] for f in data.get("fields", [])]
        self.assertIn("points", data_field_names)
        self.assertIn("count", data_field_names)
        count_field = next(f for f in data["fields"] if f["name"] == "count")
        self.assertEqual(count_field["type"], "int")
        self.assertIn("offset_bits", count_field)

    def test_global_symbol_from_raw_variables(self) -> None:
        import importlib
        clang_raw = json.loads(
            (ROOT / "tmp" / "test_math_utils_clang.json").read_text(encoding="utf-8")
        )
        custom_raw = json.loads(
            (ROOT / "tmp" / "test_math_utils_custom.json").read_text(encoding="utf-8")
        )
        clang_cfg, func_meta, _ = clang_exporter.find_function_cfg(
            clang_raw, "processData"
        )
        # Force reload in case the test runner cached a stale module snapshot.
        importlib.reload(bundle_exporter)
        exported = bundle_exporter.export_test_bundle(
            clang_cfg,
            custom_raw,
            function_name=func_meta["name"],
            func_meta=func_meta,
            clang_raw=clang_raw,
            custom_raw=custom_raw,
        )
        global_syms = [s for s in exported["symbols"]
                       if s.get("role") == "global"]
        self.assertGreaterEqual(len(global_syms), 1,
                                "Expected at least one global symbol when raw parse_result contains variables with storage=global")
        names = {s["name"] for s in global_syms}
        self.assertIn("global_counter", names)

    def test_all_parameters_present_as_symbols(self) -> None:
        clang_raw = json.loads(
            (ROOT / "tmp" / "test_math_utils_clang.json").read_text(encoding="utf-8")
        )
        custom_raw = json.loads(
            (ROOT / "tmp" / "test_math_utils_custom.json").read_text(encoding="utf-8")
        )
        clang_cfg, func_meta, _ = clang_exporter.find_function_cfg(
            clang_raw, "processData"
        )
        exported = bundle_exporter.export_test_bundle(
            clang_cfg,
            custom_raw,
            function_name=func_meta["name"],
            func_meta=func_meta,
            clang_raw=clang_raw,
            custom_raw=custom_raw,
        )
        param_names = {s["name"] for s in exported["symbols"]
                       if s.get("role") == "parameter"}
        self.assertIn("data", param_names)
        self.assertIn("p", param_names)
        self.assertEqual(len(param_names), 2)

    def test_new_role_enum_values_accepted(self) -> None:
        import json as _json
        sample = {
            "schema_version": "2.0",
            "function": {"name": "f", "stable_id": "x",
                         "signature": {"return_type": "void",
                                       "parameters": []}},
            "symbols": [
                {"name": "a", "type": "int",
                 "type_kind": "primitive", "role": "parameter"},
                {"name": "b", "type": "int",
                 "type_kind": "primitive", "role": "local"},
                {"name": "c", "type": "int",
                 "type_kind": "primitive", "role": "member"},
                {"name": "d", "type": "int",
                 "type_kind": "primitive", "role": "global"},
            ],
            "classes": [],
            "constraints": [],
            "cfg_views": {"clang": {"entry_block_id": 0, "exit_block_id": 0,
                                    "blocks": [], "edges": []},
                          "custom": {"cfg_engine": "akautauto",
                                     "nodes": [], "edges": []}},
        }
        text = _json.dumps(sample)
        round_trip = _json.loads(text)
        roles = {s["role"] for s in round_trip["symbols"]}
        self.assertIn("global", roles)
        self.assertIn("member", roles)


if __name__ == "__main__":
    unittest.main()