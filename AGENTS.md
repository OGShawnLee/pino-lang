# Pino Lang — Agent Guide

Pino is a statically typed, expression-oriented language for Go-like services and games, implemented in C# (`.NET 11`, NativeAOT CLI `pino`) under `pino-csharp-re/` with a single typed PIR (Perceus RC + reclaimed slab allocator + 22-byte SSO + BCE/`PINO_RESTRICT` + Pre-RC inlining) feeding two engines: `Pino.Vm` (IR VM, REPL, `Pino.Wasm`) and `CodeGen/C` (strict C99 + `runtime-re/`, TCC 0.9.27 / GCC / Clang), alongside the owner's hand-written self-host compiler (`projects/pino-compiler/`, off-limits).

## Read First
- **[.routing/CONTEXT.md](.routing/CONTEXT.md)** *(read first)*: repo map, ground rules, stack, and agent roles.
- **[spec/SPEC.md](spec/SPEC.md)** & **[spec/rules.json](spec/rules.json)**: normative language spec (591 rules) and machine-readable rule index (backed by `conformance/`).
- **Scoped subsystem maps:** [IR/AGENTS.md](pino-csharp-re/Pino.Compiler/IR/AGENTS.md), [CodeGen/C/AGENTS.md](pino-csharp-re/Pino.Compiler/CodeGen/C/AGENTS.md), [runtime-re/AGENTS.md](runtime-re/AGENTS.md).

## Agent Workflow & Split Verification
1. Router tracks state in `.routing/PROGRESS.md` (and worker complaints in `.routing/FRICTION.md`) and writes approved tickets in `.tickets/<id>-<slug>/` (`task.md` + `spec.md`, untracked — exists only in the main checkout).
2. Workers execute one ticket at a time strictly within `task.md` scope, using a warm worktree when reused (`git checkout -b <branch> main`) or a fresh worktree (`tools\setup-worktree.ps1`).
3. **Split verification (low machine load):**
   - Workers iterate with `tools\verify.ps1 -Quick -Filter "<Area>"` (~3–14 s), then verify `tools\verify.ps1 -Format -ChangedOnly`, `dotnet build pino-csharp-re/Pino.sln -warnaserror -m:1 -nr:false`, targeted tests (plus `tools\verify.ps1 -CRuntime` whenever `runtime-re/` changes), and make one Conventional Commit.
   - Router runs the single full `tools\verify.ps1 -Gate` (or `-All`) before merging onto `main`, and regenerates `spec/rules.json` (`PINO_UPDATE_SPEC_INDEX=1`) / `conformance/STATUS.md` (`PINO_CONFORMANCE_STATUS=1`) when affected.
4. Every ticket `changelog.md` must end with **`## Friction (max 6)`** (report at most the 6 worst workflow/tooling/test slowdowns: what happened, repro, cost — or `None`), **`## Perf Opportunities (max 12)`** (report up to 12 concrete compiler/IR/C/runtime optimization opportunities spotted while reading code: exact file/function, redundant work, repro/probe, estimated gain — or `None`), and **`## Security Findings (max 12)`** (report up to 12 concrete memory-safety, UB, overflow, auth, crypto, parser, or DoS findings spotted while reading code: exact `file:line`, CWE/class, trigger/repro, severity `P0`–`P3` — or `None`); never fix out-of-scope friction, perf, or security findings inside the ticket.

## Agent CLI Probes
- `pino ir <file> [--pass pre-rc|inline|rc|moves|reuse|borrows|fusion|drop-spec|uniqueness|bce|all] [--fn <name>] [--stdin]`
- `pino check --json [--stdin]`, `pino test --json`, `pino run -e "<code>"`, `pino run --c --opt low|medium|high [--check-memory] [--stats]`
- `pino mcp` — built-in NativeAOT stdio JSON-RPC 2.0 MCP server (`pino_check`, `pino_run`, `pino_ir`, `pino_explain`, `pino_spec_lookup`).

## Windows / PowerShell 5.1
- Chain commands with `;` (never `&&`, `||`, or `??`); close stdin for native compilers/tests (`cmd /c "... < NUL"`).
- Always run verification via `powershell -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1 [-Quick [-Filter "..."] | -CRuntime | -Gate | -All | -Format [-ChangedOnly]]`.
