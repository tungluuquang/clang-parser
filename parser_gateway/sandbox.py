import os
import re
from pathlib import Path


_PROJECT_ID_RE = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9._-]{0,127}$")


class SandboxError(ValueError):
    pass


def validate_project_id(project_id: str) -> str:
    if not project_id or not _PROJECT_ID_RE.match(project_id):
        raise SandboxError(
            "Invalid project_id: use 1-128 chars of [a-zA-Z0-9._-], must start with alphanumeric"
        )
    return project_id


def resolve_project_path(project_path: str, vol_root: str) -> str:
    vol = Path(vol_root).resolve()
    candidate = Path(project_path)
    if not candidate.is_absolute():
        candidate = vol / candidate
    resolved = candidate.resolve()

    if vol not in resolved.parents and resolved != vol:
        raise SandboxError(f"project_path must stay under VOL_ROOT={vol}: {resolved}")

    return str(resolved)


def validate_optional_files(files: list[str] | None, vol_root: str) -> list[str] | None:
    if not files:
        return files
    return [resolve_project_path(path, vol_root) for path in files]