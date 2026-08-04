import logging
from contextlib import asynccontextmanager
from typing import Any, Optional

import httpx
from fastapi import Depends, FastAPI, Header, HTTPException, Query, Request, status
from fastapi.responses import JSONResponse
from fastapi.security import APIKeyHeader

from parser_runtime.models import CfgRequest, LegacyCfgRequest, ParseRequest, WarmRequest

from .auth import require_project_auth
from .config import GatewayConfig
from .job_queue import JobQueue, JobStatus, ParseJob
from .models import GatewayParseRequest, GatewayParseResponse, JobStatusResponse, RuntimeRegisterRequest
from .proxy import RuntimeProxy
from .rate_limiter import check_rate_limit
from .registry import RuntimeRegistry
from .sandbox import SandboxError, resolve_project_path, validate_optional_files, validate_project_id

logger = logging.getLogger("parser_gateway")

config = GatewayConfig.from_env()
registry = RuntimeRegistry(config)
proxy = RuntimeProxy(timeout_sec=config.request_timeout_sec)
job_queue = JobQueue()

api_key_header = APIKeyHeader(name="X-API-Key", auto_error=False)


def _check_api_key(api_key: Optional[str]) -> None:
    if config.api_key and api_key != config.api_key:
        raise HTTPException(status_code=401, detail="Invalid or missing API key")


async def require_api_key(api_key: Optional[str] = Depends(api_key_header)) -> None:
    _check_api_key(api_key)


def _resolve_runtime(project_id: str) -> tuple[str, str]:
    try:
        validate_project_id(project_id)
        runtime_url = registry.resolve(project_id)
        routed_by = "explicit" if project_id in registry.router_snapshot()["explicit"] else "consistent_hash"
        return runtime_url, routed_by
    except SandboxError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except KeyError as exc:
        raise HTTPException(status_code=404, detail=str(exc)) from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=503, detail=str(exc)) from exc


def _build_runtime_request(request: GatewayParseRequest) -> ParseRequest:
    project_path = resolve_project_path(request.project_path, config.vol_root)
    files = validate_optional_files(request.files, config.vol_root)
    return ParseRequest(
        project_id=request.project_id,
        project_path=project_path,
        files=files,
        func=request.func,
        cfg_all=request.cfg_all,
        force_cold=request.force_cold,
        include_anonymous=request.include_anonymous,
        compiler_flags=request.compiler_flags,
        cfg_engine=request.cfg_engine,
        cfg_coverage=request.cfg_coverage,
    )


def _resolve_warm_request(request: WarmRequest) -> WarmRequest:
    project_path = resolve_project_path(request.project_path, config.vol_root)
    files = validate_optional_files(request.files, config.vol_root)
    return WarmRequest(
        project_path=project_path,
        files=files,
        force_cold=request.force_cold,
        compiler_flags=request.compiler_flags,
    )


def _resolve_cfg_request(request: CfgRequest) -> CfgRequest:
    project_path = resolve_project_path(request.project_path, config.vol_root)
    files = validate_optional_files(request.files, config.vol_root)
    return CfgRequest(
        project_path=project_path,
        files=files,
        func=request.func,
        cfg_engine=request.cfg_engine,
        cfg_coverage=request.cfg_coverage,
        compiler_flags=request.compiler_flags,
    )


def _run_job_sync(job: ParseJob) -> None:
    job_queue.update(job.job_id, status=JobStatus.QUEUED)
    job_queue.update(job.job_id, status=JobStatus.RUNNING)
    try:
        runtime_url, _ = _resolve_runtime(job.project_id)
        job_queue.update(job.job_id, runtime_url=runtime_url)
        runtime_request = ParseRequest(**job.request)
        with httpx.Client(timeout=config.request_timeout_sec) as client:
            response = client.post(
                f"{runtime_url.rstrip('/')}/parse",
                json=runtime_request.model_dump(exclude_none=True),
            )
            response.raise_for_status()
            result = response.json()
        job_queue.update(job.job_id, status=JobStatus.COMPLETED, result=result)
    except Exception as exc:
        logger.exception("Async parse job failed job_id=%s", job.job_id)
        job_queue.update(job.job_id, status=JobStatus.FAILED, error=str(exc))


@asynccontextmanager
async def lifespan(_app: FastAPI):
    logger.info("Gateway started with %d runtime(s)", len(registry.list_runtimes()))
    yield


app = FastAPI(
    title="Clang Parser Gateway",
    version="1.0.0",
    description="Ingress router for per-project parser runtimes (Phase 1)",
    lifespan=lifespan,
    dependencies=[Depends(check_rate_limit)],
)


@app.exception_handler(SandboxError)
async def sandbox_error_handler(_request: Request, exc: SandboxError) -> JSONResponse:
    return JSONResponse(status_code=400, content={"detail": str(exc)})


@app.get("/health/live")
def health_live() -> dict[str, str]:
    return {"status": "alive", "service": "parser-gateway"}


@app.get("/health/ready")
async def health_ready() -> dict[str, Any]:
    runtimes = registry.list_runtimes()
    if not runtimes:
        return {"status": "not_ready", "reason": "no runtimes registered"}

    checks = []
    for record in runtimes:
        try:
            ready = await proxy.health_ready(record["url"])
            checks.append({"url": record["url"], "healthy": True, "detail": ready})
        except Exception as exc:
            registry.mark_unhealthy(record["url"])
            checks.append({"url": record["url"], "healthy": False, "error": str(exc)})

    healthy_count = sum(1 for item in checks if item["healthy"])
    return {
        "status": "ready" if healthy_count > 0 else "not_ready",
        "healthy_runtimes": healthy_count,
        "total_runtimes": len(checks),
        "checks": checks,
    }


@app.get("/admin/runtimes", dependencies=[Depends(require_api_key)])
def list_runtimes() -> dict[str, Any]:
    return {
        "runtimes": registry.list_runtimes(),
        "router": registry.router_snapshot(),
    }


@app.post("/admin/runtimes/register")
def register_runtime(request: RuntimeRegisterRequest, api_key: Optional[str] = Depends(api_key_header)) -> dict[str, Any]:
    _check_api_key(api_key)
    record = registry.register(
        url=request.url,
        project_id=request.project_id,
        healthy=request.healthy,
        metadata=request.metadata,
    )
    return {
        "project_id": record.project_id,
        "url": record.url,
        "healthy": record.healthy,
    }


@app.post("/admin/runtimes/heartbeat")
def runtime_heartbeat(request: RuntimeRegisterRequest, api_key: Optional[str] = Depends(api_key_header)) -> dict[str, str]:
    _check_api_key(api_key)
    registry.heartbeat(request.url, project_id=request.project_id)
    return {"status": "ok"}


@app.get("/projects/{project_id}/status", dependencies=[Depends(require_project_auth)])
async def project_status(project_id: str) -> dict[str, Any]:
    runtime_url, routed_by = _resolve_runtime(project_id)
    status_data = await proxy.status(runtime_url)
    status_data["gateway"] = {"runtime_url": runtime_url, "routed_by": routed_by}
    return status_data


@app.post("/projects/{project_id}/cache/warm", dependencies=[Depends(require_project_auth)])
async def warm_project_cache(project_id: str, request: WarmRequest) -> dict[str, Any]:
    runtime_url, routed_by = _resolve_runtime(project_id)
    runtime_request = _resolve_warm_request(request)
    try:
        result = await proxy.warm_cache(runtime_url, runtime_request)
    except httpx.HTTPStatusError as exc:
        raise HTTPException(status_code=exc.response.status_code, detail=exc.response.text) from exc
    except httpx.RequestError as exc:
        registry.mark_unhealthy(runtime_url)
        raise HTTPException(status_code=503, detail=f"Runtime unreachable: {exc}") from exc

    return {
        **result,
        "runtime_url": runtime_url,
        "routed_by": routed_by,
    }


@app.post("/projects/{project_id}/cfg", dependencies=[Depends(require_project_auth)])
async def extract_project_cfg(project_id: str, request: CfgRequest) -> dict[str, Any]:
    runtime_url, routed_by = _resolve_runtime(project_id)
    runtime_request = _resolve_cfg_request(request)
    try:
        result = await proxy.extract_cfg(runtime_url, runtime_request)
    except httpx.HTTPStatusError as exc:
        raise HTTPException(status_code=exc.response.status_code, detail=exc.response.text) from exc
    except httpx.RequestError as exc:
        registry.mark_unhealthy(runtime_url)
        raise HTTPException(status_code=503, detail=f"Runtime unreachable: {exc}") from exc

    return {
        **result,
        "runtime_url": runtime_url,
        "routed_by": routed_by,
    }


@app.get("/projects/{project_id}/symbols/{stable_id}", dependencies=[Depends(require_project_auth)])
async def get_project_symbol(project_id: str, stable_id: str) -> dict[str, Any]:
    """Return a single parsed function symbol by stable_id.

    Reads from the runtime's in-memory SymbolIndex — no re-parse triggered.
    Requires a prior POST /parse or POST /cfg to have populated the index.
    """
    runtime_url, routed_by = _resolve_runtime(project_id)
    try:
        result = await proxy.get_symbol(runtime_url, stable_id)
    except httpx.HTTPStatusError as exc:
        raise HTTPException(status_code=exc.response.status_code, detail=exc.response.text) from exc
    except httpx.RequestError as exc:
        registry.mark_unhealthy(runtime_url)
        raise HTTPException(status_code=503, detail=f"Runtime unreachable: {exc}") from exc
    return {**result, "runtime_url": runtime_url, "routed_by": routed_by}


@app.get("/projects/{project_id}/cfg/{stable_id}", dependencies=[Depends(require_project_auth)])
async def get_project_cfg_by_id(project_id: str, stable_id: str) -> dict[str, Any]:
    """Return the CFG for a function by stable_id.

    Reads from the cached cfg.json of the most recent job that parsed this
    function — no re-parse triggered.  stable_id is available in the index
    returned by POST /parse.
    """
    runtime_url, routed_by = _resolve_runtime(project_id)
    try:
        result = await proxy.get_cfg_by_id(runtime_url, stable_id)
    except httpx.HTTPStatusError as exc:
        raise HTTPException(status_code=exc.response.status_code, detail=exc.response.text) from exc
    except httpx.RequestError as exc:
        registry.mark_unhealthy(runtime_url)
        raise HTTPException(status_code=503, detail=f"Runtime unreachable: {exc}") from exc
    return {**result, "runtime_url": runtime_url, "routed_by": routed_by}


@app.post("/parse", dependencies=[Depends(require_project_auth)])
async def parse_project(
    request: GatewayParseRequest,
    async_mode: bool = Query(False, alias="async"),
) -> dict[str, Any]:
    runtime_url, routed_by = _resolve_runtime(request.project_id)
    runtime_request = _build_runtime_request(request)

    if async_mode:
        job = job_queue.create(
            project_id=request.project_id,
            request=runtime_request.model_dump(exclude_none=True),
        )
        submitted_status = job.status.value
        job_queue.submit(job, _run_job_sync)
        return JSONResponse(
            status_code=status.HTTP_202_ACCEPTED,
            content={
                "job_id": job.job_id,
                "project_id": request.project_id,
                "status": submitted_status,
                "runtime_url": runtime_url,
                "routed_by": routed_by,
            },
        )

    try:
        result = await proxy.parse(runtime_url, runtime_request)
    except httpx.HTTPStatusError as exc:
        raise HTTPException(status_code=exc.response.status_code, detail=exc.response.text) from exc
    except httpx.RequestError as exc:
        registry.mark_unhealthy(runtime_url)
        raise HTTPException(status_code=503, detail=f"Runtime unreachable: {exc}") from exc

    return {
        **result,
        "runtime_url": runtime_url,
        "routed_by": routed_by,
    }


@app.get("/parse/jobs/{job_id}", response_model=JobStatusResponse, dependencies=[Depends(require_project_auth)])
def get_parse_job(job_id: str) -> JobStatusResponse:
    job = job_queue.get(job_id)
    if not job:
        raise HTTPException(status_code=404, detail=f"Job not found: {job_id}")
    payload = job_queue.to_dict(job)
    return JobStatusResponse(**payload)


@app.post("/api/cfg", dependencies=[Depends(require_project_auth)])
async def get_cfg(request: LegacyCfgRequest, project_id: str = Query(...)) -> dict[str, Any]:
    runtime_url, _ = _resolve_runtime(project_id)
    project_path = resolve_project_path(request.file_path, config.vol_root)
    runtime_request = LegacyCfgRequest(file_path=project_path, func_name=request.func_name)
    try:
        return await proxy.cfg(runtime_url, runtime_request)
    except httpx.HTTPStatusError as exc:
        raise HTTPException(status_code=exc.response.status_code, detail=exc.response.text) from exc
    except httpx.RequestError as exc:
        raise HTTPException(status_code=503, detail=f"Runtime unreachable: {exc}") from exc