# Pino 0.6/0.7 Production Roadmap — Olas 6 → 10 (Operation Mega-Mog Go)

Every wave is explicitly engineered around the 8 production distributed-systems pillars:
1. **Race conditions** — compile-time isolation (`D-198` snapshots, `D-202` checked HTTP pools) + multi-worker stress tests + ASan/UBSan/TSan CI.
2. **Idempotency** — `Idempotency-Key` middleware (`409` on payload mismatch, cached replay), idempotent checksummed SQL migrations, transactional outbox.
3. **Rate limiting** — token-bucket / sliding-window middleware (`429 Too Many Requests` + `Retry-After` / `X-RateLimit-*`), local actor & distributed Redis.
4. **Cache invalidation** — bounded LRU + TTL + prefix/tag/generation invalidation (`STD::Cache` + `STD::Redis`).
5. **Database transactions** — scoped `transaction(...)` with automatic rollback on `Result::Failure`, isolation levels, savepoints, deadlock-safe error codes.
6. **Connection pooling** — bounded `Channel` pool with `recv_timeout(ms)`, broken-socket eviction, `COM_PING` health validation, leak-free shutdown.
7. **Message queues** — bounded FIFO `Channel[T]` backpressure + `STD::Redis` queues/streams + transactional outbox pattern.
8. **CI/CD pipelines** — automated GitHub Actions gates (`runtime-re` ASan/UBSan, `self-host` triple bootstrap + `stdlib` suites, `pino fmt --check`, `pino sql check`, `SpecLintTests`).

---

## Wave Plan

### Ola 6 — `STD::` Stdlib Foundation & Binary Primitives *(in progress)*
- **`196` (DONE `7cb0ef1`):** `D-203` `STD::<Module>` (`Parser`/`AST`/`Modules`/`Checker`/`LSP`), normalized `stdlib/REST/`, `examples/rest/receipt_service.pino`, `benchmarks/rest/main.pino`, synced `~/.pino/stdlib/`.
- **`197` (DONE `9ee75be`):** Normative `D-203` & `D-204` specs + `spec/rules.json` (`732` rules).
- **`199` (DONE `2d62415`):** `pino_executable_path()`, SWAR JSON string escape, shared `pino_format_f64_buf`, heap `ReOutBuf` `seal_ascii`, dynamic `ReDfa.hash_slots`.
- **`198` (RUNNING, Astra High):** `D-204` bitwise (`& | ^ ~ << >>`, compound ops, safe bounds-checked shifts), `TCPStream:read_bytes`/`write_bytes`, `byte` match patterns.
- **`201a` (RUNNING, Helium High):** Runtime C99 `HMAC-SHA256`, `Base64url`, `random_bytes`, `constant_time_eq`, `pino_chan_try_recv`/`pino_chan_recv_timeout`, Perf Pass 12.

### Ola 7 — Wire New Builtins, `STD::MySQL` (Pool + Transactions), Embedded SQLite & Perf Pass 6
- **`200a` (Astra High, `self-host/`):** Wire `executable_path()` (cutting installed `STD::` lookup `839 ms -> <1 ms`), `hmac_sha256*`, `base64url_*`, `random_bytes`, `constant_time_eq`, `Channel:try_recv()` & `Channel:recv_timeout(ms)` into `self-host/` + `Checker/http_pool.pino` free-function fix (removing `ensure_listen_with_site()`).
- **`200b` (Astra High, `stdlib/MySQL/`):** 100% pure-Pino MySQL 8.0 wire driver over `TCPStream:read_bytes`/`write_bytes` + bitwise + `sha256`: `HandshakeV10`, `mysql_native_password` & `caching_sha2_password`, `COM_QUERY`, `COM_PING`, `COM_STMT_PREPARE`/`EXECUTE`, **scoped `transaction()` with auto-rollback + isolation levels + savepoints**, **bounded `Pool` over `Channel:recv_timeout` with health-check eviction & clean shutdown**, deterministic mock-TCP loopback suite + opt-in live `PINO_MYSQL_URL` test against local `MySQL80`.
- **`201b` (parallel, Astra High, `runtime-re/` + `self-host/`):** Embedded opt-in SQLite3 engine (`WAL` mode, busy timeout, prepared statements, scoped transactions + savepoints, zero `cgo`/FFI overhead, 0 bytes when unused).
- **`202` (parallel, Helium XHigh, `self-host/` + `stdlib/REST/`):** Perf Pass 6 — parallelize `codegen_test` with `spawn`/`Channel` (bootstrap `< 25 s`), direct callback-to-slot streaming JSON decode (pushing `POST` JSON REST past `55k+ RPS`!), single-borrowed `RouteBuild` in `stdlib/REST/compiler.pino`, fused target scan in `stdlib/REST/query.pino`.

### Ola 8 — Native `pino sql` (`gen` Mode A + `pull` + Goose `migrate`) & Production Patterns
- **`203` (Astra High, design + `D-205`):** Normative spec for `pino sql` (`gen` Mode A `modules/DB/<domain>.pino` from `db/schema/*.sql` + `db/queries/*.sql`, `pull` introspection from live MySQL/SQLite, `migrate up|down|status|create` Goose-style `-- +pino Up`/`-- +pino Down` with `_pino_migrations` checksums & lock, `pino sql check` CI drift gate).
- **`204` (Astra High, `self-host/`):** Implement `self-host/modules/SQL/` (`D-200` directory module, each `<= 600` LOC) + CLI wiring `pino sql {gen,check,pull,migrate}` in `Driver.pino`.
- **`205` (Astra High, `examples/rest/` + `stdlib/REST/`):** Production-grade `examples/rest/receipt_service_db/` (DDD multi-file `db/schema/`, `db/queries/`, `db/migrations/`, `STD::REST` + **`Idempotency-Key` middleware** + **`rate_limit` middleware** + **transactional outbox queue** + `STD::MySQL` / `STD::SQLite`).

### Ola 9 — Security, Caching, Queues, TLS & Production Batteries
- **`206` (Astra High, `runtime-re/` + `self-host/`):** Native TLS (`https://`) in `http_get`/`http_request` (Win32 SChannel / Linux OpenSSL, opt-in `PINO_TLS`).
- **`207a` (parallel, Helium High, `stdlib/`):** **`STD::JWT`** (`HS256` typed claims via `@@JSON`, `exp`/`nbf`, `STD::REST` auth middleware, `PBKDF2-HMAC-SHA256`), **`STD::Env`** (`.env` + typed config), **`STD::Log`** (structured JSON over `eprint_line_sync`).
- **`207b` (parallel, Astra High, `stdlib/`):** **`STD::Cache`** (bounded LRU + TTL + prefix/tag/generation invalidation) + **`STD::Redis`** (RESP2/RESP3 pure-Pino client: `GET`/`SET EX`/`DEL`/`INCR`, distributed rate-limiting, cache invalidation, `LPUSH`/`BRPOP`/`XADD`/`XREAD` message queues over mock TCP + opt-in live `PINO_REDIS_URL`).

### Ola 10 — CI/CD Pipelines, Real-Time & Pino vs Go Showdown
- **`208` (Astra Medium, `.github/workflows/`):** Full CI/CD pipeline upgrade — Linux ASan/UBSan across all `runtime-re/` suites (threads, HTTP pool, crypto, timed channels, SQLite), `self-host` bootstrap + `stdlib` test suites, `pino fmt --check`, `pino sql check` drift gate, `SpecLintTests`.
- **`209` (Astra High, `stdlib/WS/` + `benchmarks/`):** Pure-Pino RFC 6455 WebSockets (`STD::WS`) + head-to-head **Pino vs Go** microservice benchmark (`REST` + `JSON` + rate-limit + cache + DB transaction) + final GCC `--opt high` release promotion!
