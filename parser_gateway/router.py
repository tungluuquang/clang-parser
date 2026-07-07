import hashlib
from typing import Sequence


def consistent_hash_index(key: str, bucket_count: int) -> int:
    if bucket_count <= 0:
        raise ValueError("bucket_count must be positive")
    digest = hashlib.md5(key.encode("utf-8")).hexdigest()
    return int(digest, 16) % bucket_count


class ConsistentHashRouter:
    """Route project_id to a runtime endpoint using explicit mapping or consistent hashing."""

    def __init__(self) -> None:
        self._explicit: dict[str, str] = {}
        self._pool: list[str] = []

    def register_explicit(self, project_id: str, url: str) -> None:
        self._explicit[project_id] = url.rstrip("/")

    def register_pool_node(self, url: str) -> None:
        normalized = url.rstrip("/")
        if normalized not in self._pool:
            self._pool.append(normalized)

    def remove(self, url: str) -> None:
        normalized = url.rstrip("/")
        self._pool = [node for node in self._pool if node != normalized]
        self._explicit = {
            project_id: endpoint
            for project_id, endpoint in self._explicit.items()
            if endpoint != normalized
        }

    def resolve(self, project_id: str) -> str:
        if project_id in self._explicit:
            return self._explicit[project_id]
        if not self._pool:
            raise KeyError(f"No runtime registered for project_id={project_id}")
        index = consistent_hash_index(project_id, len(self._pool))
        return self._pool[index]

    def list_nodes(self) -> dict[str, object]:
        return {
            "explicit": dict(self._explicit),
            "pool": list(self._pool),
        }

    def load_from_urls(self, explicit: dict[str, str], pool: Sequence[str]) -> None:
        self._explicit = {k: v.rstrip("/") for k, v in explicit.items()}
        self._pool = [url.rstrip("/") for url in pool]