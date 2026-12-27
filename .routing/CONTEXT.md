# CONTEXT

Central routing directory for all agents. Read this first.

## Files
- [spec/SPEC.md](../spec/SPEC.md) & [spec/rules.json](../spec/rules.json): the normative language spec (features, rule IDs, grammar, decisions) and machine-readable rule index (auto-enforced by `SpecLintTests`).
- [conformance/](../conformance/): executable proof of the spec.
- [PROGRESS.md](PROGRESS.md): where we are, what's next, open decisions. History is in [archive/](archive/).
- [FRICTION.md](FRICTION.md): rolling worker friction log (`## Friction (max 2)` in ticket changelogs).
- [docs/guide/](../docs/guide/): the user guide (`values-and-mutation.md`, `surprises.md`, `testing.md`).
- Scoped subsystem maps: `pino-csharp-re/Pino.Compiler/IR/AGENTS.md`, `CodeGen/C/AGENTS.md`, `runtime-re/AGENTS.md`.
- `docs/archive/LANGUAGE_REFERENCE.md` and `docs/archive/ARCHITECTURE.md` are **archived/stale**. Defer to `spec/` and `-re`.

## Project
- **Pino Lang:** a small, statically typed, expression-oriented language for people and AI. It targets Go-like services and games. Values instead of shared references, no `null`, plain-sentence errors, no garbage collector.
- **The compiler is `pino-csharp-re/`** (C#, .NET 11, NativeAOT CLI `pino`). It parses and checks, then lowers to one IR (PIR) with Perceus reference counting. Two engines read the IR:
  1. `Pino.Vm`: the IR VM. It's the default for `pino run`, and it powers the REPL and `Pino.Wasm`.
  2. `CodeGen/C`: C99, compiled with bundled TCC on Windows (dev) or GCC/Clang (`--release`, `-O3 -flto`) against `runtime-re/` (including `pino_alloc.c`, `pino_str.c`, `pino_io.c`, `pino_regex.c`).
- **Legacy compiler deleted:** `pino-csharp/`, `pino-csharp.tests/`, and `runtime/` were retired and deleted in `077`/`084`/`086`.
- **Self-host:** `projects/pino-compiler/` is the owner's hand-written compiler in Pino.

## Repo Map
- **Active:**
  - `pino-csharp-re/`: `Pino.Compiler`, `Pino.Vm`, `Pino.Cli`, `Pino.Wasm`, `Pino.Compiler.Tests`
  - `runtime-re/`: the C99 RC/arena/regex runtime (`-DPINO_DEBUG_RC`, `-DPINO_STATS`, Linux ASan/UBSan in CI)
  - `spec/`, `conformance/`, `docs/guide/`
  - `games/`: the games for the new Pino
  - `.github/workflows/`: `ci.yml`, `release.yml`
- **Tooling (gitignored):** `tooling/tcc/` (TinyCC 0.9.27 win64; CI downloads it pinned by SHA256).
- **Legacy, frozen:** `pino.games/` (downloaded by 0.3's `pino play update`; don't edit existing games).
- **Owner's, off-limits unless asked:** `projects/` (never rewrite `projects/pino-compiler/`), `main.pino`, `pino-site-next/`, `vscode-pino/`, `zed-pino/`, `benchmarks/`.

## Ground rules
- **Quality gate (`tools\verify.ps1`):**
  - Worktree setup: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\setup-worktree.ps1` (copies `tooling/tcc/` and verifies GCC).
  - Fast iteration: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -Quick` (or `-Quick -Filter "<Area>"`) — skips analyzers & `[Trait("Category", "Slow")]` for ~3–14 s feedback.
  - Full .NET gate: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -Gate` (`dotnet format whitespace --verify-no-changes`, `dotnet build -warnaserror -m:1 -nr:false`, `build-server shutdown`, full `dotnet vstest` with **0 failures**).
  - C runtime gate (whenever `runtime-re/` changes): `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -CRuntime` (or `-All` for both).
  - Agent CLI probes: `pino ir`, `pino check --json --stdin`, `pino test --json`, `pino run -e`, `pino run --c --stats`, and `pino mcp` (sub-ms stdio MCP server).
  - **Two-tier verification & machine-load rules (owner, 2026-12-24):**
    - Run **at most 1 heavy `.NET` code writer at a time** (may pair with 1 doc/spec writer or read-only auditor in `shared` mode; avoid 2–3 simultaneous full builds on 8 GB RAM).
    - **Keep warm worktrees alive** across sequential tickets (`git checkout -b <next-branch> main`) so `obj/`, `bin/`, and `tooling/tcc/` stay warm (2–4 s incremental builds instead of 50 s cold builds).
    - **Split full-gate load:** Workers iterate with `-Quick -Filter "<Area>"`, then verify `-Format -ChangedOnly`, `dotnet build -warnaserror`, targeted tests (plus `-CRuntime` when touching `runtime-re/`), and commit. The **router runs the single full `-Gate` (or `-All`)** on the branch before merging — zero weakened coverage, half the CPU/heat.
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
- **C# style (`pino-csharp-re/`):**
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
- **Workers** (owner, 2026-12-26 — reserve Gemini weekly quota strictly for the planner/router; **ALL workers run on Codex `gpt-6.3-astra`**):

  | Work | Model |
  | :--- | :--- |
  | Hardest compiler, runtime, and `self-host/` work (IR passes, emitters, RC, concurrency, designs) | **GPT-6.3 Astra (High)** (`codex`, `reasoningEffort: "high"`) |
  | Mid-sized, well-specified features, `self-host/` stages & refactors | **GPT-6.3 Astra (Medium)** (`codex`, `reasoningEffort: "medium"`) |
  | Small, mechanical tickets, docs, spec & quick audits | **GPT-6.3 Astra (Low)** (`codex`, `reasoningEffort: "low"`) |
  | **Gemini (`antigravity`) workers** | **DISABLED** until owner lifts quota rule (reserve Gemini exclusively for this planner/router) |
  | When the owner picks it (or Claude is re-enabled) | **Claude Sonnet 5.5** (`claudeAgent`), reviewed extra carefully |
- **Reviewer:** the owner. Approves plans and owns architecture and language decisions.
