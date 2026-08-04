import json
import os
import re
import subprocess
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Optional

from .art_storage import ArtStorage
from .config import RuntimeConfig
from .pch_manager import PchInfo, ensure_project_pch
from .warm_cold import WarmColdManager, WarmColdState


import logging
import resource

logger = logging.getLogger("parser_runtime.runner")

class CacheMissError(Exception):
    """Raised when CFG is requested before AST cache is warmed."""


@dataclass
class ParseJobResult:
    job_id: str
    exit_code: int
    envelope: dict[str, Any]   # assembled from separated artifact files
    parse_result_path: Path    # base output directory for this job
    stderr: str
    delivery_mode: str
    size_bytes: int


def _collect_source_files(project_path: Path, files: Optional[list[str]]) -> list[str]:
    if files:
        return [str(Path(f).resolve()) for f in files]

    if project_path.is_file():
        return [str(project_path.resolve())]

    extensions = {".cpp", ".cc", ".cxx", ".c", ".h", ".hpp"}
    skip_names = {"CMakeCCompilerId.c", "CMakeCXXCompilerId.cpp"}
    collected: list[str] = []
    for path in sorted(project_path.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix not in extensions:
            continue
        if path.name in skip_names:
            continue
        if "build" in path.parts or ".git" in path.parts:
            continue
        collected.append(str(path.resolve()))
    return collected


def _smart_include_dirs(project_dir: Path) -> list[str]:
    dirs: set[str] = set()
    for name in ("include", "inc", "src", "public", "headers"):
        candidate = project_dir / name
        if candidate.is_dir():
            dirs.add(str(candidate.resolve()))

    count = 0
    for path in project_dir.rglob("*"):
        if count >= 64:
            break
        if not path.is_file() or path.suffix not in {".h", ".hpp"}:
            continue
        if "build" in path.parts or ".git" in path.parts:
            continue
        dirs.add(str(path.parent.resolve()))
        count += 1

    if not dirs:
        dirs.add(str(project_dir.resolve()))
    return sorted(dirs)


class ParserRunner:
    def __init__(self, config: RuntimeConfig, warm_cold: WarmColdManager):
        self.config = config
        self.warm_cold = warm_cold
        self.art = ArtStorage.from_env(config.project_id, config.cache_root)
        self.warm_cold.mark_art_backend(self.art.backend)

    def run_parse(
        self,
        project_path: Path,
        files: Optional[list[str]] = None,
        func: Optional[str] = None,
        cfg_all: Optional[bool] = None,
        force_cold: bool = False,
        include_anonymous: bool = False,
        compiler_flags: Optional[list[str]] = None,
        cfg_engine: Optional[str] = None,
        cfg_coverage: Optional[str] = None,
    ) -> ParseJobResult:
        job_id = str(uuid.uuid4())
        self.config.ensure_dirs()

        project_path = project_path.resolve()
        if not project_path.exists():
            raise FileNotFoundError(f"Project path not found: {project_path}")

        source_files = _collect_source_files(project_path, files)
        if not source_files:
            raise ValueError(f"No C/C++ source files found under {project_path}")

        self.warm_cold.initialize(project_path, self.config.ast_dir, force_cold=force_cold)
        self.warm_cold.mark_parse_started(force_cold=force_cold)

        pch_info: Optional[PchInfo] = None
        if self.config.enable_pch:
            pch_info = ensure_project_pch(
                project_path,
                self.config.pch_dir,
                self.config.parser_version,
                self.config.environment_id,
            )
            if pch_info:
                self.warm_cold.mark_pch_ready(
                    str(pch_info.pch_path),
                    pch_info.pch_hash,
                    pch_info.built_at,
                )

        parse_output_dir = self.config.results_dir / job_id
        parse_output_dir.mkdir(parents=True, exist_ok=True)
        cmd = [
            str(self.config.parser_binary),
            f"-cache-dir={self.config.ast_dir}",
            f"-cfg-out={self.config.cfg_dir}",
            f"-index-out={self.config.results_dir}",
            f"-output-dir={parse_output_dir}",   # separated output artifacts
            f"-project-id={self.config.project_id}",
        ]
        if self.config.environment_id:
            cmd.append(f"-env-id={self.config.environment_id}")

        if func:
            cmd.append(f"-func={func}")
        if cfg_all is False:
            cmd.append("-cfg-all=0")
        if cfg_engine:
            cmd.append(f"-cfg-engine={cfg_engine}")
        if cfg_coverage:
            cmd.append(f"-cfg-coverage={cfg_coverage}")
        if include_anonymous:
            cmd.append("-include-anonymous")
        if pch_info and pch_info.pch_path.is_file():
            cmd.append(f"-pch-file={pch_info.pch_path}")

        compile_db = WarmColdManager.find_compile_db(
            project_path if project_path.is_dir() else project_path.parent
        )
        if compile_db:
            cmd.extend(["-p", str(compile_db.parent)])

        cmd.extend(source_files)

        if compile_db is None:
            project_dir = project_path if project_path.is_dir() else project_path.parent
            cmd.append("--")
            cmd.extend(["-std=c++17"])
            for inc in _smart_include_dirs(project_dir):
                cmd.append(f"-I{inc}")
            if compiler_flags:
                cmd.extend(compiler_flags)

        env = os.environ.copy()
        env["LD_LIBRARY_PATH"] = env.get("LD_LIBRARY_PATH", "/app/libs")

        def set_limits():
            max_memory = int(os.environ.get("PARSER_MAX_MEMORY_BYTES", "2147483648")) # 2GB
            max_cpu = int(os.environ.get("PARSER_MAX_CPU_SEC", "300")) # 300s
            try:
                resource.setrlimit(resource.RLIMIT_AS, (max_memory, max_memory))
                resource.setrlimit(resource.RLIMIT_CPU, (max_cpu, max_cpu))
            except Exception:
                pass

        result = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
            timeout=int(os.environ.get("PARSER_TIMEOUT_SEC", "3600")),
            preexec_fn=set_limits,
        )

        is_limit_exceeded = (
            result.returncode in (-9, -24, -getattr(resource, "SIGXCPU", 24))
            or (result.returncode != 0 and not result.stderr.strip())
        )
        if is_limit_exceeded:
            err_msg = "resource_limit_exceeded: Process terminated due to resource limit (CPU or Memory) exhaustion"
            self.warm_cold.mark_parse_failed(err_msg)
            raise RuntimeError(err_msg)

        if result.returncode != 0 and not result.stdout.strip():
            self.warm_cold.mark_parse_failed(result.stderr)
            raise RuntimeError(f"clang_parser failed: {result.stderr}")

        # ── Assemble envelope from separated artifact files ────────────────
        def _load(name: str) -> Any:
            p = parse_output_dir / name
            if p.exists():
                with open(p, encoding="utf-8") as fh:
                    return json.load(fh)
            return None

        metadata_data = _load("metadata.json") or {}
        metadata_data["schema_version"] = self.config.schema_version
        metadata_data["project_id"] = self.config.project_id
        metadata_data["warm_cold_state"] = self.warm_cold.state.value
        metadata_data["cache_root"] = str(self.config.cache_root)
        if pch_info:
            metadata_data["pch_hash"] = pch_info.pch_hash
            metadata_data["pch_path"] = str(pch_info.pch_path)

        envelope = {
            "job_id": job_id,
            "metadata": metadata_data,
            "index": _load("index.json"),
            "symbols": _load("symbols.json"),
            "cfg": _load("cfg.json"),
            "diagnostics": _load("diagnostics.json"),
            "includes": _load("includes.json"),
            "macros": _load("macros.json"),
            "output_dir": str(parse_output_dir),
        }

        # Write a combined manifest for storage/delivery tracking
        parse_result_path = parse_output_dir / "manifest.json"
        with open(parse_result_path, "w", encoding="utf-8") as f:
            json.dump({"job_id": job_id, "output_dir": str(parse_output_dir),
                       "files_parsed": metadata_data.get("files_parsed", 0)}, f, indent=2)

        # Delivery decision is based on total output dir size
        size_bytes = sum(
            (parse_output_dir / name).stat().st_size
            for name in ["symbols.json", "cfg.json", "diagnostics.json",
                         "includes.json", "macros.json"]
            if (parse_output_dir / name).exists()
        )
        delivery_mode = "inline" if size_bytes <= self.config.inline_threshold_bytes else "s3_uri"
        envelope["delivery"] = {
            "mode": delivery_mode,
            "size_bytes": size_bytes,
            "inline_threshold_bytes": self.config.inline_threshold_bytes,
            "output_dir": str(parse_output_dir),
            "backend": self.art.backend,
        }
        if delivery_mode == "s3_uri":
            index_path = parse_output_dir / "index.json"
            art_delivery = self.art.upload_parse_result(job_id, parse_result_path, index_path)
            envelope["delivery"].update(art_delivery)
            envelope["delivery"]["mode"] = "s3_uri"

        if result.returncode == 0:
            self._schedule_ast_uploads(source_files)

        if result.returncode == 0:
            self.warm_cold.mark_parse_completed(self.config.ast_dir)
        else:
            self.warm_cold.mark_parse_failed(result.stderr)

        return ParseJobResult(
            job_id=job_id,
            exit_code=result.returncode,
            envelope=envelope,
            parse_result_path=parse_output_dir,
            stderr=result.stderr,
            delivery_mode=delivery_mode,
            size_bytes=size_bytes,
        )

    def _schedule_ast_uploads(self, source_files: list[str]) -> None:
        for source in source_files:
            ast_candidates = list(self.config.ast_dir.glob(f"*{_safe_stem(source)}*.ast"))
            if not ast_candidates:
                continue
            ast_path = max(ast_candidates, key=lambda path: path.stat().st_mtime)
            meta_path = Path(str(ast_path) + ".meta")
            cache_key = ast_path.stem

            def _upload(ast_file: Path = ast_path, meta_file: Path = meta_path, key: str = cache_key) -> None:
                try:
                    self.art.upload_ast_snapshot(key, ast_file, meta_file if meta_file.is_file() else None)
                except Exception:
                    pass

            self.art.upload_async(_upload)

    def run_warm_cache(
        self,
        project_path: Path,
        files: Optional[list[str]] = None,
        force_cold: bool = False,
        compiler_flags: Optional[list[str]] = None,
    ) -> tuple[ParseJobResult, list[dict[str, Any]]]:
        job = self.run_parse(
            project_path=project_path,
            files=files,
            cfg_all=False,
            force_cold=force_cold,
            compiler_flags=compiler_flags,
        )
        source_files = _collect_source_files(project_path.resolve(), files)
        return job, self._list_ast_files(source_files)

    def run_cfg_extract(
        self,
        project_path: Path,
        func: str,
        files: Optional[list[str]] = None,
        cfg_engine: str = "custom",
        cfg_coverage: str = "branch",
        compiler_flags: Optional[list[str]] = None,
    ) -> tuple[ParseJobResult, dict[str, Any], Optional[str]]:
        project_path = project_path.resolve()
        if not project_path.exists():
            raise FileNotFoundError(f"Project path not found: {project_path}")

        source_files = _collect_source_files(project_path, files)
        self._ensure_ast_cache(source_files)

        job = self.run_parse(
            project_path=project_path,
            files=files,
            func=func,
            cfg_all=False,
            cfg_engine=cfg_engine,
            cfg_coverage=cfg_coverage,
            compiler_flags=compiler_flags,
        )

        for item in job.envelope.get("symbols", []) or []:
            for function in item.get("functions", []):
                if function.get("name") == func:
                    stable_id = function.get("stable_id")
                    # Look up CFG from dedicated cfg.json (keyed by stable_id)
                    cfg_data = (job.envelope.get("cfg") or {}).get(stable_id or "", None)
                    if cfg_data:
                        return job, cfg_data, stable_id

        cfg_path = self.config.cfg_dir / f"{_sanitize_filename(func)}.json"
        if cfg_path.exists():
            with open(cfg_path, encoding="utf-8") as f:
                return job, json.load(f), None

        raise ValueError(f"CFG not found for function: {func}")

    def _list_ast_files(self, source_files: list[str]) -> list[dict[str, Any]]:
        ast_files: list[dict[str, Any]] = []
        for source in source_files:
            ast_path = self._find_ast_for_source(source)
            if ast_path is None:
                continue
            ast_files.append(
                {
                    "source": source,
                    "ast_path": str(ast_path),
                    "cache_valid": ast_path.is_file(),
                }
            )
        return ast_files

    def _ensure_ast_cache(self, source_files: list[str]) -> None:
        missing = [source for source in source_files if self._find_ast_for_source(source) is None]
        if missing:
            raise CacheMissError(
                "AST cache miss — call POST /cache/warm first. Missing: "
                + ", ".join(missing)
            )

    def _restore_from_s3_if_any(self, source: str) -> Optional[Path]:
        client = self.art._get_client()
        if client is None:
            local_ast_dir = self.art.local_root / self.art.ast_bucket
            if local_ast_dir.is_dir():
                stem = _safe_stem(source)
                candidates = list(local_ast_dir.glob(f"{self.art.project_id}/{stem}_*.ast"))
                if candidates:
                    target_ast = max(candidates, key=lambda p: p.stat().st_mtime)
                    cache_key = target_ast.stem
                    ast_path = self.config.ast_dir / f"{cache_key}.ast"
                    meta_path = Path(str(ast_path) + ".meta")
                    if self.art.restore_ast_snapshot(cache_key, ast_path, meta_path):
                        return ast_path
            return None
        try:
            stem = _safe_stem(source)
            prefix = f"{self.art.project_id}/{stem}_"
            resp = client.list_objects_v2(Bucket=self.art.ast_bucket, Prefix=prefix)
            contents = resp.get("Contents", [])
            if not contents:
                return None
            contents.sort(key=lambda x: x["LastModified"], reverse=True)
            best_key = contents[0]["Key"]
            if best_key.endswith(".ast"):
                cache_key = Path(best_key).stem
                ast_path = self.config.ast_dir / f"{cache_key}.ast"
                meta_path = Path(str(ast_path) + ".meta")
                if self.art.restore_ast_snapshot(cache_key, ast_path, meta_path):
                    return ast_path
        except Exception as exc:
            logger.warning("Failed to check/restore AST cache from S3: %s", exc)
        return None

    def _find_ast_for_source(self, source: str) -> Optional[Path]:
        ast_candidates = list(self.config.ast_dir.glob(f"*{_safe_stem(source)}*.ast"))
        if not ast_candidates:
            restored = self._restore_from_s3_if_any(source)
            if restored:
                return restored
            return None
        return max(ast_candidates, key=lambda path: path.stat().st_mtime)


def _safe_stem(source_path: str) -> str:
    return Path(source_path).stem


def _sanitize_filename(name: str) -> str:
    return re.sub(r"[^a-zA-Z0-9_.-]", "_", name)