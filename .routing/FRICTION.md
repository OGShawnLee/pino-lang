# FRICTION

Rolling log of workflow, tooling, test, and doc friction (`## Friction (max 2)`) plus compiler/runtime performance opportunities (`## Perf Opportunities (max 4)`) reported by workers in ticket `changelog.md` files.

**Rule:** Workers report at most 2 workflow complaints and up to 4 concrete perf opportunities per ticket (what happened / exact file & redundant work, repro/probe, cost or estimated gain) and do **not** fix out-of-scope items inside their ticket. The router logs real/high-leverage items here and batches them into dedicated cleanup or optimization tickets.

## Perf Opportunities (Open)

- **Ticket `145` — Unlock Sibling/Tail-Call Optimization (TCO) blocked by `PINO_FRAME_POP()`** (`CEmitter.Functions.cs` `EmitFunctionBody`/`EmitTerminator`): `PINO_FRAME_POP()` sits after direct tail calls (e.g. `quicksort` right-partition recursion), blocking GCC/Clang from turning tail calls into `jmp` loops (`sub rsp, 184` + 8 callee-saved pushes per frame). Repro: `gcc -O3 -S` on `benchmarks/sort/main.pino`. Est. gain: **15–25%** on `sort`, `fib`, `binary-trees`.
- **Ticket `145` — Skip redundant `rc != 1` CoW check on proven-unique `VecSwap`** (`IrLowerer.Intrinsics.cs`, `UniquenessPass.cs`, `CEmitter.Functions.cs`): `VecSwap` carries no `Unique` flag so proven-unique `quicksort` still reloads `*(pl_p0_arr)` and branches on `rc != 1` every swap. Est. gain: **5–10%** on `sort`.
- **Ticket `145` — Fuse `VecGet` + `FieldGet` for struct-element vectors** (`CEmitter.Functions.cs`): `bodies[i]:x` copies the full 56-byte `Body` struct into a stack temp 8× per iteration (`448 B`/iter) instead of `_vec_data_0[idx].pfld_K`. Repro: `pino compile benchmarks/nbody/main.pino`. Est. gain: **10–25%** on struct-heavy vector loops in TCC/`-O2`.
- **Ticket `145` — Eliminate duplicate division-by-zero checks on dynamic divisors** (`IrLowerer.Expressions.cs`, `CEmitter.Functions.cs`): IR emits `if (rhs == 0) panic`, then `CEmitter` calls `pino_div_f64`/`pino_floordiv_i64` which checks `b == 0` a second time and materializes a 16-byte `PinoLoc`. Repro: `pino compile benchmarks/nbody/main.pino`. Est. gain: **5–10%** in division-heavy loops under TCC/`-O2`.
- **Ticket `147` — Reuse scratch buffers across `run_pike_vm` calls** (`runtime-re/pino_regex.c`): allocates 2 thread lists, visited array, and stack per invocation (4 allocs + 4 frees per call on `\b`/Pike paths).
- **Ticket `147` — Reuse scratch block in `dfa_compute_trans` / `dfa_epsilon_closure`** (`runtime-re/pino_regex.c`): allocates up to 4 temporary buffers per cold nonempty DFA transition.
- **Ticket `148` — Mirror `C+ literal` prefilter & single-candidate retry in VM regex** (`Pino.Vm/Regex/RegexEngine.cs` `FindFrom`): retries anchored prefix searches per occurrence and runs up to 3,920 Pike VM passes on multi-byte email matches on `benchmarks/regex/main.pino`.
- **Ticket `150` — Guard `_POSIX_C_SOURCE 200809L` in shared header for unity builds** (`runtime-re/pino_io.c:6` / `pino_rt.h`): unconditional `#define _POSIX_C_SOURCE 200809L` in `pino_io.c` makes unity-TU include order fragile on Linux `-std=c99`.
- **Ticket `146` — Inline `1..4`-byte literal compares in `EmitMatchSwitch` for TCC** (`CEmitter.Functions.cs`): TCC emits `msvcrt.dll` `memcmp` calls for short string-match literals (`1..4 B`) instead of inlining byte/word compares.
- **Ticket `146` — Skip dead duplicate-pattern arm blocks after switch rewriting** (`CEmitter.Functions.cs` `EmitFunctionBody`): deduplicated `match` cases omit the `case:` label but still emit unreachable dead block instructions.
- **Ticket `146` — Allow byte literal patterns in `match` on `byte` subjects** (`Parser`/`BodyChecker`): currently rejects `when byte('(')` / `when 40`, forcing `match rune(c)` casts in byte lexers (high ergonomics win for `self-host/`).
- **Ticket `146` — Static ASCII flag on non-empty `PINO_STR_LIT`** (`runtime-re/pino_rt.h` `pino_str_is_ascii`): non-empty string literals always return `false` from `pino_str_is_ascii`, sending literal `substring` calls down `pino_str_substring_slow`.

## Open

- **Ticket `113`:** `spec/rules.json` had no `borrow` keyword matches (minor test-spec wording mismatch; tests use `vector` instead).
- **Ticket `117`:** New `.cs` files created on Windows default to CRLF, tripping `dotnet format whitespace` until converted to LF (consider adding `end_of_line = lf` reminder in worker setup or `.gitattributes`).
- **Ticket `119`:** `SpecLintTests.EveryDecisionHasAValidStatus` requires lowercase `Status: accepted` (tickets should always spell it lowercase).
- **Ticket `122`:** `benchmarks/data/` is gitignored and absent in fresh worktrees, so standalone runs of `benchmarks/{lexer,word-count,regex}/main.pino` need `benchmarks/data/` generated (`benchmarks/run.py`) or copied from the main checkout first.
- **Ticket `132`:** `tools/verify.ps1 -Format -ChangedOnly` calls `git status --porcelain` without `-uall`, omitting new `.cs` files inside untracked subdirectories until staged.
- **Ticket `136`:** `pino check` writes diagnostics to `stdout` while `pino run` writes diagnostics to `stderr` (inconsistent stream convention across CLI subcommands).
- **Ticket `137`:** `tools\verify.ps1 -Quick -Filter "SpecLintTests"` cold-built the full .NET solution (~1m 22s) in a fresh worktree for a 1s docs-only lint check.
- **Ticket `145`:** Per-case GCC subprocess links in xUnit `[Theory]` panic tests (`VecLoopHoistAndConstDivTests`) add ~25–30 s even with cached runtime `.o` files.
- **Tickets `139` / `146` / `147` / `150` (recurring ×5!):** Fresh worktrees lack `tooling/tcc/` (need `setup-worktree.ps1`) and check out LF-indexed `.c`/`.h`/`.cs`/`.yml` files with CRLF on Windows (`core.autocrlf=true`) → top priority for single Workflow Cleanup ticket (`.gitattributes` `eol=lf`).
- **Ticket `146`:** `pino build --c` rejects `--c` (`unknown option '--c'`) even though `pino run --c` accepts it (minor CLI papercut).

## Resolved (recent)

- `.gitignore:31:*.out` hid new `conformance/**/*.out` files from `git status` → added `!conformance/**/*.out` in `127` (`34e96be`).
- Workers running redundant full `dotnet format pino-csharp-re/Pino.sln --verify-no-changes` (~1–2.5 min per ticket on top of `-Format -ChangedOnly` + router's full format) → removed from worker `spec.md` checklists (`122`/`123`/`129`/`130`/`132`); router runs the single full format check.
- `benchmarks/run.py` forced NativeAOT rebuild on every run (`~80–98 s`) → added `--no-rebuild` in `121` (`75ded2e`).
- `PINO_CONFORMANCE_STATUS=1` unbatched conformance status generation (`2m 16s`) → batched across 8 parallel shards via `BatchedCRunner` (`16 s` test duration, 8.5× faster) in `121` (`75ded2e`).
- `setup-worktree.ps1` `gcc --version | Select-Object -First 1` early-pipe-close exit `-1` → fixed in `110` (`f04293b`).
- `verify.ps1` `DOTNET_gcServer=0` slowing `dotnet build` (`51 s → 28 s`) → fixed in `110` (`f04293b`).
- `spec/rules.json` raw-byte CRLF mismatch on Windows `core.autocrlf=true` → fixed in `112` (`1ae4416`).
