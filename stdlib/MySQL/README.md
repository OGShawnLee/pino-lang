# MySQL

A pure-Pino MySQL 8.0 client for the native compiler. It speaks the classic TCP protocol and needs no client library. Import selected names from `STD::MySQL` or use `import STD::MySQL` and qualified names.

## Quickstart

```pino
from STD::MySQL import Config, Conn, MySQLError, Param, QueryResult, connect

fn lookup(c Conn, id int) Result[QueryResult, MySQLError] {
  return c:query_params("SELECT name FROM users WHERE id = ?", [Param::Int(id)])
}

fn main {
  val cfg = Config {
    addr: "127.0.0.1:3306",
    user: "app",
    password: env("DB_PASSWORD"):unwrap_or(""),
    database: "shop"
  }
  val c = connect(cfg) or { panic(str(err)) }
  val result = lookup(c, 42)
  c:close()
  val users = result or { panic(str(err)) }
  for row in users:rows {
    if not row:is_null(0):unwrap() { println(row:get_string_by_name("name"):unwrap()) }
  }
}
```

The driver negotiates UTF-8 (`utf8mb4`), MySQL 4.1 protocol capabilities and optional EOF suppression. It supports `mysql_native_password`, `caching_sha2_password` and server-requested switches between them. **Plain TCP is unencrypted.** Use a trusted local connection or a protected tunnel. Plain `connect`, `from_stream` and the pools reject TLS configurations and return `MySQLError::Auth` if a server requests full SHA-2 authentication.

## TLS connections

Use `mysqls://app:password@db.example.com/shop` or `mysql://app:password@db.example.com/shop?tls=true` with percent-encoded credentials and database names. The default port is 3306. Supply a host matching the server certificate.

```pino
from STD::MySQL import parse_url, connect_tls, Param

fn main {
  val cfg = parse_url(env("PINO_MYSQL_TLS_URL"):unwrap()):unwrap()
  val c = connect_tls(cfg) or { panic(str(err)) }
  val reply = c:query_params("SELECT CAST(? AS SIGNED)", [Param::Int(42)])
  c:close()
  println(reply:unwrap():rows[0]:get_int(0):unwrap())
}
```

`connect_tls(cfg)` always requires TLS, including for a manually built `Config`. It checks `CLIENT_SSL`, sends SSLRequest and verifies the certificate and hostname before sending the login response. On a `caching_sha2_password` cache miss it sends the NUL-terminated password inside the verified TLS stream. There is no plaintext fallback. Plain callers have no TLS runtime dependency.

`TLSConn` supports `ping`, `query`, `query_params`, `exec`, `prepare` and `close`. Reuse a `TLSStmt` as shown below for a plain statement. For transactions call `begin()` or `begin_with(level)` and finish the returned `TLSTx` with `commit()` or `rollback()`. The callback and pool examples below use plain connections.

`ping()` checks the connection. `close()` sends QUIT and closes the socket. Copies of a connection, its statements and its transactions share the socket and session state. Keep them on one thread. A server ERR carries `MySQLError::Server(code, sqlstate, message)`. Transport and malformed-packet failures invalidate the connection. Avoid retrying a write whose outcome is unknown.

## Queries and prepared statements

Use `query(sql)` for fixed SQL. Pass values through `?` placeholders and `Param` for user input. The prepared path sends SQL once and binds values separately in binary, including NUL and quote bytes. Placeholders represent values only. Choose table and column names from application-controlled identifiers.

```pino
fn update_name(c Conn, id int, name string) Result[QueryResult, MySQLError] {
  val stmt = c:prepare("UPDATE users SET name = ? WHERE id = ?")?
  val result = stmt:exec([Param::Text(name), Param::Int(id)])
  stmt:close()?
  return result
}
```

- Reuse a statement with `stmt:query(params)` or `stmt:exec(params)`. Close it before returning its connection. `query_params(sql, params)` handles prepare, execute and close in one call. `exec(sql, params)` uses the text protocol when the parameter vector is empty.
- Parameters support `Null`, signed 64-bit `Int`, finite `Float`, `Bool`, `Text` and `Bytes`.
- Results retain `columns`, `rows`, `affected_rows` and `last_insert_id`. Each row has `get_int`, `get_float`, `get_string`, `get_bytes` and `is_null` by zero-based index, plus corresponding `_by_name` methods. Names match the first exact column label. All return a result. Invalid indexes, unknown names and mismatches return `TypeMismatch`.
- DECIMAL values preserve precision as text. Binary strings and BLOBs use bytes. Integers must fit a Pino `int`. Binary temporal values are unsupported. Cast them to CHAR in SQL. Queries buffer one result set in memory. Multiple results, LOCAL INFILE and compression are unsupported.
- Safety limits on `Config`: pre-auth handshake/auth frames are capped at 64 KiB, post-auth packets default to `max_packet_bytes = 16777216` (16 MiB, advertised in the handshake response), upfront read reserves are capped at 64 KiB, and buffered result sets default to `max_rows = 100000` and `max_result_bytes = 67108864` (64 MiB).

## Transactions

```pino
from STD::MySQL import IsolationLevel, Tx

fn adjust(tx Tx) Result[void, MySQLError] {
  tx:savepoint("before_adjust")?
  tx:exec("UPDATE stock SET qty = qty - 1 WHERE id = ?", [Param::Int(7)])?
  tx:release_savepoint("before_adjust")?
  return Result::Success
}

fn reserve(c Conn) Result[void, MySQLError] {
  return c:transaction_with(IsolationLevel::Serializable, adjust)
}
```

`transaction(body)` uses the server's isolation level. `transaction_with` accepts `ReadCommitted`, `RepeatableRead` or `Serializable`. Return success to commit or failure to roll back. A failed rollback discards the connection. For explicit control, use `begin()` or `begin_with(level)` and finish the returned `Tx` once with `commit()` or `rollback()`. Savepoints, including `rollback_to(name)`, accept only `[A-Za-z0-9_]+`.

Use transactional tables and statements. Avoid implicit commits such as DDL and explicit transaction control inside callbacks and batches. Pools retain session settings across borrows.

## LocalPool

Create one mutable pool per thread, for example inside each `STD::REST` worker's factory. Keep that instance in the worker's handler and close it when the worker finishes. Size the total socket budget across all workers.

```pino
from STD::MySQL import LocalPool, PoolConfig

fn local_example(cfg Config) Result[QueryResult, MySQLError] {
  var pool = LocalPool::new(PoolConfig { config: cfg, max_open: 2, max_idle: 1 })
  val result = pool:query_params("SELECT name FROM users WHERE id = ?", [Param::Int(42)])
  pool:close()
  return result
}
```

`query`, `query_params`, `exec`, `transaction` and `transaction_with` manage the borrow. Manual callers use `acquire()` followed by `release(c)` or `discard(c)`. Keep a single pool owner and avoid copying it. The local pool fails immediately with `PoolTimeout` when all slots are in use. It checks idle sockets with PING by default, rolls back unfinished transactions and discards broken sockets or connections with unclosed statements. Returning a connection invalidates the borrowed handle. `stats()` reports `open` and `idle`. `close()` closes idle and outstanding sockets.

## SharedPool

```pino
from STD::MySQL import SharedPool, Statement

fn shared_example(cfg Config) Result[void, MySQLError] {
  val options = PoolConfig { config: cfg, max_open: 2, max_idle: 2, acquire_timeout_ms: 500 }
  return SharedPool::run(options, fn (pool SharedPool) {
    val permits = pool:permits
    val requests = pool:requests
    val replies = pool:replies
    val timeout = pool:timeout_ms
    val reader = spawn fn {
      val client = SharedPool { permits: permits, requests: requests, replies: replies, timeout_ms: timeout }
      return client:query("SELECT 1")
    }
    val batch = pool:exec_tx([
      Statement { sql: "UPDATE stock SET qty = qty - 1 WHERE id = ?", params: [Param::Int(7)] },
      Statement { sql: "INSERT INTO orders(item) VALUES (?)", params: [Param::Int(7)] }
    ])
    val read = reader:join()
    pool:shutdown()
    if batch is Result::Failure or read is Result::Failure { println("A database operation failed.") }
  })
}
```

`SharedPool::run` scopes 1 to 128 dedicated worker tasks so Pino can join them in their declaring blocks. Each worker opens its own connection on demand. Pino permits direct channel captures only. Copy the three channel bindings into each caller as shown and leave their contents to the pool. Sockets stay on their owning threads.

At most `max_open` operations can be outstanding. `acquire_timeout_ms` bounds the wait for admission. A timeout means no request was submitted. Once accepted, a request waits for its database response. `exec_tx` pins all statements to one worker, commits and returns the total affected row count on success, or rolls back on the first failure. Call `shutdown()` on the owner to stop admission, drain accepted requests and wait for socket closure. Returning from the callback also shuts down the pool and joins all workers.

## Tests

```powershell
$env:PINO_FAIL_ON_LEAK = '1'
pino fmt --check stdlib/MySQL
pino test stdlib/MySQL/mysql_test.pino --cc ftlc --unity --strict --check-memory
```

Default tests use ephemeral loopback listeners. A nonempty `PINO_MYSQL_URL` opts into a live `SELECT 1 + 1` and a prepared integer round trip. Use `mysql://user:pass@host:port/db` with percent-encoded credentials and database name. Leave the variable unset to skip the live connection.

Run `pino test stdlib/MySQL/mysql_tls_test.pino --check-memory --strict` for offline TLS negotiation and password encoding tests. Set `PINO_MYSQL_TLS_URL` to include live queries, a prepared statement and read-only transactions.
