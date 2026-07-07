import json
import time
from dataclasses import asdict, dataclass
from enum import Enum
from pathlib import Path
from typing import Any, Optional


class WarmColdState(str, Enum):
    COLD_BOOTING = "COLD_BOOTING"
    WARM_READY = "WARM_READY"
    STALE = "STALE"
    FAILED = "FAILED"


@dataclass
class RuntimeState:
    state: WarmColdState
    project_id: str
    cache_root: str
    vol_root: str
    ast_cache_count: int = 0
    compile_db_path: Optional[str] = None
    pch_path: Optional[str] = None
    pch_hash: Optional[str] = None
    pch_built_at: Optional[str] = None
    art_backend: Optional[str] = None
    last_init_at: Optional[str] = None
    last_parse_at: Optional[str] = None
    last_error: Optional[str] = None

    def to_dict(self) -> dict[str, Any]:
        data = asdict(self)
        data["state"] = self.state.value
        return data


class WarmColdManager:
    def __init__(self, state_file: Path, project_id: str, cache_root: Path, vol_root: Path):
        self.state_file = state_file
        self.project_id = project_id
        self.cache_root = cache_root
        self.vol_root = vol_root
        self._state = RuntimeState(
            state=WarmColdState.COLD_BOOTING,
            project_id=project_id,
            cache_root=str(cache_root),
            vol_root=str(vol_root),
        )

    @property
    def state(self) -> WarmColdState:
        return self._state.state

    @property
    def runtime_state(self) -> RuntimeState:
        return self._state

    def load(self) -> None:
        if not self.state_file.exists():
            return
        with open(self.state_file, encoding="utf-8") as f:
            raw = json.load(f)
        self._state = RuntimeState(
            state=WarmColdState(raw.get("state", WarmColdState.COLD_BOOTING.value)),
            project_id=raw.get("project_id", self.project_id),
            cache_root=raw.get("cache_root", str(self.cache_root)),
            vol_root=raw.get("vol_root", str(self.vol_root)),
            ast_cache_count=raw.get("ast_cache_count", 0),
            compile_db_path=raw.get("compile_db_path"),
            pch_path=raw.get("pch_path"),
            pch_hash=raw.get("pch_hash"),
            pch_built_at=raw.get("pch_built_at"),
            art_backend=raw.get("art_backend"),
            last_init_at=raw.get("last_init_at"),
            last_parse_at=raw.get("last_parse_at"),
            last_error=raw.get("last_error"),
        )

    def save(self) -> None:
        self.state_file.parent.mkdir(parents=True, exist_ok=True)
        with open(self.state_file, "w", encoding="utf-8") as f:
            json.dump(self._state.to_dict(), f, indent=2)

    def _utc_now(self) -> str:
        return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())

    def _count_ast_cache(self, ast_dir: Path) -> int:
        if not ast_dir.exists():
            return 0
        return len(list(ast_dir.glob("*.ast")))

    @staticmethod
    def find_compile_db(project_path: Path) -> Optional[Path]:
        candidates = [
            project_path / "compile_commands.json",
            project_path / "build" / "compile_commands.json",
            project_path.parent / "compile_commands.json",
            project_path.parent / "build" / "compile_commands.json",
        ]
        for candidate in candidates:
            if candidate.is_file():
                return candidate
        return None

    def initialize(self, project_path: Path, ast_dir: Path, force_cold: bool = False) -> RuntimeState:
        self.load()
        compile_db = self.find_compile_db(project_path)
        ast_count = self._count_ast_cache(ast_dir)

        self._state.compile_db_path = str(compile_db) if compile_db else None
        self._state.ast_cache_count = ast_count
        self._state.last_init_at = self._utc_now()

        if force_cold or ast_count == 0:
            self._state.state = WarmColdState.COLD_BOOTING
        elif compile_db is None:
            self._state.state = WarmColdState.STALE
            self._state.last_error = "compile_commands.json not found"
        else:
            self._state.state = WarmColdState.WARM_READY
            self._state.last_error = None

        self.save()
        return self._state

    def mark_parse_started(self, force_cold: bool = False) -> WarmColdState:
        if force_cold:
            self._state.state = WarmColdState.COLD_BOOTING
        elif self._state.state == WarmColdState.WARM_READY:
            return self._state.state
        else:
            self._state.state = WarmColdState.COLD_BOOTING
        self.save()
        return self._state.state

    def mark_parse_completed(self, ast_dir: Path) -> None:
        self._state.ast_cache_count = self._count_ast_cache(ast_dir)
        self._state.state = WarmColdState.WARM_READY
        self._state.last_parse_at = self._utc_now()
        self._state.last_error = None
        self.save()

    def mark_parse_failed(self, error: str) -> None:
        self._state.state = WarmColdState.FAILED
        self._state.last_error = error
        self._state.last_parse_at = self._utc_now()
        self.save()

    def is_ready(self) -> bool:
        return self._state.state in (WarmColdState.WARM_READY, WarmColdState.STALE)

    def mark_pch_ready(self, pch_path: str, pch_hash: str, built_at: str) -> None:
        self._state.pch_path = pch_path
        self._state.pch_hash = pch_hash
        self._state.pch_built_at = built_at
        self.save()

    def mark_art_backend(self, backend: str) -> None:
        self._state.art_backend = backend
        self.save()