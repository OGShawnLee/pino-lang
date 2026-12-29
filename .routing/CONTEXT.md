# CONTEXT

Central routing directory for all agents. Read this first.

## Files
- [spec/SPEC.md](../spec/SPEC.md) & [spec/rules.json](../spec/rules.json): normative language spec and machine-readable rule index (enforced by `SpecLintTests`).
- [conformance/](../conformance/): executable proof of the spec.
- [PROGRESS.md](PROGRESS.md): current state, recent milestones, open work. History lives in [archive/](archive/).
- [FRICTION.md](FRICTION.md): rolling worker friction, perf & security log (`## Friction (max 6)`, `## Perf Opportunities (max 12)`, `## Security Findings (max 12)`).
- [docs/guide/](../docs/guide/): slow-paced, bilingual (`docs/guide/*.md` EN + `docs/guide/es/*.md` ES, identical Astro 7 i18n slugs) user guide governed by [pino-prose](../.claude/skills/pino-prose/SKILL.md).
- Scoped subsystem maps: `runtime-re/AGENTS.md`, `pino-csharp-re/Pino.Compiler/IR/AGENTS.md`, `CodeGen/C/AGENTS.md`.
- `docs/archive/` is **archived/stale**. Defer to `spec/` and `self-host/`.

## Project
- **Pino Lang:** statically typed, expression-oriented language for Go-like services, data science, and games. Value semantics (CoW), Perceus RC + reclaimed slab (no GC, no borrow checker), no `null`, plain-sentence errors.
- **Active compiler (`self-host/` — pure Pino, promoted to native Stage 0 `~/.pino/pino.exe`):** compiles Pino directly to strict C99 targeting `runtime-re/` via bundled TCC 0.9.27, GCC/Clang (`--opt medium`/`high` with content-hashed `ObjCache.pino`), or local `tooling/ftlc.exe` (FTLC `0.4.26`). Built-in `check`, `emit-c`, `build`, `run`, `test`, `fmt`, `ir`, `explain`, `sql`, `mcp`, and `lsp`. Verified via `tools\bootstrap-selfhost.ps1 -Cc ftlc` (byte-identical `stage2.c == stage3.c`, `0` warnings, `0` leaks).
- **Frozen Stage 0 legacy / Playground (`pino-csharp-re/` — FROZEN after `144`):** C# / .NET 11 reference baseline (`6,556/6,556` tests, `Pino.Wasm` Playground v0.5). **ZERO new features in C#; ZERO `.NET` builds** for `self-host/`, `stdlib/`, or `runtime-re/` work (only `SpecLintTests` when regenerating `spec/rules.json`).
- **Owner's hand-written compiler:** `projects/pino-compiler/` is off-limits.

## Repo Map
- **Active:** `self-host/` (`modules/`, `test/`, `main.pino`), `stdlib/` (pure-Pino `STD::` modules, zero C FFI), `runtime-re/` (strict C99 runtime, `<= 750` LOC/file), `spec/`, `conformance/`, `docs/guide/`, `tools/`, `examples/`, `games/`, `.github/workflows/`.
- **Frozen legacy:** `pino-csharp-re/`, `pino.games/`.
- **Tooling (gitignored):** `tooling/tcc/` (TinyCC 0.9.27 win64), optional local `tooling/ftlc.exe` (FTLC `0.4.26`).
- **Off-limits to compiler router unless asked:** `projects/`, `main.pino`, `pino-site-next/`, `README.md`, `vscode-pino/`, `zed-pino/`.

## Ground rules
- **Verification & machine load:**
  - Cap parallel builders to **at most 2 heavy compiler/runtime writers + 1 light worker** (spec/docs/small stdlib).
  - Keep warm worktrees alive across sequential tickets in the same subsystem (`git checkout -b <next-branch> main`, up to 2 clean tickets).
  - **Split verification:** workers verify their scoped gate (`bootstrap-selfhost.ps1 -Cc ftlc` / `verify.ps1 -CRuntime` / FTLC+TCC+strict GCC stdlib tests / `SpecLintTests`); the **router runs independent verification** before `--ff-only` merge onto `main`.
  - **Batch audit discipline (owner, 2026-12-29):** accumulate perf and security findings calmly in `FRICTION.md` and batch-audit before implementing (**Neon High** for security, **Astra High** for perf).
- **Spec & rule IDs:** behavior changes require a spec rule ID or accepted decision in `spec/decisions/`. Only the owner changes a decision's `Status`.
- **Messages:** plain sentences with no compiler jargon.
- **C99 & module hygiene:** every file under `self-host/modules/**`, `stdlib/**`, `runtime-re/**/*.{c,h,inc}` `<= 750` LOC, UTF-8 without BOM, LF (`\n`), no emojis. Emitted C must compile cleanly with TCC 0.9.27 and `gcc -std=c99 -pedantic-errors -Wall -Wextra -Werror`.
- **Grammar invariants:** `for` is the only loop keyword; empty vectors are `[]T`; member access `:`, static access `::`; `?` and `or { yield ... }`; types after names (`val n int = 12`); arrows `->` (never `=>`); `/` returns `float`, `//` floors; `fn name {` valid with no params; `;` ignored with hint; enums cannot declare methods.
- **Windows / PowerShell 5.1:** chain with `;` (never `&&`/`||`), close stdin (`< NUL`) for native builds/tests, run verification via `powershell -NoProfile -ExecutionPolicy Bypass -File tools\...`.
- **Pino naming (`D-195` / `D-200`):** ALL-CAPS acronyms on modules/types/attributes (`AST`, `IR`, `JSON`, `@@JSON`, `HTTPHeader`, `TLSStream`, `GZIP`, `SVG`); `snake_case` on variables/fields/functions/methods; `modules/<Name>/*.pino` directory modules (`module Name`, no `extend`/`partial`); zero public C FFI.
- **Commits:** English Conventional Commits, one commit per ticket, rebase + `--ff-only` (no merge commits), never `git add -A`/`git add .`, sign with model `Co-Authored-By`.

## Agent roles
- **Two routers, separate files** (coordinate via [HANDOFF.md](HANDOFF.md); neither edits the other's files):
  - **Compiler router** ([router skill](../.claude/skills/router/SKILL.md)): owns `self-host/`, `stdlib/`, `runtime-re/`, `spec/`, `conformance/`, `games/`, `docs/guide/` content, `PROGRESS.md`, `FRICTION.md`, tickets `NNN`.
  - **Site router** ([site-router skill](../.claude/skills/site-router/SKILL.md), **Gemini Neon High**): owns `pino-site-next/**`, `README.md`, [SITE.md](SITE.md), tickets `S<NN>`. Site renders `docs/guide/` at build time (never copies) and follows [pino-prose](../.claude/skills/pino-prose/SKILL.md).
- **Workers** (balance evenly across **GPT-6.3 Astra** and **Gemini Helium**; use **Neon High** for defensive security audits/verifications since Codex trips Daybreak filters on security prompts, and **Astra High** for perf audits):

  | Work | Model |
  | :--- | :--- |
  | Hard compiler/IR/C99 features & perf audits | **GPT-6.3 Astra (High)** or **Gemini Helium (High/XHigh)** |
  | Standard `self-host/`, pure-Pino `stdlib/`, `runtime-re/` & specs | **GPT-6.3 Astra (Medium/High)** or **Gemini Helium (High)** |
  | Defensive security audits & adversarial verification | **Gemini Neon (High)** / **Gemini Helium (High)** |
  | Docs, guides (`pino-prose`) & small mechanical tickets | **Gemini Helium (Medium/High)** or **GPT-6.3 Astra (Medium)** |
- **Reviewer:** the owner. Approves plans and owns architecture and language decisions.
