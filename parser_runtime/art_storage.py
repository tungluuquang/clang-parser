import hashlib
import logging
import os
import shutil
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Optional
from urllib.parse import urlparse

logger = logging.getLogger("parser_runtime.art")


@dataclass
class UploadResult:
    uri: str
    etag: str
    size_bytes: int
    backend: str


class ArtStorage:
    """ART storage for AST snapshots and large parse results.

    Uses S3/MinIO when configured; otherwise falls back to a local directory.
    """

    def __init__(
        self,
        *,
        project_id: str,
        local_root: Path,
        ast_bucket: str = "ast-snapshots",
        results_bucket: str = "parse-results",
        endpoint_url: Optional[str] = None,
        access_key: Optional[str] = None,
        secret_key: Optional[str] = None,
        region: str = "us-east-1",
    ):
        self.project_id = project_id
        self.local_root = local_root
        self.ast_bucket = ast_bucket
        self.results_bucket = results_bucket
        self.endpoint_url = endpoint_url
        self.access_key = access_key
        self.secret_key = secret_key
        self.region = region
        self._client = None
        self.local_root.mkdir(parents=True, exist_ok=True)

    @property
    def backend(self) -> str:
        return "s3" if self._s3_enabled else "local"

    @property
    def _s3_enabled(self) -> bool:
        return bool(self.endpoint_url or os.environ.get("S3_ENDPOINT_URL") or os.environ.get("AWS_ENDPOINT_URL"))

    def _get_client(self):
        if self._client is not None:
            return self._client
        if not self._s3_enabled:
            return None
        try:
            import boto3
        except ImportError as exc:
            raise RuntimeError("boto3 is required for S3 ART storage") from exc

        endpoint = self.endpoint_url or os.environ.get("S3_ENDPOINT_URL") or os.environ.get("AWS_ENDPOINT_URL")
        self._client = boto3.client(
            "s3",
            endpoint_url=endpoint,
            aws_access_key_id=self.access_key or os.environ.get("S3_ACCESS_KEY") or os.environ.get("AWS_ACCESS_KEY_ID"),
            aws_secret_access_key=self.secret_key or os.environ.get("S3_SECRET_KEY") or os.environ.get("AWS_SECRET_ACCESS_KEY"),
            region_name=self.region or os.environ.get("S3_REGION", "us-east-1"),
        )
        return self._client

    @staticmethod
    def _etag_for_file(path: Path) -> str:
        digest = hashlib.md5()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1024 * 1024), b""):
                digest.update(chunk)
        return digest.hexdigest()

    def _local_uri(self, bucket: str, key: str) -> str:
        return f"file://{self.local_root / bucket / key}"

    def _upload_local(self, bucket: str, key: str, source: Path) -> UploadResult:
        artifact_root = Path(os.environ.get("VOL_ROOT", "/input")) / "artifacts"
        target = artifact_root / bucket / key
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        return UploadResult(
            uri=f"file://{target.resolve()}",
            etag=self._etag_for_file(source),
            size_bytes=source.stat().st_size,
            backend="local",
        )

    def upload_file(self, bucket: str, key: str, source: Path) -> UploadResult:
        if not source.is_file():
            raise FileNotFoundError(f"ART upload source not found: {source}")

        client = self._get_client()
        if client is None:
            return self._upload_local(bucket, key, source)

        client.upload_file(str(source), bucket, key)
        head = client.head_object(Bucket=bucket, Key=key)
        try:
            uri = client.generate_presigned_url(
                ClientMethod="get_object",
                Params={"Bucket": bucket, "Key": key},
                ExpiresIn=int(os.environ.get("S3_PRESIGNED_TTL_SEC", "86400")),
            )
        except Exception as exc:
            logger.warning("Failed to generate pre-signed URL for %s/%s: %s. Using raw s3 URI.", bucket, key, exc)
            uri = f"s3://{bucket}/{key}"
        return UploadResult(
            uri=uri,
            etag=head.get("ETag", "").strip('"'),
            size_bytes=source.stat().st_size,
            backend="s3",
        )

    def download_file(self, bucket: str, key: str, target: Path) -> bool:
        target.parent.mkdir(parents=True, exist_ok=True)
        client = self._get_client()
        if client is None:
            source = self.local_root / bucket / key
            if not source.is_file():
                return False
            shutil.copy2(source, target)
            return True

        try:
            client.download_file(bucket, key, str(target))
            return True
        except Exception as exc:
            logger.warning("ART download failed bucket=%s key=%s error=%s", bucket, key, exc)
            return False

    def upload_parse_result(self, job_id: str, parse_result_path: Path, index_path: Optional[Path] = None) -> dict[str, Any]:
        base_key = f"{self.project_id}/{job_id}"
        result = self.upload_file(self.results_bucket, f"{base_key}/parse_result.json", parse_result_path)
        payload: dict[str, Any] = {
            "parse_result_uri": result.uri,
            "parse_result_etag": result.etag,
            "size_bytes": result.size_bytes,
            "backend": result.backend,
        }
        if index_path and index_path.is_file():
            index_upload = self.upload_file(self.results_bucket, f"{base_key}/index.json", index_path)
            payload["index_uri"] = index_upload.uri
            payload["index_etag"] = index_upload.etag
        return payload

    def upload_ast_snapshot(self, cache_key: str, ast_path: Path, meta_path: Optional[Path] = None) -> Optional[UploadResult]:
        if not ast_path.is_file():
            return None
        key = f"{self.project_id}/{cache_key}.ast"
        result = self.upload_file(self.ast_bucket, key, ast_path)
        if meta_path and meta_path.is_file():
            self.upload_file(self.ast_bucket, f"{self.project_id}/{cache_key}.ast.meta", meta_path)
        return result

    def restore_ast_snapshot(self, cache_key: str, ast_path: Path, meta_path: Optional[Path] = None) -> bool:
        key = f"{self.project_id}/{cache_key}.ast"
        if not self.download_file(self.ast_bucket, key, ast_path):
            return False
        if meta_path is not None:
            self.download_file(self.ast_bucket, f"{self.project_id}/{cache_key}.ast.meta", meta_path)
        return True

    def upload_async(self, worker, *args, **kwargs) -> None:
        thread = threading.Thread(target=worker, args=args, kwargs=kwargs, daemon=True)
        thread.start()

    @classmethod
    def from_env(cls, project_id: str, cache_root: Path) -> "ArtStorage":
        local_root = Path(os.environ.get("ART_LOCAL_ROOT", str(cache_root / "art")))
        return cls(
            project_id=project_id,
            local_root=local_root,
            ast_bucket=os.environ.get("S3_AST_BUCKET", "ast-snapshots"),
            results_bucket=os.environ.get("S3_RESULTS_BUCKET", "parse-results"),
            endpoint_url=os.environ.get("S3_ENDPOINT_URL"),
            access_key=os.environ.get("S3_ACCESS_KEY"),
            secret_key=os.environ.get("S3_SECRET_KEY"),
            region=os.environ.get("S3_REGION", "us-east-1"),
        )