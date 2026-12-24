# C99 Backend (`pino-csharp-re/Pino.Compiler/CodeGen/C/`) — Agent Map

Emits self-contained, GC-free C99 targeting `runtime-re/pino_rt.h` from a post-RC `IrModule`.

## Files
- `CEmitter.cs`: program driver (`Emit`), `CEmitOptions`, `Utf8NoBom`, file header/format buffer helpers, string pool, C type/name mangling (`CType`, `CParamType`).
- `CEmitter.Types.cs`: forward declarations, concrete struct/tuple/union/collection/cell/env/interface definitions, immortal singletons.
- `CEmitter.Collections.cs`: monomorphized helpers for `[]T`, `map[K, V]`, `set[T]`, `Pool[T]`, and interface `ensure_unique`.
- `CEmitter.Functions.cs`: VTables, globals, prototypes, uniform-ABI closure thunks, function bodies, terminators, `main()` and `--c` test runner.
- `CEmitter.Formatting.cs`: generated equality, hashing, string formatting, and `repr` helpers.
- `CCompilerDriver.cs`: discovers bundled `tooling/tcc/tcc.exe` and GCC/Clang; supports `COptLevel` (`Low` `-O0`/TCC, `Medium` `-O2`, `High` `-O3 -flto`) and `~/.pino/cache/rt/` runtime object caching (skipped for `High`).

## Portability Constraints (C99 + TCC 0.9.27)
- Always emit **UTF-8 without BOM** (`CEmitter.Utf8NoBom`); TCC 0.9.27 rejects a UTF-8 BOM.
- Keep output valid under both **TCC 0.9.27** and **`gcc -std=c99 -pedantic-errors -Wall -Wextra -Werror`** (`-O2`/`-O3`, `-DPINO_DEBUG_RC`, `-DPINO_STATS`).
- Avoid C11-only features (`_Static_assert`, `<stdatomic.h>`), GCC extensions (`__sync_*`, statement expressions), and empty initializers.
- Use `{0}` for zero-initializing structs/unions (e.g., `PinoResult` / `PinoIoError`).
- String literals use 22-byte SSO `PinoString`: emitted as `static const char pstr_N[]` wrapped via `PINO_STR_STATIC` / `PINO_STR_LIT` (or `PINO_STR_EMPTY`), read via `pino_str_data(&s)` / `pino_str_len(&s)`.

## ABI & Memory Conventions
- **By-value vs `const T*` ABI**: `CParamType` passes non-`@mut` parameters with `IrType.PassByConstPtr == true` (`> 16 B` aggregates) as `const T* PINO_RESTRICT` (when `@borrowed`); `@mut` parameters pass `T PINO_RESTRICT`.
- **CoW `EnsureUnique`**: mutating collection/interface helpers (`pino_vec_tN_ensure_unique`, `pino_map_tN_ensure_unique`, `pino_set_tN_ensure_unique`, `pino_pool_tN_ensure_unique`, `pino_iface_tN_ensure_unique`) short-circuit on `hdr.rc == 1`, otherwise clone, `inc` RC elements, drop the old container, and update `*ptr`.
- **Backtrace frames**: functions emitted with `EmitFrames` push `PINO_FRAME_PUSH("name");` at entry and must execute `PINO_FRAME_POP();` on every `Ret` / `RetVoid` path (panics unwind via `exit(101)`).
- **Non-mutating interface calls**: `pvt_m_*` thunks `rc_inc` a copy of the boxed struct receiver before calling the concrete method, honoring the `PassByConstPtr` rule on parameter 0.

## Testing C Output
- Filtered tests: `cmd /c "dotnet test pino-csharp-re/Pino.sln --filter \"FullyQualifiedName~CEmitter\" < NUL"`.
- Runtime verification: `.\tools\verify.ps1 -CRuntime`.
- Full gate: `.\tools\verify.ps1 -Gate` (note: always run from PowerShell with stdin closed `< NUL`).
