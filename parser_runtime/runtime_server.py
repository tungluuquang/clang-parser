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
from .models import CFGRequest, ParseRequest, ParseResponse, RuntimeStatus
from .parser_runner import ParserRunner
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

    project_path = Path(request.project_path)
    if not project_path.is_absolute():
        project_path = config.vol_root / project_path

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

    return ParseResponse(
        job_id=job.job_id,
        metadata=envelope.get("metadata", {}),
        delivery=envelope.get("delivery", {}),
        index=envelope.get("index", {}),
        results=envelope.get("results", []),
    )


@app.post("/api/cfg")
def get_cfg(request: CFGRequest) -> dict[str, Any]:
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

    for item in job.envelope.get("results", []):
        for func in item.get("functions", []):
            if func.get("name") == request.func_name and "cfg" in func:
                return func["cfg"]

    safe_name = request.func_name.replace("::", "_").replace(":", "_")
    cfg_path = config.cfg_dir / f"{safe_name}.json"
    if cfg_path.exists():
        import json

        with open(cfg_path, encoding="utf-8") as f:
            return json.load(f)

    raise HTTPException(status_code=404, detail=f"CFG not found for function: {request.func_name}")