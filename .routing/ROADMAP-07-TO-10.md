# Pino 0.7 → 1.0 Roadmap — Batteries-Included, Zero-Install Singularity

> **Core Philosophy:** Minimalist, beautiful, zero-boilerplate, zero-bureaucracy, zero-install native performance. One `pino` binary ships everything a developer or agent needs — opt-in at zero byte cost when unused (`0` bytes in binary, `0` external installers, `<= 750` LOC per module).

---

## Completed Foundation (`main` @ `b2f8eff`)
- **Native self-hosted compiler (`self-host/`):** beats frozen C# on 4/4 benchmarks (even with FTLC!), `D-200` directory modules (`<= 652` LOC), `D-198` concurrency (`spawn`/`Channel` + `try_recv`/`recv_timeout`), `D-201` compile-time `@@JSON` (direct-to-slot flat decode), `D-202` concurrent HTTP worker pool, `D-203` `STD::<Module>`, `D-204` bitwise & binary TCP, `D-205` native `pino sql` (`gen` Mode A, `pull`, `migrate`, `check`).
- **8 pure-Pino `STD::` modules (0 C FFI):** `STD::REST`, `STD::MySQL`, `STD::Redis`, `STD::WS`, `STD::JWT`, `STD::Env`, `STD::Log`, `STD::Cache` (LRU+TTL+tags, rate limiter, idempotency store).
- **100% modularized C99 runtime (`runtime-re/`):** `<= 705` LOC across all 57 `.c`/`.inc` files, Win32 thread-init race hardened, **3,401,728** checks (`allocs == frees`), `0` warnings on GCC 16 & TCC 0.9.27.
- **Idle-host Pino vs Go 1.27.1 (`b2f8eff`, 378k reqs, 0 errors):**
  - **Pino-FTLC:** `668 ms` build (`11.7×` faster), `673 KB` bin (`9.9×` smaller), `6.59 MB` RSS (`7.9×` less), **`46,326` GET / `28,325` POST RPS**, `p99 0.254 ms`.
  - **Pino-GCC:** `519 KB` bin (`12.8×` smaller), `6.33 MB` RSS (`8.2×` less), **`31,634` GET / `28,969` POST RPS**, `p99 0.342 ms`.
  - **Go 1.27.1:** `7,814 ms` build, `6,661 KB` bin, `51.75 MB` RSS, `31,261` GET / `25,022` POST RPS, `p99 0.585 ms`.

---

## Fase 1 — Complete Production Backend (Olas 9–10)
1. **`206a` + `206b` Native Opt-In TLS (`PINO_TLS`, `D-206`):**
   - `206a` (`runtime-re/`): opt-in `pino_tls.{h,c}` (`PINO_TLS`, `0` bytes when unused) using native Win32 **SChannel** (`secur32`/`crypt32`, TCC-compatible via `.def`/dynamic load, zero OpenSSL installer needed on Windows!) and POSIX **OpenSSL** (`libssl`/`libcrypto` on Linux/macOS): client `TLSStream` (`connect`, `upgrade_tcp` for StartTLS/MySQL/Postgres, `read_bytes`/`write_bytes`, SNI + OS root-store certificate verification) + `https://` in `pino_http_request`/`pino_http_get`.
   - `206b` (`self-host/` + `spec/`): `D-206` spec + wire `TLSStream` (`tls_connect`, `tls_upgrade`) & `https://` into `self-host/`, conditional `-DPINO_TLS` emission (`stage2.c` stays 0-TLS!), and enable full `caching_sha2_password` over TLS in `STD::MySQL`.
2. **`202e` `self-host/` Speed & Ergonomics Pass 10 (Close `FRICTION.md`):**
   - Split/parallelize `codegen_test.pino` (`42 s` → `~12 s`, dropping full FTLC bootstrap from `67 s` to `~35 s`!).
   - Native checked `bytes_to_string(b []byte) Result[string, string]` builtin (single UTF-8 check + bulk copy, removing duplicate UTF-8/StringBuilder passes in `STD::Redis`, `STD::WS`, `STD::Postgres`, `STD::MySQL`).
   - `sh_probe` reuse (`k in m` followed by `m[k]`), skip unused `SjEvent` readers on flat-only `@@JSON` programs, 1.5× map growth when tombstones exist, and direct `Driver`↔`MCP` payload helper.
3. **`201m` Runtime C99 Perf Pass 22 (Zero-Copy HTTP Parser & Contiguous Header Formatter):**
   - In-place `decode()` header parsing directly from `in->bytes` (skipping the 32 KiB stack `line[]` `memcpy` on normal buffered requests), contiguous single-check header writes in `format_headers()`, `k_http_char` in `authority()`, conditional lowercase writeback in `header()`, static 500 in `pino_http_write_response`, and `named_len` in `pino_http_encode_request`.
4. **`201b` Embedded Opt-In SQLite3 (`PINO_SQLITE`) & `STD::SQLite`:**
   - Zero-setup local SQL engine (`WAL` mode, busy timeout, prepared statements, scoped transactions + savepoints, `0` bytes when unused) + `pino sql pull sqlite://...`.

---

## Fase 2 — Real-World Engineering Ecosystem (Olas 11–12)
5. **`211` `STD::Postgres` (100% Pure-Pino PostgreSQL v3 Wire Driver, 0 `libpq`, 0 C FFI):**
   - `StartupMessage`, `SSLRequest` (`TLSStream` upgrade!), `SCRAM-SHA-256` (reusing our `HMAC-SHA256` + `Base64` + `PBKDF2`), `Extended Query` (`Parse`/`Bind`/`Execute`, SQLi-proof), `LISTEN`/`NOTIFY`, scoped `transaction()` + savepoints, `LocalPool`/`SharedPool`, and `postgres://` support in `pino sql gen/pull/migrate`.
6. **`212` Pure-Pino Go-Style Stdlib Batteries (`0` C FFI):**
   - **`STD::TOML`** (full TOML parser/serializer — also powers `pino.toml` workspaces!).
   - **`STD::CSV`** (RFC 4180 streaming reader/writer + typed `@@JSON`-style row helpers).
   - **`STD::S3`** (AWS SigV4 client for S3 / Cloudflare R2 / MinIO built purely on `SHA-256`, `HMAC-SHA256`, `ISO-8601`, `HTTP`/`HTTPS`).
   - **`STD::CLI`** (declarative typed flags/subcommands + `--help` generator) & **`STD::Metrics` (Amrita)** (OpenMetrics `/metrics` + trace-ID middleware for `STD::REST`).
   - **`STD::Compression`** (pure-Pino or tiny opt-in `deflate`/`gzip` for HTTP compression & archives).
7. **`213` Pino Workspaces (`pino.toml` Monorepos, `D-207`):**
   - Declarative root `pino.toml` (`[workspace] members = ["services/*", "libs/*"]`) + `[package]` manifests, cross-member imports (`import Shared::Auth`), `pino check|test|fmt --workspace`, and multi-package workspace-aware LSP parse cache.

---

## Fase 3 — Desktop Killer, AI Agents, Systems & Data Science (Olas 13–15)
8. **`214` Romdeau (`STD::Desktop` — Electron / Tauri / Wails Killer):**
   - Tiny opt-in `PINO_WEBVIEW` C99 shim (`WebView2` on Windows, `WKWebView` on macOS, `WebKitGTK` on Linux) + `embed_dir("web/")` static binary asset bundling + compile-time typed `@@JSON` IPC bindings (`app:bind("save", handler)`). Target: `~700 KB` binary, `~40 ms` startup, `~20 MB` RAM, zero Node/Rust/Electron.
9. **`215` AutoReiv (`STD::SSE` + `STD::AI` + Native MCP SDK) & ProxyOne (`STD::Jobs` / `STD::Cron`):**
   - Server-Sent Events streaming in `STD::REST` & HTTP client, typed LLM streaming + tool-calling over `@@JSON`, 20-line MCP servers, and distributed background job queues with exponential backoff, idempotency, DLQ, and cron scheduling over `STD::Redis`/`SQL`.
10. **`216` Daedalus & Centzon Foundations (`i32`/`u32`/`u64`/`f32`/`f16` + `STD::Math`/`STD::Tensor` + `Cogito` Load/Bench):**
    - Keep `int` (`i64`) and `float` (`f64`) as clean application defaults; add explicit fixed-width systems/data types (`i32`, `u32`, `u64`, `f32` native C99; `f16` compact `uint16_t` storage promoted to `f32` compute for 100% TCC compatibility) powering `STD::Tensor`, `STD::Stats`, and `Centzon` 2D/3D ECS (`Pool[T]`/`Handle[T]`).
    - Built-in `Cogito` load-testing & benchmarking (`STD::Bench` / `pino bench`).
11. **`217` Minimalist `extern "C"` FFI (Final Escape Hatch):**
    - Clean, explicit `extern "C"` with opaque `RawPtr` + `[]byte` buffers (no C preprocessor/macros) for CUDA, Vulkan, SDL3, and legacy C SDKs once the batteries-included stdlib stands on its own.
