import os
import time
from fastapi import HTTPException, Request, status


class TokenBucketLimiter:
    def __init__(self, rate: float, capacity: float):
        """
        rate: tokens added per second
        capacity: max tokens in the bucket
        """
        self.rate = rate
        self.capacity = capacity
        self.buckets = {}  # key: (tokens, last_update_time)

    def _allow(self, key: str) -> bool:
        now = time.time()
        tokens, last_update = self.buckets.get(key, (self.capacity, now))

        # Calculate new tokens
        elapsed = now - last_update
        tokens = min(self.capacity, tokens + elapsed * self.rate)

        if tokens >= 1.0:
            self.buckets[key] = (tokens - 1.0, now)
            return True
        else:
            self.buckets[key] = (tokens, now)
            return False


# Default: 5 requests per second, capacity 20
rate_val = float(os.environ.get("RATE_LIMIT_TOKENS_PER_SEC", "5.0"))
capacity_val = float(os.environ.get("RATE_LIMIT_BURST_CAPACITY", "20.0"))
rate_limit_enabled = os.environ.get("ENABLE_RATE_LIMIT", "true").lower() in ("1", "true", "yes")

limiter = TokenBucketLimiter(rate=rate_val, capacity=capacity_val)


async def check_rate_limit(request: Request) -> None:
    if not rate_limit_enabled:
        return

    # Limiting by client host IP
    client_ip = request.client.host if request.client else "unknown"

    if not limiter._allow(client_ip):
        raise HTTPException(
            status_code=status.HTTP_429_TOO_MANY_REQUESTS,
            detail="Rate limit exceeded. Please wait before retrying.",
        )
