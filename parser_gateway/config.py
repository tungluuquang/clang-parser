import json
import os
from dataclasses import dataclass, field
from typing import Optional


@dataclass
class RuntimeEndpoint:
    project_id: Optional[str]
    url: str
    weight: int = 100


@dataclass
class GatewayConfig:
    host: str = "0.0.0.0"
    port: int = 8080
    vol_root: str = "/input"
    api_key: Optional[str] = None
    redis_url: Optional[str] = None
    default_runtime_url: str = "http://runtime:8000"
    request_timeout_sec: float = 3600.0
    runtimes: list[RuntimeEndpoint] = field(default_factory=list)

    @classmethod
    def from_env(cls) -> "GatewayConfig":
        runtimes: list[RuntimeEndpoint] = []
        raw = os.environ.get("GATEWAY_RUNTIMES", "")
        if raw.strip():
            for item in json.loads(raw):
                runtimes.append(
                    RuntimeEndpoint(
                        project_id=item.get("project_id"),
                        url=item["url"].rstrip("/"),
                        weight=int(item.get("weight", 100)),
                    )
                )
        else:
            default_url = os.environ.get("DEFAULT_RUNTIME_URL", "http://runtime:8000").rstrip("/")
            runtimes.append(RuntimeEndpoint(project_id=None, url=default_url))

        return cls(
            host=os.environ.get("GATEWAY_HOST", "0.0.0.0"),
            port=int(os.environ.get("GATEWAY_PORT", "8080")),
            vol_root=os.environ.get("VOL_ROOT", "/input"),
            api_key=os.environ.get("GATEWAY_API_KEY") or None,
            redis_url=os.environ.get("REDIS_URL") or None,
            default_runtime_url=os.environ.get("DEFAULT_RUNTIME_URL", "http://runtime:8000").rstrip("/"),
            request_timeout_sec=float(os.environ.get("GATEWAY_REQUEST_TIMEOUT_SEC", "3600")),
            runtimes=runtimes,
        )