from typing import Any, Optional

from pydantic import BaseModel, Field

from parser_runtime.models import ParseRequest, ParseResponse


class GatewayParseRequest(ParseRequest):
    project_id: str = Field(description="Required project id for gateway routing")


class RuntimeRegisterRequest(BaseModel):
    url: str
    project_id: Optional[str] = None
    healthy: bool = True
    metadata: dict[str, Any] = Field(default_factory=dict)


class JobStatusResponse(BaseModel):
    job_id: str
    project_id: str
    status: str
    runtime_url: Optional[str] = None
    error: Optional[str] = None
    result: Optional[dict[str, Any]] = None


class GatewayParseResponse(ParseResponse):
    runtime_url: str
    routed_by: str = "consistent_hash"