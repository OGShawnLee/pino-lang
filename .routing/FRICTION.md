# FRICTION

Rolling log of workflow, tooling, test, and doc friction (`## Friction (max 6)`), compiler/runtime performance opportunities (`## Perf Opportunities (max 12)`), and defensive security findings (`## Security Findings (max 12)`) reported by workers in ticket `changelog.md` files.

Historical C# (`pino-csharp-re/`, frozen after `144`) and pre-175 items are archived in [archive/FRICTION-2026-v05-csharp-frozen.md](archive/FRICTION-2026-v05-csharp-frozen.md).

**Rule:** Workers report at most 6 workflow complaints, up to 12 concrete perf opportunities, and up to 12 concrete security findings per ticket and do **not** fix out-of-scope items inside their ticket. The router logs real/high-leverage items here and batches them into dedicated cleanup, optimization, or security hardening tickets.

## Security Findings (Open — Active Native Pino)

Full 100% line-by-line Operation Aegis Phase 1 defensive audits (`1139d566`, **141 files, 31,981 LOC** by Gemini Helium High), Phase 2 remediation (`229k` `d2d9bdef`, `229j` `355647fd`, `229i` `fdcd5f6c`), and **independent adversarial verification by Gemini Neon High (`229v`, `.tickets/229-aegis/neon-verification-report.md`)** — **0 hallucinations** across 44 checked findings (`24/24` P0/P1+fixed-P2 confirmed, `15/20` open P2 confirmed, `5/20` overstated/deferred, `21/24` Phase 2 fixes solid):

- **P0 Critical: 0 open! P1 High: 0 open!** *(All 3 live gaps found by Neon High `229v` — `D-02` sibling-loop BCE, `D-03` pre-pivot Hoare + `head`/`h1`/`h2`/`cmp_b`, `D-05` POSIX-TCC guard & unified `sh_hash_seed()` — are CLOSED in `229l` `d52b3766`!)*
- **Pruned Confirmed Open P2 Medium (16 confirmed + 1 new in `229j`; 4 overstated dropped/deferred: `A-11`, `B-07`, `C-08`, `D-10`):**
  - `runtime-re/` Core: `AEGIS-A-06` & `A-07` (`alloc_debug.inc` debug checks), `AEGIS-A-09` (`str_core.inc` `PINO_STR_MAX_BYTES`), `AEGIS-A-10` (`str_format.inc` `sb_extend`/`pino_vec_string`). *(Deferred: `A-11`.)*
  - `runtime-re/` Net/Parsers/Crypto: `AEGIS-B-06` (SChannel `in_buf`/renegotiation caps — high priority), `AEGIS-B-08` (`re_out_append`/`pino_regex_replace` overflow), `AEGIS-B-09` (OpenSSL IP literal SNI/SAN interop), plus `229j` `re_parse_1.inc:145` (`set_error_reason` truncation on long patterns). *(Dropped: `B-07`.)*
  - `stdlib/`: `AEGIS-C-07` (`Template` `max_steps`/compile nesting — high priority), `AEGIS-C-09` (real parts only: `URL::resolve` skipping `checked(r)` at `types.pino:49-53`, `%00`/`%31` host escapes, `normalize_path("a/..")`), `AEGIS-C-10` (`WS` `max_fragments_per_message` — high priority), `AEGIS-C-11` (`REST` encoded CTLs & `safe_segment`), `AEGIS-C-12` (`MySQL` SHA-1 opt-in & read timeout — high priority), `AEGIS-C-13` (`Cache/ratelimit` expired-first eviction), `AEGIS-C-14` (`YAML`/`TOML`/`CSV` bounds). *(Deferred: `C-08` docs+`json_script` helper only.)*
  - `self-host/`: `AEGIS-D-06` (bounded recursion in `sh_hash`/`sh_eq`/`sh_show`/unions), `AEGIS-D-08` (`Driver::temporary` `0700` dir + CSPRNG). *(Deferred: `D-10`.)*
  - Linux CI note (`229i` / `229j`): `tls_posix.inc` OpenSSL >= 1.2 & `close_notify` checks and `-D_FORTIFY_SOURCE=2` on Linux distros that predefine `_FORTIFY_SOURCE=3` need Linux CI verification.
- **Remaining P3 Low:** 20 from Phase 1 (`audit-229{a,b,c,d}-*.md`) + minor follow-ups logged in `229i`/`229j`/`229k` changelogs (`Redis::scan` `max_scan_keys`, `MySQL` expanded row overhead, `io_process.inc` 1024-char Win32 stack path buffer, `RtlGenRandom` → `BCryptGenRandom`).

## Perf Opportunities (Open — Active Native Pino, Audited by Neon High `229v`)

Curated from [neon-perf-verification-report.md](file:///C:/Users/OGSha/OneDrive/Escritorio/Developer/Systems%20Programming/Pino/.tickets/229-aegis/neon-perf-verification-report.md) (`19` HIGH-ROI confirmed, `34` low-ROI micro-noise dropped, `5` already-fixed pruned, `7` invalid/unsafe rejected — **DO NOT** short-circuit `!o->len` in `sh_probe` or switch POSIX `pthread_cond_signal` to edge-triggered!):

- **Tier 1 High-ROI (`stdlib/`):**
  - `STD::GZIP`: cache/const 256-entry CRC-32 table (`checksum.pino:4-13`) and build fixed Huffman LUTs lazily only for `btype == 1` (`inflate.pino:122`).
  - `STD::Redis`: replace exact-size `data:reserve(data:len + n)` per 16 KiB chunk with geometric growth (`resp.pino:135`, fixes `O(N^2)` reallocs).
  - `STD::TOML`: avoid holding `doc[key]` while mutating `items` in `[[array_of_tables]]` (`parser.pino:27-49`, fixes `O(N^2)` CoW cloning).
  - `STD::DataFrame`: single-probe `group_ids` (`ops.pino:54-75`) and direct per-column appends in `integer_columns` (`io.pino:50-86`).
  - `STD::REST`: ASCII case-insensitive scans without per-header `:lower()`/`:split()` allocs (`cors.pino:19-45`, `compression.pino:26-48`).
- **Tier 1 High-ROI (`runtime-re/` & `self-host/`):**
  - Avoid double-hashing already-keyed `pino_str_hash` inside `sh_mix` (`CEmitter/runtime.pino:325,360`, removes 2nd atomic load & 2nd finalizer per map lookup) + avoid TCC `InterlockedCompareExchange` per hash under `PINO_THREADS` (`str_api.inc:106-107`).
  - POSIX `getrandom`/`arc4random_buf` in `enc_crypto_time.inc:293-310` (3× fewer syscalls + resolves `AEGIS-B-15`).
- **Tier 2 High-Impact:**
  - `parser_parse_number` short-int fast path + single-pass `@@JSON` number span (`json_parse.inc:332-430`, `CEmitter/json_flat.pino:60-67`).
  - Win32 `run_process` 15.6 ms poll (`io_process.inc:480`), wiring `pino_str_append_lit_i64_lit` (`CEmitter/strings.pino:448`), sizing prepass for unequal-width `pino_str_replace` (`str_search.inc`), native `[]byte:extend` + `Postgres/query.pino:125` direct cell decode.
  - Compiler/LSP: lazy reachability-driven lowering (`Lowerer/functions.pino:258-271`), dense `sh_types` descriptor index (`CEmitter/metadata.pino`), workspace parse cache (`Modules.pino:32-42`, `LSP/{imports,server}.pino`), and `range.pino:find_nonneg_vals` propagation across permutation functions.

## Open (Active Native Pino)

- **Ticket `227c`:** Passing a bare literal `[1]` directly to a generic parameter `[]T` (`non_empty_list([1])`) emits `PN3102` (expected `T`, found `int`); binding the list first succeeds.
- **Ticket `205`:** `Checker/http_pool.pino` rejects `Channel:recv`/`try_recv` inside HTTP pool workers (`PN3605`), forcing concurrent services with shared channel-backed DB/Redis pools to split into an edge + core process (`env(...)` in HTTP pool resolved in `202c`).
- **Tickets `200b` / `207b` / `209a`:** `Checker/concurrency.pino` rejects `Channel` inside captured structs/requests (3× recurring `PN3603` pre-join loop friction resolved in `202c`!).
- **Ticket `136`:** `pino check` writes diagnostics to `stdout` while `pino run` writes diagnostics to `stderr` (inconsistent stream convention across CLI subcommands).
- **Ticket `155`:** Strict C runner (Windows 1 MB default stack + debug RC frame sizes) required a conservative `24`-level nesting guard (`PN2020`) in `self-host/modules/Parser/`.
- **Ticket `157`:** `self-host/modules/Checker/` can retain a provisional return type on earlier recursive call expressions, requiring `Lowerer/` to re-read the final signature from the symbol table.
- **Ticket `159`:** FTLC 0.4.26 on Windows returns `ENOSYS` from POSIX `fork()` in `pino_io.c`; worked around in `self-host` FTLC unity output via `posix_spawnp`.

## Resolved (recent — 0.6 Sprint)

- **Self-Host Developer Velocity Pack (`ObjCache.pino` `4.8×–10.9×` Warm Builds, Executable-Relative Kit Discovery, Scalar `sh_hash`/`sh_pack_edge` & 56-Suite Bootstrap)** → `228a` (`da7e09b3`, `self-host/` + `tools/bootstrap-selfhost.ps1`, max module `648` LOC, `56/56` suites byte-identical SHA-256 `157FBC49...`, `0` warnings/leaks, Stage 0 promoted).

- **Normative Spec `D-208` Accepted (Daedalus `i32`/`u32`/`u64`/`f32`/`f16`, `NUM-1..20`, `NUM-E1..E8`, `814` Rules)** → `224-1` (`03627174`, `spec/**`, `Friction: None`, `7/7` `SpecLintTests` in `519 ms`).

- **Pure-Pino `STD::Plot` SVG Data Visualization Library (7 Chart Types, XML-Escaped, Light/Dark Themes — 32nd `STD::` Module)** → `227f` (`ac8a9fd8`, `stdlib/Plot/`, max `157` LOC, `13/13` FTLC & strict GCC `0` warnings/leaks, `~/.pino/stdlib/Plot/` synced).

- **Operation Aegis Surgical Patch — Close All 3 Live Gaps Found by Neon High `229v` (`D-02` Enclosing-Loop BCE, `D-03` Two-Pass Hoare + Extra Block Checks, `D-05` POSIX-TCC Mutex & Unified `sh_hash_seed()`)** → `229l` (`d52b3766`, `self-host/` + `runtime-re/str/str_search.inc`, `Friction: None`, `10,510,955` C checks + `47/47` bootstrap byte-identical SHA-256 `6216AEC8...`, `0` warnings/leaks, `sort` `goto bf_` & `nbody` `0` `sh_bound` preserved, Stage 0 promoted & `~/.pino/runtime-re/` synced).
- **Bilingual Slow-Paced Human-Prose Guides (`docs/guide/` EN + `docs/guide/es/` ES, Astro 7 i18n Parity & `pino-prose` Skill)** → `230a` (`40540f41`, `docs/guide/**`, `EN=11, ES=11, PARITY=True`, `0` `pino-prose` issues, `130/130` native Pino snippets verified with `0` leaks).

- **Operation Aegis Remediation #1 — `self-host/` P0 BCE + P1 Overflow/HashDoS + Hardening (`-fwrapv`, `-fstack-protector-strong`, `_FORTIFY_SOURCE=2`, RELRO) & FBIP Guards (`AEGIS-D-01..05`, `D-07`, `D-09`)** → `229i` (`fdcd5f6c`, `self-host/`, max module `658` LOC, `47/47` bootstrap suites byte-identical SHA-256 `095DBD52...`, `0` `PINO_THREADS|PINO_TLS` refs, `0` warnings/leaks, Stage 0 `~/.pino/pino.exe` promoted).
- **Operation Aegis Remediation #2 — `runtime-re/` All 8 P1 + Key P2 + CSPRNG-Seeded `pino_str_hash` (`AEGIS-A-01..05, A-08`, `AEGIS-B-01..05`, `D-05`)** → `229j` (`355647fd`, `runtime-re/`, `77` files UTF-8/LF, max `712` LOC, `80/80` GCC+TCC compile checks, **`10,510,955` checks**, `allocs=58,493 == frees=58,493`, `0` warnings/leaks, `~/.pino/runtime-re/` synced).
- **Operation Aegis Remediation #3 — `stdlib/` All 6 P1 Anti-DoS, Auth Downgrade & S3 Validation Fixes (`AEGIS-C-01..06`)** → `229k` (`d2d9bdef`, `stdlib/{MySQL,Redis,Diff,Postgres,S3}/`, max `665` LOC, `5/5` FTLC + strict GCC + `3/3` TLS suites `0` warnings/leaks, `~/.pino/stdlib/` synced).

- **Runtime C99 Perf Pass 33 (Exact-Sized `ReAsciiRun replace` `1.74×`/`0` Reallocs, `json_target_float` Int Fast Path `4.16×`/`5.08×` & `pino_str_append_lit_i64_lit`)** → `221e` (`5f3e2832`, `runtime-re/`, `77` files UTF-8/LF, `80/80` checks, `10,510,884` checks, `allocs=58,290 == frees=58,290`, `~/.pino/runtime-re/` synced).

- **Pure-Pino DevTools Pack (`STD::URL` RFC 3986 & `STD::Diff` Myers Unified Patch)** → `227e` (`0056d2b3`, `stdlib/{URL,Diff}/`, max `147` LOC, `19/19` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/` synced — **31 `STD::` modules**).

- **`self-host/` Perf Pass 13 (`45.9×` `[]int` `==`, `34.7×` `in`, `4×` Smaller `Channel` Snapshots, Lazy Probes & `[]Item -> []Named` Fix)** → `221d` (`19ba2974`, `self-host/`, `47/47` suites in `113.0 s`, Stage 3 `6.30 s`, `0` warnings/leaks, Stage 0 promoted).

- **Pure-Pino Batteries Pack (`STD::Time` RFC 3339/HTTP-Date & `STD::YAML` 1.2)** → `227d` (`bc0ed34d`, `stdlib/{Time,YAML}/`, max `167` LOC, `21/21` FTLC/TCC/strict GCC `0` warnings/leaks, `Friction: None`, `~/.pino/stdlib/` synced — **29 `STD::` modules**).
- **Self-Host Native Release Packaging Pipeline & Offline Unpacked Kit Verification** → `224-p3` (`a8513538`, `.github/scripts/package-selfhost.{ps1,sh}`, `.github/workflows/selfhost-release.yml`, `tools/test-native-kit.ps1`, verified offline in path with spaces, `0` leaks).

- **Pure-Pino Full-Stack Web Pack (`STD::Template` Auto-Escaping HTML/Text Engine & `STD::Validate` 422 Validator)** → `227c` (`0a33a2f1`, `stdlib/{Template,Validate}/`, max `169` LOC, `15/15` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/` synced — **27 `STD::` modules**).
- **Centralized `NativeDeps.pino` Target, Feature & Link Planner (98,304 Matrix, 47/47 Bootstrap Suites)** → `224-p1` (`bc3a95f6`, `self-host/`, `188` LOC, `47/47` suites byte-identical, Stage 0 promoted).

- **Runtime C99 Perf Pass 32 (Win32 QPC `1 ms` `pino_monotonic_ms`, Zero-Realloc `ReAsciiRun find_all` `-36.7%` & Multi-Byte `split` `-26.8%`, Zero-Copy `tls_posix_fill` BIO & `4.4×` `u64->f16` Overflow)** → `221c` (`9253622c`, `runtime-re/`, `77` files UTF-8/LF, `80/80` checks, `10,248,385` checks, `allocs=58,092 == frees=58,092`, `~/.pino/runtime-re/` synced).

- **`STD::TUI` (Monad — 100% Pure-Pino ANSI Styling, Panels, Tables, Sparklines & Terminal Markdown)** → `227b` (`0bcd7abc`, `stdlib/TUI/`, max `161` LOC, `10/10` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/TUI/` synced — **25 `STD::` modules**).

- **Daedalus Exact-Precision JSON Number Span Parsers (`f16`/`f32`/`u64`/`i32`/`u32` — `10.18M` C Checks, Completing Daedalus C99 Runtime)** → `224c.2` (`8b42d9c0`, `runtime-re/json/`, `129` LOC, `77` files UTF-8/LF, `10,188,378` checks, `allocs=58,037 == frees=58,037`, `~/.pino/runtime-re/` synced).

- **`STD::Search` (Cogito — 100% Pure-Pino BM25, Dense Vector Search, Hybrid RRF & JSON Snapshots)** → `227a` (`14d0d044`, `stdlib/Search/`, max `153` LOC, `11/11` FTLC/TCC/strict GCC `0` warnings/leaks, `Friction: None`, `~/.pino/stdlib/Search/` synced — **24 `STD::` modules**).

- **Sound Reachability Pruning Before Feature Scan & C Emission (`-60.85%` Emitted C, `-40.4%` JSON REST Binary, 46/46 Suites & `lsp_test.pino` Fix)** → `224-p2` (`99c05364`, `self-host/`, `CEmitter/prune.pino` `157` LOC, `639 → 251 KB` `receipt_service.pino`, `46/46` suites byte-identical, Stage 0 promoted).
- **Data Science & Stdlib Perf Pass 5 (`STD::CSV` Unquoted Fast Scan, `STD::DataFrame` `2.81×` Python ETL, `STD::Stats` GCC LTO Fix & `STD::WS` Zero-Copy UTF-8)** → `222c` (`164eb62a`, `stdlib/{CSV,DataFrame,Stats,WS}/`, `MAX_LOC=245`, `0` warnings/leaks, `~/.pino/stdlib/` synced).
- **Daedalus Opt-In Shortest-Roundtrip Decimal Formatting (`f32`, `f16`, `u64` — `10.11M` C Checks, 100% Inline SSO, 0 Bytes Disabled)** → `224b.6` (`751cc281`, `runtime-re/`, `75` files UTF-8/LF, `80/80` checks, `10,116,407` checks, `allocs=58,037 == frees=58,037`, `~/.pino/runtime-re/` synced).

- **Daedalus Opt-In C99 Numeric Runtime (`pino_numeric`: Binary16, Exact Zero-Double-Rounding Conversions, 12 Checked Casts & 6.42M Checks)** → `224b.1` (`56c17d95`, `runtime-re/` + `tools/verify.ps1`, `73` files UTF-8/LF, `80/80` checks, `6,423,313` checks, `allocs=58,037 == frees=58,037`, `0` bytes disabled, `0` warnings/leaks).
- **Operation Overdrive Pass 3 (`self-host/`: `pino_str_append_owned_n`, `static inline` `is_keyword` `-32.1%` `lexer`, Borrowed Local `ShRec`, Unique `mut` Vecs, Zero-RC Probes `-99.6%` & Multi-Branch FBIP 2.0)** → `221a` (`ed433a7d`, `self-host/`, `45/45` suites, `-5.6%` GCC / `-8.0%` FTLC geomean, Stage 0 promoted).
- **Open Normative Decision Drafts (`D-208` Daedalus, `D-209` SQLite, `D-210` Romdeau)** → `224-0` (`a89763d5`, `spec/decisions/`, `Status: open`, `7/7` `SpecLintTests`, `Friction: None`).

- **Rename `STD::Gzip` → `STD::GZIP`, `STD::REST` Production Middleware Pack & 45-Suite Bootstrap** → `223a` (`427640cf`, `stdlib/{GZIP,REST}/` + `tools/bootstrap-selfhost.ps1`, 5 opt-in middleware modules `33–89` LOC, `27/27` FTLC/TCC/strict GCC `0` warnings/leaks, `45/45` bootstrap, `~/.pino/stdlib/{GZIP,REST}/` synced).
- **Production Cloud DB TLS Pack (`STD::Postgres` & `STD::MySQL` StartTLS + Full `caching_sha2_password` TLS, `STD::Redis` `rediss://` + Block Reserve)** → `223b` (`55988b0f`, `stdlib/{Postgres,MySQL,Redis}/`, `0/0/0` `PINO_TLS` hits on plain suites, `12/12` FTLC & strict GCC runs `0` warnings/leaks, `~/.pino/stdlib/` synced).
- **Data Science Pack #2 — Pure-Pino `STD::DataFrame`, `STD::Tensor` (2-Layer MLP `100%` XOR) & Pino vs Python 3.14 Benchmark (`41.5×` matmul)** → `222b` (`348f4962`, `stdlib/{DataFrame,Tensor}/` + `benchmarks/data-science-vs-python/`, max `201` LOC, `12/12` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/` synced — **23 `STD::` modules**).

- **Data Science Pack #1 — Pure-Pino `STD::Math` & `STD::Stats` (LinAlg, LU/Cholesky/QR, FFT, OLS/Ridge/KMeans, Welch/Bootstrap — max 192 LOC, 0 C FFI)** → `222a` (`beca6d84`, `stdlib/{Math,Stats}/`, `15/15` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/` synced — **21 `STD::` modules**).

- **Operation Overdrive Runtime Pass 31 (Direct `ReAsciiRun` Count `-53.6%` `218 µs`, Cached Regex TLS `3,921 → 1`, Exact UTF-8 Split `-54.1%` & `pino_str_append_i64` `-62.6%`)** → `221b` (`efcc2c2a`, `runtime-re/`, `67` files UTF-8/LF, `62/62` checks, `3,551,435` checks, `allocs=58,037 == frees=58,037`, `0` warnings/leaks).

- **Operation Overdrive Pass 2 (`self-host/`: True Perceus FBIP `reset`/`reuse`, `static inline` Helpers, Hoare & Invariant-Bound Range BCE, Flat 2-Field `ShVU`, SWAR `sh_split_vec` & `word-count` GCC Fix)** → `220a` (`25d6714e`, `self-host/`, `40/40` suites in `78.7 s`, FBIP `0` new allocs / `0` `rc_inc`, `0` warnings/leaks, Stage 0 promoted; Pino-GCC compute geomean `0.668×` of Rust 1.92 = **1.50× faster than Rust overall**!).

- **Operation Overdrive Runtime Pass 30 (Single-Pass HTTP `Connection: close`, Exact Empty-Delim `pino_str_split` `-46.5%`, `pino_str_append_owned_n` & `ReAsciiRun` Fast Regex `-75.5%`)** → `220b` (`3733763f`, `runtime-re/`, `67` files UTF-8/LF, `62/62` checks, `3,497,838` checks, `allocs=57,547 == frees=57,547`, `0` warnings/leaks).
- **Operation Overdrive Pass 1 (`self-host/`: Unboxed Flat Value Unions `ShVU<t>`, Per-Loop `PINO_RESTRICT` + `swap`, Direct `split`/`join` `2.2×` Rust, Scalar `row$head`, Leaf Frame Elision & 40-Suite Bootstrap)** → `219a` (`7c050290`, `self-host/` + `tools/bootstrap-selfhost.ps1`, `40/40` suites in `86.9 s`, `0` warnings/leaks, Stage 0 promoted).

- **Operation Overdrive Runtime Pass 29 (`TCP_NODELAY`, Zero-Clock & Zero-Memset Keep-Alive HTTP `223 ns`, SWAR `split`/`join` `2.43×`, `pino_rt.h <= 690` LOC & Worktree TCC Fallback)** → `219b` (`90d094a0`, `runtime-re/` + `tools/verify.ps1`, `67` files UTF-8/LF, `62/62` checks, `3,446,396` checks, `allocs=57,007 == frees=57,007`, `0` warnings/leaks).

- **`self-host/` Core Perf Pass 12 — Operation 10/10 Sweep Over Rust & Go (`pino_str_append_owned` `16.7×`, Unboxed Slab Recursive Unions `11.4×` / `6.3×` Rust & Loop-Hoisted `PINO_RESTRICT` `mut []Struct`)** → `218b` (`41c54629`, `self-host/`, `301/301` across 36 suites in `59.9 s`, Stage 3 in `4.80 s`, `0` warnings/leaks, Stage 0 promoted; Pino-GCC compute geomean `0.72×` of Rust 1.92!).

- **Runtime C99 Core Perf Pass 28 (O(1) Bump-Carved Slab `1.32×`, `__thread` TLS Cache `0` `TlsGetValue`, Single-Pass Ryū + TCC Fast `div10`/`div5` `1.34×` & Chunk-Reserve JSON)** → `218e` (`9f36ddba`, `runtime-re/`, `65` files UTF-8/LF, `62/62` checks, `3,432,123` checks, `allocs=56,359 == frees=56,359`, `0` warnings/leaks).

- **Pure-Pino `STD::Gzip` (RFC 1951 DEFLATE, RFC 1952 Gzip, RFC 1950 Zlib, CRC-32 & Adler-32 — 440 LOC lib, 0 C FFI)** → `215b` (`e5e5d066`, `stdlib/Gzip/`, `12/12` FTLC/TCC/strict GCC `0` warnings/leaks, Python bidirectional interop, `Friction: None`, `~/.pino/stdlib/Gzip/` synced — **19 `STD::` modules**).

- **Normative Spec `D-207` (Pino Workspaces `pino.toml`) & `spec/rules.json`** → `214` (`9e80c651`, `spec/`, `755` → `786` rules, `7/7` `SpecLintTests`, `Friction: None`).

- **Runtime C99 Core Perf Pass 27 (2-Mul Ryū + Exact-Int Fast Path, 2-Digit LUT `str_write_i64`, Direct `json_write`, Zero-Rescan `read_body()` & SWAR `;chunk-ext`)** → `218d` (`a1c74781`, `runtime-re/`, `65` files UTF-8/LF, `62/62` checks, `3,431,566` checks, `allocs=55,337 == frees=55,337`, `0` warnings/leaks).

- **Pure-Pino Stdlib Perf Pass 4 (`STD::Redis`/`STD::WS` Native `bytes_to_string`, Direct `SSEParser` Line Scan, Index-Only `JobQueue` Outcomes & Impossible-Cron `0–1 ms`)** → `218c` (`0624550a`, `stdlib/{Redis,WS,SSE,Jobs}/`, `+105/-105` LOC, `32/32` FTLC/TCC/strict GCC `0` warnings/leaks, `Friction: None`, `~/.pino/stdlib/` synced).
- **Pino Workspaces (`pino.toml` Monorepos, Cross-Package Imports, `--workspace` CLI, Workspace LSP, Boxed-Map `sh_compact` Reuse & `Postgres` in Bootstrap)** → `213` (`b2024827`, `self-host/` + `tools/bootstrap-selfhost.ps1`, `297/297` across 36 suites in `74.5 s`, byte-identical Stage 2/3, `0` warnings/leaks, Stage 0 promoted).

- **Runtime C99 Core Perf Pass 26 (Portable Strict-C99 Ryū `f64` `95.3×` GCC / `24.9×` TCC, SWAR `read_body()`, Buffered Chunked Paths & `-CRuntimeFilter` `7.3 s`)** → `218a` (`b6ae4a88`, `runtime-re/` + `tools/verify.ps1`, `65` files UTF-8/LF, `62/62` checks, `3,427,948` checks, `allocs=55,283 == frees=55,283`, `0` warnings/leaks).

- **Pure-Pino AutoReiv (`STD::SSE`, `STD::AI`) & ProxyOne (`STD::Jobs` + 5-Field Cron)** → `215a` (`6f65a1a1`, `stdlib/{SSE,AI,Jobs}/`, max `174` LOC lib, zero C FFI, `17/17` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/` synced — **18 `STD::` modules**).

- **Runtime C99 Perf Pass 25 (SWAR `field_text()` & Chunked Parsing, `tls_posix` Retry + Zero-Copy BIO & Balanced `<= 644` LOC Tests)** → `201o` (`70a3ff06`, `runtime-re/`, `64` files UTF-8/LF, `3,414,410` checks, `allocs=55,267 == frees=55,267`, `0` warnings/leaks).
- **Normative Spec `D-206` (Opt-In TLS/HTTPS/Chunked), `bytes_to_string`, HTTP Client Conformance & `spec/rules.json`** → `206c` (`c5238b08`, `755` rules, `17/17` `SpecLintTests|HttpClientTests` + native `client.pino` exact match).
- **`self-host/` Opt-In `TLSStream` & `https://` (`PINO_TLS`), `sh_reindex` Bucket Reuse (`-37.5%` Churn Bytes) & Gate All 14 `STD::` Suites** → `206b` (`e2408b92`, `self-host/`, `282/282` across 34 suites, `0` TLS/thread refs in `stage2.c`, `0` warnings/leaks, Stage 0 promoted).
- **Runtime C99 Perf Pass 24 (No-`_chkstk` HTTP Hot Path, Static Header Interning, SWAR `scan_eol` & Cached TLS Contexts)** → `201n` (`502a6dbe`, `runtime-re/`, `64` files UTF-8/LF, `3,409,978` checks, `allocs=49,552 == frees=49,552`, `0` warnings/leaks).
- **`STD::Postgres` — 100% Pure-Pino PostgreSQL v3 Wire Driver (`SCRAM-SHA-256`, `Extended Query`, `LISTEN`/`NOTIFY`, Transactions & Pools)** → `211` (`b41add8e`, `stdlib/Postgres/`, `64–282` LOC/module, `11/11` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/Postgres/` synced).
- **Runtime C99 Client `Transfer-Encoding: chunked` (`https://example.com/` HTTP 200!) & HTTP/TLS Perf Pass 23** → `206a2` (`871f3fa1`, `runtime-re/`, `64` files UTF-8/LF, `3,409,301` checks, live HTTPS 200 on GCC & TCC, `0` warnings/leaks).
- **`self-host/` Speed & Ergonomics Pass 10 (3-Way Split `codegen_test` `43.9 s` Bootstrap, Native `bytes_to_string`, Flat-Only `@@JSON` C Trim, Map Compaction + Probe Reuse & Direct `Driver`↔`MCP`)** → `202e` (`5809f1cd`, `self-host/`, `254/254` across 27 suites in `43.9 s`, `-14.6%` map churn peak RAM, `0` `SjEvent` on flat REST, Stage 0 promoted).
- **Native Opt-In TLS Engine (`PINO_TLS`: Win32 Dynamic SChannel + POSIX OpenSSL, StartTLS & `https://` Client)** → `206a` (`df7a4925`, `runtime-re/`, `62` files UTF-8/LF, `62/62` checks, `3,403,636` checks, live SChannel verified on GCC & TCC `0` warnings/leaks).
- **Pure-Pino Go-Style Stdlib Pack #2 (`STD::CLI`, `STD::Metrics` Amrita & `STD::Webhook`)** → `212b` (`d33d35d9`, `stdlib/{CLI,Metrics,Webhook}/`, max `122` LOC, `9/9` FTLC/TCC/strict GCC `0` warnings/leaks, `Friction: None`, `~/.pino/stdlib/` synced).
- **Pure-Pino Go-Style Stdlib Pack #1 (`STD::TOML`, `STD::CSV` & `STD::S3` AWS SigV4)** → `212a` (`755a9be`, `stdlib/{TOML,CSV,S3}/`, max `164` LOC, `11/11` FTLC/TCC/strict GCC `0` warnings/leaks, `~/.pino/stdlib/` synced).
- **Runtime C99 Perf Pass 22 (Zero-Copy In-Place HTTP `decode()`, Contiguous `format_headers()`, `authority()` LUT & Conditional Lowercase)** → `201m` (`1dbb3dd`, `runtime-re/`, `3,403,600` checks, `allocs=49,263 == frees=49,263`, `0` warnings).
- **Runtime C99 Perf Pass 21 (HTTP 256-Byte Char LUT, Single-Pass ASCII `field_text`, Length-Switched Headers, Bulk Line Scan & `enc_hex` Cleanup)** → `201l` (`b2f8eff`, `runtime-re/`, `3,401,728` checks, `allocs=49,123 == frees=49,123`, `0` warnings).
- **`self-host/` Perf Pass 9 (Direct-to-Slot Flat `@@JSON` Decode `-78.7%` bytes / `0` `SjEvent`, Unboxed String Queries, Map Tombstones `-88.2%` Churn Allocs & Scalar Snapshot Zero-Skip)** → `202d` (`b44d1ba`, `self-host/`, `246/246` across 24 suites in `67.3 s`, `0` warnings/leaks).
- **Runtime C99 Perf Pass 20 (Inline SSO HTTP `read_body`, Zero-`snprintf` Responses, Direct `conn_read` & Pair-LUT `pino_uuid_v4`)** → `201k` (`f816e07`, `runtime-re/`, `3,253,290` checks, `allocs=48,949 == frees=48,949`, `0` warnings).
- **P0 CI Fix Across Windows, Linux & macOS (`HttpClientTests` `D-202` + Apple Clang `-Wno-unused-function` & `test_io.inc` init)** → `210` (`3bbe27d`, `75/75` targeted `.NET` + `3,253,237` `-CRuntime` checks, `0` warnings/leaks).
- **`self-host/` Ergonomics (`PN3603` Pre-Join Loops, `env` in HTTP Pool), Perf Pass 8 & Bootstrap `sql_cli_test`** → `202c` (`92cc70d`, `self-host/`, `244/244` across 24 suites, `stage2.exe` `-141 KiB`, `Friction: None`, Stage 0 promoted).
- **Runtime C99 Perf Pass 19 (Zero-Clock Ready HTTP Response Writes, `enc_store_be32` SHA-256, 512 B Hex-Pair LUT & GCC 16 Single-TU Fix)** → `201j` (`568b7a9`, `runtime-re/`, `3,253,237` checks, `allocs=48,951 == frees=48,951`, `0` clock calls on ready HTTP 200 writes, `0` warnings).
- **Head-to-Head Pino (`STD::REST` + `@@JSON`) vs Go 1.27.1 (`net/http` + `encoding/json`) Concurrent Microservice Benchmark** → `209b` (`864db0a`, `benchmarks/rest-vs-go/`, 378,000 requests / `0` errors: Pino-GCC `21,795` GET / `19,633` POST RPS, `516 KB` bin, `6.33 MB` RSS vs Go `4,324` / `4,520` RPS, `6,661 KB` bin, `51.58 MB` RSS; Pino-FTLC `1.33 s` build vs Go `6.72 s`!).
- **Native `pino sql` CLI (`gen` Mode A `modules/DB/<domain>.pino`, `pull`, `migrate create|status|up|down`, `check` — `D-205`)** → `203b` (`5403f23`, `self-host/modules/SQL/`, 10 modules `58–205` LOC, `stage2.c` 100% single-threaded, `7/7` FTLC/TCC/strict GCC + `234/234` bootstrap, Stage 0 promoted).
- **Full-Stack Pure-Pino Production Reference Microservice (`STD::REST` + `MySQL` + `Redis` + `JWT` + `Env` + `Log` + `Cache`)** → `205` (`9dc4f05`, `examples/rest/production_service/`, 7 files `25–258` LOC, `3/3` FTLC/TCC/strict GCC `0` warnings/leaks).
- **CI/CD Pipeline Upgrade (`self-host-linux` + `self-host-windows` Triple Bootstrap, Dynamic `stdlib/`, `-CRuntime` & Linux ASan/UBSan)** → `208` (`339d8c8`, `.github/workflows/ci.yml`, PyYAML/`actionlint`/shell/UTF-8 verified).
- **`STD::WS` — 100% Pure-Pino RFC 6455 WebSockets Client & Server** → `209a` (`36f23d0`, `stdlib/WS/`, 5 modules `24–238` LOC, zero C FFI, RFC 6455 §1.3 handshake/masking/fragmentation/UTF-8/Close, `9/9` FTLC/TCC/strict GCC, `234/234` bootstrap across 23 suites, `~/.pino/stdlib/WS/` synced).
- **`self-host/` Perf Pass 7 (Zero-Retain `by_pointer` Callers, Borrowed `byte_at`/Field Index, Bulk `[]byte`/Inline `Channel` Snapshots & Zero-Copy `sh_tcp_read`)** → `202b` (`37e38d2`, `self-host/`, `-92.4%` 10k-route `rc_inc` / `-96.6%` vs pre-`202`, `-49.4%` live JSON REST `rc_inc`, `-93.8%` `alloc_bytes` & `-91.2%` peak RAM on 256 KiB `[]byte` channels, `0` retains on `sh_byte`, `225/225` bootstrap across 22 suites, Stage 0 promoted).
- **Runtime C99 Perf Pass 18 (Lazy HTTP Keep-Alive Clock `-3` calls/req, Single-Pass Stack `pino_url_decode`, Fast SHA-256 `enc_load_be32` & ARM64-Safe `io_win32_time_init`)** → `201i` (`24ee5fc`, `runtime-re/`, `3,252,717` checks, `allocs=48,950 == frees=48,950`, `0` warnings).
- **`STD::Redis` — 100% Pure-Pino RESP2/3 Client, Pipelining, List/Stream Message Queues, Pub/Sub, Atomic `EVAL` Rate-Limiting, Prefix Invalidation & Bounded Pools** → `207b` (`7f8c657`, `stdlib/Redis/`, 5 modules `53–437` LOC, zero C FFI, `11/11` FTLC/TCC/strict GCC, `223/223` bootstrap across 22 suites in `72.3 s`, `~/.pino/stdlib/Redis/` synced).
- **Runtime C99 Perf Pass 17 (Lazy TCP Deadline Clock, Lock-Free Monotonic Fast Path, URL Decode Trim & Portable `test_io.inc`)** → `201h` (`8bf495c`, `runtime-re/`, zero clock call on ready TCP packets, `3,252,688` checks, `allocs=48,943 == frees=48,943`, `0` warnings).
- **Pure-Pino Microservice Stdlib Pack (`STD::JWT`, `STD::Env`, `STD::Log`, `STD::Cache` with LRU+TTL+Tag-Invalidation + `TokenBucket`/`RateLimiter` + `IdempotencyStore`)** → `207a` (`30af64c`, `stdlib/{JWT,Env,Log,Cache}/`, max `221` LOC, `19/19` FTLC/TCC/strict GCC, `212/212` bootstrap across 21 suites in `57.0 s`, `~/.pino/stdlib/` synced).
- **Runtime C99 Perf Pass 16 & Zero-Copy `pino_tcp_stream_read_into`** → `201g` (`e66e4be`, `runtime-re/`, `0` intermediate heap allocs on TCP read, single-pass `<= 384 B` stack Base64/Base64url decode, atomic TCC CSPRNG init, `3,252,682` checks, `allocs=48,941 == frees=48,941`, `0` warnings).
- **`self-host/` & `STD::REST` Perf Pass 6 (Streaming JSON Unknown-Skip, No-Newline Lexing, Indexed Pool Checks, `match` `worker_builtin`, Shared `HttpHeaderLayout`, `REST` Pass 3)** → `202` (`776947c`, `self-host/` + `stdlib/REST/`, `+38.5%` live JSON REST RPS, `+14.7%` text RPS, `-55.1%` 10k-route compile `rc_inc`, `0` extra `SjEvent` on wide-unknown JSON, `193/193` bootstrap in `65.0 s`, Stage 0 & `~/.pino/stdlib/REST/` synced).
- **`STD::MySQL` — 100% Pure-Pino MySQL 8.0 Wire Driver (`HandshakeV10`, `SHA-1`/`SHA-256` Auth, Binary Prepared Statements, Scoped Transactions & Bounded `LocalPool`/`SharedPool`)** → `200b` (`061d8b7`, `stdlib/MySQL/`, 8 modules `96–521` LOC, zero C FFI, `12/12` FTLC/TCC/strict GCC, `192/192` bootstrap in `55.8 s`, `~/.pino/stdlib/MySQL/` synced).
- **100% `<= 705` LOC C99 Runtime (`pino_encoding.c` Split), Final Win32 Thread-Init Race Hardening & Perf Pass 15** → `201f` (`b7b2552`, `57` files verified UTF-8/LF, `3,252,659` checks, `allocs=48,937 == frees=48,937`, `pino_stderr_mutex_init` + `io_win32_time_init` atomic, `0` warnings).
- **Thread-Safe `pino_net.c` Init, Full `<= 692` LOC Modularization (`alloc`/`str`/`json`/`http`) & Runtime Perf Pass 14** → `201e` (`157b5ec`, `runtime-re/`, `55` files verified UTF-8/LF, `3,252,659` checks, `allocs=48,937 == frees=48,937`, 4-thread concurrent TCP loopback stress test, `0` warnings).
- **Native `executable_path()` in `Modules.pino` (`917 → 39 ms`, LSP `11.8 → 2.6 s`), Worker-Local `TCPStream`/Crypto & `89×` Faster Bulk `string:bytes()`** → `200a2` (`b780982`, `self-host/`, `180/180` tests in `62.8 s`, `PN3606` intact, `Friction: None`, Stage 0 promoted).
- **Modularize `pino_regex.c` (`3,086 → 23` LOC + 7 `regex/*.inc`) & `pino_io.c` (`1,706 → 51` LOC + 4 `io/*.inc`), Runtime Perf Pass 13 & `.inc` LF Gate** → `201d` (`87433e4`, `runtime-re/`, max `615` LOC, `45` files verified UTF-8/LF, `3,252,650` checks, `0` allocs on invalid `> 22 B` Base64/Base64url, `SHA-256` 16-word ring).
- **`self-host/` `executable_path`, Crypto (`HMAC-SHA256`, `Base64url`, `random_bytes`, `constant_time_eq`), `RecvError` + `Channel:try_recv`/`recv_timeout` & Free-Function Pool Skip** → `200a` (`bb7b6ac`, `self-host/`, `175/175` tests across 16 suites, `stdlib/REST/server.pino` cleaned, Stage 0 promoted).
- **Modularize `runtime-re/tests/test_runtime.c` (`5,649 → 231` LOC hub + 14 domain `*.inc` files, max `601` LOC)** → `201c` (`06a6dad`, `3,252,626` checks, `allocs=48,864 == frees=48,864`, fixed uninitialized byte UB in `test_json_2.inc`, updated `runtime-re/AGENTS.md`, zero build-system changes).
- **`D-204` Bitwise Operators (`& | ^ ~ << >>`), Binary `TCPStream:read_bytes`/`write_bytes` & `byte` Match Patterns (`146`)** → `198` (`95cc29e`, `self-host/`, `168/168` tests across 15 FTLC suites, strict GCC `0` warnings/leaks, byte-identical Stage 2/3, Stage 0 promoted).
- **Runtime C99 Crypto (`HMAC-SHA256`, `Base64url`, `random_bytes`, `constant_time_eq`), Timed Channels (`try_recv`/`recv_timeout`) & Perf Pass 12** → `201a` (`b80456b`, `3,252,626` checks, `allocs=48,864 == frees=48,864`, SWAR `parser_parse_string`, stack `pino_cwd`, SWAR `re_out_append`).
- **Runtime C99 Perf Pass 11 & Native `pino_executable_path()`** → `199` (`2d62415`, `GetModuleFileNameW`/Linux/macOS `pino_executable_path`, SWAR `pino_json_write_string`, shared `pino_format_f64_buf`, heap `ReOutBuf` `seal_ascii`, dynamic 64-slot `ReDfa.hash_slots`; `3,251,407` checks, `allocs=48,120 == frees=48,120`, `-488 KB` alloc bytes, `0` warnings).
- **`D-203` `STD::<Module>` Standard Library Imports & Normalized `stdlib/REST/`, `examples/rest/`, `benchmarks/rest/` Layout** → `196` (`7cb0ef1`, `159/159` tests, `~/.pino/stdlib/` synced).
- **`self-host/` Perf Pass 5 & `Checker/http_pool` Ergonomics** → `195` (`6b4b19c`, `152/152` tests + `750/750` conformance in `119.8 s`).
- **`packages/rest/` Perf Pass 2** → `192` (`b3b5172`, `57,277 RPS` text / `49,111 RPS` JSON, `0` alloc static + dynamic `params_for`, `-43.1%` 10k-route compile RAM).
- **Runtime C99 Perf Pass 10** → `194` (`1737612`, stack `json_format_f64`, `ReDfa.pc_slab`, SWAR `map_case_ascii`, `ReOutBuf` ASCII tag).
- **`self-host/` Perf Pass 4** → `191` (`65f7300`, zero-box pooled HTTP headers, stack JSON ints, OS-mutex logging, single-pass loops, indexed concurrency/pool checkers, GCC `sh_substring` fix).
- **Pure-Pino High-Throughput Concurrent REST Framework** → `190` (`9813fa6`, `0`-alloc DFA, 30-line receipt service, `40,966 RPS` initial).
- **Runtime C99 Perf Pass 9 & OS Mutex `pino_eprint_line_sync`** → `175h` (`502f3ab`).
- **`self-host/` Checked Concurrent HTTP Worker Pool Bridge** → `189` (`12a7c4a`).
- **Runtime C99 Perf Passes 3–8** → `175c`..`175g` (`91f6050`..`6db6d94`, `-74.2%` runtime test allocs, `3.25M` checks).
- **`self-host/` `D-201` Compile-Time Typed JSON & Microservice Builtins** → `182` (`55c4ad5`).
- **`self-host/` Perf Pass 3 — Beat Frozen C# GCC on ALL 4/4 Benchmarks (with GCC & FTLC!)** → `181` (`40aeca9`) & **`benchmarks/run.py` native default** → `183` (`ef53e43`).
- **`self-host/` `D-200` Directory Modules Split (`<= 524` LOC max) & `D-198` Concurrency** → `169b` (`bdd0296`) & `174a` (`c15d45a`).
