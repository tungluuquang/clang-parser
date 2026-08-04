import json
import os
from typing import Optional
from fastapi import Depends, HTTPException, Request, status
from fastapi.security import APIKeyHeader

api_key_header = APIKeyHeader(name="X-API-Key", auto_error=False)


def get_project_keys() -> dict[str, str]:
    raw = os.environ.get("GATEWAY_PROJECT_KEYS", "")
    if raw:
        try:
            return json.loads(raw)
        except Exception:
            pass
    # Fallback to single global key if project_keys is not set
    global_key = os.environ.get("GATEWAY_API_KEY", "")
    return {"*": global_key} if global_key else {}


def check_project_key(project_id: str, api_key: Optional[str]) -> None:
    keys = get_project_keys()
    if not keys:
        return

    required_key = keys.get(project_id)
    if required_key is None:
        required_key = keys.get("*")

    if required_key is None:
        raise HTTPException(
            status_code=status.HTTP_403_FORBIDDEN,
            detail=f"Access denied: project '{project_id}' is not configured/authorized",
        )

    if api_key != required_key:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Invalid or missing API key for this project",
        )


async def require_project_auth(
    request: Request,
    api_key: Optional[str] = Depends(api_key_header),
) -> None:
    project_id = request.path_params.get("project_id")

    if not project_id:
        try:
            # Safe JSON extraction without consuming request body permanently
            body_bytes = await request.body()
            if body_bytes:
                body = json.loads(body_bytes)
                if isinstance(body, dict):
                    project_id = body.get("project_id")
        except Exception:
            pass

    if not project_id:
        project_id = request.query_params.get("project_id")

    if not project_id:
        # Default global fallback check
        global_key = os.environ.get("GATEWAY_API_KEY")
        if global_key and api_key != global_key:
            raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Invalid API key")
        return

    check_project_key(project_id, api_key)
