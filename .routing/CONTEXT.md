# CONTEXT

Central routing directory for all agents. Read this first.

## Files
- [spec/SPEC.md](../spec/SPEC.md) & [spec/rules.json](../spec/rules.json): the normative language spec (features, rule IDs, grammar, decisions) and machine-readable rule index (auto-enforced by `SpecLintTests`).
- [conformance/](../conformance/): executable proof of the spec.
- [PROGRESS.md](PROGRESS.md): where we are, what's next, open decisions. History is in [archive/](archive/).
- [FRICTION.md](FRICTION.md): rolling worker friction, perf & security log (`## Friction (max 6)` / `## Perf Opportunities (max 12)` / `## Security Findings (max 12)` in ticket changelogs).
- [docs/guide/](../docs/guide/): the user guide (`values-and-mutation.md`, `surprises.md`, `testing.md`).
- Scoped subsystem maps: `pino-csharp-re/Pino.Compiler/IR/AGENTS.md`, `CodeGen/C/AGENTS.md`, `runtime-re/AGENTS.md`.
- `docs/archive/LANGUAGE_REFERENCE.md` and `docs/archive/ARCHITECTURE.md` are **archived/stale**. Defer to `spec/` and `-re`.

## Project
- **Pino Lang:** a small, statically typed, expression-oriented language for people and AI. It targets Go-like services and games. Values instead of shared references, no `null`, plain-sentence errors, no garbage collector.
- **Active compiler (`self-host/` — pure Pino, promoted to native Stage 0 `pino.exe`):** compiles Pino directly to strict C99 targeting `runtime-re/` via bundled TCC 0.9.27 (dev), GCC/Clang (`--opt medium`/`high`), or opt-in local `tooling/ftlc.exe` (FTLC `0.4.26`). Built-in `check`, `emit-c`, `build`, `run`, `test`, `fmt`, `ir`, `explain`, `mcp`, and `lsp` (LSP 3.17 with import completions, struct snippets, auto-import, and reverse-dep incremental analysis). Verified via `tools\bootstrap-selfhost.ps1 -Cc ftlc` (byte-identical `stage2.c == stage3.c`, `0` warnings, `0` leaks).
- **Frozen Stage 0 legacy / Playground (`pino-csharp-re/` — FROZEN after `144`):** C# / .NET 11 reference baseline (`6,556/6,556` tests, `Pino.Wasm` for Playground v0.5). **ZERO new features in C#; ZERO `.NET` builds** for `self-host/` or `runtime-re/` work (only `SpecLintTests` when regenerating `spec/rules.json`).
- **Legacy compiler deleted:** `pino-csharp/`, `pino-csharp.tests/`, and `runtime/` were retired and deleted in `077`/`084`/`086`.
- **Owner's hand-written compiler:** `projects/pino-compiler/` is off-limits (owner writes it by hand).

## Repo Map
- **Active:**
  - `self-host/`: active pure-Pino self-hosted compiler (`modules/`, `test/`, `main.pino`)
  - `runtime-re/`: strict C99 RC/slab/regex/JSON/TCP/HTTP/threads/encoding runtime (`-DPINO_DEBUG_RC`, `-DPINO_STATS`, `-DPINO_THREADS`, Linux ASan/UBSan in CI)
  - `spec/` (`SPEC.md`, `rules.json`, `decisions/`, `features/`, `stdlib/{io,encoding,builtins,concurrency,http,net,json,regex,string,...}.md`), `conformance/`, `docs/guide/`
  - `tools/`: `bootstrap-selfhost.ps1`, `verify.ps1`, `setup-worktree.ps1`
  - `games/`: the games for the new Pino
  - `.github/workflows/`: `ci.yml`, `release.yml`, `ftlc-experiment.yml`
- **Frozen legacy:** `pino-csharp-re/` (v0.5 reference + `Pino.Wasm` Playground), `pino.games/` (0.3 legacy)
- **Tooling (gitignored):** `tooling/tcc/` (TinyCC 0.9.27 win64; CI downloads pinned by SHA256), optional local `tooling/ftlc.exe` (FTLC `0.4.26`).
- **Owner's, off-limits unless asked:** `projects/` (never rewrite `projects/pino-compiler/`), `main.pino`, `pino-site-next/`, `vscode-pino/`, `zed-pino/`, `benchmarks/`.

## Ground rules
- **Quality gate (`tools\verify.ps1`):**
  - Worktree setup: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\setup-worktree.ps1` (copies `tooling/tcc/` and verifies GCC).
  - Fast iteration: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -Quick` (or `-Quick -Filter "<Area>"`) — skips analyzers & `[Trait("Category", "Slow")]` for ~3–14 s feedback.
  - Full .NET gate: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -Gate` (`dotnet format whitespace --verify-no-changes`, `dotnet build -warnaserror -m:1 -nr:false`, `build-server shutdown`, full `dotnet vstest` with **0 failures**).
  - C runtime gate (whenever `runtime-re/` changes): `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -CRuntime` (or `-All` for both).
  - Agent CLI probes: `pino ir`, `pino check --json --stdin`, `pino test --json`, `pino run -e`, `pino run --c --stats`, and `pino mcp` (sub-ms stdio MCP server).
  - **Two-tier verification & machine-load rules (owner, 2026-12-24; updated 2026-12-28):**
    - Run **at most 2 heavy compiler/runtime writers + 1 light worker** (spec/docs/small pure-Pino stdlib) in parallel on this host — avoid 3 simultaneous heavy GCC/FTLC build loops, which stretch build times ~35–45% from CPU contention. Keep at most 1 `.NET` writer if ever touching frozen test harnesses.
    - **Keep warm worktrees alive** across sequential tickets (`git checkout -b <next-branch> main`, up to 2 tickets per clean thread) so `obj/`, `bin/`, and `tooling/tcc/` stay warm.
    - **Split full-gate load:** Workers iterate fast, then verify their scoped gate (`bootstrap-selfhost.ps1` / `-CRuntime` / targeted tests) and commit. The **router runs independent verification** before `--ff-only` merge onto `main`.
  - ReVm and ReC have 0 known failures
  - Conformance, spec lint, `spec/rules.json` (`PINO_UPDATE_SPEC_INDEX=1`), `.ir.snap` golden snapshots (`PINO_UPDATE_SNAPSHOTS=1`), and `STATUS.md` (`PINO_CONFORMANCE_STATUS=1`) live in `pino-csharp-re/Pino.Compiler.Tests/`.
- **Spec and rule IDs:** tickets that change language behavior cite rule IDs (for example `LOOP-2`). Behavior with no rule ID needs a decision file first. Only the owner changes a decision's `Status`.
- **Messages:** every diagnostic and panic is a plain sentence with no compiler jargon. Tickets spell out the exact texts.
- **C output** must compile cleanly with TCC 0.9.27 and with `gcc -std=c99 -pedantic-errors -Wall -Wextra -Werror` (`-O2`/`-O3 -flto`, `-DPINO_DEBUG_RC`, `-DPINO_STATS`).
- **Self-host rule:** never rewrite or bulk-generate `projects/pino-compiler/`. The owner writes it by hand.
- **Grammar invariants:**
  - `for` is the only loop keyword.
  - Empty vectors are `[]T`.
  - Commas are optional in lists, collections, parameters and struct literals. They're required between positional union payload types, and never used between union variants.
  - Member access uses `:`; static access uses `::`.
  - Errors use suffix `?` and `or { yield fallback }`.
  - Types go after the name (`val n int = 12`).
  - Arrows are `->`; `=>` is an error.
  - `/` returns a float; `//` floors.
  - `fn name {` with no parentheses is valid when there are no parameters.
  - `;` is ignored with a hint.
- **Windows:**
  - Chain commands with `;` in PowerShell.
  - Run test suites and GCC **from PowerShell with stdin closed** (`cmd /c "dotnet test ... < NUL"`). From Git Bash, GCC fails silently, and with an open stdin, gcc-built test programs hang.
- **Pino naming & ergonomic design rules (`self-host/` & stdlib — `D-195` / `D-200` / owner rules):**
  - **ALL-CAPS acronyms** in module filenames, module names, attributes, `struct`, `enum`, `union`, `interface`, and variant names (`AST.pino`, `IR.pino`, `RCPasses.pino`, `MCP.pino`, `LSP.pino`, `ASTArena`, `IRModule`, `LSPServer`, `ABI`, `JSON`, `@@JSON`, `HTTPHeader`, `TCPListener`, `VM`, `EOF`).
  - **`snake_case`** for variables, fields, functions, and methods (`check_expr`, `read_stdin_bytes`, `byte_slice`).
  - **Directory modules (`D-200`):** `modules/<Name>/*.pino` with explicit `module Name` header sharing full private module visibility — **NO `extend` and NO `partial` structs**.
  - **Compile-time typed JSON (`D-201`, owner-approved Option B):** automatic `json_decode[T]` / `json_encode(v)` for eligible structs (zero boilerplate, zero reflection, streaming directly over `pino_json.c`) with a single optional ALL-CAPS `@@JSON(...)` attribute on fields or struct for overrides (`"custom_name"`, `rename_all`, `skip`, `omit_empty`).
  - **C FFI deferred (owner, 2026-12-27):** keep C FFI out of scope for now; prioritize stdlib batteries (`URL`, `UUID`, `DateTime`/ISO-8601, concurrent `http_serve`) and a minimalist, high-throughput, concurrent Go-class REST framework designed in pure Pino.
  - **Continuous `self-host/` perf tuning (owner, 2026-12-27):** interleave surgical `self-host/` optimization passes between major feature tickets whenever significant opportunities surface.
- **C# style (`pino-csharp-re/` — FROZEN as Stage 0 / Playground v0.5 legacy after `144`):**
  - uppercase acronyms (`EOF`, `IR`, `AST`)
  - `net11.0`, `<Nullable>enable</Nullable>`, `<TreatWarningsAsErrors>true</TreatWarningsAsErrors>`
  - error-tolerant diagnostics (never throw on invalid user code)
  - `.editorconfig`: 2-space indent, same-line `{`, LF
  - triple-quoted multi-line strings
- **Commits:**
  - English Conventional Commits with detailed bodies, one commit per ticket.
  - Integrate by rebase plus fast-forward; no merge commits.
  - Never `git add -A` or `git add .`.
  - Workers sign with their model's `Co-Authored-By` trailer.

## Agent roles
- **Two routers, separate files.** They talk through [HANDOFF.md](HANDOFF.md).
  - **The compiler router** owns the compiler, `runtime-re/`, `spec/`, `conformance/`, `games/` and the **content** of `docs/guide/`. It tracks work in PROGRESS.md and numbers tickets `NNN`.
  - **The site router** ([skill](../.claude/skills/site-router/SKILL.md)) owns `pino-site-next/**` and `README.md`. Its workers are Opus for UI and Neon Low for side tasks. It tracks work in [SITE.md](SITE.md) and numbers tickets `S<NN>`. The site renders `docs/guide/` at build time and never copies it.
  - Neither router edits the other's files.
- **Compiler router & planner:** **Gemini 4 Neon (High)** (or Claude Opus 5.5). Keeps [PROGRESS.md](PROGRESS.md), answers architecture questions, writes tickets in `.tickets/` (untracked: they exist only in the main checkout, so say so in every brief), verifies every deliverable by running the tests itself, and integrates. Never writes compiler code. Instructions: [router skill](../.claude/skills/router/SKILL.md).
- **Workers** (owner, 2026-12-28 — balance work evenly across **Gemini Helium (High)** and **Codex `gpt-6.3-astra` (Medium/High)** across **ALL** subsystems — do NOT pigeonhole Helium into `runtime-re/` or Astra into `stdlib/`/`self-host/`! Helium High handles ~90% of `self-host/`, `stdlib/`, and `runtime-re/` tickets cleanly in one pass; reserve Helium `XHigh` for deep IR/aliasing/borrow passes):

  | Work | Model |
  | :--- | :--- |
  | Deep IR/aliasing/borrow passes & hardest compiler/protocol designs | **GPT-6.3 Astra (High)** or **Gemini Helium (High / XHigh)** |
  | Standard `self-host/` features, pure-Pino `stdlib/` modules, `runtime-re/` features & C99 perf packs | **Gemini Helium (High)** or **GPT-6.3 Astra (Medium / High)** (alternate to balance quotas!) |
  | Small mechanical tickets, docs, normative specs & read-only audits | **Gemini Helium (Medium)** or **GPT-6.3 Astra (Low / Medium)** |
- **Reviewer:** the owner. Approves plans and owns architecture and language decisions.
