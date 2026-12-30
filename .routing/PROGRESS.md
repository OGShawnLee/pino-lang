# PROGRESS

Current state of Pino Lang. Rules live in [CONTEXT.md](CONTEXT.md) and [spec/SPEC.md](../spec/SPEC.md).

Full history is archived in [archive/](archive/): [Nov 19–23](archive/PROGRESS-2026-11-19-to-2026-11-23.md), [Nov 23–27](archive/PROGRESS-2026-11-23-to-2026-11-27.md), [Nov 28–Dec 27 v0.5 & Bootstrap](archive/PROGRESS-2026-11-28-to-2026-12-27-v05-and-bootstrap.md), and [Dec 27–28 v0.6 Stdlib & Overdrive](archive/PROGRESS-2026-12-27-to-2026-12-28-v06-overdrive.md). Each ticket's `changelog.md` in `.tickets/` holds full verification logs.

**Keep this file short.** One 2–4 line bullet per finished ticket; archive oldest entries once "Done" exceeds ~20 tickets.

## Where we are (2026-12-30)

- **Branch:** `main` at **`0ccee22d`** (**~92% complete** — **ALL THREE flagship pillars are now LIVE end-to-end!**). Canonical repo path: `C:\dev\Systems Programming\Pino`.
- **Active compiler (`self-host/` — pure Pino, Stage 0 `~/.pino/pino.exe` promoted at `0ccee22d`):**
  - 3-stage byte-identical bootstrap (**56/56 parallel suites, 495 tests**, SHA-256 `408DAFFE...`, `0` `PINO_NUMERIC|PINO_SQLITE|PINO_WEBVIEW|PINO_THREADS|PINO_TLS` refs in `stage2.c`, `0` warnings/leaks).
  - **All 3 pillars LIVE in Stage 0:**
    1. **Project Daedalus (`224a.1`–`224c.4`, PUBLIC):** `i32`, `u32`, `u64`, `f32`, `f16` publicly enabled in `pino run`/`build`/`test`/`check`/`lsp`/`mcp` — dense native vectors, checked casts, shortest-roundtrip rendering, canonical `NaN`/±0 map/set keys, raw cross-thread snapshots, exact-precision `@@JSON`, and `0` bytes when unused.
    2. **`STD::SQLite` + `pino sql pull sqlite://` (`225a`–`225g`, `225i`–`225k`, LIVE):** Embedded SQLite 3.55.0 (GCC static + Windows TCC verified DLL), WAL, transactions, depth-32 savepoints, authorizer, concurrent `spawn` workers, plus live `tools/sqlite-pull/main.pino` read-only introspection & atomic sibling replacement.
    3. **`STD::Desktop` / Romdeau Windows (`226a`–`226j`, LIVE):** `embed_dir`, offline static C99 asset tables, `App:bind` automatic typed JSON IPC codecs & bounded replies, verified Windows WebView2 DLL staging (`pino_webview_win.dll` + `WebView2Loader.dll`), and live Evergreen WebView2 C99 COM adapter (`0` bytes when unused).
  - Core features: `D-200` directory modules (`<= 716` LOC max), `D-198` snapshot concurrency, `D-201` compile-time `@@JSON`, `D-202` concurrent HTTP pool, `D-203` `STD::<Module>`, `D-204` bitwise & binary TCP, `D-205` native `pino sql`, `D-206` opt-in `TLSStream`/`https://`, `D-207` `pino.toml` workspaces + LSP, sound reachability pruning (`224-p2`, `-60.8%` C), `NativeDeps.pino`, native release kit, and content-hashed `ObjCache.pino` (`228a`, **`4.8×–10.9×`** faster warm builds).
  - `pino-csharp-re/` is **FROZEN** after `144` (`6,556/6,556` `.NET` tests, `Pino.Wasm` Playground v0.5). Only `SpecLintTests` runs on `.NET` when regenerating `spec/rules.json`.
- **Runtime C99 (`runtime-re/`, synced to `~/.pino/runtime-re/`):** 100% modularized (`<= 712` LOC across all `.c`/`.inc`, `96` files UTF-8/LF), **10,519,147** C checks (`122/122` GCC+TCC compile checks, `allocs=59,219 == frees=59,219`, `0` leaks), including complete opt-in `PINO_NUMERIC`, `PINO_SQLITE`, and `PINO_WEBVIEW`.
- **Standard Library (`stdlib/`, synced to `~/.pino/stdlib/`):** **35 `STD::` modules** — 33 pure-Pino (`REST` +6 middleware, `Postgres` +StartTLS, `MySQL` +StartTLS, `Redis` +`rediss://`, `WS`, `JWT`, `Crypto` SHA-512/HKDF/PBKDF2/ChaCha20-Poly1305 AEAD, `Env`, `Log`, `Cache`, `TOML`, `CSV`, `S3`, `CLI`, `Metrics`, `Webhook`, `SSE`, `AI`, `Jobs`, `GZIP`, `Math`, `Stats`, `DataFrame`, `Tensor`, `Plot` SVG, `Search`, `TUI`, `Template`, `Validate`, `Time`, `YAML`, `URL`, `Diff`) + **live `STD::SQLite`** + **live `STD::Desktop`**.
- **Spec & Guides:** **`851`** normative rules (`spec/rules.json`, `7/7` `SpecLintTests`), `D-200`..`D-210` all accepted. Bilingual slow-paced `pino-prose` guides live in `docs/guide/*.md` (EN) + `docs/guide/es/*.md` (ES, Astro 7 i18n slug parity, `130/130` snippets verified natively).
- **Security (Operation Aegis):** 141 files / 31,981 LOC audited (`229a`–`229d`), independently verified by Gemini Neon High (`229v`, `0` hallucinations), and fully patched (`229i`–`229l`) + P1 `IndexAddr` BCE dominance fix in `224b.5` — **0 P0 Critical and 0 P1 High open**.
- **Benchmarks (Windows x64 i3-N305):**
  - Wave 221 (`73d43bb7`): `Pino-GCC` compute geomean **`0.621×` Rust 1.92 (`1.61×` faster than Rust)**, beating Rust on 10/11 wall-clock (`Pino-FTLC` 9/11) and Go 1.27.1 on 11/11.
  - Post-Aegis sanity (`8b80f72c`, 0% perf penalty): `regex` `0.93 ms`, `string-build` `1.11 ms`, `lexer` `1.17 ms`, `nbody` `1.64 ms`, `fib` `2.15 ms`, `word-count` `3.53 ms`, `sort` `3.61 ms`, `spectral-norm` `3.97 ms`, `binary-trees` `7.59 ms`, `mandelbrot` `10.48 ms`; binaries `280–407 KB`, RSS `4.3–5.9 MB`, FTLC compile `241–328 ms`.
  - Data Science vs Python 3.14 (`164eb62a`): beats Python 4/4 (`40.4×` matmul, `15.2×` kmeans, `8.8×` MLP, `2.81×` ETL).
  - Concurrent REST vs Go 1.27.1 (`25d6714e`, 378k reqs): `43,035` GET / `43,238` POST RPS, `6.21 MB` RSS (`8.3×` less), `554 KB` bin (`12×` smaller).
- **Only 4 polish/packaging tickets left to 100% Windows Singularity (paused by owner to save quota for Neon Site Router + Astra site build):**
  - **Daedalus (1):** `224c.5` (`STD::Math`/`STD::Tensor` `f32` kernels).
  - **SQLite (1):** `225l` (release kit packaging + disabled-byte matrix).
  - **Romdeau Windows + DX (2):** `226m` (real GUI app fixture + startup/RSS/size measurements) & **`226n`** (`pino desktop bindings` TypeScript generator + loopback Vite dev-server HMR mode, drafted!).

## Architecture decisions (accepted)

- **AD-001 (one IR):** typed PIR feeds codegen (Perceus RC + reclaimed 6-class slab + 22 B SSO + Range BCE/`PINO_RESTRICT` + true FBIP `reset`/`reuse`).
- **AD-002 (no GC):** Perceus RC directly, `Pool[T]`/`Handle[T]` for linked graphs, zero-overhead single-threaded RC (atomic/snapshot only on thread crossing).
- **AD-003 (value semantics):** CoW structs/collections, deeply immutable `val`, explicit `mut`, no `null`.
- **AD-004 (0.6+ conventions):** ALL-CAPS acronyms on types/modules/attributes (`JSON`, `HTTPHeader`, `TLSStream`, `GZIP`, `@@JSON`), `snake_case` functions/methods, opaque OS resources closed on final drop, snapshot-isolated OS threads (`spawn`/`Task[T]`/`Channel[T]`).
- **D-208 (Daedalus):** explicit-cast `i32`/`u32`/`u64`/`f32`/`f16`, wrapping fixed-int arithmetic, `f16` computes in `f32`, dense native vectors, canonical same-width NaN/±0 map/set keys, exact-precision `@@JSON`, opt-in `PINO_NUMERIC`.
- **D-209 (`STD::SQLite`) & D-210 (`STD::Desktop` / Romdeau):** opt-in zero-byte-when-unused native bridges (`PINO_SQLITE`, `PINO_WEBVIEW`), SHA-256-pinned wrapper directories, verified offline kits (`SQLite 3.55.0`, `WebView2 1.0.4443.33`), strict CSP/origin isolation (`https://pino.invalid/`).

## Done (recent)

- **226g Romdeau Desktop #10 (`CEmitter/desktop.pino` Automatic JSON IPC Codecs & Windows WebView2 Staging)** (`0ccee22d`, Astra High warm): **`STD::Desktop` live end-to-end** — `CEmitter/desktop.pino` (`348` LOC), automatic codec rooting, bounded replies, verified adjacent Windows DLL loading & staging (`13/13` FTLC/TCC/strict GCC high, `56/56` bootstrap byte-identical, `0` `PINO_WEBVIEW` refs, `0` leaks).
- **224c.4 Daedalus Self-Host #13 (Public Activation, LSP & Release Suite)** (`b855e6c9`, Astra High warm): **Project Daedalus 100% PUBLIC** — `i32`/`u32`/`u64`/`f32`/`f16` enabled across CLI, LSP & MCP (`16/16` `fixed_release_test` FTLC/TCC/strict GCC high, `28/28` LSP, `66/66` legacy suites, `56/56` bootstrap byte-identical, `0` `PINO_NUMERIC` refs, `0` leaks).
- **225i.2 SQLite Pull Companion (`tools/sqlite-pull/main.pino` & Live `pino sql pull sqlite://`)** (`f7a22d20`, Astra Medium warm): **`pino sql pull sqlite://` live end-to-end** against SQLite 3.55.0 (`248` LOC pure Pino + `143` LOC live test script, `19/19` projection tests, atomic replace, locked-file & 8 failure checks, `0` leaks).
- **225g SQLite Compiler #2 (`CEmitter/sqlite.pino` + Full `STD::SQLite` End-to-End)** (`d2b53ef8`, Astra High warm): **`STD::SQLite` live end-to-end** (`23/23` frontend, `18/18` live SQLite 3.55.0 on strict GCC high `484 ms` & TCC DLL, `56/56` bootstrap byte-identical, `0` `PINO_SQLITE` refs, `0` leaks).
- **224c.3 (`fdf91ffc`), 224c.1 (`167a59e1`), 224b.5 (`81fabc51`), 224b.7 (`c678bf63`), 225f (`d86a949b`), 224b.4 (`dbc96e11`), 226c (`dbd49901`), 226f (`f4763569`), 224b.3 (`7877fa93`), 225k (`8c198fcf`), 226b (`5f9636be`), 224b.2 (`adbc0ad7`), 225i.1 (`ab4e281d`), 226e.2 (`85c1ced7`), 225j (`7537b8d5`), 225e (`b1021c9f`), 224a.5 (`85a95d09`), 226j (`349c9351`), 226i (`a8a9dc18`), 225d (`cfe3b52d`), 224a.4 (`940c6138`), 226h (`6cd3be09`), 226e (`9af5fca6`), 226d (`cfc8d645`), 225c (`c8b0c260`), 224a.3 (`94f39d5f`), 225a (`b6383e69`), 225b (`bc4c8563`), 224a.2 (`7a2a2d33`), 226a (`73a49884`), 224-2 (`049a4616`), 224a.1 (`4d1c6b12`), 227g (`2efb6cad`), 228a (`da7e09b3`), 224-1 (`03627174`), 227f (`ac8a9fd8`), 229l (`d52b3766`), 230a (`40540f41`).** *(Earlier details in [archive/PROGRESS-2026-12-27-to-2026-12-28-v06-overdrive.md](archive/PROGRESS-2026-12-27-to-2026-12-28-v06-overdrive.md).)*
