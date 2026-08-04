from typing import Any, Literal, Optional

from pydantic import BaseModel, Field

CfgEngine = Literal["custom", "clang"]
CfgCoverage = Literal["branch", "mcdc"]


class ParseRequest(BaseModel):
    project_id: Optional[str] = Field(
        default=None,
        description="Project id; defaults to runtime PROJECT_ID env",
    )
    project_path: str = Field(description="Absolute path to project on VOL mount")
    files: Optional[list[str]] = None
    func: Optional[str] = None
    cfg_all: Optional[bool] = True
    force_cold: bool = False
    include_anonymous: bool = False
    compiler_flags: Optional[list[str]] = None
    cfg_engine: Optional[CfgEngine] = None
    cfg_coverage: Optional[CfgCoverage] = None


class WarmRequest(BaseModel):
    project_path: str
    files: Optional[list[str]] = None
    force_cold: bool = False
    compiler_flags: Optional[list[str]] = None


class WarmResponse(BaseModel):
    project_id: str
    warm_cold_state: str
    ast_files: list[dict[str, Any]]


class CfgRequest(BaseModel):
    project_path: str
    func: str
    files: Optional[list[str]] = None
    cfg_engine: CfgEngine = "custom"
    cfg_coverage: CfgCoverage = "branch"
    compiler_flags: Optional[list[str]] = None


class CfgResponse(BaseModel):
    job_id: str
    function: str
    function_stable_id: Optional[str] = None
    cfg: dict[str, Any]


class DeliveryInfo(BaseModel):
    mode: Literal["inline", "s3_uri"]
    size_bytes: int
    inline_threshold_bytes: int
    backend: Optional[str] = None
    output_dir: Optional[str] = None       # local path to separated artifact dir
    parse_result_uri: Optional[str] = None
    parse_result_etag: Optional[str] = None
    index_uri: Optional[str] = None
    index_etag: Optional[str] = None


class ParseResponse(BaseModel):
    job_id: str
    metadata: dict[str, Any]
    delivery: DeliveryInfo
    index: Optional[dict[str, Any]] = None
    symbols: Optional[list[dict[str, Any]]] = None   # AST entities (functions stripped of cfg, classes, enums, …)
    cfg: Optional[dict[str, Any]] = None             # CFG graphs keyed by stable_id
    diagnostics: Optional[list[dict[str, Any]]] = None
    includes: Optional[list[dict[str, Any]]] = None
    macros: Optional[list[dict[str, Any]]] = None


class SymbolResponse(BaseModel):
    """Single function symbol — returned by GET /symbols/{stable_id}."""
    stable_id: str
    name: str
    file: str
    symbol: dict[str, Any]          # full function object (name, parameters, return_type, calls, …)


class CfgByIdResponse(BaseModel):
    """CFG for a single function — returned by GET /cfg/{stable_id}."""
    stable_id: str
    name: Optional[str] = None
    cfg: dict[str, Any]


class LegacyCfgRequest(BaseModel):
    file_path: str
    func_name: str


class RuntimeStatus(BaseModel):
    project_id: str
    state: str
    cache_root: str
    vol_root: str
    ast_cache_count: int
    compile_db_path: Optional[str] = None
    pch_path: Optional[str] = None
    pch_hash: Optional[str] = None
    pch_built_at: Optional[str] = None
    art_backend: Optional[str] = None
    last_init_at: Optional[str] = None
    last_parse_at: Optional[str] = None
    last_error: Optional[str] = None
    parser_binary: str
    schema_version: str