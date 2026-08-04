#!/usr/bin/env python3
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

import export_cfg_testdata as exporter  # noqa: E402


class ExportCfgTestdataTest(unittest.TestCase):
    def setUp(self) -> None:
        self.fixture = json.loads(
            (ROOT / "fixtures" / "cfg" / "fmt_file_dup2.cfg.json").read_text(encoding="utf-8")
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
                            "location": self.fixture["function"]["location"],
                            "cfg": {
                                "function": self.fixture["function"]["name"],
                                "function_usr": self.fixture["function"]["usr"],
                                "function_stable_id": self.fixture["function"]["stable_id"],
                                "entry_block_id": self.fixture["cfg"]["entry_block_id"],
                                "exit_block_id": self.fixture["cfg"]["exit_block_id"],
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
                                    for block in self.fixture["cfg"]["blocks"]
                                ],
                            },
                        }
                    ],
                }
            ]
        }

    def test_slim_export_keeps_schema_1_0(self) -> None:
        cfg, func, _ = exporter.find_function_cfg(self.parse_like, "fmt::file::dup2")
        exported = exporter.export_cfg_testdata(cfg, function_name=func["name"], func_meta=func)
        self.assertEqual(exported["schema_version"], "1.0")
        self.assertNotIn("symbols", exported)
        stmt = exported["cfg"]["blocks"][1]["statements"][0]
        self.assertEqual(set(stmt.keys()), {"kind", "text", "stable_id", "location"})

    def test_typed_export_adds_signature_symbols_constraints(self) -> None:
        cfg, func, _ = exporter.find_function_cfg(
            self.parse_like,
            "fmt::file::dup2",
            function_usr="c:@N@fmt@N@v12@S@file@F@dup2#I#",
        )
        exported = exporter.export_cfg_testdata(
            cfg,
            function_name=func["name"],
            func_meta=func,
            with_types=True,
        )
        self.assertEqual(exported["schema_version"], "1.1")
        self.assertIn("signature", exported["function"])
        self.assertEqual(exported["function"]["signature"]["parameters"][0]["type"], "int")
        self.assertTrue(any(sym["role"] == "parameter" for sym in exported["symbols"]))
        self.assertTrue(any(c.get("expr_text") for c in exported["constraints"]))

    def test_usr_disambiguates_overloads(self) -> None:
        payload = json.loads(json.dumps(self.parse_like))
        second = json.loads(json.dumps(payload["results"][0]["functions"][0]))
        second["usr"] = "c:@N@fmt@N@v12@S@file@F@dup2#I#&$@N@std@S@error_code#"
        payload["results"][0]["functions"].append(second)
        _, func, _ = exporter.find_function_cfg(
            payload,
            "fmt::file::dup2",
            function_usr="c:@N@fmt@N@v12@S@file@F@dup2#I#&$@N@std@S@error_code#",
        )
        self.assertIn("error_code", func["usr"])


if __name__ == "__main__":
    unittest.main()