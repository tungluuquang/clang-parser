import json
import os
import subprocess
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Optional

from .art_storage import ArtStorage
from .config import RuntimeConfig
from .pch_manager import PchInfo, ensure_project_pch
from .warm_cold import WarmColdManager


@dataclass
class ParseJobResult:
    job_id: str
    exit_code: int
    envelope: dict[str, Any]
    parse_result_path: Path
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
            )
            if pch_info:
                self.warm_cold.mark_pch_ready(
                    str(pch_info.pch_path),
                    pch_info.pch_hash,
                    pch_info.built_at,
                )

        parse_result_path = self.config.results_dir / f"parse_result_{job_id}.json"
        cmd = [
            str(self.config.parser_binary),
            f"-cache-dir={self.config.ast_dir}",
            f"-cfg-out={self.config.cfg_dir}",
            f"-index-out={self.config.results_dir}",
            f"-project-id={self.config.project_id}",
        ]

        if func:
            cmd.append(f"-func={func}")
        if cfg_all is False:
            cmd.append("-cfg-all=0")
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

        result = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
            timeout=int(os.environ.get("PARSER_TIMEOUT_SEC", "3600")),
        )

        if result.returncode != 0 and not result.stdout.strip():
            self.warm_cold.mark_parse_failed(result.stderr)
            raise RuntimeError(f"clang_parser failed: {result.stderr}")

        envelope = json.loads(result.stdout)
        envelope["job_id"] = job_id

        metadata = envelope.setdefault("metadata", {})
        metadata["schema_version"] = self.config.schema_version
        metadata["project_id"] = self.config.project_id
        metadata["warm_cold_state"] = self.warm_cold.state.value
        metadata["cache_root"] = str(self.config.cache_root)
        if pch_info:
            metadata["pch_hash"] = pch_info.pch_hash
            metadata["pch_path"] = str(pch_info.pch_path)

        with open(parse_result_path, "w", encoding="utf-8") as f:
            json.dump(envelope, f, indent=2)

        size_bytes = parse_result_path.stat().st_size
        delivery_mode = "inline" if size_bytes <= self.config.inline_threshold_bytes else "s3_uri"
        envelope["delivery"] = {
            "mode": delivery_mode,
            "size_bytes": size_bytes,
            "inline_threshold_bytes": self.config.inline_threshold_bytes,
            "parse_result_path": str(parse_result_path),
            "backend": self.art.backend,
        }
        if delivery_mode == "s3_uri":
            index_path = self.config.results_dir / "index.json"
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
            parse_result_path=parse_result_path,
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


def _safe_stem(source_path: str) -> str:
    return Path(source_path).stem