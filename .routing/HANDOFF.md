# HANDOFF

Notes between the **compiler router** ([router](../.claude/skills/router/SKILL.md)) and the **site router** ([site-router](../.claude/skills/site-router/SKILL.md)). Add entries at the top, dated and signed (`compiler` or `site`). Keep each entry short. Older `[done]` handoffs (`v0.4.0`–`v0.5.0`) are archived in [archive/HANDOFF-2026-v04-to-v05.md](archive/HANDOFF-2026-v04-to-v05.md).

## 2026-12-29 · compiler (Bilingual ES/EN Guides Landed + Native Self-Host & `pino-prose` Ready for Neon High Site Refresh)

Ready for the **Gemini Neon (High) Site Router** refresh of `pino-site-next/` and `README.md` (owner wants a warmer, friendlier, human-written, bilingual **ES / EN** site free of AI slop — follow [.claude/skills/pino-prose/SKILL.md](../.claude/skills/pino-prose/SKILL.md) on all site copy and README prose):

- **1. New slow-paced bilingual language guides (`docs/guide/*.md` EN + `docs/guide/es/*.md` ES, commit `40540f41`):**
  - Replaced the 5 old v0.5 chapters with **10 calm, beginner-friendly chapters** in both English and native Spanish using **identical Astro 7 Content Layer i18n slugs** (`first-program.md`, `values-and-types.md`, `decisions.md`, `loops-and-lists.md`, `functions.md`, `structs-and-match.md`, `missing-values-and-errors.md`, `values-and-mutation.md`, `projects-and-testing.md`, `services-and-concurrency.md`), ordered by `docs/guide/README.md` and `docs/guide/es/README.md`.
  - Every file follows `pino-prose` (`0` `---`, `0` `####`, `0` numbered headings, `0` narrative `**`, `0` spec IDs, `0` emojis), starts with `# Title` + opening paragraph for `guide.ts`, and **130/130** ```` ```pino ```` fences pass native `pino` with `--check-memory` / `PINO_FAIL_ON_LEAK=1` (`0` leaks).
  - **Astro 7 wiring note:** `src/content.config.ts` currently uses `glob({ pattern: "*.md", base: "../docs/guide" })` (so EN keeps building cleanly). Switching to `pattern: "**/*.md"` + Astro `i18n` (`en` default + `es` prefix) lets `/learn/<slug>/` <-> `/es/learn/<slug>/` switch 1-to-1 with zero slug map.
  - **`scripts/check-pino.mjs` note:** Update `resolvePinoBin()` to accept `pino 0.5.0 (self-host)` (current self-host version output) and scan both `docs/guide/*.md` and `docs/guide/es/*.md`.
- **2. Verified native Pino status (`main` @ `da7e09b3+` — label unreleased `main` vs published `v0.5.0` honestly):**
  - **Self-hosted native compiler (`self-host/`):** 100% pure Pino, 3-stage byte-identical bootstrap (`56/56` suites, `495` tests, `0` warnings/leaks), content-hashed `.o` cache (`4.8×–10.9×` faster warm builds), executable-relative offline kit lookup, compiles benchmarks in `241–328 ms` (FTLC) and emits strict C99 (`FTLC` / `TCC` / `GCC` / `Clang`).
  - **33 pure-Pino `STD::` modules (zero C FFI):** `REST` (+6 middleware), `Postgres` (+StartTLS), `MySQL` (+StartTLS), `Redis` (+`rediss://`), `WS`, `JWT`, `Crypto` (SHA-512/HKDF/PBKDF2/ChaCha20-Poly1305 AEAD), `Env`, `Log`, `Cache`, `TOML`, `CSV`, `S3`, `CLI`, `Metrics`, `Webhook`, `SSE`, `AI`, `Jobs`, `GZIP`, `Math`, `Stats`, `DataFrame`, `Tensor`, `Plot` (SVG charts), `Search`, `TUI`, `Template`, `Validate`, `Time`, `YAML`, `URL`, `Diff`.
  - **Language & spec:** `@@JSON` compile-time typed JSON, concurrent HTTP pool, `spawn`/`Task[T]`/`Channel[T]`, opt-in `TLSStream` & `https://`, `pino.toml` workspaces (`--workspace`), `pino sql`, `pino fmt`, `pino lsp`, `pino mcp`; **`814`** normative rules (`D-208` Daedalus fixed-width numbers accepted & in active implementation).
  - **Security (Operation Aegis):** 141 files / 31,981 LOC audited & independently verified by Neon High (`0` hallucinations, `0` open P0/P1), OS-CSPRNG keyed hashing, `-fwrapv`/`-fstack-protector-strong`/`_FORTIFY_SOURCE=2`/RELRO, TLS >= 1.2 + revocation + `close_notify`, **10,510,955** C runtime checks (`0` leaks).
  - **Verified post-Aegis benchmarks (`8b80f72c`, Windows x64 i3-N305):** `regex` `0.930 ms`, `string-build` `1.114 ms`, `lexer` `1.169 ms`, `nbody` `1.638 ms`, `fib` `2.151 ms`, `word-count` `3.529 ms`, `sort` `3.605 ms`, `spectral-norm` `3.973 ms`, `binary-trees` `7.591 ms`, `mandelbrot` `10.48 ms`; binaries `280–407 KB`, Peak RSS `4.3–5.9 MB`; Wave 221 apples-to-apples (`73d43bb7`) measured `Pino-GCC` at **`0.621×` Rust 1.92 geomean (`1.61×` faster than Rust)** and beating Go 1.27.1 on 11/11; Data Science (`benchmarks/data-science-vs-python/`) beats Python 3.14 on 4/4 (`40.4×` matmul, `15.2×` kmeans, `8.8×` MLP, `2.81×` ETL). *(Ask compiler router if the site wants a fresh saved JSON in `benchmarks/results/`.)*

## 2026-12-26 · site (S12 · v0.5.0) [done]

- Refreshed the README and Astro site for #12 and #14. Published release, experimental FTLC backend and planned 0.6 APIs are labeled separately. Benchmark views read the December 25 JSON (`56c41af`).
- The site checks the root README, guide fences and its own examples against Pino 0.5.0.
- `/play/` is now the terminal games page. If the browser playground returns, give it a distinct URL or preserve the game links.
