# Cache

Bounded, in-memory LRU storage, rate limits and idempotency keys. Keep each mutable instance under one owner and supply nondecreasing timestamps in milliseconds, usually from `monotonic_ms()`. Separate workers and processes have separate state. For shared decisions, serialize access through one owner or use a shared store.

## Cache and invalidation

```pino
from STD::Cache import LRUCache

fn main {
  var cache = LRUCache::new(512)
  val now = monotonic_ms()
  cache:set_tagged("user:7", "Ada", 30000, ["users", "team:2"], now)
  val name = cache:get("user:7", now) or { yield "unknown" }
  println(name, cache:invalidate_tag("team:2"))
}
```

`set(key, value, ttl_ms, now_ms)` replaces the value and clears old tags. `set_tagged` replaces both. A nonpositive TTL removes the entry. A nonpositive capacity disables storage. A hit promotes the key without extending its deadline. Entries expire exactly at the deadline. Reads remove expired entries lazily. Call `sweep_expired(now_ms)` to reclaim all expired entries.

The cache uses a key index and doubly linked slots for amortized constant-time lookups, updates and LRU eviction. The index periodically drops removed keys. `invalidate(key)` reports whether the key existed. `invalidate_prefix(prefix)`, `invalidate_tag(tag)` and `sweep_expired(now_ms)` scan live slots and return the number removed. Tags match exactly. `len()` includes expired entries awaiting removal.

`stats()` reports hits, misses, capacity evictions and explicit invalidations. Expiration counts separately from eviction and invalidation. `clear()` counts removed entries as invalidations and preserves cumulative statistics.

## Rate limits

```pino
from STD::Cache import TokenBucket, RateLimiter

fn main {
  var burst = TokenBucket::new(20, 5)
  var clients = RateLimiter::new(10000, 60, 60000)
  val now = monotonic_ms()
  val decision = clients:allow("customer-7", now)
  if decision:allowed and burst:allow(now):allowed { println("accepted") }
}
```

- A token bucket starts full. Each allowed call consumes one token. Integer arithmetic retains fractional refill credit. Zero refill allows only the starting burst.
- Each client key gets a fixed window starting on its first request. Rejected requests leave the deadline unchanged. When `max_keys` is reached, a new key replaces the least recently used key. A returning evicted key gets a fresh window. Use bounded, normalized keys and a separate global limit when needed.
- `RateDecision` gives `allowed`, whole tokens or requests `remaining`, the configured `limit`, and `retry_after_ms` rounded up. A zero wait means success or no scheduled refill. Nonpositive key capacity, limit or window denies requests.

## Idempotency

```pino
from STD::Cache import IdempotencyStore, IdemDecision

fn main {
  var store = IdempotencyStore::new(1000, 300000)
  val key = "account-7:create-order:request-42"
  val hash = sha256_str("request body")
  match store:begin(key, hash, monotonic_ms()) {
    when IdemDecision::Proceed {
      store:complete(key, 201, "created", "text/plain", monotonic_ms())
    }
    when IdemDecision::Replay(status, body, content_type) { println(status, body, content_type) }
    when IdemDecision::InFlight { println("409 Conflict") }
    when IdemDecision::PayloadMismatch { println("422 Unprocessable Content") }
  }
}
```

Scope each key to the principal and operation. Hash the complete request representation. Only `Proceed` authorizes execution. Use `complete` to save the response for a fresh TTL or `abort(key)` to release an active reservation after a retryable failure. Aborting a completed key leaves its replay intact.

The oldest completed response by access time is evicted first. If every slot is pending, `begin` returns `InFlight` until space becomes available. Zero capacity or a nonpositive TTL also fails closed. Choose a TTL longer than the maximum execution time. Completion and abort identify requests by key alone, so an expired handler must never finalize a later reservation. Entries are bounded by count. Limit key, tag and body sizes separately. Eviction, expiry and restart all end replay protection.

Run `pino test stdlib/Cache/cache_test.pino --strict --cc ftlc --unity --check-memory`.
