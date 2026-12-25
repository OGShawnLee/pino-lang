# IR (`pino-csharp-re/Pino.Compiler/IR/`) — Agent Map

Pino lowers checked ASTs into a single typed IR (PIR) with Perceus reference counting, consumed by both `Pino.Vm` and `CodeGen/C`.

## Stages (`IrModule.cs`)
- `IrPassStage.PreRc`: output of `Lowering/IrLowerer*.cs` before RC ops exist.
- `IrPassStage.PostRcStep1`: after `RcInsertPass` synthesizes `IrTypeRcDescriptor` metadata and inserts `RcInc`/`RcDec`.

## Pass Pipeline (`Passes/IrPassPipeline.cs`)
Order executed by `IrPassPipeline.Run(module, options)`:
1. `InlinePass` (Pre-RC, `OptimizeRc && EnableInlining`) — inlines small functions and callbacks before RC insertion.
2. `DeadFunctionElimPass` (Pre-RC, `OptimizeRc && EnableDfe`) — removes unreachable functions (such as fully-inlined helpers) from entry/init/test/shutdown/vtable/closure roots and compacts `IrFuncId`s.
3. `RcInsertPass` (Step 1, runs when `module.Stage == IrPassStage.PreRc`).
4. `RcMovePass` (Step 2a, `EnableMoves`) — turns last-use slot loads into `Move` (no `rc_inc` + `rc_dec`).
5. `ResetReusePass` (Step 2e, `EnableResetReuse`) — emits `Reset` / `Reuse` tokens for in-place constructor reuse.
6. `BorrowInferencePass` (Step 2b, `EnableBorrowInference`) — SCC-based `@borrowed` parameter inference.
7. `RcFusionPass` (Step 2c, `EnableFusion`) — dup/drop fusion, borrowed loop-element collapse, branch `rc_dec` sinking, and loop-invariant RC elimination.
8. `DropSpecPass` (Step 2d, `EnableDropSpec`) — specializes drops/moves on inline unions with known tags.
9. `UniquenessPass` (Step 2f, `EnableUniqueness`) — inter-procedural `@mut` uniqueness propagation, loop-invariant guarded-preheader `EnsureUnique` hoisting, and redundant CoW check elision.
10. `BoundsCheckElimPass` (`EnableBce`, independent of `OptimizeRc`) — intra- and inter-procedural bounds-check elimination for vectors and UTF-8 byte indexing.

## Analysis Helpers (`Passes/LivenessAnalysis.cs`)
- `IrCfg.Build(fn)`: reachability, `Preds`, `Succs`, `Idom`, `Rpo`, `PanicOnly`, `Dominates()`, `ComputeNaturalLoops()`.
- `PointerAliasInfo.Analyze(fn)`: flow-insensitive alias map for `AddrLocal`, `AddrGlobal`, `CellAddr`, and `@mut` params.
- `FunctionLiveness.Compute(fn, cfg, aliases, ignoreRcDec)`: backward `LiveIn`/`LiveOut` over params, temps, and slots.
- `IrPassHelpers`: `IsOperandRcManaged`, `ComputeStrictlyReadOnlyFunctions`, `MayMutateMemoryOrObserveRc`.

## Verifier Invariants (`IrVerifier.cs`)
Always returns `IrVerificationResult` (never throws). Post-RC verification checks:
- **CFG/SSA/Types**: entry `bb0`, valid terminators, unique `%t` defs, dominator-respecting uses (`IR-SSA-01..04`, `IR-CFG-01..03`, `IR-TYPE-01..03`).
- **RC balance & leaks**: `@owned` RC params start at balance `1`; clean return requires balance `0`, all RC slots `Uninit`, and no live reset tokens (`IR-RC-03..05`).
- **Recognized atomic idioms (A–H)**:
  - **A**: slot overwrite (`load $s; store $s, %new; rc_dec %old`)
  - **B**: slot drop (`load $s; rc_dec %d`)
  - **C**: pointer overwrite (`load_ptr %p; store_ptr %p, %new; rc_dec %old`)
  - **D**: cell overwrite (`cell.get %c; cell.set %c, %new; rc_dec %old`)
  - **E**: global shutdown drop in `__pino_shutdown` (`load_ptr %addrGlobal; rc_dec %v`)
  - **F**: slot last-use move (`load $s; move %raw`)
  - **G**: specialized inline-union field drops (`union.field` + `rc_dec` for all RC fields of known variant)
  - **H**: specialized inline-union single-RC-field move-out (`union.field` + `move`)

## Adding & Testing a Pass
1. Add the pass under `Passes/` and gate it via `IrPassOptions` in `IrPassPipeline.cs`.
2. Reuse `IrCfg`, `PointerAliasInfo`, `FunctionLiveness`, and `IrPassHelpers` instead of duplicating CFG/alias walks.
3. Preserve all `IrVerifier.VerifyAfterRc(module)` invariants (update `VerifyPostRcFunction` only if introducing a new sound IR idiom).
4. Verify with `cmd /c "dotnet test pino-csharp-re/Pino.sln --filter \"FullyQualifiedName~Ir\" < NUL"` and then `.\tools\verify.ps1 -Gate`.
