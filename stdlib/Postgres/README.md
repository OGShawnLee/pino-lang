# STD::Postgres

A pure-Pino PostgreSQL v3.0 client for the native compiler. It uses the TCP prelude and requires no PostgreSQL client library.

Use `connect_tls` for remote servers. Plain `connect`, `connect_url` and the pools send unencrypted traffic, including passwords when requested by the server. Use them only with a trusted local endpoint or protected tunnel.

Both transports support [SCRAM-SHA-256](https://www.rfc-editor.org/rfc/rfc7677.html#section-3) with a fresh nonce, 4,096 to 1,000,000 iterations and constant-time server signature verification. Cleartext (`AuthenticationCleartextPassword`) and MD5 (`AuthenticationMD5Password`) downgrades are rejected by default with `PGErrorKind::Auth`; set `PGConfig:allow_insecure_auth = true` only when explicitly opting in for a legacy endpoint on a trusted network or tunnel. The driver uses password bytes as supplied. Prepare non-ASCII passwords that require SASLprep before connecting. SCRAM channel binding is unsupported.

## TLS connections

Set `PINO_POSTGRES_TLS_URL` to a URL such as `postgresql://app@db.example.com/shop?sslmode=require`. Use the hostname on the server certificate.

```pino
from STD::Postgres import connect_tls, parse_url, PGValue

fn main {
  val cfg = parse_url(env("PINO_POSTGRES_TLS_URL"):unwrap()):unwrap()
  val c = connect_tls(cfg) or { panic(err:message) }
  val reply = c:query("SELECT $1::bigint AS answer", [PGValue::Int(42)])
  c:close()
  println(reply:unwrap():rows[0]:get_int(0):unwrap())
}
```

`connect_tls(cfg)` sends the PostgreSQL SSLRequest and verifies the certificate chain and hostname before startup. A refusal or failed handshake closes the socket. With `PGConfig:sslmode` omitted or empty, `connect_tls` requires TLS and `connect` uses plain TCP. Explicit `require` and `disable` must match the selected entry point. Plain callers have no TLS runtime dependency.

`TLSConn` supports the query, notification and ping methods below. Use `begin(iso)` and finish the returned `TLSTx` with `commit()` or `rollback()`. Keep TLS handles on their owning thread. The callback and pool examples below use plain connections.

## Connect and query

Set `PINO_POSTGRES_URL` to a URL such as `postgres://app@127.0.0.1:5432/shop?application_name=store`. Both `postgres` and `postgresql` schemes work. Percent-encode reserved characters in credentials and database names.

```pino
from STD::Postgres import connect_url, PGValue

fn main {
  val url = env("PINO_POSTGRES_URL") or { panic("Set PINO_POSTGRES_URL.") }
  val c = connect_url(url) or { panic(err:message) }
  val reply = c:query("SELECT $1::bigint AS answer", [PGValue::Int(42)])
  c:close()
  val result = reply or { panic(err:message) }
  println(result:rows[0]:get_int_by_name("answer"):unwrap())
}
```

Alternatively call `connect(PGConfig { user: "app", database: "shop" })`. Defaults are `127.0.0.1`, port 5432, an empty password, the user's database, application name `pino`, `connect_timeout_ms = 5000`, `query_timeout_ms = 30000`, `max_rows = 100000`, `max_result_bytes = 67108864`, `max_async_messages = 1024`, `max_pending_notifications = 4096` and `allow_insecure_auth = false`. The startup and per-query budgets are checked between blocking operations (set `query_timeout_ms = 0` to disable the post-login deadline). The native network deadlines apply during each call. URL options are `application_name`, `connect_timeout_ms` and `sslmode` (`disable` or `require`). Other SSL modes return a configuration error.

- Use `query_simple(sql)` for fixed SQL. For multiple commands it returns the last result. Use `query(sql, params)` for a single statement with separately bound values and `exec(sql, params)` for its affected row count. Placeholders represent values only. Keep SQL and identifiers under application control.
- `PGValue` supports `Null`, `Bool`, `Int` (bigint), `Float` (double precision), `Text` and `Bytes` (binary bytea). Cast ambiguous NULLs in SQL. Results use text format with hex bytea. Numeric, temporal and unknown types remain text.
- `PGResult` contains `columns`, `rows`, `affected_rows` and the command tag in `command`. Rows offer `is_null`, `get_int`, `get_float`, `get_bool`, `get_string` and `get_bytes` by zero-based index. Append `_by_name` for the first exact column match. Getters return a result.
- Server errors carry SQLSTATE in `PGError:code`, plus `message`, `detail` and `hint`. The driver drains to ReadyForQuery after an error. Transport errors and malformed frames invalidate the connection. Avoid retrying writes with unknown outcomes. Frames are limited to 16 MiB. Results are buffered in memory. COPY streams are unsupported.

## Transactions

```pino
from STD::Postgres import PGConn, PGTx, PGError, PGIsolation, PGValue

fn adjust(tx PGTx) Result[void, PGError] {
  tx:savepoint("before_change")?
  tx:exec("UPDATE stock SET qty = qty - 1 WHERE id = $1", [PGValue::Int(7)])?
  tx:release_savepoint("before_change")?
  return Result::Success
}

fn reserve(c PGConn) Result[void, PGError] {
  return c:transaction(PGIsolation::Serializable, adjust)
}
```

A successful callback commits. A failure rolls back and returns the original error. For manual control, use `begin(iso)` and finish the returned `PGTx` with `commit()` or `rollback()`. Use `rollback_to(name)` to recover at a savepoint. Available levels are `ReadCommitted`, `RepeatableRead` and `Serializable`.

## Notifications

Keep a dedicated connection for `listen(channel)` and `unlisten(channel)`. Publish with `notify(channel, payload)`, which binds both arguments to `pg_notify`. The driver queues notifications received during queries. `poll_notification()` returns a result containing the next `PGNotification` (pid, channel and payload) or `Option::None`. With an empty queue it makes an empty-query round trip to collect idle messages. Poll regularly to drain the queue.

## Pools

Use `PGLocalPool::new(PGPoolConfig { config: cfg })` on one thread. Call `acquire()` and `release(c)` for a dedicated lease, or use the pool's query and transaction methods. Returning a connection invalidates copies of the lease and rolls back open transactions. Listening and broken sockets are discarded. Other session settings persist. The default limits are four open and four idle sockets with ping on borrow. Call `close()` when finished.

`PGSharedPool::run(cfg, body)` scopes 1 to 128 workers. Each worker owns at most one connection. Use `query_simple`, `query`, `exec` or `exec_tx` with a batch of `PGStatement` values. The acquisition timeout (default 5,000 ms) applies before enqueueing. Shutdown drains accepted requests, closes sockets and joins workers. Keep connection and transaction handles on their owning thread.

Run `pino test stdlib/Postgres/postgres_test.pino --check-memory --strict` for offline and loopback tests. The live SELECT checks run only when `PINO_POSTGRES_URL` is set and nonempty.

Run `pino test stdlib/Postgres/postgres_tls_test.pino --check-memory --strict` for SSLRequest and handshake tests. Set `PINO_POSTGRES_TLS_URL` to include a live bound query and read-only transactions.
