# C99 Runtime (`runtime-re/`) — Agent Map

GC-free C99 reference-counting runtime linked into every program emitted by `CodeGen/C`.

## Files
- `pino_rt.h`: core types (`PinoAlloc`, `PinoRcHeader`, `PinoString`, `PinoStrBuf`, `PinoHandle`, `PinoClosure`, `PinoIfaceBox`, `PinoFrame`), atomic shims, and `pino_rc_inc`/`pino_rc_dec`.
  - `str/str_api.inc`: string, vector and builder API included by `pino_rt.h`, including `pino_str_join`.
- `pino_alloc.c`: thin hub compiling `alloc/*.inc` for the default allocator (`pino_sys_alloc`), 6-class slab free list, `-DPINO_DEBUG_RC` poisoning/quarantine/leak tracker, `-DPINO_STATS` telemetry, and `pino_frame_top`/`pino_test_mode`.
  - `alloc/alloc_core.inc`: globals/TLS/stats/OOM, 6-class slab freelist, `sys_alloc*`, `pino_sys_alloc`, and `pino_packet_*`.
  - `alloc/alloc_debug.inc`: release wrappers, `-DPINO_DEBUG_RC` live/quarantine tracker and leak report, and `PINO_THREADS` flush/run/finish.
- `pino_str.c`: thin hub compiling `str/*.inc` for UTF-8 decoding, `PinoStrBuf` allocation/sealing, `PinoString` helpers, `PinoStringBuilder`, and `PinoVec_string`.
  - `pino_str_byte_slice` checks both UTF-8 endpoints in constant time and copies the half-open byte range into an owned string (inline through 22 bytes).
  - `PinoStringBuilder` handles reserve a total byte capacity and snapshots own independent bytes.
  - `str/str_core.inc`: `PinoStrBuf` alloc/seal/free, UTF-8/SWAR helpers, slicing, copies, and concatenation (`pino_str_append_owned`).
  - `str/str_search.inc`: case mapping, trimming, substring search, replace, compare, and `pino_str_hash_long`.
  - `str/str_ryu.inc`: portable strict-C99 Ryū shortest-roundtrip IEEE-754 `f64` formatter (`ryu_format_f64_buf`).
  - `str/str_format.inc`: int/float/bool/rune/handle formatting, `PinoStringBuilder`, int/float parsing, `PinoVec_string`, and `pino_str_split`.
- `pino_io.c`: thin hub (`51` LOC) compiling `io/*.inc` for panics, console/binary stdio, streaming files, processes, lexical paths, clocks, PRNG, and sleep.
  - For binary framing, `pino_read_stdin_bytes` reads up to the requested count through EOF and `pino_write_stdout_raw` flushes exact bytes. On Windows use these before text I/O on the same stream because each switches its stream to binary mode once.
  - Opaque binary file streams share one cursor across copies; check `ok` before interpreting `has_line` or a byte length.
  - `io/io_console.inc`: panics, math shims, raw stdio, console I/O.
  - `io/io_files.inc`: args/env/exit, streaming `PinoFile` handles, whole-file text I/O.
  - `io/io_process.inc`: `pino_executable_path`, `cwd`, `temp_dir`, subprocess capture.
  - `io/io_paths_os.inc`: dir/entry ops, lexical paths, clocks, PRNG, sleep.
- `pino_encoding.h` / `pino_encoding.c`: thin hub compiling `encoding/*.inc` for strict Base64/Base64url, hexadecimal, SHA-256, HMAC, constant-time compare, RFC 3986 URL percent-encoding (`pino_url_encode`/`pino_url_decode`), RFC 4122 UUID v4 (`pino_uuid_v4`, Win32 cached `advapi32.dll` `SystemFunction036` / POSIX `/dev/urandom`, zero extra TCC `.def`/libs), and locale-/TZ-invariant ISO-8601 UTC datetime (`pino_format_iso8601`/`pino_parse_iso8601`). Enable the vectors with `-DPINO_TEST_ENCODING`. File reads and byte decoders share `PinoBytesResult`; URL decode and ISO-8601 parse use `PinoStrResult` and `PinoIntResult`. Free successful data with `pino_dealloc(pino_cur_alloc, data, (size_t)len)` and release error/value strings with `pino_str_release`.
  - `encoding/enc_base_hex_url.inc`: hex, Base64, Base64url, and RFC 3986 URL percent-encoding.
  - `encoding/enc_crypto_time.inc`: SHA-256, HMAC-SHA256, constant-time equality, OS CSPRNG / UUID v4, and ISO-8601 UTC datetime.
- `pino_numeric.h` / `pino_numeric.c` expose D-208 numeric helpers with `-DPINO_NUMERIC`. Disabled builds emit no code or data.
  - `numeric/convert.inc` packs unsigned significands with ties-to-even rounding, checks truncated integer ranges, and implements binary32 division, remainder and map keys.
  - `numeric/half.inc` widens binary16 encodings, rounds binary32 and binary64 directly to binary16, and canonicalizes binary16 map keys.
  - `numeric/format.inc` writes unsigned decimal pairs and shortest TYPE-20 binary16 and binary32 decimals into NUL-terminated buffers or inline ASCII strings.
- `pino_sqlite.h` / `pino_sqlite.c` expose the optional SQLite provider with `-DPINO_SQLITE`. Disabled builds emit no code or data.
  - `sqlite/provider.inc` checks the typed ABI, SQLite 3.51.3 minimum, thread support and the kit's `OMIT_LOAD_EXTENSION` option. Define `PINO_SQLITE_STATIC` to link the matching archive. The first successful engine stays resident. Drop owned statuses with `pino_sqlite_status_drop`.
  - `sqlite/win32.inc` loads the private `pino_sqlite3.dll` beside the executable or a caller-trusted absolute drive path. Use `pino_sqlite_provider_init_n` for UTF-8 spans to reject embedded NULs. DLL dependencies resolve only in the DLL directory and System32.
- `pino_threads.h` / `pino_threads.c` implement D-198 OS tasks and bounded FIFO channels. Define `PINO_THREADS` consistently for every translation unit and use `-pthread` on POSIX. Enable the stress suite with `PINO_TEST_THREADS`.
- `pino_net.h` / `pino_net.c` implement blocking IPv4 TCP with opaque RC handles and monotonic deadlines (thread-safe tri-state `InterlockedCompareExchange` Win32 init for `WSAStartup` and TCC `GetTickCount64` under `PINO_THREADS`). Enable the loopback suite with `-DPINO_TEST_NET`.
- `pino_tls.h` / `pino_tls.c`: opt-in (`-DPINO_TLS`; empty ISO C99 TU when undefined) TLS 1.2/1.3 client over a retained `PinoTcpStream*` (supports `pino_tls_connect`, StartTLS `pino_tls_upgrade_tcp`, deadline-aware read/receive/write, and idempotent `close_notify`). Zero changes to `pino_net.{h,c}`.
  - `tls/tls_win32.inc`: self-contained SSPI/SChannel ABI dynamically loading `secur32.dll` (tri-state atomic init under `PINO_THREADS`; zero OpenSSL, zero extra `.def`/link flags on TCC 0.9.27 & GCC 16).
  - `tls/tls_posix.inc`: OpenSSL (`TLS_client_method()`, `SSL_CTX_set_default_verify_paths()`, SNI, `SSL_set1_host`, `SSL_VERIFY_PEER`) memory-BIO pair driving `PinoTcpStream*`.
- `pino_http.h` / `pino_http.c`: thin hub compiling `http/*.inc` for HTTP/1.1 over TCP (D-197, D-202) and optional `https://` client transport under `-DPINO_TLS` (default `:443`, SNI hostname verification; returns `INVALID_REQUEST` when `!PINO_TLS`) for GET, POST, PUT, PATCH, DELETE, HEAD and OPTIONS. Client `HTTP_RESPONSE` supports RFC 9112 bounded `Transfer-Encoding: chunked` (extensions, trailers, `BODY_LIMIT`, smuggling rejection when paired with `Content-Length`, inline SSO `<= 22 B`); server `HTTP_REQUEST` still rejects `Transfer-Encoding` with `501`. The sequential reader and writer share bit 15 of the stream's leading `PinoRcHeader.flags` for a pending HEAD response. Preserve this layout and flag when changing `pino_net.c`. HEAD validates the equivalent GET body and sends only headers. The client stops after the headers even without EOF. Enable framing and loopback tests with `-DPINO_TEST_HTTP`.
  - `http/http_wire.inc`: HTTP/1.1 validation, fused header/token/lowercase parsing, cold lazy split-line fallback, contiguous header framing, and response/body codec.
  - `http/http_client.inc`: RFC 9112 chunked response decoding and sequential client/server exchanges (`pino_http_encode_request`, `pino_http_request`, `pino_http_get`, `pino_http_read_request`/`write_response`/`receive_request`).
  - `http/http_pool.inc`: `PINO_THREADS` keep-alive connection, borrowed writer, signal handlers, and D-202 worker pool.
- `pino_winsock_tcc.h` and `ws2_32.def` supply the private Win64 Winsock declarations and imports for bundled TCC. Link the absolute `.def` path with TCC or append `-lws2_32` with Windows GCC/Clang. POSIX needs neither.
- `pino_json.h` / `pino_json.c`: thin hub compiling `json/*.inc` for the strict RFC 8259 / D-196 UTF-8 JSON parser (explicit depth-64 stack, typed `PinoJsonCallbacks`, locale-invariant exact binary64 parsing) and streaming `PinoJsonWriter` sealing into `PinoString`.
  - `json/json_number.inc` keeps the Clinger fast path for binary64 and shares stack-based exact rounding across IEEE formats.
  - `json/json_target.inc` (`PINO_NUMERIC`) parses strict JSON number spans directly into i32, u32, u64, binary32 and binary16. Failed parses leave the output unchanged.
  - `json/json_parse.inc`: strict RFC 3629 UTF-8 validation, SWAR + table-driven string scanner, number scanner, and iterative parser.
  - `json/json_write.inc`: streaming compact UTF-8 JSON writer.
- `pino_regex.h` / `pino_regex.c` / `pino_casefold.h`: linear-time Thompson NFA + lazy DFA regex engine and Unicode casefolding table. `pino_regex.c` is a thin hub (`23` LOC) compiling `regex/*.inc`:
  - `regex/re_types.inc`: constants, AST/NFA/DFA types, UTF-8/ASCII helpers, character classes.
  - `regex/re_parse_1.inc` / `regex/re_parse_2.inc`: arena AST pool, escapes/classes/groups, concat/alt parser.
  - `regex/re_compile.inc`: AST simplification, static analysis, NFA compiler, ASCII byte classes.
  - `regex/re_dfa.inc`: ASCII byte-class lazy DFA, search prefilters, inner-start scan.
  - `regex/re_pike.inc`: Pike VM leftmost-first matcher and literal substring search.
  - `regex/re_api.inc`: public `pino_re_*` C API and `PinoRegex` runtime entry points.
- `tests/test_runtime.c`: single compiled C test hub (`<= 250` LOC) including modular domain suites (`<= 750` LOC each) and keeping panic/leak child cases in `test_runtime.c` so `__FILE__` stays `"test_runtime.c:"`.

### Test Suite Map (`runtime-re/tests/`)
- `test_harness.h`: shared `CHECK`/`LIT` macros, `str_is`, `run_child`, `contains`, `expect_panic`.
- `test_optional.inc` registers optional suites for the test hub. With `PINO_NUMERIC` and `PINO_TEST_NUMERIC`, `test_half.inc` checks every binary16 encoding and finite midpoint, direct rounding, checked casts, binary32 arithmetic and map keys.
- `test_sqlite_provider.inc` (`PINO_SQLITE`) checks each required export, fake engine validation, owned diagnostics and Windows loader failures offline. Keep test overrides alive until all users finish, then restore the provider with `pino_sqlite_provider_set_test_override(NULL)`.
- `test_numeric_format.inc` checks exact rounding intervals, minimality and nearest decimal selection for every finite binary16 and sampled binary32 values, plus special values, unsigned boundaries and allocation-free strings.
- `test_alloc.inc`: layout, RC, slab freelist/reclaim, panics, `-DPINO_DEBUG_RC`, and `-DPINO_STATS` tests.
- `test_str_1.inc`: core `PinoString`, UTF-8 SWAR boundary, and owned-append tests.
- `test_str_2.inc`: SSO, string hashing, formatting, byte slice/stdio helpers, and `PinoStringBuilder` tests.
- `test_str_3.inc`: single-byte SWAR split, exact capacity, separator-aware join and ASCII flags.
- `test_regex.inc`: regex matching, counting, prefilter, and error tests.
- `test_io.inc` / `test_io_streams.inc`: math, system, OS, process/temp, dir, file, clock/path, stdio child, and binary `PinoFile` stream tests.
- `test_encoding.inc` (`PINO_TEST_ENCODING`): Base64/Base64url, hex, SHA-256, HMAC, URL, UUID v4, ISO-8601, and CSPRNG vectors.
- `test_json_1.inc` / `test_json_2.inc` (`PINO_TEST_JSON`): RFC 8259 / D-196 parser sink/tests (1–8) and writer/leak tests (9–10).
- `test_json_target.inc` (`PINO_TEST_JSON` and `PINO_TEST_NUMERIC`) checks integer bounds, direct rounding at midpoints, every finite binary16 round trip and binary32/binary64 regressions.
- `test_net.inc` (`PINO_TEST_NET`): blocking IPv4 TCP socket loopback tests.
- `test_tls.inc` (`PINO_TEST_TLS`): offline TLS/StartTLS/HTTPS validation tests (and opt-in `PINO_TEST_TLS_LIVE=1` live HTTPS GET check).
- `test_http.inc` / `test_http_2.inc` (`PINO_TEST_HTTP`) / `test_http_pool.inc` (`PINO_TEST_HTTP && PINO_THREADS`): HTTP/1.1 framing/loopback, RFC 9112 chunked response & split-line fallback tests, and D-202 worker pool tests.
- `test_threads.inc` (`PINO_TEST_THREADS`): D-198 OS tasks, inline results, timed/try channel ops, and stress tests.

## Encoding & Portability Rules
- Every `.c` and `.h` file must be **UTF-8 without BOM** with **LF line endings** in git (TCC 0.9.27 rejects a UTF-8 BOM).
- Plain **C99** only: must compile cleanly with **TCC 0.9.27** and **`gcc -std=c99 -pedantic-errors -Wall -Wextra -Werror`**.
- No `<gc.h>`, no `<stdatomic.h>`, and no `__sync_*` builtins under TCC (TCC uses the inline `lock; xaddl` shim in `pino_rt.h`; GCC/Clang use `__atomic_add_fetch`).
- Preserve C99 layout assertions: `sizeof(PinoRcHeader) == 8`, `sizeof(PinoHandle) == 8`, and on 64-bit `sizeof(PinoClosure) == 16`, `sizeof(PinoString) == 24` (22-byte SSO with byte-23 tag; `{0}` is a valid empty string).

## Allocator (`pino_alloc.c`)
- In non-debug, non-ASan builds (`PINO_USE_FREELIST`), small allocations (`<= 128 B`) use a 6-class aligned-slab free list:
  - Classes: `{16, 32, 48, 64, 96, 128}` bytes (`PINO_FL_CLASSES = 6`).
  - Slab size: `8192` bytes (`PINO_FL_SLAB_BYTES`) with `64`-byte header (`PINO_FL_HDR_BYTES`), portable C99 over-allocation + alignment.
  - Retention cap: `PINO_FL_MAX_IDLE_SLABS = 2` idle slabs per class; excess idle slabs are returned via `free()`.
- `pino_dealloc` / `pino_realloc_at` require `size` to match the original allocation size.

## Thread ownership (D-198)

- The default build retains ordinary global state. With `PINO_THREADS`, main initializes the TLS key before spawning. Each worker owns its frames, RNG, current allocator, slabs, debug list and quarantine. It flushes these before returning. Join publishes its counters to the parent.
- Only task and channel controls have shared atomic pins. Hold a pin through each wait. Call `pino_task_join` once and release the handle. The last release also reaps an unjoined native worker.
- Result and channel slots move process-owned packets. Never send raw local RC values, slab pointers or borrowed environments. For strings, pack on the sender, release the local string, then unpack on the receiver. A rejected send leaves ownership with the caller. Drop callbacks receive the slot address.
- An entry can return an owned diagnostic via `out_panic`. Fatal runtime panics print the worker's own frames and terminate with code 101.

## Native HTTP worker pool (D-202)

- Compile all units with `PINO_THREADS` and link `pino_threads.c` for `pino_http_serve_pool`. The ordinary server and client still close after one exchange. The pool owns process stop handlers while it runs. Use `PINO_HTTP_POOL_DEFAULTS` to initialize options. On Windows the owner initializes Winsock and the clock before spawning. When linking UUID support in separate units define `PINO_HTTP_UUID` on `pino_http.c` to prime the TCC UUID provider. Unity builds that include encoding before HTTP and `PINO_TEST_ENCODING` builds do this automatically.
- Pass a scalar factory ID and native callbacks. Each worker calls `make` once, retains its own context and calls `drop` locally. On failure return an owned error and leave any partial context safe to drop. The owner unpacks the first startup error and joins every started task. The optional `ready` callback borrows the bound address only after every factory succeeds.
- A single owner waits for FIFO space before accepting. Only a `PinoNetRaw` socket and accept timestamp move through the bounded queue. The worker adopts the socket into its local heap. The first read includes queue time. Keep one initialized `PinoHttpConn` in place per peer so the reader retains pipelined bytes. Later requests arm one absolute read budget at the first refill after idle. Only headers below the message count are live. The pool reuses all 100 inline slots per peer. A zero rejection status means silent close.
- `handle` borrows the request. Keep response headers and body alive through `finish`, which runs after the write attempt even on failure. The writer validates the full response before sending bounded headers and the borrowed body under one deadline. Only an unsent suffix may resume after a poll timeout. Invalid output produces 500 and closes. A close token, request cap, full queue or shutdown also ends reuse.
- SIGINT, SIGTERM, a Windows console stop or an optional atomically published stop flag initiates drain. Keep the flag alive until return. Queued and idle peers close, and in-flight responses use the remaining drain budget. Handler completion is cooperative. The owner joins workers before restoring process handlers and releasing queue storage.
- Compile all test units with `PINO_TEST_HTTP` and `PINO_THREADS` for the pool fixture, including native socket accounting, overlap, backlog pressure, partial startup, idle and partial reads, borrowed writes and shutdown.

## Debug, Stats & Sanitizer Modes
- **`-DPINO_DEBUG_RC`**: disables the slab free list; uses direct `malloc`/`free` with a 64-byte `PinoDebugNode` prefix, `0xDD` poisoning + `0xDEADFACE` magic + quarantine ring, and leak reporting (`PINO_FAIL_ON_LEAK=1` fails on leaks; `pino_debug_reset_leaks()` clears leak tracking).
- **`-DPINO_STATS`**: prints `PINO_STATS allocs=... reallocs=... frees=... alloc_bytes=... peak_live_bytes=... rc_inc=... rc_dec=...` on exit (`atexit`).
- **ASan/UBSan (Linux CI)**: automatically disables the slab free list (`PINO_HAS_ASAN`) so ASan keeps per-object redzones and checks.

## Verification
Run the full C runtime matrix (encoding/LF, GCC 7-mode syntax checks, TCC `-c`, and all 4 `test_runtime.c` modes with `allocs == frees`):
```powershell
.\tools\verify.ps1 -CRuntime
```
