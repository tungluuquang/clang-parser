import threading
import time
import uuid
from dataclasses import dataclass, field
from enum import Enum
from typing import Any, Callable, Optional


class JobStatus(str, Enum):
    QUEUED = "queued"
    RUNNING = "running"
    COMPLETED = "completed"
    FAILED = "failed"


@dataclass
class ParseJob:
    job_id: str
    project_id: str
    status: JobStatus
    created_at: float
    updated_at: float
    request: dict[str, Any]
    result: Optional[dict[str, Any]] = None
    error: Optional[str] = None
    runtime_url: Optional[str] = None


class JobQueue:
    def __init__(self) -> None:
        self._jobs: dict[str, ParseJob] = {}
        self._lock = threading.RLock()

    def create(self, project_id: str, request: dict[str, Any]) -> ParseJob:
        now = time.time()
        job = ParseJob(
            job_id=str(uuid.uuid4()),
            project_id=project_id,
            status=JobStatus.QUEUED,
            created_at=now,
            updated_at=now,
            request=request,
        )
        with self._lock:
            self._jobs[job.job_id] = job
        return job

    def get(self, job_id: str) -> Optional[ParseJob]:
        with self._lock:
            return self._jobs.get(job_id)

    def update(
        self,
        job_id: str,
        *,
        status: Optional[JobStatus] = None,
        result: Optional[dict[str, Any]] = None,
        error: Optional[str] = None,
        runtime_url: Optional[str] = None,
    ) -> Optional[ParseJob]:
        with self._lock:
            job = self._jobs.get(job_id)
            if not job:
                return None
            if status is not None:
                job.status = status
            if result is not None:
                job.result = result
            if error is not None:
                job.error = error
            if runtime_url is not None:
                job.runtime_url = runtime_url
            job.updated_at = time.time()
            return job

    def submit(self, job: ParseJob, worker: Callable[[ParseJob], None]) -> None:
        thread = threading.Thread(target=worker, args=(job,), daemon=True)
        thread.start()

    def to_dict(self, job: ParseJob) -> dict[str, Any]:
        return {
            "job_id": job.job_id,
            "project_id": job.project_id,
            "status": job.status.value,
            "created_at": job.created_at,
            "updated_at": job.updated_at,
            "runtime_url": job.runtime_url,
            "error": job.error,
            "result": job.result,
        }