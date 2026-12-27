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
- **Ticket `152` / `142` (×2!) — Avoid double PIR lowering in `CliApp.Mcp.cs` `RunProgram`** (`Pino.Cli/CliApp.Mcp.cs`): MCP `pino_run` (`engine="c"`) lowers the compilation once to inspect capabilities (`exec_process`/`tcp`) and then lowers it again for codegen; reusing the inspected PIR saves one full lowering per request.
- **Ticket `154` / `155` / `163` / `164` — Non-ASCII byte-range slicing (`s:byte_slice` or non-ASCII checkpoint index)** (`stdlib-string` & `self-host/modules/Source.pino`): resolved in `178` (`SourceFile:slice` & `LSP.pino:feed_framed` now use O(1) `byte_slice` directly!).
- **Ticket `155` — Suppress newline tokens optionally in `Lexer.pino`** (`self-host/modules/Parser.pino`): `parse` copies non-newline tokens into a second vector; a newline-suppressing lexer mode retaining line numbers avoids 1 token-vector allocation + 1 pass per file.
- **Ticket `160` — Narrow deferred index-key liveness in `CEmitter.pino` `layout`** (`self-host/modules/CEmitter.pino`): pins deferred index keys for the entire function; extending liveness only to the consuming write frees slots on long indexed-store sequences.
- **Ticket `160` — Tombstones + periodic compaction in `CEmitter.pino` `sh_collection` map removal** (`self-host/modules/CEmitter.pino`): compacts ordered map & invalidates hash index on every removal; tombstones + periodic compaction avoids O(N) shifts on delete-heavy maps.
- **Ticket `163` — Workspace parse cache in `Modules.pino` for LSP multi-file edits** (`self-host/modules/Modules.pino` `load_with`/`CompiledUnit:add`): reparses shared dependencies independently for every open root on each edit; caching parsed modules by `(path, rev)` avoids redundant dependency parses.
- **Ticket `164` — Direct payload helper between `Driver.pino` and `Mcp.pino`** (`self-host/modules/{Driver,Mcp}.pino`): local CLI calls (`check --json`, `explain`) serialize and re-parse the JSON-RPC envelope; a direct payload helper eliminates 2 envelope round-trips.
- **Ticket `142` — Pool temporary receive buffer in `PinoVm.Net.cs` `ExecTcp`** (`Pino.Vm/PinoVm.Net.cs`): allocates `new byte[maxBytes]` before each receive (up to 1 MiB per read on small loopback packets); pooling the temporary array avoids the allocation after warmup.
- **Ticket `143` — Grow-in-place for EOF-framed HTTP bodies in `pino_http.c`** (`runtime-re/pino_http.c` `read_body`): grows lengthless responses via alloc+copy (~7 copies / ~1 MiB for 1 MiB body); allocator-backed grow-in-place avoids redundant copies.
- **Ticket `143` — Avoid `Array.Resize` copy on EOF-framed VM HTTP bodies** (`Pino.Vm/PinoVm.Http.cs` `ReadHttp`): trims EOF-framed body buffers with `Array.Resize`; passing used length to string decoding avoids up to ~1 MiB copy.
- **Ticket `144` — Avoid re-encoding HTTP header octets in VM** (`Pino.Vm/PinoVm.Http.cs` `HttpValue`): re-encodes parsed headers into VM UTF-8 buffers (up to 200 intermediate strings per 100-header request).
- **Ticket `170` — Inline small task results inside `PinoTask` handle** (`runtime-re/pino_threads.c` `pino_task_spawn`): allocates handle and result buffer separately; an aligned inline slot for small results saves 1 malloc/free pair per scalar task.
- **Ticket `172` — Parallelize independent native compile checks in `codegen_test.pino`** (`tools/bootstrap-selfhost.ps1` / `self-host/test/codegen_test.pino`): `codegen_test` accounts for ~45% (`27–29 s` of `60 s`) of the entire FTLC bootstrap run; parallelizing once `spawn`/`Channel` lands (`174`) will cut full bootstrap under ~30 s.
- **Ticket `175b` — 8-byte SWAR `count_runes` / `rune_to_byte_offset` in `runtime-re/pino_str.c`** (`runtime-re/pino_str.c`): currently scans byte-by-byte checking `(b & 0xC0u) != 0x80u`; SWAR continuation-byte mask speeds up non-ASCII UTF-8 scans ~8×.
- **Ticket `175b` — Avoid second TLS lookup in `pino_dealloc` → `sys_dealloc` & stack first-chunk in `pino_readline`** (`runtime-re/pino_alloc.c`, `runtime-re/pino_io.c`): halves TLS lookups per small free under `PINO_THREADS` and eliminates 128 B heap alloc on short `readline` inputs.
- **Ticket `178` — Fast ASCII `substring` / direct `int(s:byte_slice(a, b))` without intermediate string alloc** (`self-host/modules/CEmitter.pino`): `benchmarks/lexer/main.pino` (`8.06 ms`) allocates/parses `int(sub)` per numerical token; direct parsing closes the remaining gap vs C# GCC.
- **Ticket `178` — Factor `CEmitter.pino` `Writer.instruction` (`5,860` C lines) & `Writer.body` (`2,143` C lines) + skip dead `preds==0` `str_chain` blocks** (`self-host/modules/CEmitter.pino`): shrinks giant generated C functions (cutting strict GCC compile time from `80.5 s`) and omits dead deduplicated string-match arm blocks.
- **Ticket `178` — Hoist single element pointer across consecutive `FieldAddr` updates on same `IndexAddr`** (`self-host/modules/CEmitter.pino`): eliminates 2 of 3 `sh_slot` calls per body step (`vx`/`vy`/`vz`) in `benchmarks/nbody/main.pino` (big win for FTLC `6.86 ms`).
- **Ticket `169a` — Avoid CoW clones in `Checker.pino` `save_slot`/`load_slot`/`switch_file`** (`self-host/modules/Checker.pino`): swaps `a`, `words`, `constants`, `expr_types`, `resolved`, `declarations` with both `State` and `file_states[slot]` briefly live; clearing source slot or indexing `file_states` directly eliminates CoW array clones when `169b` splits large compiler modules.
- **Ticket `169a` — Deduplicate `dir_module_files` & cache merged directory exports in `LSP.pino`** (`self-host/modules/{LSP,Modules}.pino`): `nearby()` + `exports_of()` scan and insertion-sort each directory module twice per completion; short-circuit `has_qualifying_member()`, shared UTF-8 sort helper, and merged directory-export cache speed up LSP completions.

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
- **Ticket `159`:** FTLC 0.4.26 on Windows returns `ENOSYS` from POSIX `fork()` in `pino_io.c`; worked around in `self-host` FTLC unity output via `posix_spawnp` (FTLC still emits a warning about the unused `fork` definition in `pino_io.c`).
- **Ticket `161`:** C# `pino fmt --stdin` on Windows decodes redirected UTF-8 stdin through the console code page instead of UTF-8 (good catch to keep UTF-8 cleanly in `self-host/`).

## Resolved (recent)

- Eight `self-host/` Perf Opportunities & 2 Friction items (`165` skip 405 empty record helpers / single-address compound vec / single-probe map update, `167` `sh_bytes`/`sh_network` bulk `memcpy` / unboxed `StringBuilder`+`File`+`path`+clocks / `byte_slice` in `Source` & `LSP` / `-SmokeOnly`, `168` `LSPServer.notify` reverse-dep incremental re-analysis, `176`/`167` Defender `EIO` via `~/.pino/tmp` + 1.5 s backoff) → implemented in `178` (`c39068f`).
- Runtime C99 Micro-Perf Pass 2 & Parallel 4-Mode `-CRuntime` (`175a` SWAR `bytes_are_ascii`, zero-alloc tiny `exec_process`, on-demand `PinoFile.rbuf`, cached `ts` in `pino_packet_alloc`/`free`, `-DPINO_THREADS` syntax check + `176` parallel 4-mode `test_runtime` builds & runs dropping `-CRuntime` to `51.6 s`) → implemented in `175b` (`766e06b`).
- Five `runtime-re/` Perf Opportunities (`173` buffered 4 KiB `memchr` `pino_file_read_line` + `pino_strbuf_seal_ascii` for `hex`/`base64`, `166` direct-grow `pino_read_stdin_bytes`, `152` raw-byte `exec_process` `append_output`, `170` cached TLS heap pointer in `pino_alloc.c`) → implemented in `175a` (`d8d72e2`).
- Parallel `-CRuntime` 36 compile checks (`151` Perf Opportunity) & `bootstrap-selfhost.ps1 -KeepTemp` (`165` Friction) → implemented in `176` (`2b49690`).

- FTLC 0.4.26 missing `EAI_SYSTEM` in `runtime-re/pino_net.c` (`166`) → guarded with `#ifdef EAI_SYSTEM` in `170` (`5e87630`).

- `runtime-re/pino_http.c` `hex_digit` unity collision (`164`) & static wire literals for fixed empty HTTP error replies (`144` Perf Opportunity) → fixed in `166` (`9906bb9`).

- `self-host/modules/Source.pino` O(1) ASCII fast path (`154`/`155`/`163`) and `Checker.pino` `for {}` `PN3404` false positive (`162`) → fixed in `164` (`f3328f2`).

- Nine `self-host/` Perf Opportunities from `156`/`157`/`158`/`159` (O(1) hash index in `sh_find`, SSA slot reuse `43,713 -> 3,071`, capture-free `sh_invoke`, local unboxed C99 scalars, cached prelude seed in `Checker.pino`, compact `Types.pino:intern`, indexed captures & cached rune offsets in `Lowerer.pino`, direct move transfer in `RcPasses.pino`, cached compiler path in `Driver.pino`) + FTLC `fork` warning suppression → implemented in `160` (`f4c217d`).
- Caller-owned HTTP receive buffer in `runtime-re/pino_net.c` (`141` Perf Opportunity) → implemented in `143` (`eb9d295`).

- Recurring Windows CRLF (`117`/`139`/`146`/`147`/`150`), `verify.ps1 -Format -ChangedOnly` missing untracked subdirs (`132`), missing `benchmarks/data/` in fresh worktrees (`122`), and unguarded `_POSIX_C_SOURCE 200809L` in `runtime-re/pino_io.c` (`150`) → fixed in `151` (`8c6bfb2`).

- All 4 Perf Opportunities from `145` (TCO `PINO_FRAME_POP` placement, proven-unique `VecSwap` skipping `rc != 1`, fused `VecGet+FieldGet` eliminating 11 56-byte `Body` copies in `nbody::advance`, and unchecked IR-guarded div/mod) → implemented & verified in `149` (`d42ce7a`).

- `.gitignore:31:*.out` hid new `conformance/**/*.out` files from `git status` → added `!conformance/**/*.out` in `127` (`34e96be`).
- Workers running redundant full `dotnet format pino-csharp-re/Pino.sln --verify-no-changes` (~1–2.5 min per ticket on top of `-Format -ChangedOnly` + router's full format) → removed from worker `spec.md` checklists (`122`/`123`/`129`/`130`/`132`); router runs the single full format check.
- `benchmarks/run.py` forced NativeAOT rebuild on every run (`~80–98 s`) → added `--no-rebuild` in `121` (`75ded2e`).
- `PINO_CONFORMANCE_STATUS=1` unbatched conformance status generation (`2m 16s`) → batched across 8 parallel shards via `BatchedCRunner` (`16 s` test duration, 8.5× faster) in `121` (`75ded2e`).
- `setup-worktree.ps1` `gcc --version | Select-Object -First 1` early-pipe-close exit `-1` → fixed in `110` (`f04293b`).
- `verify.ps1` `DOTNET_gcServer=0` slowing `dotnet build` (`51 s → 28 s`) → fixed in `110` (`f04293b`).
- `spec/rules.json` raw-byte CRLF mismatch on Windows `core.autocrlf=true` → fixed in `112` (`1ae4416`).
