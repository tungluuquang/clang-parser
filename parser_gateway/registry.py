import json
import logging
import threading
import time
from dataclasses import dataclass
from typing import Any, Optional

from .config import GatewayConfig, RuntimeEndpoint
from .router import ConsistentHashRouter

logger = logging.getLogger("parser_gateway.registry")


@dataclass
class RuntimeRecord:
    project_id: Optional[str]
    url: str
    healthy: bool = True
    last_seen: float = 0.0
    metadata: dict[str, Any] | None = None


class RuntimeRegistry:
    def __init__(self, config: GatewayConfig):
        self.config = config
        self._lock = threading.RLock()
        self._router = ConsistentHashRouter()
        self._records: dict[str, RuntimeRecord] = {}
        self._redis = self._connect_redis(config.redis_url)
        self._load_initial()

    def _connect_redis(self, redis_url: Optional[str]):
        if not redis_url:
            return None
        try:
            import redis

            client = redis.from_url(redis_url, decode_responses=True)
            client.ping()
            logger.info("Connected to Redis registry at %s", redis_url)
            return client
        except Exception as exc:
            logger.warning("Redis unavailable, using in-memory registry: %s", exc)
            return None

    def _redis_key(self, url: str) -> str:
        return f"parser:runtime:{url}"

    def _persist_record(self, record: RuntimeRecord) -> None:
        if not self._redis:
            return
        payload = {
            "project_id": record.project_id,
            "url": record.url,
            "healthy": record.healthy,
            "last_seen": record.last_seen,
            "metadata": json.dumps(record.metadata or {}),
        }
        self._redis.hset(self._redis_key(record.url), mapping=payload)
        if record.project_id:
            self._redis.set(f"parser:project:{record.project_id}", record.url)

    def _load_initial(self) -> None:
        with self._lock:
            for endpoint in self.config.runtimes:
                self.register(
                    url=endpoint.url,
                    project_id=endpoint.project_id,
                    healthy=True,
                    metadata={"source": "config"},
                )
            if self._redis:
                self._load_from_redis()

    def _load_from_redis(self) -> None:
        if not self._redis:
            return
        for key in self._redis.scan_iter("parser:runtime:*"):
            data = self._redis.hgetall(key)
            if not data:
                continue
            self.register(
                url=data["url"],
                project_id=data.get("project_id") or None,
                healthy=data.get("healthy", "true") == "true",
                metadata=json.loads(data.get("metadata") or "{}"),
                persist=False,
            )

    def register(
        self,
        url: str,
        project_id: Optional[str] = None,
        healthy: bool = True,
        metadata: Optional[dict[str, Any]] = None,
        persist: bool = True,
    ) -> RuntimeRecord:
        normalized = url.rstrip("/")
        record = RuntimeRecord(
            project_id=project_id,
            url=normalized,
            healthy=healthy,
            last_seen=time.time(),
            metadata=metadata or {},
        )
        with self._lock:
            self._records[normalized] = record
            if project_id:
                self._router.register_explicit(project_id, normalized)
            else:
                self._router.register_pool_node(normalized)
            if persist:
                self._persist_record(record)
        logger.info("Registered runtime url=%s project_id=%s", normalized, project_id)
        return record

    def heartbeat(self, url: str, project_id: Optional[str] = None) -> RuntimeRecord:
        normalized = url.rstrip("/")
        with self._lock:
            record = self._records.get(normalized)
            if record:
                record.last_seen = time.time()
                record.healthy = True
                if project_id:
                    record.project_id = project_id
                self._persist_record(record)
                return record
        return self.register(url=normalized, project_id=project_id, metadata={"source": "heartbeat"})

    def mark_unhealthy(self, url: str) -> None:
        normalized = url.rstrip("/")
        with self._lock:
            record = self._records.get(normalized)
            if record:
                record.healthy = False
                self._persist_record(record)

    def resolve(self, project_id: str) -> str:
        with self._lock:
            url = self._router.resolve(project_id)
            record = self._records.get(url)
            if record and not record.healthy:
                raise RuntimeError(f"Runtime unhealthy: {url}")
            return url

    def list_runtimes(self) -> list[dict[str, Any]]:
        with self._lock:
            return [
                {
                    "project_id": record.project_id,
                    "url": record.url,
                    "healthy": record.healthy,
                    "last_seen": record.last_seen,
                    "metadata": record.metadata or {},
                }
                for record in self._records.values()
            ]

    def router_snapshot(self) -> dict[str, object]:
        with self._lock:
            return self._router.list_nodes()