import logging
import os
import time
import urllib.error
import urllib.request
from contextlib import asynccontextmanager
from pathlib import Path
from typing import Any

from fastapi import FastAPI, HTTPException

from .config import RuntimeConfig
from .models import (
    CfgByIdResponse,
    CfgRequest,
    CfgResponse,
    LegacyCfgRequest,
    ParseRequest,
    ParseResponse,
    RuntimeStatus,
    SymbolResponse,
    WarmRequest,
    WarmResponse,
)
from .parser_runner import CacheMissError, ParserRunner
from .warm_cold import WarmColdManager

logger = logging.getLogger("parser_runtime")

config = RuntimeConfig.from_env()
warm_cold = WarmColdManager(
    state_file=config.state_file,
    project_id=config.project_id,
    cache_root=config.cache_root,
    vol_root=config.vol_root,
)
runner = ParserRunner(config, warm_cold)


class SymbolIndex:
    """In-memory lookup table for function symbols and CFG, keyed by stable_id.

    Built lazily from the job output directories under CACHE_ROOT/results/.
    Each entry stores the function object (without cfg) and a reference to the
    cfg.json path so it can be lazy-loaded on demand.
    """

    def __init__(self) -> None:
        # stable_id -> {"symbol": {...}, "file": "...", "cfg_path": Path, "name": str}
        self._index: dict[str, dict] = {}

    def build_from_disk(self, results_dir: Path) -> None:
        """Scan all job directories and index all function symbols."""
        if not results_dir.is_dir():
            return
        for job_dir in sorted(results_dir.iterdir()):
            if job_dir.is_dir():
                self._index_job_dir(job_dir)

    def update_from_job(self, job_dir: Path) -> None:
        """Incrementally add/overwrite entries from a single job output dir."""
        self._index_job_dir(job_dir)

    def _index_job_dir(self, job_dir: Path) -> None:
        import json
        symbols_path = job_dir / "symbols.json"
        cfg_path = job_dir / "cfg.json"
        if not symbols_path.exists():
            return
        try:
            per_file: list = json.loads(symbols_path.read_text(encoding="utf-8"))
        except Exception:
            return
        for file_entry in per_file:
            file_name = file_entry.get("file", "")
            for func in file_entry.get("functions", []):
                sid = func.get("stable_id") or func.get("usr") or func.get("name", "")
                if sid:
                    self._index[sid] = {
                        "symbol": func,
                        "file": file_name,
                        "name": func.get("name", ""),
                        "cfg_path": cfg_path,
                    }

    def get_symbol(self, stable_id: str) -> dict | None:
        entry = self._index.get(stable_id)
        if entry is None:
            return None
        return {"stable_id": stable_id, "name": entry["name"],
                "file": entry["file"], "symbol": entry["symbol"]}

    def get_cfg(self, stable_id: str) -> dict | None:
        import json
        entry = self._index.get(stable_id)
        if entry is None:
            return None
        cfg_path: Path = entry["cfg_path"]
        if not cfg_path.exists():
            return None
        try:
            cfg_map: dict = json.loads(cfg_path.read_text(encoding="utf-8"))
            cfg_data = cfg_map.get(stable_id)
            if cfg_data is None:
                return None
            return {"stable_id": stable_id, "name": entry["name"], "cfg": cfg_data}
        except Exception:
            return None


symbol_index = SymbolIndex()


def _emit_event(event: str, payload: dict[str, Any] | None = None) -> None:
    logger.info(
        "event=%s project_id=%s payload=%s",
        event,
        config.project_id,
        payload or {},
    )


def _register_with_gateway() -> None:
    gateway_url = os.environ.get("GATEWAY_URL", "").rstrip("/")
    if not gateway_url:
        return

    runtime_port = os.environ.get("RUNTIME_PORT", "8000")
    public_url = os.environ.get("RUNTIME_PUBLIC_URL", f"http://127.0.0.1:{runtime_port}")
    payload = {
        "url": public_url,
        "project_id": config.project_id,
        "healthy": True,
        "metadata": {"registered_at": time.time()},
    }
    import json

    req = urllib.request.Request(
        f"{gateway_url}/admin/runtimes/register",
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    api_key = os.environ.get("GATEWAY_API_KEY")
    if api_key:
        req.add_header("X-API-Key", api_key)

    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            _emit_event("runtime.gateway_registered", {"status": resp.status, "gateway": gateway_url})
    except urllib.error.URLError as exc:
        logger.warning("Failed to register with gateway %s: %s", gateway_url, exc)


def _init_runtime() -> None:
    config.ensure_dirs()
    default_project = config.vol_root
    if default_project.exists():
        warm_cold.initialize(default_project, config.ast_dir)
        _emit_event(
            "runtime.init_completed",
            {
                "state": warm_cold.state.value,
                "compile_db": warm_cold.runtime_state.compile_db_path,
                "ast_cache_count": warm_cold.runtime_state.ast_cache_count,
                "pch_hash": warm_cold.runtime_state.pch_hash,
            },
        )
    else:
        warm_cold.load()
        _emit_event("runtime.init_started", {"vol_root": str(config.vol_root), "exists": False})
    _register_with_gateway()
    # Populate SymbolIndex from any previous job outputs on disk
    symbol_index.build_from_disk(config.results_dir)


def _resolve_project_path(project_path: str) -> Path:
    path = Path(project_path)
    if not path.is_absolute():
        path = config.vol_root / path
    return path


@asynccontextmanager
async def lifespan(_app: FastAPI):
    _emit_event("runtime.init_started", {"cache_root": str(config.cache_root)})
    _init_runtime()
    yield


app = FastAPI(
    title="Clang Parser Runtime",
    version=config.parser_version,
    description="Per-project parser runtime daemon (Phase 2)",
    lifespan=lifespan,
)


@app.get("/health/live")
def health_live() -> dict[str, str]:
    return {"status": "alive", "project_id": config.project_id}


@app.get("/health/ready")
def health_ready() -> dict[str, Any]:
    ready = warm_cold.is_ready() and config.parser_binary.is_file()
    return {
        "status": "ready" if ready else "not_ready",
        "project_id": config.project_id,
        "warm_cold_state": warm_cold.state.value,
        "parser_binary_exists": config.parser_binary.is_file(),
    }


@app.get("/status")
def runtime_status() -> RuntimeStatus:
    state = warm_cold.runtime_state
    return RuntimeStatus(
        project_id=config.project_id,
        state=state.state.value,
        cache_root=str(config.cache_root),
        vol_root=str(config.vol_root),
        ast_cache_count=state.ast_cache_count,
        compile_db_path=state.compile_db_path,
        pch_path=state.pch_path,
        pch_hash=state.pch_hash,
        pch_built_at=state.pch_built_at,
        art_backend=state.art_backend,
        last_init_at=state.last_init_at,
        last_parse_at=state.last_parse_at,
        last_error=state.last_error,
        parser_binary=str(config.parser_binary),
        schema_version=config.schema_version,
    )


@app.post("/cache/warm", response_model=WarmResponse)
def warm_cache(request: WarmRequest) -> WarmResponse:
    project_path = _resolve_project_path(request.project_path)
    _emit_event(
        "cache.warm.started",
        {"project_path": str(project_path), "force_cold": request.force_cold},
    )

    try:
        job, ast_files = runner.run_warm_cache(
            project_path=project_path,
            files=request.files,
            force_cold=request.force_cold,
            compiler_flags=request.compiler_flags,
        )
    except FileNotFoundError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=500, detail=str(exc)) from exc

    if job.exit_code != 0:
        raise HTTPException(status_code=500, detail=job.stderr or "clang_parser failed during warm")

    _emit_event(
        "cache.warm.completed",
        {"job_id": job.job_id, "ast_files": len(ast_files)},
    )
    return WarmResponse(
        project_id=config.project_id,
        warm_cold_state=warm_cold.state.value,
        ast_files=ast_files,
    )


@app.post("/cfg", response_model=CfgResponse)
def extract_cfg(request: CfgRequest) -> CfgResponse:
    project_path = _resolve_project_path(request.project_path)
    _emit_event(
        "cfg.started",
        {
            "project_path": str(project_path),
            "func": request.func,
            "cfg_engine": request.cfg_engine,
            "cfg_coverage": request.cfg_coverage,
        },
    )

    try:
        job, cfg, stable_id = runner.run_cfg_extract(
            project_path=project_path,
            func=request.func,
            files=request.files,
            cfg_engine=request.cfg_engine,
            cfg_coverage=request.cfg_coverage,
            compiler_flags=request.compiler_flags,
        )
    except CacheMissError as exc:
        raise HTTPException(status_code=409, detail=str(exc)) from exc
    except FileNotFoundError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except ValueError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=500, detail=str(exc)) from exc

    if job.exit_code != 0:
        raise HTTPException(status_code=500, detail=job.stderr or "clang_parser failed during cfg extract")

    _emit_event("cfg.completed", {"job_id": job.job_id, "func": request.func})
    return CfgResponse(
        job_id=job.job_id,
        function=request.func,
        function_stable_id=stable_id,
        cfg=cfg,
    )


@app.post("/parse", response_model=ParseResponse)
def parse_project(request: ParseRequest) -> ParseResponse:
    project_id = request.project_id or config.project_id
    if project_id != config.project_id:
        raise HTTPException(
            status_code=400,
            detail=(
                f"This runtime serves project_id={config.project_id}, "
                f"got {project_id}"
            ),
        )

    project_path = _resolve_project_path(request.project_path)

    _emit_event(
        "parse.started",
        {"project_path": str(project_path), "force_cold": request.force_cold},
    )
    started = time.time()

    try:
        job = runner.run_parse(
            project_path=project_path,
            files=request.files,
            func=request.func,
            cfg_all=request.cfg_all,
            force_cold=request.force_cold,
            include_anonymous=request.include_anonymous,
            compiler_flags=request.compiler_flags,
            cfg_engine=request.cfg_engine,
            cfg_coverage=request.cfg_coverage,
        )
    except FileNotFoundError as exc:
        _emit_event("parse.failed", {"error": str(exc)})
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except ValueError as exc:
        _emit_event("parse.failed", {"error": str(exc)})
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except RuntimeError as exc:
        _emit_event("parse.failed", {"error": str(exc)})
        raise HTTPException(status_code=500, detail=str(exc)) from exc

    envelope = job.envelope
    _emit_event(
        "parse.completed",
        {
            "job_id": job.job_id,
            "duration_ms": int((time.time() - started) * 1000),
            "delivery_mode": job.delivery_mode,
            "exit_code": job.exit_code,
        },
    )

    # Update SymbolIndex with the freshly parsed job output
    output_dir = Path(envelope.get("output_dir", ""))
    if output_dir.is_dir():
        symbol_index.update_from_job(output_dir)

    return ParseResponse(
        job_id=job.job_id,
        metadata=envelope.get("metadata", {}),
        delivery=envelope.get("delivery", {}),
        index=envelope.get("index"),
        symbols=envelope.get("symbols"),
        cfg=envelope.get("cfg"),
        diagnostics=envelope.get("diagnostics"),
        includes=envelope.get("includes"),
        macros=envelope.get("macros"),
    )


@app.get("/symbols/{stable_id}", response_model=SymbolResponse)
def get_symbol(stable_id: str) -> SymbolResponse:
    """Return a single parsed function symbol by its stable_id.

    stable_id is the USR-based identifier emitted by the parser for each
    function definition.  Clients (e.g. test autogen) can use the index
    returned by /parse to discover stable_ids without re-parsing.
    """
    result = symbol_index.get_symbol(stable_id)
    if result is None:
        raise HTTPException(
            status_code=404,
            detail=f"Symbol not found: {stable_id}. Run /parse first to populate the index.",
        )
    return SymbolResponse(**result)


@app.get("/cfg/{stable_id}", response_model=CfgByIdResponse)
def get_cfg_by_id(stable_id: str) -> CfgByIdResponse:
    """Return the CFG for a function identified by its stable_id.

    Reads from the most recent job output that contains this stable_id.
    No re-parse is triggered — the function must have been parsed before
    (via /parse or /cfg) for the CFG to be available.
    """
    result = symbol_index.get_cfg(stable_id)
    if result is None:
        raise HTTPException(
            status_code=404,
            detail=f"CFG not found for stable_id: {stable_id}. Run /cfg first to generate it.",
        )
    return CfgByIdResponse(**result)



@app.post("/api/cfg")
def get_cfg(request: LegacyCfgRequest) -> dict[str, Any]:
    """Legacy CFG endpoint for backward compatibility."""
    file_path = Path(request.file_path)
    if not file_path.exists():
        raise HTTPException(status_code=404, detail=f"Source file not found: {request.file_path}")

    project_path = file_path.parent
    job = runner.run_parse(
        project_path=project_path,
        files=[str(file_path)],
        func=request.func_name,
        cfg_all=False,
    )

    for item in job.envelope.get("symbols", []) or []:
        for func in item.get("functions", []):
            if func.get("name") == request.func_name:
                stable_id = func.get("stable_id", "")
                cfg_data = (job.envelope.get("cfg") or {}).get(stable_id, None)
                if cfg_data:
                    return cfg_data

    import re

    safe_name = re.sub(r"[^a-zA-Z0-9_.-]", "_", request.func_name)
    cfg_path = config.cfg_dir / f"{safe_name}.json"
    if cfg_path.exists():
        import json

        with open(cfg_path, encoding="utf-8") as f:
            return json.load(f)

    raise HTTPException(status_code=404, detail=f"CFG not found for function: {request.func_name}")