# Redis

`STD::Redis` is a pure-Pino client for Redis over TCP. It uses the native Pino compiler and requires no Redis client library.

## Connect and use a cache

```pino
from STD::Redis import Config, Conn, RedisError, connect

fn cache(c Conn) Result[void, RedisError] {
  c:set_ex("profile:42", "Ada", 60)?
  val name = c:get("profile:42")?
  if name is Option::Some(value) { println(value) }
  return Result::Success
}

fn main {
  val cfg = Config { password: env("REDIS_PASSWORD"):unwrap_or("") }
  val c = connect(cfg) or { panic(str(err)) }
  val result = cache(c)
  c:close()
  result or { panic(str(err)) }
}
```

`Config {}` connects to `127.0.0.1:6379` and database 0. Set `host`, `port`, `username`, `password` and `db` as needed. The client sends password-only or ACL `AUTH` when configured, followed by `SELECT` for a nonzero database. **TCP is unencrypted, including credentials.** Use a trusted network or a protected tunnel.

Keep a connection on one thread. Copies share the socket, unread data and close state. Check it with `ping()` and call `close()` when finished. An I/O or framing failure closes the connection. A write might have reached Redis even if its reply was lost.

## TLS connections

Use `connect_tls(url)` with a `rediss://` URL such as `rediss://app:password@cache.example.com:6380/2`. The default port is 6379 and the default database is 0. Percent-encode reserved characters in credentials. Use `rediss://:password@host` for password-only authentication.

```pino
from STD::Redis import connect_tls

fn main {
  val c = connect_tls(env("PINO_REDIS_TLS_URL"):unwrap()) or { panic(str(err)) }
  val replies = c:pipeline([["PING"], ["GET", "profile:42"]])
  c:close()
  println(str(replies:unwrap()))
}
```

The driver verifies the server certificate and hostname before sending AUTH or SELECT. `parse_url` accepts both `redis://` and `rediss://` and sets `Config:tls` for the latter. Plain `connect` and the pools reject encrypted configurations. Plain callers have no TLS runtime dependency.

`TLSConn` exposes `command` (also `cmd`), `cmd_bytes`, `pipeline`, `ping`, `get`, `set`, `set_ex`, `set_nx_px`, `del` and `close`. The RESP2 and RESP3 reply rules below apply to both transports. The queue, subscription and pool examples use plain connections.

## Commands and replies

Use `c:cmd(["GET", "key"])` for one command and `c:cmd_bytes(["ECHO":bytes(), data])` for arbitrary bytes. A single command converts a Redis error into `RedisError::Server`. A pipeline sends one buffer, reads every reply in order and keeps individual `Reply::Error` values in place. A pipeline provides no transaction isolation.

```pino
val results = c:pipeline([["SET", "k", "v"], ["GET", "k"], ["TTL", "k"]]):unwrap()
```

Connections start in RESP2. Use `c:cmd(["HELLO", "3"])` to switch a dedicated connection to RESP3. Use commands that produce one reply each. Use the subscription methods for Pub/Sub. Unsolicited client tracking pushes and commands that disable replies are unsupported.

| Wire value | Pino value |
| --- | --- |
| Simple string, double or big number | `Reply::Simple` with the original text |
| Error or blob error | `Reply::Error` |
| Integer or boolean | `Reply::Int` or `Reply::Bool` |
| Bulk or verbatim string | `Reply::Bulk` for valid UTF-8 including NUL, otherwise `Reply::Bytes` |
| Null bulk, null array or RESP3 null | `Reply::Null` |
| Array, set or push | `Reply::Array` in wire order |
| Map | `Reply::Array` of alternating keys and values |

`encode_command` and `encode_bytes_command` return raw frames. A mutable `RespReader { stream: stream }` retains unread bytes across `read()` calls. It consumes attributes before returning the associated value and accepts streamed blobs and aggregates. It limits lines to 64 KiB, nesting to 64 levels, and enforces a global per-reply budget (`max_reply_bytes = 16777216`, `max_reply_nodes = 100000`). `Config` also bounds `SCAN` iterations (`max_scan_pages = 10000`) and queued Pub/Sub messages received during subscription acknowledgements (`max_pending = 10000`).

## Cache and rate limits

- `get` returns an optional string. `mget(keys)` preserves missing positions. Use raw commands for non-UTF-8 values. `set`, `set_ex(key, value, seconds)`, `expire`, `ttl`, `del(keys)`, `incr` and `incr_by` follow Redis semantics. TTL keeps the Redis values -1 for no expiry and -2 for missing keys.
- `set_nx_px(key, value, milliseconds)` returns true only if the atomic claim succeeds. Check ownership atomically before releasing a lock.
- `scan_prefix(prefix, count)` follows every cursor and treats glob characters in the prefix literally. Count is a hint. Redis can return duplicates. `invalidate_prefix(prefix)` deletes in groups of up to 100 and returns the number removed. An empty prefix matches the entire database. Concurrent changes can affect the scan.
- `rate_limit_fixed_window(key, limit, window_sec)` runs `INCR` and first-use `EXPIRE` atomically via `EVAL`. Use a dedicated counter key and grant the corresponding Redis permissions. The window starts on the first request. Calls beyond the limit return false and still increment the counter.

## Queues and Pub/Sub

Use `rpush(queue, value)` with `lpop(queue)` for FIFO delivery. The client also provides `lpush`, `rpop` and `llen`. `blpop(queues, timeout_sec)` returns an optional `QueueItem` containing the queue and payload. Pino TCP operations have a 30-second deadline. Keep blocking waits below that deadline, including waits for Pub/Sub messages.

`xadd(stream, "*", fields)` returns the generated ID. Pass the last processed ID to `xread(stream, last_id, count)`, starting with `"0-0"` to read from the beginning. Each `StreamEntry` contains an ID and a string map. An empty read returns an empty vector. `xlen(stream)` gives the length.

Call `subscribe(["cache"])` on a dedicated connection. Publish from another connection with `publish("cache", "profile:42")`. Read `channel` and `payload` from `next_message()`. Use `unsubscribe(channels)` for selected channels or `unsubscribe([]string)` for all. Messages arriving between acknowledgements remain queued. Ordinary commands resume after the last subscription ends.

## Pools

`LocalPool::new(PoolConfig { config: cfg })` creates a per-thread pool. Use a mutable pool and call `cmd` or `pipeline` directly, or pair `acquire()` with `release(c)` for typed methods. Use `discard(c)` to retire a socket. A returned handle is stale. The pool checks idle connections with PING by default, drops broken or session-modified connections, and returns `PoolTimeout` immediately at capacity. `close()` drains even borrowed sockets. Inspect `stats():open` and `stats():idle`.

`SharedPool::run` scopes one worker per open slot. Each worker owns its socket. Callers exchange commands and replies via bounded channels. Only the direct channel handles can cross a task boundary.

```pino
from STD::Redis import Config, PoolConfig, SharedPool

fn main {
  val cfg = PoolConfig { config: Config {}, max_open: 2, max_idle: 2, acquire_timeout_ms: 250 }
  SharedPool::run(cfg, fn (pool SharedPool) {
    val permits = pool:permits
    val requests = pool:requests
    val replies = pool:replies
    val timeout = pool:timeout_ms
    val task = spawn fn {
      val p = SharedPool { permits: permits, requests: requests, replies: replies, timeout_ms: timeout }
      return p:cmd(["PING"])
    }
    val local = pool:cmd(["PING"])
    val other = task:join()
    local:unwrap()
    other:unwrap()
  }):unwrap()
}
```

Defaults are four open and four idle connections, a 5000 ms acquisition timeout and `ping_on_borrow: true`. Shared pools accept 1 to 128 workers. A timeout occurs before submission. Once accepted, work runs to completion or an I/O error. Call `shutdown()` on the owner to stop accepting work and wait for sockets to close. Returning from the callback also shuts down the pool and joins the workers.

## Tests

Run `pino test stdlib/Redis/redis_test.pino --unity --check-memory --strict` with `PINO_FAIL_ON_LEAK=1`. The mock peers bind ephemeral IPv4 loopback ports. Set `PINO_REDIS_URL` to a URL such as `redis://user:password@127.0.0.1:6379/0` to enable an additional read-only PING and ECHO check. Percent-encode reserved characters in credentials. An unset or empty variable skips that check.

Run `pino test stdlib/Redis/redis_tls_test.pino --check-memory --strict` for offline TLS tests. Set `PINO_REDIS_TLS_URL` to include a live PING, HELLO 3 and a read-only pipeline.
