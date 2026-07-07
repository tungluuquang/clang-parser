from typing import Any, Literal, Optional

from pydantic import BaseModel, Field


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


class DeliveryInfo(BaseModel):
    mode: Literal["inline", "s3_uri"]
    size_bytes: int
    inline_threshold_bytes: int
    backend: Optional[str] = None
    parse_result_path: Optional[str] = None
    parse_result_uri: Optional[str] = None
    parse_result_etag: Optional[str] = None
    index_uri: Optional[str] = None
    index_etag: Optional[str] = None


class ParseResponse(BaseModel):
    job_id: str
    metadata: dict[str, Any]
    delivery: DeliveryInfo
    index: dict[str, Any]
    results: list[dict[str, Any]]


class CFGRequest(BaseModel):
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