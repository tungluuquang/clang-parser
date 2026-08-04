from typing import Any

import httpx

from parser_runtime.models import CfgRequest, LegacyCfgRequest, ParseRequest, WarmRequest


from urllib.parse import quote

class RuntimeProxy:
    def __init__(self, timeout_sec: float = 3600.0):
        self.timeout_sec = timeout_sec

    async def parse(self, runtime_url: str, request: ParseRequest) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=self.timeout_sec) as client:
            response = await client.post(
                f"{runtime_url.rstrip('/')}/parse",
                json=request.model_dump(exclude_none=True),
            )
            response.raise_for_status()
            return response.json()

    async def status(self, runtime_url: str) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=30.0) as client:
            response = await client.get(f"{runtime_url.rstrip('/')}/status")
            response.raise_for_status()
            return response.json()

    async def health_ready(self, runtime_url: str) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=10.0) as client:
            response = await client.get(f"{runtime_url.rstrip('/')}/health/ready")
            response.raise_for_status()
            return response.json()

    async def warm_cache(self, runtime_url: str, request: WarmRequest) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=self.timeout_sec) as client:
            response = await client.post(
                f"{runtime_url.rstrip('/')}/cache/warm",
                json=request.model_dump(exclude_none=True),
            )
            response.raise_for_status()
            return response.json()

    async def extract_cfg(self, runtime_url: str, request: CfgRequest) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=self.timeout_sec) as client:
            response = await client.post(
                f"{runtime_url.rstrip('/')}/cfg",
                json=request.model_dump(exclude_none=True),
            )
            response.raise_for_status()
            return response.json()

    async def cfg(self, runtime_url: str, request: LegacyCfgRequest) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=self.timeout_sec) as client:
            response = await client.post(
                f"{runtime_url.rstrip('/')}/api/cfg",
                json=request.model_dump(),
            )
            response.raise_for_status()
            return response.json()

    async def get_symbol(self, runtime_url: str, stable_id: str) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=30.0) as client:
            response = await client.get(
                f"{runtime_url.rstrip('/')}/symbols/{quote(stable_id, safe='')}",
            )
            response.raise_for_status()
            return response.json()

    async def get_cfg_by_id(self, runtime_url: str, stable_id: str) -> dict[str, Any]:
        async with httpx.AsyncClient(timeout=30.0) as client:
            response = await client.get(
                f"{runtime_url.rstrip('/')}/cfg/{quote(stable_id, safe='')}",
            )
            response.raise_for_status()
            return response.json()