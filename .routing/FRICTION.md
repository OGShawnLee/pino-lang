# FRICTION

Rolling log of workflow, tooling, test, and doc friction (`## Friction (max 2)`) plus compiler/runtime performance opportunities (`## Perf Opportunities (max 4)`) reported by workers in ticket `changelog.md` files.

**Rule:** Workers report at most 2 workflow complaints and up to 4 concrete perf opportunities per ticket (what happened / exact file & redundant work, repro/probe, cost or estimated gain) and do **not** fix out-of-scope items inside their ticket. The router logs real/high-leverage items here and batches them into dedicated cleanup or optimization tickets.

## Perf Opportunities (Open)

- **Ticket `147` — Reuse scratch buffers across `run_pike_vm` calls** (`runtime-re/pino_regex.c`): allocates 2 thread lists, visited array, and stack per invocation (4 allocs + 4 frees per call on `\b`/Pike paths).
- **Ticket `147` — Reuse scratch block in `dfa_compute_trans` / `dfa_epsilon_closure`** (`runtime-re/pino_regex.c`): allocates up to 4 temporary buffers per cold nonempty DFA transition.
- **Ticket `148` — Mirror `C+ literal` prefilter & single-candidate retry in VM regex** (`Pino.Vm/Regex/RegexEngine.cs` `FindFrom`): retries anchored prefix searches per occurrence and runs up to 3,920 Pike VM passes on multi-byte email matches on `benchmarks/regex/main.pino`.
- **Ticket `146` — Inline `1..4`-byte literal compares in `EmitMatchSwitch` for TCC** (`CEmitter.Functions.cs`): TCC emits `msvcrt.dll` `memcmp` calls for short string-match literals (`1..4 B`) instead of inlining byte/word compares.
- **Ticket `146` — Skip dead duplicate-pattern arm blocks after switch rewriting** (`CEmitter.Functions.cs` `EmitFunctionBody`): deduplicated `match` cases omit the `case:` label but still emit unreachable dead block instructions.
- **Ticket `146` — Allow byte literal patterns in `match` on `byte` subjects** (`Parser`/`BodyChecker`): currently rejects `when byte('(')` / `when 40`, forcing `match rune(c)` casts in byte lexers (high ergonomics win for `self-host/`).
- **Ticket `146` — Static ASCII flag on non-empty `PINO_STR_LIT`** (`runtime-re/pino_rt.h` `pino_str_is_ascii`): non-empty string literals always return `false` from `pino_str_is_ascii`, sending literal `substring` calls down `pino_str_substring_slow`.
- **Ticket `149` — Reuse verified stable `VecElemAddr` across contiguous scalar field stores** (`CEmitter.Functions.cs`): `nbody` velocity updates (`vx`/`vy`/`vz`) compute the same indexed address 3× per pair (~600k extra address calculations under TCC).
- **Ticket `149` — Skip logical tail-frame saving on provably panic-free tail chains** (`CEmitter.Functions.cs` `AnalyzeTailCalls`/`EmitTailFrameHelpers`): pure scalar tail-recursive chains retain 16 B/step tail frames even when transitively non-panicking.
- **Ticket `151` — Parallelize/cache `Invoke-CRuntimeVerify` syntax checks** (`tools/verify.ps1`): runs 15 sequential `gcc -fsyntax-only` + 5 `tcc -c` subprocesses + 4 full `test_runtime.c` compiles (~48 s total); parallelizing the syntax checks or caching unchanged `.o` per flag set would cut `-CRuntime` time significantly.
- **Ticket `152` / `142` (×2!) — Avoid double PIR lowering in `CliApp.Mcp.cs` `RunProgram`** (`Pino.Cli/CliApp.Mcp.cs`): MCP `pino_run` (`engine="c"`) lowers the compilation once to inspect capabilities (`exec_process`/`tcp`) and then lowers it again for codegen; reusing the inspected PIR saves one full lowering per request.
- **Ticket `152` — Append raw bytes directly in `pino_io.c` `append_output`** (`runtime-re/pino_io.c`): `exec_process` pipe reads allocate and release a temporary heap `PinoString` per 8 KiB chunk before appending (~16 extra allocs+copies per 128 KiB); appending raw bytes into `PinoStrBuf` eliminates the transient strings.
- **Ticket `154` / `155` (×2!) — Add `s:byte_slice(start, end)` byte-range string slice primitive** (`stdlib-string` / `runtime-re/pino_str.c`): `self-host/modules/Source.pino` `SourceFile:slice` currently scans UTF-8 runes from byte 0 because `substring` is rune-indexed; a UTF-8-validated O(1) `byte_slice` would make token spelling extraction linear instead of quadratic on long files.
- **Ticket `155` — Suppress newline tokens optionally in `Lexer.pino`** (`self-host/modules/Parser.pino`): `parse` copies non-newline tokens into a second vector; a newline-suppressing lexer mode retaining line numbers avoids 1 token-vector allocation + 1 pass per file.
- **Ticket `156` — Cache immutable prelude seed in `Checker.pino` `check_unit`** (`self-host/modules/Checker.pino`): reparses the fixed prelude and re-interns all builtin signatures for every entry (741 redundant setups per conformance corpus pass).
- **Ticket `156` — Avoid string-key construction on `TypeTable:intern` cache hits** (`self-host/modules/Types.pino`): builds a string key + integer formatting on every intern hit; a compact lookup for common arities eliminates per-hit string allocations.
- **Ticket `157` — Direct move transfer in `RcPasses.pino` `insert`/`compact`** (`self-host/modules/RcPasses.pino`): emits an `Inc`+`Dec` pair for final-use stores and deletes them in `fuse`; direct transfer at insertion saves 2 instruction records + 2 operand vectors per pair.
- **Ticket `157` — Avoid full-file expression scans per lambda in `Lowerer.pino` `Builder.captures`** (`self-host/modules/Lowerer.pino`): scans all file expressions per lambda/callback; indexing expression subtree ranges once cuts quadratic file scans to linear.
- **Ticket `158` — Add hash index alongside order vector in `self-host` `CEmitter.pino` `sh_find`** (`self-host/modules/CEmitter.pino`): generated maps/sets currently scan keys linearly; adding an open-addressing hash index makes map/set lookup O(1) for `word-count` & large compiler tables.
- **Ticket `158` — Reuse non-overlapping SSA slots in `self-host` `CEmitter.pino` `Writer.body`** (`self-host/modules/CEmitter.pino`): allocates one value slot per IR instruction for the entire call; slot liveness coloring cuts stack frame sizes to peak live values.
- **Ticket `158` — Forward args directly for capture-free closures in `self-host` `CEmitter.pino` `sh_invoke`** (`self-host/modules/CEmitter.pino`): allocates an argument array on every callback call; direct forwarding when env is empty removes 10k allocs/frees on `map`/`filter`.
- **Ticket `141` — Caller-owned receive buffer for HTTP fragments** (`runtime-re/pino_net.c` `pino_tcp_stream_read_deadline`): shrinks short reads to preserve exact-size deallocation; an HTTP-internal caller-owned buffer helper (for `143`) would avoid an alloc+shrink+free per fragment.
- **Ticket `142` — Pool temporary receive buffer in `PinoVm.Net.cs` `ExecTcp`** (`Pino.Vm/PinoVm.Net.cs`): allocates `new byte[maxBytes]` before each receive (up to 1 MiB per read on small loopback packets); pooling the temporary array avoids the allocation after warmup.

## Open

- **Ticket `113`:** `spec/rules.json` had no `borrow` keyword matches (minor test-spec wording mismatch; tests use `vector` instead).
- **Ticket `119`:** `SpecLintTests.EveryDecisionHasAValidStatus` requires lowercase `Status: accepted` (tickets should always spell it lowercase).
- **Ticket `136`:** `pino check` writes diagnostics to `stdout` while `pino run` writes diagnostics to `stderr` (inconsistent stream convention across CLI subcommands).
- **Ticket `137`:** `tools\verify.ps1 -Quick -Filter "SpecLintTests"` cold-built the full .NET solution (~1m 22s) in a fresh worktree for a 1s docs-only lint check.
- **Ticket `145`:** Per-case GCC subprocess links in xUnit `[Theory]` panic tests (`VecLoopHoistAndConstDivTests`) add ~25–30 s even with cached runtime `.o` files.
- **Ticket `146`:** `pino build --c` rejects `--c` (`unknown option '--c'`) even though `pino run --c` accepts it (minor CLI papercut).
- **Ticket `152`:** Bundled TCC 0.9.27 exposes `MultiByteToWideChar` in `kernel32.def` but omits its declaration and `CP_UTF8` from its Windows headers (resolved locally with guarded declaration in `pino_io.c`).
- **Ticket `154`:** Ticket text pointed to `conformance/lexing` instead of the real directory `conformance/lexical` (minor ticket typo; check real folder names in future `self-host/` tickets).
- **Ticket `141`:** TCC 0.9.27 fails with `index too large` on local arrays of `PinoString` compound literals (`LIT(...)`) and bundled `kernel32.def` omits `GetTickCount64` (resolved locally via assertion helper + cached `GetProcAddress` lookup in `pino_net.c`).
- **Ticket `155`:** Strict C runner (Windows 1 MB default stack + debug RC frame sizes) overflowed on 600-deep nested expressions, requiring a conservative `24`-level nesting guard (`PN2020`) in `self-host/modules/Parser.pino` (future `CEmitter` stack-slot sharing or iterative parsing can raise this).
- **Ticket `156`:** Strict C runner overflowed the Windows 1 MB stack on a 56-deep chain of forward calls with inferred returns; resolved locally by switching forward return inference in `self-host/modules/Checker.pino` to an iterative worklist.
- **Ticket `157`:** `self-host/modules/Checker.pino` can retain a provisional return type on earlier recursive call expressions (e.g. `infer-late-base-case.pino`), requiring `Lowerer.pino` to re-read the final signature from the symbol table (clean candidate to tighten in `Checker.pino` during Stage 6 polish).
- **Ticket `158`:** TCC `index too large` on inferred-size arrays of compound `PinoString` literals (`×2` with `141`) and GCC `-pedantic-errors` 4095-byte string literal cap on embedded helper text (resolved locally in `CEmitter.pino` via explicit array assignments and chunked literal joining).

## Resolved (recent)

- Recurring Windows CRLF (`117`/`139`/`146`/`147`/`150`), `verify.ps1 -Format -ChangedOnly` missing untracked subdirs (`132`), missing `benchmarks/data/` in fresh worktrees (`122`), and unguarded `_POSIX_C_SOURCE 200809L` in `runtime-re/pino_io.c` (`150`) → fixed in `151` (`8c6bfb2`).

- All 4 Perf Opportunities from `145` (TCO `PINO_FRAME_POP` placement, proven-unique `VecSwap` skipping `rc != 1`, fused `VecGet+FieldGet` eliminating 11 56-byte `Body` copies in `nbody::advance`, and unchecked IR-guarded div/mod) → implemented & verified in `149` (`d42ce7a`).

- `.gitignore:31:*.out` hid new `conformance/**/*.out` files from `git status` → added `!conformance/**/*.out` in `127` (`34e96be`).
- Workers running redundant full `dotnet format pino-csharp-re/Pino.sln --verify-no-changes` (~1–2.5 min per ticket on top of `-Format -ChangedOnly` + router's full format) → removed from worker `spec.md` checklists (`122`/`123`/`129`/`130`/`132`); router runs the single full format check.
- `benchmarks/run.py` forced NativeAOT rebuild on every run (`~80–98 s`) → added `--no-rebuild` in `121` (`75ded2e`).
- `PINO_CONFORMANCE_STATUS=1` unbatched conformance status generation (`2m 16s`) → batched across 8 parallel shards via `BatchedCRunner` (`16 s` test duration, 8.5× faster) in `121` (`75ded2e`).
- `setup-worktree.ps1` `gcc --version | Select-Object -First 1` early-pipe-close exit `-1` → fixed in `110` (`f04293b`).
- `verify.ps1` `DOTNET_gcServer=0` slowing `dotnet build` (`51 s → 28 s`) → fixed in `110` (`f04293b`).
- `spec/rules.json` raw-byte CRLF mismatch on Windows `core.autocrlf=true` → fixed in `112` (`1ae4416`).
