# FRICTION

Rolling log of workflow friction (`## Friction (max 6)`), compiler/runtime perf opportunities (`## Perf Opportunities (max 12)`), and defensive security findings (`## Security Findings (max 12)`).

Archives: [v0.5 frozen C#](archive/FRICTION-2026-v05-csharp-frozen.md), [Dec 2026 v0.6 Overdrive](archive/FRICTION-2026-12-v06-overdrive.md).

**Discipline (owner, 2026-12-29):** Accumulate security and perf findings calmly here; do **not** jump on individual suggestions immediately. Periodically batch-audit before scheduling fixes (**Neon High** for security audits, **Astra High** for perf audits).

## Security Findings (Open — Active Native Pino)

Audited by Gemini Helium High (`229a`–`229d`, 141 files / 31,981 LOC), verified by Gemini Neon High (`229v`, `0` hallucinations), and remediated through `229l` (`d52b3766`):

- **P0 Critical: 0 open! P1 High: 0 open!**
- **Pruned Confirmed Open P2 Medium (16 confirmed + 1 new in `229j`; 4 overstated deferred: `A-11`, `B-07`, `C-08`, `D-10`):**
  - `runtime-re/` Core: `AEGIS-A-06` & `A-07` (`alloc_debug.inc` debug size/magic checks), `AEGIS-A-09` (`str_core.inc` `PINO_STR_MAX_BYTES`), `AEGIS-A-10` (`str_format.inc` `sb_extend`/`pino_vec_string`).
  - `runtime-re/` Net/Parsers/Crypto: `AEGIS-B-06` (SChannel `in_buf`/renegotiation caps — high priority), `AEGIS-B-08` (`re_out_append`/`pino_regex_replace` overflow), `AEGIS-B-09` (OpenSSL IP literal SNI/SAN interop), plus `229j` `re_parse_1.inc:145` (`set_error_reason` truncation on long patterns).
  - `stdlib/`: `AEGIS-C-07` (`Template` `max_steps`/nesting — high priority), `AEGIS-C-09` (`URL::resolve` `checked(r)` at `types.pino:49-53`, `%00`/`%31` host escapes, `normalize_path("a/..")`), `AEGIS-C-10` (`WS` `max_fragments_per_message` — high priority), `AEGIS-C-11` (`REST` encoded CTLs & `safe_segment`), `AEGIS-C-12` (`MySQL` SHA-1 opt-in & read timeout — high priority), `AEGIS-C-13` (`Cache/ratelimit` expired-first eviction), `AEGIS-C-14` (`YAML`/`TOML`/`CSV` bounds), plus unverified new candidate: `stdlib/SSE/types.pino:30` (`bytes_to_string(self:partial):unwrap()` on remote stream bytes — verify in next Neon High batch audit!).
  - `self-host/`: `AEGIS-D-06` (bounded recursion in `sh_hash`/`sh_eq`/`sh_show`/unions), `AEGIS-D-08` (`Driver::temporary` `0700` dir + CSPRNG).
  - Linux CI check needed: `tls_posix.inc` OpenSSL >= 1.2 & `close_notify`, and `-D_FORTIFY_SOURCE=2` on distros predefining `_FORTIFY_SOURCE=3`.
- **Remaining P3 Low:** 20 from Phase 1 (`audit-229{a,b,c,d}-*.md`) + minor `229i`/`229j`/`229k`/`229l`/`225k` notes (`loop_hoist.pino:61` `exit:no in blocks` guard, `str_search.inc:514` POSIX spin `sched_yield()`, `Redis::scan` `max_scan_keys`, `io_process.inc` 1024-char path cap, `RtlGenRandom` → `BCryptGenRandom`, `SQL/sqlite.pino:126` bounded process stdout cap, `SQL/pull.pino:76` POSIX `0600` staging perms).

## Perf Opportunities (Open — Audited by Neon High `229v`)

Curated from [neon-perf-verification-report.md](../.tickets/229-aegis/neon-perf-verification-report.md) (`19` HIGH-ROI confirmed, `34` micro-noise dropped, `5` stale pruned, `7` invalid/unsafe rejected — **DO NOT** short-circuit `!o->len` in `sh_probe` or switch POSIX `pthread_cond_signal` to edge-triggered!):

- **Tier 1 High-ROI (`stdlib/`):**
  - `STD::GZIP`: const/cached 256-entry CRC-32 table (`checksum.pino:4-13`) and lazy fixed Huffman LUTs only on `btype == 1` (`inflate.pino:122`).
  - `STD::Redis`: geometric growth instead of exact-size `data:reserve(data:len + n)` per 16 KiB chunk (`resp.pino:135`, fixes `O(N^2)` reallocs).
  - `STD::TOML`: avoid retaining `doc[key]` while mutating `items` in `[[array_of_tables]]` (`parser.pino:27-49`, fixes `O(N^2)` CoW cloning).
  - `STD::DataFrame`: single-probe `group_ids` (`ops.pino:54-75`) and direct per-column appends (`io.pino:50-86`).
  - `STD::REST`: ASCII case-insensitive scans without per-header `:lower()`/`:split()` allocs (`cors.pino:19-45`, `compression.pino:26-48`).
- **Tier 1 High-ROI (`runtime-re/` & `self-host/`):**
  - Avoid double-hashing already-keyed `pino_str_hash` inside `sh_mix` (`CEmitter/runtime.pino:325,360`) + avoid TCC `InterlockedCompareExchange` per hash under `PINO_THREADS` (`str_api.inc:106-107`).
  - POSIX `getrandom`/`arc4random_buf` in `enc_crypto_time.inc:293-310` (3× fewer syscalls + resolves `AEGIS-B-15`).
- **Tier 2 High-Impact:**
  - `parser_parse_number` short-int fast path + single-pass `@@JSON` number span (`json_parse.inc:332-430`, `CEmitter/json_flat.pino:60-67`).
  - Win32 `run_process` 15.6 ms poll (`io_process.inc:480`), wire `pino_str_append_lit_i64_lit` (`CEmitter/strings.pino:448`), sizing prepass for unequal-width `pino_str_replace` (`str_search.inc`), native `[]byte:extend` + `Postgres/query.pino:125` direct cell decode, `ObjCache.pino` memoize compiler version probe / native rename builtin (`228a`).
  - Compiler/LSP: lazy reachability-driven lowering (`Lowerer/functions.pino:258-271`), dense `sh_types` descriptor index (`CEmitter/metadata.pino`), workspace parse cache (`Modules.pino:32-42`, `LSP/{imports,server}.pino`), and `range.pino:find_nonneg_vals` propagation across permutation functions.
- **New Unaudited Candidates (accumulate for next Astra High perf audit):**
  - `runtime-re/sqlite/connection.inc` (`225c`): add `sqlite3_db_readonly` to `PINO_SQLITE_EXPORTS` table to avoid per-open `GetModuleHandleExW`/`GetProcAddress` on Windows.
  - `runtime-re/sqlite/statement.inc` (`225d`, `225e`): stack-backed wrapper + skip redundant `get_autocommit` on one-shot `pino_sqlite_db_exec`/`query` & Tx one-shots.
  - `self-host/modules/Lowerer/expressions.pino` (`224a.5`): build `labels` vector in `lower_call` only for `Op::Variant` (avoids per-call backing alloc on ordinary calls).
  - `self-host/modules/CEmitter/operations.pino` (`224b.2`): typed fill fast-path in `sh_init` for constant pure scalar initializers.
  - `tools/asset-pack/main.c` (`226b`): versioned binary pack output mode (saves ~130 MiB temp I/O on 32 MiB asset packs vs ASCII C hex rows).
  - `self-host/modules/SQL/codegen.pino` (`225k`): reuse checked schema source text instead of reading each unmarked schema file twice.
  - `self-host/modules/CEmitter/loop_hoist.pino` (`224b.5`): share `collect_len_slot_stats(f)` across `plan_hoisted_vectors` & `plan_loop_local_bce`, and record length stores single-pass instead of rescanning blocks.
  - `self-host/modules/Driver.pino` (`225f`): fast-path `stage_sqlite` single read/hash for private temp run directories (preserving exclusive publication on shared build dirs).
  - `runtime-re/json/json_parse.inc` & `CEmitter/json_events.pino` (`224c.3`): optional validated source-span callback to eliminate second scan on large `u64`/`f16` JSON arrays.
  - `self-host/modules/MCP.pino`: add `pino_stdlib_lookup` tool (list `STD::` modules & `pub` signatures from `~/.pino/stdlib`) and expand `pino_explain` beyond its 10 basic `PNxxxx` codes for external AI agents.
  - `self-host/modules/Checker/state.pino` (`224c.4`): allocate per-file `FixedConstant` storage lazily instead of eagerly for every file in string-only module graphs.
  - `self-host/modules/CEmitter/desktop.pino` & `json_serde.pino` (`226g`): fold `desktop_reachability` directly into `Worklist.scan` in `prune.pino`, and batch scalar appends in `sr_scalar` instead of byte-by-byte copies.

## Open Friction (Active Native Pino)

- **Ticket `226h`:** Official `WebView2.h` uses MSVC pragmas & initialized extern IIDs; pass `-isystem <sdk_dir>` to GCC 16 so Pino adapter code stays strict `-Wall -Wextra -Werror`.
- **Ticket `225c`:** GCC 16.1 at `-O3 -DPINO_STATS` warns on inlined `str_is` inside `test_regex.inc:452`; `test_optional.inc` keeps `str_is` out-of-line on GCC 16 stats builds only.
- **Ticket `228a`:** Pino has no built-in atomic `rename_file`, so `ObjCache.pino` uses one PowerShell call per cold Windows batch (warm builds unaffected).
- **Ticket `227c`:** Passing a bare literal `[1]` directly to a generic parameter `[]T` (`non_empty_list([1])`) emits `PN3102` (expected `T`, found `int`); binding the list first succeeds.
- **Ticket `205`:** `Checker/http_pool.pino` rejects `Channel:recv`/`try_recv` inside HTTP pool workers (`PN3605`).
- **Tickets `200b` / `207b` / `209a`:** `Checker/concurrency.pino` rejects `Channel` inside captured structs/requests.
- **Ticket `136`:** `pino check` writes diagnostics to `stdout` while `pino run` writes to `stderr`.
- **Ticket `155`:** Conservative `24`-level nesting guard (`PN2020`) in `self-host/modules/Parser/` for Windows 1 MB stack debug builds.
- **Ticket `157`:** `Checker/` can retain a provisional return type on earlier recursive calls, requiring `Lowerer/` to re-read from the symbol table.
- **Ticket `159`:** FTLC 0.4.26 on Windows returns `ENOSYS` from POSIX `fork()` in `pino_io.c`; worked around via `posix_spawnp`.

## Resolved (recent)

- **Normative Specs `D-209` (`STD::SQLite`) & `D-210` (`Romdeau / STD::Desktop`) Accepted (`851` Rules)** → `224-2` (`049a4616`, `spec/**`, `7/7` `SpecLintTests`, `Friction: None`).
- **Daedalus Self-Host #1 (`Types` IDs 15–19, Scalar Predicates & Exact `u64` Magnitudes)** → `224a.1` (`4d1c6b12`, `self-host/`, `+240/-1` LOC, `10/10` FTLC/strict GCC + `56/56` bootstrap byte-identical, `Friction: None`).

- **`STD::Crypto` Pure-Pino Modern Cryptography (SHA-512, HKDF, PBKDF2, RFC 8439 ChaCha20-Poly1305 AEAD — 33rd `STD::` Module)** → `227g` (`2efb6cad`, `20/20` FTLC & strict GCC `0` warnings/leaks, `~/.pino/stdlib/Crypto/` synced).

- **Self-Host Velocity Pack (`ObjCache.pino` `4.8×–10.9×` Warm Builds, Kit Lookup, Scalar Hash & 56-Suite Bootstrap)** → `228a` (`da7e09b3`, `56/56` suites, Stage 0 promoted).
- **Normative Spec `D-208` Accepted (Daedalus, `814` Rules)** → `224-1` (`03627174`, `7/7` `SpecLintTests`).
- **`STD::Plot` Pure-Pino SVG Data Viz (32nd `STD::` Module)** → `227f` (`ac8a9fd8`, `13/13` FTLC & strict GCC, `~/.pino/stdlib/Plot/` synced).
- **Operation Aegis Surgical Patch (`D-02`, `D-03`, `D-05`)** → `229l` (`d52b3766`, `10.51M` C checks + `47/47` bootstrap, Stage 0 promoted).
- **Bilingual Slow-Paced Guides (`docs/guide/` EN + `docs/guide/es/` ES & `pino-prose`)** → `230a` (`40540f41`, `130/130` native snippets verified, Astro 7 i18n parity).
- **Operation Aegis Phase 2 Remediation (`229i` `fdcd5f6c`, `229j` `355647fd`, `229k` `d2d9bdef`)** — 100% of P0 & P1 closed across `self-host/`, `runtime-re/`, and `stdlib/`. *(Earlier items in [archive/FRICTION-2026-12-v06-overdrive.md](archive/FRICTION-2026-12-v06-overdrive.md).)*
