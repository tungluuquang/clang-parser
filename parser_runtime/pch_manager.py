import hashlib
import json
import logging
import os
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Optional

from .warm_cold import WarmColdManager

logger = logging.getLogger("parser_runtime.pch")

VENDOR_HEADER_NAME = "vendor_pch.h"
VENDOR_PCH_NAME = "vendor.pch"
VENDOR_META_NAME = "vendor.pch.meta"

SYSTEM_INCLUDES = [
    "cstddef",
    "cstdint",
    "cstring",
    "memory",
    "string",
    "vector",
    "map",
    "set",
    "unordered_map",
    "algorithm",
    "functional",
    "iostream",
    "sstream",
    "optional",
    "variant",
]


@dataclass
class PchInfo:
    header_path: Path
    pch_path: Path
    meta_path: Path
    pch_hash: str
    built_at: str
    include_count: int
    compile_flags: list[str]


def _utc_now() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def _file_hash(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()[:16]


def _collect_project_headers(project_path: Path, limit: int = 32) -> list[str]:
    if project_path.is_file():
        project_dir = project_path.parent
    else:
        project_dir = project_path

    headers: list[str] = []
    for name in ("include", "inc", "src", "public", "headers"):
        candidate = project_dir / name
        if candidate.is_dir():
            for path in sorted(candidate.rglob("*.h"))[:limit]:
                headers.append(path.name)
            for path in sorted(candidate.rglob("*.hpp"))[:limit]:
                headers.append(path.name)

    count = 0
    for path in sorted(project_dir.rglob("*")):
        if count >= limit:
            break
        if not path.is_file() or path.suffix not in {".h", ".hpp"}:
            continue
        if "build" in path.parts or ".git" in path.parts:
            continue
        headers.append(path.name)
        count += 1

    unique: list[str] = []
    seen: set[str] = set()
    for header in headers:
        if header in seen:
            continue
        seen.add(header)
        unique.append(header)
    return unique[:limit]


def _extract_common_flags(compile_db: Optional[Path]) -> list[str]:
    if not compile_db or not compile_db.is_file():
        return ["-std=c++17"]

    with open(compile_db, encoding="utf-8") as f:
        entries = json.load(f)

    defines: set[str] = set()
    includes: set[str] = set()
    standards: set[str] = set()

    for entry in entries[:64]:
        command = entry.get("command") or entry.get("arguments") or []
        if isinstance(command, str):
            import shlex

            tokens = shlex.split(command)
        else:
            tokens = list(command)

        skip_next = False
        for token in tokens:
            if skip_next:
                skip_next = False
                continue
            if token in {"-c", "-o"}:
                skip_next = True
                continue
            if token.startswith("-D"):
                defines.add(token)
            elif token.startswith("-I"):
                includes.add(token)
            elif token.startswith("-std="):
                standards.add(token)

    flags = sorted(standards) or ["-std=c++17"]
    flags.extend(sorted(defines)[:16])
    flags.extend(sorted(includes)[:16])
    return flags


def _write_vendor_header(project_path: Path, header_path: Path) -> int:
    project_headers = _collect_project_headers(project_path)
    lines = [
        "// Auto-generated vendor PCH header (Phase 3)",
        "#pragma once",
        "",
    ]
    for include in SYSTEM_INCLUDES:
        lines.append(f"#include <{include}>")
    lines.append("")
    for header in project_headers:
        lines.append(f'#include "{header}"')

    header_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return len(SYSTEM_INCLUDES) + len(project_headers)


class PchManager:
    def __init__(
        self,
        pch_dir: Path,
        clang_binary: Path,
        parser_version: str,
        resource_dir: Optional[Path] = None,
        environment_id: Optional[str] = None,
    ):
        self.pch_dir = pch_dir
        self.clang_binary = clang_binary
        self.parser_version = parser_version
        self.resource_dir = resource_dir
        self.environment_id = environment_id
        self.pch_dir.mkdir(parents=True, exist_ok=True)

    @property
    def header_path(self) -> Path:
        return self.pch_dir / VENDOR_HEADER_NAME

    @property
    def pch_path(self) -> Path:
        return self.pch_dir / VENDOR_PCH_NAME

    @property
    def meta_path(self) -> Path:
        return self.pch_dir / VENDOR_META_NAME

    def _read_meta(self) -> Optional[dict[str, Any]]:
        if not self.meta_path.is_file():
            return None
        with open(self.meta_path, encoding="utf-8") as f:
            return json.load(f)

    def _write_meta(self, meta: dict[str, Any]) -> None:
        with open(self.meta_path, "w", encoding="utf-8") as f:
            json.dump(meta, f, indent=2)

    def is_valid(self, compile_db: Optional[Path]) -> bool:
        meta = self._read_meta()
        if not meta or not self.pch_path.is_file():
            return False
        if meta.get("parser_version") != self.parser_version:
            return False
        if self.environment_id and meta.get("environment_id") != self.environment_id:
            return False
        if compile_db:
            db_mtime = int(compile_db.stat().st_mtime)
            if meta.get("compile_db_mtime") != db_mtime:
                return False
        return meta.get("pch_hash") == _file_hash(self.pch_path)

    def ensure_pch(self, project_path: Path, compile_db: Optional[Path]) -> Optional[PchInfo]:
        if self.is_valid(compile_db):
            meta = self._read_meta()
            assert meta is not None
            logger.info("PCH cache hit path=%s", self.pch_path)
            return PchInfo(
                header_path=self.header_path,
                pch_path=self.pch_path,
                meta_path=self.meta_path,
                pch_hash=meta["pch_hash"],
                built_at=meta.get("built_at", _utc_now()),
                include_count=meta.get("include_count", 0),
                compile_flags=meta.get("compile_flags", []),
            )

        include_count = _write_vendor_header(project_path, self.header_path)
        compile_flags = _extract_common_flags(compile_db)
        project_dir = project_path.parent if project_path.is_file() else project_path
        include_dirs = {str(project_dir.resolve())}
        include_dirs.update(flag[2:] for flag in compile_flags if flag.startswith("-I"))

        cmd = [
            str(self.clang_binary),
            "-x",
            "c++-header",
            str(self.header_path),
            "-o",
            str(self.pch_path),
            *compile_flags,
        ]
        for include_dir in include_dirs:
            cmd.append(f"-I{include_dir}")
        if self.resource_dir and self.resource_dir.is_dir():
            cmd.extend(["-resource-dir", str(self.resource_dir)])

        env = os.environ.copy()
        env["LD_LIBRARY_PATH"] = env.get("LD_LIBRARY_PATH", "/app/libs")

        self.pch_dir.mkdir(parents=True, exist_ok=True)
        logger.info("Building vendor PCH for project=%s", project_path)
        result = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
            timeout=int(os.environ.get("PCH_BUILD_TIMEOUT_SEC", "600")),
        )
        if result.returncode != 0:
            logger.warning("PCH build failed: %s", result.stderr.strip())
            return None

        pch_hash = _file_hash(self.pch_path)
        built_at = _utc_now()
        meta = {
            "pch_hash": pch_hash,
            "built_at": built_at,
            "parser_version": self.parser_version,
            "environment_id": self.environment_id,
            "include_count": include_count,
            "compile_flags": compile_flags,
            "compile_db_mtime": int(compile_db.stat().st_mtime) if compile_db else None,
            "compile_db_path": str(compile_db) if compile_db else None,
        }
        self._write_meta(meta)

        return PchInfo(
            header_path=self.header_path,
            pch_path=self.pch_path,
            meta_path=self.meta_path,
            pch_hash=pch_hash,
            built_at=built_at,
            include_count=include_count,
            compile_flags=compile_flags,
        )

    @classmethod
    def from_env(cls, pch_dir: Path, parser_version: str, environment_id: Optional[str] = None) -> "PchManager":
        clang = Path(os.environ.get("CLANG_BINARY", "/usr/bin/clang++-18"))
        if not clang.is_file():
            clang = Path(os.environ.get("CLANG_BINARY", "clang++"))
        resource_dir = Path(os.environ.get("CLANG_RESOURCE_DIR", "/app/clang-resource"))
        return cls(pch_dir=pch_dir, clang_binary=clang, parser_version=parser_version, resource_dir=resource_dir, environment_id=environment_id)


def ensure_project_pch(
    project_path: Path,
    pch_dir: Path,
    parser_version: str,
    environment_id: Optional[str] = None,
) -> Optional[PchInfo]:
    compile_db = WarmColdManager.find_compile_db(
        project_path if project_path.is_dir() else project_path.parent
    )
    manager = PchManager.from_env(pch_dir, parser_version, environment_id)
    return manager.ensure_pch(project_path, compile_db)