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
    bool EnableInlining = true);

/// <summary>
/// Ordered IR pass pipeline executing Pre-RC inlining (<see cref="InlinePass"/>), Step 1 RC
/// insertion (<see cref="RcInsertPass"/>), Step 2 Perceus optimization passes (2a moves, 2e
/// reset/reuse, 2b SCC borrow inference, 2c dup/drop fusion &amp; loop-invariant RC elimination,
/// 2d drop specialization, and 2f uniqueness propagation), and bounds-check elimination
/// (<see cref="BoundsCheckElimPass"/>).
/// </summary>
public static class IrPassPipeline {
  public static IrModule Run(IrModule module, IrPassOptions? options = null) {
    ArgumentNullException.ThrowIfNull(module);
    IrPassOptions opts = options ?? new IrPassOptions();

    if (module.Stage == IrPassStage.PreRc) {
      if (opts.OptimizeRc && opts.EnableInlining) {
        InlinePass.Run(module);
      }

      RcInsertPass.Run(module);
    }

    if (opts.OptimizeRc) {
      if (opts.EnableMoves) {
        RcMovePass.Run(module);
      }

      if (opts.EnableResetReuse) {
        ResetReusePass.Run(module);
      }

      if (opts.EnableBorrowInference) {
        BorrowInferencePass.Run(module);
      }

      if (opts.EnableFusion) {
        RcFusionPass.Run(module);
      }

      if (opts.EnableDropSpec) {
        DropSpecPass.Run(module);
      }

      if (opts.EnableUniqueness) {
        UniquenessPass.Run(module);
      }
    }

    if (opts.EnableBce) {
      BoundsCheckElimPass.Run(module);
    }

    return module;
  }
}
