namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Options controlling which Perceus RC optimization passes run in <see cref="IrPassPipeline"/>.
/// </summary>
public sealed record IrPassOptions(
    bool OptimizeRc = true,
    bool EnableMoves = true,
    bool EnableResetReuse = true,
    bool EnableBorrowInference = true,
    bool EnableFusion = true,
    bool EnableDropSpec = true,
    bool EnableUniqueness = true,
    bool EnableBce = true,
    bool EnableInlining = true,
    bool EnableDfe = true);

public enum IrPassStop { PreRc, Inline, Rc, Moves, Reuse, Borrows, Fusion, DropSpec, Uniqueness, Bce, All }

/// <summary>
/// Ordered IR pass pipeline executing Pre-RC inlining (<see cref="InlinePass"/>), dead function
/// elimination (<see cref="DeadFunctionElimPass"/>), Step 1 RC insertion (<see cref="RcInsertPass"/>),
/// Step 2 Perceus optimization passes (2a moves, 2e reset/reuse, 2b SCC borrow inference, 2c dup/drop
/// fusion &amp; loop-invariant RC elimination, 2d drop specialization, and 2f uniqueness propagation
/// &amp; loop-invariant <see cref="EnsureUnique"/> hoisting), and bounds-check elimination
/// (<see cref="BoundsCheckElimPass"/>).
/// </summary>
public static class IrPassPipeline {
  public static IrModule Run(IrModule module, IrPassOptions? options = null) =>
      RunUpTo(module, IrPassStop.All, options);

  public static IrModule RunUpTo(IrModule module, IrPassStop stopAfter, IrPassOptions? options = null) {
    ArgumentNullException.ThrowIfNull(module);
    IrPassOptions opts = options ?? new IrPassOptions();

    if (stopAfter >= IrPassStop.Inline && module.Stage == IrPassStage.PreRc) {
      if (opts.OptimizeRc && opts.EnableInlining) {
        InlinePass.Run(module);
      }

      if (opts.OptimizeRc && opts.EnableDfe) {
        DeadFunctionElimPass.Run(module);
      }

      if (stopAfter >= IrPassStop.Rc) {
        RcInsertPass.Run(module);
      }
    }

    if (opts.OptimizeRc) {
      if (stopAfter >= IrPassStop.Moves && opts.EnableMoves) {
        RcMovePass.Run(module);
      }

      if (stopAfter >= IrPassStop.Reuse && opts.EnableResetReuse) {
        ResetReusePass.Run(module);
      }

      if (stopAfter >= IrPassStop.Borrows && opts.EnableBorrowInference) {
        BorrowInferencePass.Run(module);
      }

      if (stopAfter >= IrPassStop.Fusion && opts.EnableFusion) {
        RcFusionPass.Run(module);
      }

      if (stopAfter >= IrPassStop.DropSpec && opts.EnableDropSpec) {
        DropSpecPass.Run(module);
      }

      if (stopAfter >= IrPassStop.Uniqueness && opts.EnableUniqueness) {
        UniquenessPass.Run(module);
      }
    }

    if (stopAfter >= IrPassStop.Bce && opts.EnableBce) {
      BoundsCheckElimPass.Run(module);
    }

    return module;
  }
}
