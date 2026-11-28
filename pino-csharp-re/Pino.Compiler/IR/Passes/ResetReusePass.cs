namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pass 2e — Perceus <c>reset</c>/<c>reuse</c> (FBIP) for recursive unions (<c>056-re-ir-design</c> §4.4).
/// When an owned recursive union value (<see cref="IrType.IsRecursiveUnion"/>) has its final
/// <see cref="RcDec"/> inside a <c>match</c>/<c>is</c> arm where its matched variant carries a
/// runtime payload, and a post-dominating <see cref="UnionNew"/> constructs a payload-carrying
/// variant of the same recursive union type, rewrites the drop to <see cref="Reset"/> and the
/// allocation to <see cref="Reuse"/> so uniquely owned nodes (<c>rc == 1</c>) are reused in place
/// with zero heap allocations.
/// </summary>
public static class ResetReusePass {
  public static IrModule Run(IrModule module) {
    ArgumentNullException.ThrowIfNull(module);
    if (module.Stage < IrPassStage.PostRcStep1) {
      return module;
    }

    foreach (IrFunction fn in module.Functions) {
      if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
        continue;
      }

      OptimizeFunction(module, fn);
    }

    return module;
  }

  private static void OptimizeFunction(IrModule module, IrFunction fn) {
    IrTypeTable types = module.Types;
    IrCfg cfg = IrCfg.Build(fn);
    UnionTagAnalysis.FunctionTagInfo tagInfo = UnionTagAnalysis.Analyze(module, fn, cfg);
    UnionTagAnalysis.HoistUnionDropsIntoMatchArms(module, fn, cfg, tagInfo, recursiveUnions: true);
    HashSet<int>[] postDom = ComputeNonPanicPostDominators(fn, cfg);

    var pairedAllocations = new HashSet<(int Block, int Instr)>();

    foreach (int b in cfg.Rpo) {
      if (cfg.PanicOnly[b]) {
        continue;
      }

      IrBasicBlock block = fn.Blocks[b];
      List<IrInstruction> instrs = block.Instructions;
      if (instrs.Count == 0) {
        continue;
      }

      HashSet<int> protectedDecs = UnionTagAnalysis.FindProtectedIdiomDecIndices(module, fn, block);
      var known = new Dictionary<UnionTagAnalysis.OperandKey, int>(tagInfo.EntryKnownVariants[b]);

      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction instr = instrs[i];
        if (instr is RcDec rcDec && !protectedDecs.Contains(i)) {
          if (TryPairResetReuse(module, fn, cfg, postDom, b, i, rcDec, known, pairedAllocations)) {
            continue;
          }
        }

        UnionTagAnalysis.UpdateKnownTagsForInstruction(fn, types, instr, known);
      }
    }
  }

  private static bool TryPairResetReuse(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      HashSet<int>[] postDom,
      int decBlock,
      int decIdx,
      RcDec rcDec,
      Dictionary<UnionTagAnalysis.OperandKey, int> known,
      HashSet<(int Block, int Instr)> pairedAllocations) {
    IrTypeTable types = module.Types;
    IrTypeId unionTypeId = IrPassHelpers.GetOperandTypeId(fn, rcDec.Value);
    if (!types.TryGetType(unionTypeId, out IrType? opType)
        || opType is not IrUnionType { IsRecursiveUnion: true } ut) {
      return false;
    }

    // Never reset a @borrowed or @mut parameter.
    if (rcDec.Value.IsParam && fn.Parameters[rcDec.Value.Index].Ownership != IrParamOwnership.Owned) {
      return false;
    }

    // Only reset inside a match/is arm where the matched variant is statically known and heap-boxed
    // (carries at least one runtime payload field; payload-less variants are immortal singletons in C).
    if (!known.TryGetValue(UnionTagAnalysis.KeyOf(rcDec.Value), out int matchedVariantIdx)
        || !UnionTagAnalysis.HasRuntimeFields(types, ut.Variants[matchedVariantIdx])) {
      return false;
    }

    // Must be the final drop of this value in the current iteration (no subsequent uses).
    if (!UnionTagAnalysis.IsDeadAfter(fn, cfg, decBlock, decIdx, rcDec.Value)) {
      return false;
    }

    // 1. Prefer a same-block payload-carrying UnionNew of the same recursive union type.
    (int allocBlock, int allocIdx) = FindSameBlockAllocation(fn, types, ut, decBlock, decIdx, pairedAllocations);

    // 2. Otherwise search post-dominating blocks reached cleanly once per execution of decBlock.
    if (allocBlock < 0) {
      (allocBlock, allocIdx) = FindCrossBlockAllocation(fn, types, cfg, postDom, ut, decBlock, pairedAllocations);
    }

    if (allocBlock < 0) {
      return false;
    }

    var unionNew = (UnionNew) fn.Blocks[allocBlock].Instructions[allocIdx];
    IrTypeId ptrTypeId = types.GetPtr(unionTypeId);
    IrTempId tokTemp = fn.AddTemp(ptrTypeId, "reuse_tok");

    fn.Blocks[decBlock].Instructions[decIdx] = new Reset(tokTemp, rcDec.Value, rcDec.Span);
    fn.Blocks[allocBlock].Instructions[allocIdx] = new Reuse(
        unionNew.Dest,
        IrOperand.FromTemp(tokTemp),
        unionNew.VariantIndex,
        unionNew.Fields,
        unionNew.Region,
        unionNew.Span);
    pairedAllocations.Add((allocBlock, allocIdx));
    return true;
  }

  private static (int Block, int Instr) FindSameBlockAllocation(
      IrFunction fn,
      IrTypeTable types,
      IrUnionType ut,
      int blockIdx,
      int afterIdx,
      HashSet<(int Block, int Instr)> pairedAllocations) {
    List<IrInstruction> instrs = fn.Blocks[blockIdx].Instructions;
    for (int i = afterIdx + 1; i < instrs.Count; i++) {
      if (IsMatchingHeapUnionNew(fn, types, ut, blockIdx, i, instrs[i], pairedAllocations)) {
        return (blockIdx, i);
      }
    }

    return (-1, -1);
  }

  private static (int Block, int Instr) FindCrossBlockAllocation(
      IrFunction fn,
      IrTypeTable types,
      IrCfg cfg,
      HashSet<int>[] postDom,
      IrUnionType ut,
      int decBlock,
      HashSet<(int Block, int Instr)> pairedAllocations) {
    HashSet<int> decPostDoms = postDom[decBlock];
    if (decPostDoms.Count <= 1) {
      return (-1, -1);
    }

    // BFS forward from decBlock so we pick the nearest post-dominating allocation.
    var visited = new bool[cfg.BlockCount];
    var queue = new Queue<int>();
    foreach (int succ in cfg.Succs[decBlock]) {
      if (cfg.Reachable[succ] && !cfg.PanicOnly[succ] && !visited[succ]) {
        visited[succ] = true;
        queue.Enqueue(succ);
      }
    }

    while (queue.Count > 0) {
      int cand = queue.Dequeue();
      if (cand == decBlock) {
        continue;
      }

      if (decPostDoms.Contains(cand)
          && cfg.Dominates(decBlock, cand)
          && CanReachWithoutReentering(cfg, decBlock, cand)
          && !CanLoopWithoutPassingThrough(cfg, cand, decBlock)) {
        List<IrInstruction> instrs = fn.Blocks[cand].Instructions;
        for (int i = 0; i < instrs.Count; i++) {
          if (IsMatchingHeapUnionNew(fn, types, ut, cand, i, instrs[i], pairedAllocations)) {
            return (cand, i);
          }
        }
      }

      foreach (int succ in cfg.Succs[cand]) {
        if (cfg.Reachable[succ] && !cfg.PanicOnly[succ] && !visited[succ]) {
          visited[succ] = true;
          queue.Enqueue(succ);
        }
      }
    }

    return (-1, -1);
  }

  private static bool IsMatchingHeapUnionNew(
      IrFunction fn,
      IrTypeTable types,
      IrUnionType ut,
      int blockIdx,
      int instrIdx,
      IrInstruction instr,
      HashSet<(int Block, int Instr)> pairedAllocations) =>
      instr is UnionNew un
          && un.Region.Kind == AllocRegionKind.Heap
          && !pairedAllocations.Contains((blockIdx, instrIdx))
          && fn.Temps[un.Dest.Index].Type == ut.Id
          && UnionTagAnalysis.HasRuntimeFields(types, ut.Variants[un.VariantIndex]);

  /// <summary>
  /// Checks that no non-panic path from <paramref name="decBlock"/> returns to <paramref name="decBlock"/>
  /// before passing through <paramref name="useBlock"/> (preventing token overwrite/leak across a loop).
  /// </summary>
  private static bool CanReachWithoutReentering(IrCfg cfg, int decBlock, int useBlock) {
    var visited = new bool[cfg.BlockCount];
    var queue = new Queue<int>();
    foreach (int succ in cfg.Succs[decBlock]) {
      if (succ == decBlock) {
        return false;
      }

      if (succ != useBlock && cfg.Reachable[succ] && !cfg.PanicOnly[succ] && !visited[succ]) {
        visited[succ] = true;
        queue.Enqueue(succ);
      }
    }

    while (queue.Count > 0) {
      int cur = queue.Dequeue();
      foreach (int succ in cfg.Succs[cur]) {
        if (succ == decBlock) {
          return false;
        }

        if (succ != useBlock && cfg.Reachable[succ] && !cfg.PanicOnly[succ] && !visited[succ]) {
          visited[succ] = true;
          queue.Enqueue(succ);
        }
      }
    }

    return true;
  }

  /// <summary>
  /// Returns <see langword="true"/> if <paramref name="useBlock"/> can reach itself along non-panic edges
  /// without passing through <paramref name="decBlock"/> (which would execute <c>reuse</c> twice on one token).
  /// </summary>
  private static bool CanLoopWithoutPassingThrough(IrCfg cfg, int useBlock, int decBlock) {
    var visited = new bool[cfg.BlockCount];
    var queue = new Queue<int>();
    foreach (int succ in cfg.Succs[useBlock]) {
      if (succ == useBlock) {
        return true;
      }

      if (succ != decBlock && cfg.Reachable[succ] && !cfg.PanicOnly[succ] && !visited[succ]) {
        visited[succ] = true;
        queue.Enqueue(succ);
      }
    }

    while (queue.Count > 0) {
      int cur = queue.Dequeue();
      foreach (int succ in cfg.Succs[cur]) {
        if (succ == useBlock) {
          return true;
        }

        if (succ != decBlock && cfg.Reachable[succ] && !cfg.PanicOnly[succ] && !visited[succ]) {
          visited[succ] = true;
          queue.Enqueue(succ);
        }
      }
    }

    return false;
  }

  /// <summary>
  /// Standard iterative post-dominator sets over reachable non-panic blocks.
  /// Block <c>q</c> is in <c>postDom[b]</c> iff every non-panic path from <c>b</c> to a
  /// function exit passes through <c>q</c>.
  /// </summary>
  private static HashSet<int>[] ComputeNonPanicPostDominators(IrFunction fn, IrCfg cfg) {
    int n = cfg.BlockCount;
    var postDom = new HashSet<int>[n];
    var allNonPanic = new HashSet<int>();
    var nonPanicSuccs = new List<int>[n];

    for (int b = 0; b < n; b++) {
      nonPanicSuccs[b] = [];
      if (cfg.Reachable[b] && !cfg.PanicOnly[b]) {
        allNonPanic.Add(b);
        foreach (int s in cfg.Succs[b]) {
          if (cfg.Reachable[s] && !cfg.PanicOnly[s]) {
            nonPanicSuccs[b].Add(s);
          }
        }
      }
    }

    for (int b = 0; b < n; b++) {
      if (!cfg.Reachable[b] || cfg.PanicOnly[b]) {
        postDom[b] = [];
      } else if (fn.Blocks[b].Terminator is Ret or RetVoid or Unreachable || nonPanicSuccs[b].Count == 0) {
        postDom[b] = [b];
      } else {
        postDom[b] = [.. allNonPanic];
      }
    }

    bool changed = true;
    while (changed) {
      changed = false;
      for (int i = cfg.Rpo.Length - 1; i >= 0; i--) {
        int b = cfg.Rpo[i];
        if (cfg.PanicOnly[b] || nonPanicSuccs[b].Count == 0 || fn.Blocks[b].Terminator is Ret or RetVoid or Unreachable) {
          continue;
        }

        var next = new HashSet<int>(postDom[nonPanicSuccs[b][0]]);
        for (int s = 1; s < nonPanicSuccs[b].Count; s++) {
          next.IntersectWith(postDom[nonPanicSuccs[b][s]]);
        }

        next.Add(b);
        if (!next.SetEquals(postDom[b])) {
          postDom[b] = next;
          changed = true;
        }
      }
    }

    return postDom;
  }
}
