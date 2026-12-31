# HANDOFF

Notes between the **compiler router** ([router](../.claude/skills/router/SKILL.md)) and the **site router** ([site-router](../.claude/skills/site-router/SKILL.md)). Add entries at the top, dated and signed (`compiler` or `site`). Keep each entry short. Older `[done]` handoffs (`v0.4.0`–`v0.5.0`) are archived in [archive/HANDOFF-2026-v04-to-v05.md](archive/HANDOFF-2026-v04-to-v05.md).

## 2026-12-30 · site (S13 to S17 · Full Bilingual EN/ES v0.6.0 Site Refresh, Expressive Layouts & 2026-12-30 Benchmarks) [done]

- Completed the full route-by-route bilingual refresh of `pino-site-next/` and root `README.md` targeting upcoming `v0.6.0` (Gemini Neon High as Site Router for prose, verified snippets, and specs; GPT-6.3 Astra High/XHigh for expressive Astro UI, bespoke inline SVG art, and reduced-motion animations).
- Switched `pino-site-next/` and `README.md` to the fresh `2026-12-30-windows-x64.json` self-hosted 9-language compute suite (`8/10` wins & `1.77x` geomean vs Rust, including `pino-ftlc`), plus `RestBench.astro` (`benchmarks/rest-vs-go/`: `57,541` GET RPS, `8x` less RAM, `11.5x` smaller binary vs Go 1.27.1), `DataScienceBench.astro` (`benchmarks/data-science-vs-python/`: `40.4x` vs Python 3.14), and real self-hosting metrics (`27,088` vs `88,735` prod LOC).
- `pino-site-next/` builds 36 static pages with 100% 1-to-1 `EN / ES` parity (`/` <-> `/es/`, 10-chapter bilingual `/learn/`, 35-module `/stdlib/`, `/install/`, `/performance/`, `/play/`, `/status/`, `/about/`), extensible `src/i18n/locales.ts` ready for `fr`, `ru`, `zh`, and `ja`, `140/140` `check:pino` passing, `36/36` CSS linked, and zero em-dashes across all 16 non-guide HTML pages and `README.md`. Uncommitted in the working copy for owner review.

## 2026-12-30 · compiler (Unreleased `v0.6.0` Preview — Bilingual Guides, Self-Hosting Proof & Fresh 9-Language + REST Benchmarks)

Ready for the **Gemini Neon (High) Site Router** refresh of `pino-site-next/` and `README.md`.

**Version labeling rule (CRITICAL):** All compiler capabilities, stdlib expansions, dogfooding stats, and 2026-12-30 benchmarks below come from **unreleased `v0.6.0` (`main` @ `68ea0417+`, self-hosted native compiler)** — **NOT** the published `v0.5.0` release. Label **unreleased `v0.6.0` (on `main`)** vs **published `v0.5.0`** explicitly everywhere on the site and README, and follow [.claude/skills/pino-prose/SKILL.md](../.claude/skills/pino-prose/SKILL.md) (warm, human, bilingual ES/EN, zero AI slop).

### 1. New slow-paced bilingual language guides (`docs/guide/*.md` EN + `docs/guide/es/*.md` ES, commit `40540f41`)
- Replaced the 5 old v0.5 chapters with **10 calm, beginner-friendly chapters** in both English and native Spanish using **identical Astro 7 Content Layer i18n slugs** (`first-program.md`, `values-and-types.md`, `decisions.md`, `loops-and-lists.md`, `functions.md`, `structs-and-match.md`, `missing-values-and-errors.md`, `values-and-mutation.md`, `projects-and-testing.md`, `services-and-concurrency.md`), ordered by `docs/guide/README.md` and `docs/guide/es/README.md`.
- Every file follows `pino-prose` (`0` `---`, `0` `####`, `0` numbered headings, `0` narrative `**`, `0` spec IDs, `0` emojis), starts with `# Title` + opening paragraph for `guide.ts`, and **130/130** ```` ```pino ```` fences pass native `pino` with `--check-memory` / `PINO_FAIL_ON_LEAK=1` (`0` leaks).
- **Astro 7 wiring note:** `src/content.config.ts` currently uses `glob({ pattern: "*.md", base: "../docs/guide" })`. Switching to `pattern: "**/*.md"` + Astro `i18n` (`en` default + `es` prefix) lets `/learn/<slug>/` <-> `/es/learn/<slug>/` switch 1-to-1 with zero slug map.
- **`scripts/check-pino.mjs` note:** Update `resolvePinoBin()` to accept `pino 0.5.0 (self-host)` (current version string printed by `main`) and scan both `docs/guide/*.md` and `docs/guide/es/*.md`.

### 2. Unreleased `v0.6.0` (`main` @ `68ea0417+`) Capabilities
- **Self-hosted native compiler (`self-host/`):** 100% pure Pino, 3-stage byte-identical bootstrap (`56/56` suites, `495` tests, `0` warnings/leaks), content-hashed `.o` cache (`4.8×–10.9×` faster warm builds), executable-relative offline kit lookup, emits strict C99 (`TCC` / `FTLC` / `GCC` / `Clang`).
- **35 `STD::` modules (33 pure-Pino zero-FFI + live `STD::SQLite` + live `STD::Desktop`):** `REST` (+6 middleware), `Postgres` (+StartTLS), `MySQL` (+StartTLS), `Redis` (+`rediss://`), `WS`, `JWT`, `Crypto` (SHA-512/HKDF/PBKDF2/ChaCha20-Poly1305 AEAD), `Env`, `Log`, `Cache`, `TOML`, `CSV`, `S3`, `CLI`, `Metrics`, `Webhook`, `SSE`, `AI`, `Jobs`, `GZIP`, `Math`, `Stats`, `DataFrame`, `Tensor`, `Plot` (SVG charts), `Search`, `TUI`, `Template`, `Validate`, `Time`, `YAML`, `URL`, `Diff`, **`SQLite`** (embedded SQLite 3.55.0 with WAL, transactions, savepoints, authorizer, worker-local concurrency, live `pino sql pull sqlite://`, 0 bytes when unused), and **`Desktop`** (Romdeau Windows: `embed_dir`, offline static C99 asset tables, `App:bind` automatic typed JSON IPC codecs, Windows WebView2 C99 COM adapter, 0 bytes when unused).
- **Language & spec:** **Public Project Daedalus fixed-width numerics (`i32`, `u32`, `u64`, `f32`, `f16` live in CLI/LSP/MCP with dense vectors, exact `@@JSON`, raw thread snapshots, 0 bytes when unused)**, `@@JSON` compile-time typed JSON, concurrent HTTP pool, `spawn`/`Task[T]`/`Channel[T]`, opt-in `TLSStream` & `https://`, `pino.toml` workspaces (`--workspace`), `pino sql` (`mysql://` + `sqlite://`), `pino fmt`, `pino lsp`, `pino mcp`; **`851`** normative rules (`D-200`..`D-210` all accepted).
- **Security (Operation Aegis):** 141 files / 31,981 LOC audited & independently verified by Neon High (`0` hallucinations, `0` open P0/P1), OS-CSPRNG keyed hashing, `-fwrapv`/`-fstack-protector-strong`/`_FORTIFY_SOURCE=2`/RELRO, TLS >= 1.2 + revocation + `close_notify`, **10,519,147** C runtime checks (`0` leaks).

### 3. Real-World Dogfooding Story: Replacing C# / .NET 11 with Pure Pino (unreleased `v0.6.0`, measured 2026-12-30)
Our strongest proof that Pino works for real systems software is that we rewrote Pino's own compiler in Pino, froze the C# / .NET 11 implementation (`pino-csharp-re/`), and immediately unlocked much faster iteration speed with **3×–4× less code**:
- **Code compactness (`main` @ `5f619ea1`):**
  - Frozen C# / .NET 11 compiler (`pino-csharp-re/`): **`88,735` prod LOC** across `149` `.cs` files (**`131,078` total LOC** across `268` files with tests) — and that was v0.5 *before* Daedalus, `STD::SQLite`, `STD::Desktop`, workspaces, `pino sql`, `@@JSON`, `ObjCache`, or the 35-module stdlib.
  - Self-hosted Pino compiler today (`self-host/`): **`27,088` prod LOC** across `94` `.pino` files (`40,246` total LOC with `46` test files) — **3.28× smaller than the C# compiler's production code alone** while delivering far more features (compiler + LSP + MCP + formatter + workspaces + `pino sql` + `ObjCache` + Daedalus + SQLite + Desktop).
  - All 35 `STD::` modules (`stdlib/`): **`15,723` prod LOC** across `125` files (`21,933` total with tests).
  - **Combined punchline:** The entire native self-hosted compiler (`27,088` LOC) + all 35 standard library modules (`15,723` LOC) = **`42,811` prod LOC of Pino** — **less than half of the old C# compiler's production code (`88.7k`)** and **less than one-third of the old C# repository (`131k`)**, backed by a focused `20,970`-LOC modular C99 runtime (`67` files, `<= 712` LOC/file, optional subsystems pruned to 0 bytes when unused).
  - **Why 3×–4× less code?** Three concrete reasons: (1) Pino expressiveness (`union` + `match`, `?` / `or {}`, local inference, `for i in n`, `"$x"` interpolation, directory modules without class/namespace/header boilerplate), (2) smart C99 backend (delegating x86-64/ARM64/SIMD/inlining to GCC/Clang/FTLC/TCC instead of maintaining 500k LOC of custom machine-code backend), and (3) `<= 750` LOC/file discipline (second-system clarity without bloated abstractions).
- **Iteration speed & resource footprint (C# / .NET 11 NativeAOT vs self-hosted Pino today, Windows x64 i3-N305):**
  - **Full compiler dev rebuild:** C# `dotnet build` took **`22–53 s`** and **`~800 MB` RAM** (`157 s` for NativeAOT Release); today's 3.3× more capable self-hosted Pino compiler rebuilds itself cleanly in **`6.0–11.2 s`** (`~100 MB` peak RSS) via FTLC — and with `ObjCache` (`228a`), warm C rebuilds are **`4.80×`** (GCC medium), **`10.90×`** (GCC high), and **`4.29×`** (TCC) faster.
  - **Compiler binary size:** C# NativeAOT `pino.exe` was **`12.50 MB`**; today's full self-hosted `pino.exe` is **`5.94 MB`** (FTLC) / **`~3.99 MB`** (GCC), and compiled user binaries are **`280–579 KB`**.
  - **Self-check & memory:** `pino check self-host/main.pino` (all 94 compiler files) completes in **`1.32 s`** using **`53.2 MB` peak RSS** (vs `~800 MB` for `.NET` builds).
  - **Real velocity outcome:** Byte-identical 3-stage self-hosting (`stage2.c == stage3.c`, `56/56` parallel suites in `~2.6 min`, `0` leaks, zero `.NET` builds) let us ship 35 stdlib modules, Operation Aegis security hardening, Project Daedalus, `STD::SQLite`, and Windows `STD::Desktop` in days instead of months.

### 4. Fresh Idle Benchmarks — Unreleased `v0.6.0` (`main` @ `68ea0417`, 2026-12-30, Windows 11 x64 Intel Core i3-N305)
All results below were measured on an idle laptop and are saved in git for the site's benchmark pages to consume directly:

- **Full 9-Language Systems Compute Suite (`benchmarks/results/2026-12-30-windows-x64.{json,md}`, 11 benchmarks, 5 timed runs + 1 warmup):**
  - Covers **`pino-c` (TinyCC low)**, **`pino-ftlc` (FTLC medium)**, **`pino-medium` (GCC medium)**, **`pino-gcc` (GCC high)**, **`go` 1.27.1**, **`rust` 1.92.0**, **`csharp` .NET 11.0.101**, **`bun` 1.4.4**, and **`python` 3.14.5**.
  - **In-process compute geometric mean (10 compute kernels, relative to Rust `1.000×`; lower is faster):**
    - **`pino-gcc` (GCC high):** **`0.565×` Rust (`1.77×` faster than Rust)** — wins **8/10 vs Rust**, **9/10 vs Go** (`3.36×` Go, `3.93×` Bun, `8.39×` C#, `24.07×` Python).
    - **`pino-medium` (GCC medium):** **`0.574×` Rust (`1.74×` faster than Rust)** — within 2% of GCC high, wins **7/10 vs Rust**, **9/10 vs Go** (`3.31×` Go, `3.87×` Bun, `8.25×` C#, `23.69×` Python).
    - **`pino-ftlc` (FTLC medium):** **`0.653×` Rust (`1.53×` faster than Rust)** — wins **5/10 vs Rust**, **8/10 vs Go**, while compiling benchmarks in **`262–533 ms`**!
    - **`pino-c` (TCC low):** **`3.749×` Rust** — instant compiles in **`132–302 ms`**, smallest RSS (`3.70–4.83 MB`), beats Rust on `regex` (`4.57 vs 7.70 ms`).
    - Baselines: `rust` `1.000×`, `go` `1.897×`, `bun` `2.219×`, `csharp` `4.735×`, `python` `13.590×`.
  - **Wall-clock geometric mean (all 11 incl. startup):** `pino-ftlc` **`0.875×`**, `pino-gcc` **`0.887×`**, `pino-medium` **`0.957×`** vs `rust` `1.000×`, `pino-c` `1.503×`, `go` `1.520×`, `bun` `2.446×`, `python` `6.611×`, `csharp` `6.785×`.
  - **Footprint:** Pino **`3.70–5.96 MB` Peak RSS** (vs Go `5.75–11.79 MB`, Python `10.88–15.53 MB`, C# `22.05–32.82 MB`, Bun `21.98–37.71 MB`) and **`280–409 KB`** binaries (vs Go `2,435–3,024 KB`).
  - **Site JSON pointer:** Switch `pino-site-next/` benchmark views from the old `2026-12-25` JSON to [benchmarks/results/2026-12-30-windows-x64.json](../benchmarks/results/2026-12-30-windows-x64.json) (clearly badged **Unreleased v0.6.0 · Dec 30, 2026**).

- **Head-to-Head Concurrent REST Microservice: Pino (`STD::REST` + `@@JSON`) vs Go 1.27.1 (`net/http` + `encoding/json`)** — clean idle reference run saved in [benchmarks/rest-vs-go/README.md](../benchmarks/rest-vs-go/README.md) (4 workers / `GOMAXPROCS=4`, 3 interleaved rounds, `360,000` timed requests + `18,000` warmups = `378,000` total, `0` HTTP errors, closed-loop loopback `QueryPerformanceCounter`, `GET /text` + typed JSON `POST /api/v1/receipts/shop`):
  - **Pino-FTLC (`--opt medium --unity`):** **`1,080 ms` build** (**8.7× faster build than Go**), **`731.5 KB`** binary (**9.1× smaller**), **`6.52 MB`** Peak RSS (**8.0× less RAM**), **`57,541` GET RPS** (`p50 0.0649 ms`, `p99 0.1312 ms`) & **`52,413` POST RPS** (`p50 0.0702 ms`, `p99 0.1526 ms`) — **1.95× GET / 1.61× POST** faster than Go with **2.7×–2.9× tighter p99**!
  - **Pino-GCC (`--opt high --unity`, stripped):** **`579.0 KB`** binary (**11.5× smaller than Go**), **`6.12 MB`** Peak RSS (**8.5× less RAM**), **`47,543` GET RPS** (`p50 0.0660 ms`, `p99 0.1910 ms`) & **`47,744` POST RPS** (`p50 0.0706 ms`, `p99 0.2120 ms`) — **1.61× GET / 1.47× POST** faster than Go!
  - **Go 1.27.1 (`-ldflags="-s -w"`):** `9,373 ms` build, `6,661.0 KB` binary, `52.09 MB` Peak RSS, `29,521` GET RPS (`p50 0.0968 ms`, `p99 0.3504 ms`) & `32,558` POST RPS (`p50 0.1050 ms`, `p99 0.4423 ms`).
  - *(Always keep the honest methodology note: closed-loop local loopback with 4 connections, not saturated external network capacity.)*

- **Data Science vs Python 3.14 (stdlib reference, no NumPy/BLAS)** — [benchmarks/data-science-vs-python/README.md](../benchmarks/data-science-vs-python/README.md): beats Python 4/4 (`matmul_128` **`40.4×`** `5.17 vs 208.97 ms`, `stats_kmeans` **`15.2×`** `7.20 vs 109.60 ms`, `mlp_train` **`8.8×`** `64.0 vs 560.7 ms`, `dataframe_etl` **`2.81×`** `6.00 vs 16.84 ms`).

## 2026-12-26 · site (S12 · v0.5.0) [done]

- Refreshed the README and Astro site for #12 and #14. Published release, experimental FTLC backend and planned 0.6 APIs are labeled separately. Benchmark views read the December 25 JSON (`56c41af`).
- The site checks the root README, guide fences and its own examples against Pino 0.5.0.
- `/play/` is now the terminal games page. If the browser playground returns, give it a distinct URL or preserve the game links.
