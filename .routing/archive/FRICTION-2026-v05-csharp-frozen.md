# FRICTION Archive (v0.5 / Frozen C# Compiler & Pre-175 Resolved History)

Folded from [FRICTION.md](../FRICTION.md) on 2026-12-28. All `pino-csharp-re/` items are preserved for historical reference; `pino-csharp-re/` was frozen after ticket `144` (`c7ef762`).

## Frozen C# (`pino-csharp-re/`) Perf Opportunities (Archived)

- **Ticket `148` — Mirror `C+ literal` prefilter & single-candidate retry in VM regex** (`Pino.Vm/Regex/RegexEngine.cs` `FindFrom`).
- **Ticket `146` — Inline `1..4`-byte literal compares in `EmitMatchSwitch` for TCC** (`CEmitter.Functions.cs`).
- **Ticket `146` — Skip dead duplicate-pattern arm blocks after switch rewriting** (`CEmitter.Functions.cs` `EmitFunctionBody`).
- **Ticket `146` — Static ASCII flag on non-empty `PINO_STR_LIT`** (`runtime-re/pino_rt.h` `pino_str_is_ascii`): intentionally rejected in `175f` because `PINO_STR_LIT` can contain non-ASCII UTF-8 bytes without changing the `PinoString` ABI.
- **Ticket `149` — Reuse verified stable `VecElemAddr` across contiguous scalar field stores** (`CEmitter.Functions.cs`).
- **Ticket `149` — Skip logical tail-frame saving on provably panic-free tail chains** (`CEmitter.Functions.cs`).
- **Ticket `152` / `142` — Avoid double PIR lowering in `CliApp.Mcp.cs` `RunProgram`** (`Pino.Cli/CliApp.Mcp.cs`).
- **Ticket `142` — Pool temporary receive buffer in `PinoVm.Net.cs` `ExecTcp`** (`Pino.Vm/PinoVm.Net.cs`).
- **Ticket `143` — Avoid `Array.Resize` copy on EOF-framed VM HTTP bodies** (`Pino.Vm/PinoVm.Http.cs` `ReadHttp`).
- **Ticket `144` — Avoid re-encoding HTTP header octets in VM** (`Pino.Vm/PinoVm.Http.cs` `HttpValue`).

## Historical / Resolved Tooling Notes (Archived)

- **Ticket `113`:** `spec/rules.json` had no `borrow` keyword matches (tests use `vector`).
- **Ticket `119`:** `SpecLintTests.EveryDecisionHasAValidStatus` requires lowercase `Status: accepted`.
- **Ticket `137`:** `tools\verify.ps1 -Quick -Filter "SpecLintTests"` cold-built the full .NET solution in fresh worktrees.
- **Ticket `141` / `158`:** TCC 0.9.27 `index too large` on inferred-size `PinoString` compound-literal arrays and missing `GetTickCount64` in `kernel32.def` (resolved locally via explicit sizes + `GetProcAddress`).
- **Ticket `145`:** Per-case GCC subprocess links in xUnit `[Theory]` panic tests (frozen C# suite).
- **Ticket `146`:** C# `pino build --c` rejects `--c` (frozen C# CLI).
- **Ticket `152`:** Bundled TCC `kernel32.def` missing `MultiByteToWideChar` header decl (resolved locally in `pino_io.c`).
- **Ticket `154`:** Ticket text typo `conformance/lexing` vs `conformance/lexical`.
- **Ticket `156`:** Forward return inference stack overflow (resolved via iterative worklist in `Checker`).
- **Ticket `161`:** C# `pino fmt --stdin` Windows console code page decoding (self-host reads raw UTF-8).
