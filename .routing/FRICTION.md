# FRICTION

Rolling log of workflow, tooling, test, and doc friction (`## Friction (max 2)`) plus compiler/runtime performance opportunities (`## Perf Opportunities (max 4)`) reported by workers in ticket `changelog.md` files.

Historical C# (`pino-csharp-re/`, frozen after `144`) and pre-175 items are archived in [archive/FRICTION-2026-v05-csharp-frozen.md](archive/FRICTION-2026-v05-csharp-frozen.md).

**Rule:** Workers report at most 2 workflow complaints and up to 4 concrete perf opportunities per ticket and do **not** fix out-of-scope items inside their ticket. The router logs real/high-leverage items here and batches them into dedicated cleanup or optimization tickets.

## Perf Opportunities (Open — Active Native Pino)

- **Ticket `146` — Allow byte literal patterns in `match` on `byte` subjects** (`self-host/modules/{Parser,Checker}`): currently rejects `when byte('(')` / `when 40`, forcing `match rune(c)` casts in byte lexers/parsers (scheduled in `198`).
- **Ticket `155` — Suppress newline tokens optionally in `Lexer.pino`** (`self-host/modules/{Lexer,Parser}.pino`): `parse` copies non-newline tokens into a second vector; a newline-suppressing mode avoids 1 token-vector allocation + 1 pass per file.
- **Ticket `160` — Narrow deferred index-key liveness & map tombstones** (`self-host/modules/CEmitter/`): narrow deferred index-key liveness to the consuming write and use tombstones + periodic compaction on map removal instead of O(N) shifts.
- **Ticket `163` / `181` — Workspace parse cache & mtime-aware directory export cache in LSP** (`self-host/modules/{Modules,LSP/imports}.pino`): avoid reparsing shared dependencies and rereading unchanged disk members on repeated LSP completions/edits.
- **Ticket `164` — Direct payload helper between `Driver.pino` and `MCP.pino`** (`self-host/modules/{Driver,MCP}.pino`): local CLI calls (`check --json`, `explain`) serialize and re-parse the JSON-RPC envelope; a direct payload helper removes 2 round-trips.
- **Ticket `172` — Parallelize independent native compile checks in `codegen_test.pino`** (`self-host/test/codegen_test.pino`): `codegen_test` accounts for ~60% (`32–37 s`) of the entire FTLC bootstrap run; parallelizing with `spawn`/`Channel` will cut full bootstrap under ~25 s.
- **Ticket `182` — Direct callback-to-slot streaming JSON decode in `CEmitter/json_events.pino`** (`self-host/modules/CEmitter/json_events.pino`): decoding directly from parser callbacks into typed struct slots (skipping unknown subtrees without `SjEvent` buffering) avoids allocating ignored fields (~30–50% lower peak RAM on wide payloads).
- **Ticket `192` — Single-borrowed `RouteBuild` in `stdlib/REST/compiler.pino` & fused target scan in `query.pino`** (`stdlib/REST/{compiler,query}.pino`): cuts compile-time `rc_inc` by >5× on 10,000-route compilation and fuses `raw_path_len + validate_target_bytes` into one pass.
- **Ticket `194` — SWAR unescaped scan in `pino_json_write_string`, shared shortest-roundtrip `f64` formatter, `ReOutBuf` heap `seal_ascii`, & growable `ReDfa.hash_slots`** (`runtime-re/{pino_json,pino_regex,pino_str}.c`): 8-byte SWAR accelerates JSON string escaping, shared shortest-decimal formatter removes the 17-iteration `snprintf`/`strtod` loop, `seal_ascii` avoids rescanning large ASCII regex replacements, and growable `hash_slots` trims `ReDfa`'s fixed 8 KiB table.
- **Ticket `195` — Shared `http_header_layout` helper, `s->cursor` advancement in `json_events.pino` & indexed `enclosing_fn_of_token` in `Checker/http_pool.pino`** (`self-host/modules/{CEmitter/{services,http_pool,json_events,loops},Checker/http_pool}.pino`): deduplicates native `HTTPHeader` layout lookup, avoids rescanning strings before JSON numbers, and indexes function spans for many-pool programs.
- **Ticket `196` — Native `executable_path()` primitive for `Modules.pino` `executable_stdlib`** (`runtime-re/pino_io.c` + `self-host/modules/Modules.pino`): replaces the one-time PowerShell/CIM child (`~768 ms`) with `GetModuleFileNameW` / `readlink("/proc/self/exe")` (`< 1 ms` cold installed `STD::` lookup).

## Open (Active Native Pino)

- **Ticket `136`:** `pino check` writes diagnostics to `stdout` while `pino run` writes diagnostics to `stderr` (inconsistent stream convention across CLI subcommands).
- **Ticket `155`:** Strict C runner (Windows 1 MB default stack + debug RC frame sizes) required a conservative `24`-level nesting guard (`PN2020`) in `self-host/modules/Parser/`.
- **Ticket `157`:** `self-host/modules/Checker/` can retain a provisional return type on earlier recursive call expressions, requiring `Lowerer/` to re-read the final signature from the symbol table.
- **Ticket `159`:** FTLC 0.4.26 on Windows returns `ENOSYS` from POSIX `fork()` in `pino_io.c`; worked around in `self-host` FTLC unity output via `posix_spawnp`.

## Resolved (recent — 0.6 Sprint)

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
