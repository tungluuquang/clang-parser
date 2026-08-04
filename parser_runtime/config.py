import os
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class RuntimeConfig:
    project_id: str
    vol_root: Path
    cache_root: Path
    parser_binary: Path
    inline_threshold_bytes: int = 5 * 1024 * 1024
    schema_version: str = "1.0"
    parser_version: str = "1.4.0"
    enable_pch: bool = True
    environment_id: str = ""

    @property
    def ast_dir(self) -> Path:
        return self.cache_root / "ast"

    @property
    def results_dir(self) -> Path:
        return self.cache_root / "results"

    @property
    def cfg_dir(self) -> Path:
        return self.cache_root / "cfg"

    @property
    def pch_dir(self) -> Path:
        return self.cache_root / "pch"

    @property
    def art_dir(self) -> Path:
        return self.cache_root / "art"

    @property
    def state_file(self) -> Path:
        return self.cache_root / "runtime_state.json"

    def ensure_dirs(self) -> None:
        for path in (self.cache_root, self.ast_dir, self.results_dir, self.cfg_dir, self.pch_dir, self.art_dir):
            path.mkdir(parents=True, exist_ok=True)

    @classmethod
    def from_env(cls) -> "RuntimeConfig":
        project_id = os.environ.get("PROJECT_ID", "default")
        cache_root = Path(os.environ.get("CACHE_ROOT", f"/cache/{project_id}"))
        vol_root = Path(os.environ.get("VOL_ROOT", "/input"))
        parser_binary = Path(os.environ.get("PARSER_BINARY", "/app/clang_parser"))
        threshold = int(os.environ.get("INLINE_THRESHOLD_BYTES", str(5 * 1024 * 1024)))
        enable_pch = os.environ.get("ENABLE_PCH", "true").lower() in ("1", "true", "yes")
        environment_id = os.environ.get("ENVIRONMENT_ID", "")
        return cls(
            project_id=project_id,
            vol_root=vol_root,
            cache_root=cache_root,
            parser_binary=parser_binary,
            inline_threshold_bytes=threshold,
            enable_pch=enable_pch,
            environment_id=environment_id,
        )