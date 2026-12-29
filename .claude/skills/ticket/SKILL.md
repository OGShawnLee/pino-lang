---
name: ticket
description: Create a Pino Lang ticket (task.md and spec.md) in .tickets/. Use when a task must be handed to a worker agent. The ticket must be unambiguous with executable verification checks.
---

# Ticket

A ticket is a folder in `.tickets/` with two files: `task.md` (what to do) and `spec.md` (how to verify it). Workers diverge when anything is ambiguous. Remove all guesswork before handing it out.

## Before writing: ask the user

If anything is unclear, **ask the user before writing the ticket**. Ask when:
- The language behavior or grammar edge case is not defined in [spec/SPEC.md](../../../spec/SPEC.md) and its feature files.
- Which execution engines are in scope (`Pino.Compiler`, `Pino.Vm`, `CodeGen/C`, `runtime-re/`, `Pino.Cli`) is uncertain.
- File boundaries (`May create or edit` / `Must not touch`) are uncertain.
- The task is too broad for one atomic deliverable or conflicts with [CONTEXT.md](../../../.routing/CONTEXT.md).

## Folder and naming

- Location: `.tickets/<id>-<slug>/`
- `<id>`: next free three-digit number (`001`, `002`, ...). Check `.tickets/` first.
- `<slug>`: lowercase words joined by hyphens naming the outcome.
- New tickets start with status `draft`.
- Examples: `.tickets/109-cli-opt-levels-and-runtime-cache/`, `.tickets/111-cli-observability-and-headless-ops/`.

## `task.md`

Use this exact structure:

1. **Title:** `# <id> — <short outcome>`
2. **Metadata table:**
   | ID | Status | Model | Role | Engines | Spec |
   | :--- | :--- | :--- | :--- | :--- | :--- |
   | `<id>` | `draft` | `Gemini Helium (Low/Medium)`, `GPT-6.3 Astra (Low/Medium/High)`, or `Gemini 4 Neon (Medium/High)` | Worker | e.g. `pino-csharp-re` / `runtime-re/` / `Pino.Cli` / `N/A` | `spec.md` |
3. **Rules:** the list of spec rule IDs the ticket implements or changes, or `N/A`.
4. **Scope**
   - "May create or edit": exact file paths (e.g. `pino-csharp-re/Pino.Compiler/CodeGen/C/CCompilerDriver.cs`).
   - "Must not touch": exact files or folders (always include `projects/pino-compiler/` unless explicitly in scope, plus unrelated engines, `.routing/`, `.claude/`, `pino-site-next/**`).
5. **Inputs:** relative links or exact repo paths to files/sections the worker must read first.
6. **Task:** numbered imperative steps (`Create`, `Extract`, `Update`, `Run`). One action per step.
7. **Verification:** one line pointing to `spec.md`.
8. **Change log:** instruct the worker to write `changelog.md` in the ticket folder (main checkout) listing:
   - files touched, verification outputs, warnings observed, and any blockers (stop and log instead of guessing),
   - a **`## Friction (max 6)`** section: complain about at most the **6 worst things** that slowed the worker down (flaky tests, broken scripts, stale docs, confusing APIs, slow build/test steps). For each complaint, state **what happened**, **how to reproduce it**, and **what it cost** — and **do NOT fix out-of-scope friction inside the ticket**. Write `None` if nothing slowed the worker down.
   - a **`## Perf Opportunities (max 12)`** section: report up to **12 concrete optimization opportunities** spotted while inspecting IR, emitted C, VM, or `runtime-re/` (exact file/pass/function, what redundant work or allocation happens, how to verify/repro it, and estimated speedup/memory gain) — and **do NOT implement out-of-scope optimizations inside the ticket**. Write `None` if none stood out.
   - a **`## Security Findings (max 12)`** section: report up to **12 concrete defensive security findings** spotted while inspecting code (memory safety, UB, integer overflow, parser DoS/OOM, auth/crypto weakness, path/command injection: exact `file:line`, CWE/class, minimal trigger/repro, severity `P0 Critical` / `P1 High` / `P2 Medium` / `P3 Low`) — and **do NOT silently patch out-of-scope security findings inside the ticket**. Write `None` if none stood out.

## `spec.md`

- Deterministic yes/no checklist with exact commands and expected outputs.
- Include the applicable gate(s) from [CONTEXT.md](../../../.routing/CONTEXT.md):
  - **Compiler (`pino-csharp-re/` & `runtime-re/`):**
    - Fast iteration: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -Quick [-Filter "<Area>"]`
    - Full .NET gate: `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -Gate` (`dotnet format whitespace --verify-no-changes`, `dotnet build -warnaserror`, full `dotnet vstest` with `0` failures)
    - C runtime gate (when `runtime-re/` changes): `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 -All` (`-CRuntime` + `-Gate`)
  - **Conformance & `spec/rules.json`:** behavior changes add or update conformance cases covering the cited rule IDs; ReVm and ReC keep 0 known failures; regenerate `conformance/STATUS.md` (`PINO_CONFORMANCE_STATUS=1`) and `spec/rules.json` (`PINO_UPDATE_SPEC_INDEX=1`) when affected.
  - **Running a program:** `dotnet run --no-build --project pino-csharp-re/Pino.Cli -- run [--vm | --c] <file.pino>` exits `0` with the expected stdout. With `--c`, emitted C must compile cleanly under TCC 0.9.27 and GCC `-std=c99 -pedantic-errors -Wall -Wextra -Werror`.
  - **Split verification (owner, 2026-12-24):** Workers iterate with `tools\verify.ps1 -Quick -Filter "<Area>"`, then run `tools\verify.ps1 -Format -ChangedOnly`, `dotnet build pino-csharp-re/Pino.sln -warnaserror -m:1 -nr:false`, and targeted tests (plus `tools\verify.ps1 -CRuntime` whenever `runtime-re/` changes) before committing. The **router runs the single full `-Gate` (or `-All`)** before merging — avoiding duplicate full-suite runs while keeping 100% coverage before `main`.
  - **Keep warm worktrees:** Prefer reusing an existing warm worker worktree (`git checkout -b <next> main`) over spawning a cold worktree for sequential tickets, and cap parallel `.NET` builders to 1 heavy writer at a time.
- Include a scope check (`git show --name-only --format= HEAD` lists only files in `May create or edit`).
- Include commit check when applicable: English Conventional Commit with detailed body and model `Co-Authored-By` trailer.

## Rules

- One ticket, one atomic deliverable.
- Use exact paths, symbol names, and expected outputs — never "etc." or "relevant files".
- Never hand out the ticket until the user approves the draft.
