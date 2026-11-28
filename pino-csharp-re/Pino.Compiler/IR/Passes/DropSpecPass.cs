namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Shared forward dataflow analysis tracking statically known union variant indices per basic block
/// (from <see cref="Switch"/> on <see cref="UnionTag"/>, <see cref="BrIf"/> on tag comparisons,
/// <see cref="UnionNew"/>, <see cref="Reuse"/>, <see cref="Copy"/>, and <see cref="Move"/>).
/// Used by Pass 2d (<see cref="DropSpecPass"/>) and Pass 2e (<see cref="ResetReusePass"/>).
/// </summary>
internal static class UnionTagAnalysis {
  internal readonly record struct OperandKey(bool IsParam, int Index);

  internal sealed class FunctionTagInfo {
    public required Dictionary<OperandKey, int>[] EntryKnownVariants { get; init; }
    public required Dictionary<int, IrOperand> TagTempToUnion { get; init; }
    public required Dictionary<int, long> ConstInts { get; init; }
    public required Dictionary<int, (IrOperand UnionOp, long TagOrdinal, bool IsEq)> TagComparisons { get; init; }
  }

  internal static OperandKey KeyOf(IrOperand op) => new(op.IsParam, op.Index);

  internal static bool HasRuntimeFields(IrTypeTable types, IrUnionVariant variant) {
    foreach (IrUnionVariantField f in variant.Fields) {
      if (types.TryGetType(f.Type, out IrType? ft) && ft.Kind is not (IrTypeKind.Void or IrTypeKind.Never)) {
        return true;
      }
    }

    return false;
  }

  internal static int FindVariantIndexByTag(IrUnionType ut, long tagOrdinal) {
    for (int v = 0; v < ut.Variants.Length; v++) {
      if (ut.Variants[v].TagOrdinal == tagOrdinal) {
        return v;
      }
    }

    return -1;
  }

  internal static void UpdateKnownTagsForInstruction(
      IrFunction fn,
      IrTypeTable types,
      IrInstruction instr,
      Dictionary<OperandKey, int> known) {
    switch (instr) {
      case UnionNew un:
        known[new OperandKey(false, un.Dest.Index)] = un.VariantIndex;
        break;

      case Reuse ru:
        known[new OperandKey(false, ru.Dest.Index)] = ru.VariantIndex;
        break;

      case Copy cp:
        if (known.TryGetValue(KeyOf(cp.Source), out int cpVar)) {
          known[new OperandKey(false, cp.Dest.Index)] = cpVar;
        } else {
          known.Remove(new OperandKey(false, cp.Dest.Index));
        }

        break;

      case Move mv:
        if (known.TryGetValue(KeyOf(mv.Source), out int mvVar)) {
          known[new OperandKey(false, mv.Dest.Index)] = mvVar;
        } else {
          known.Remove(new OperandKey(false, mv.Dest.Index));
        }

        break;

      default:
        if (instr.DefinedTemp is { } defId) {
          known.Remove(new OperandKey(false, defId.Index));
        }

        break;
    }

    _ = fn;
    _ = types;
  }

  internal static FunctionTagInfo Analyze(IrModule module, IrFunction fn, IrCfg cfg) {
    IrTypeTable types = module.Types;
    int blockCount = fn.Blocks.Count;

    var tagTempToUnion = new Dictionary<int, IrOperand>();
    var constInts = new Dictionary<int, long>();
    var tagComparisons = new Dictionary<int, (IrOperand UnionOp, long TagOrdinal, bool IsEq)>();

    // Collect SSA tag-extraction, integer-constant, and tag-comparison definitions.
    foreach (int b in cfg.Rpo) {
      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        switch (instr) {
          case UnionTag utag:
            tagTempToUnion[utag.Dest.Index] = utag.Union;
            break;

          case ConstInt ci:
            constInts[ci.Dest.Index] = ci.Value;
            break;

          case Cmp cmp when cmp.Op is IrCmpOp.Eq or IrCmpOp.Ne: {
              bool isEq = cmp.Op == IrCmpOp.Eq;
              if (cmp.Left.IsTemp && tagTempToUnion.TryGetValue(cmp.Left.Index, out IrOperand leftUnion)
                  && cmp.Right.IsTemp && constInts.TryGetValue(cmp.Right.Index, out long rightConst)) {
                tagComparisons[cmp.Dest.Index] = (leftUnion, rightConst, isEq);
              } else if (cmp.Right.IsTemp && tagTempToUnion.TryGetValue(cmp.Right.Index, out IrOperand rightUnion)
                  && cmp.Left.IsTemp && constInts.TryGetValue(cmp.Left.Index, out long leftConst)) {
                tagComparisons[cmp.Dest.Index] = (rightUnion, leftConst, isEq);
              }

              break;
            }
        }
      }
    }

    var entryKnown = new Dictionary<OperandKey, int>?[blockCount];
    var worklist = new Queue<int>();
    var inQueue = new bool[blockCount];

    if (blockCount > 0 && cfg.Reachable[0]) {
      entryKnown[0] = [];
      worklist.Enqueue(0);
      inQueue[0] = true;
    }

    var targets = new List<IrBlockId>();

    while (worklist.Count > 0) {
      int b = worklist.Dequeue();
      inQueue[b] = false;
      if (!cfg.Reachable[b] || entryKnown[b] is null) {
        continue;
      }

      var state = new Dictionary<OperandKey, int>(entryKnown[b]!);
      IrBasicBlock block = fn.Blocks[b];
      foreach (IrInstruction instr in block.Instructions) {
        UpdateKnownTagsForInstruction(fn, types, instr, state);
      }

      IrTerminator? term = block.Terminator;
      if (term is null) {
        continue;
      }

      // Compute per-edge narrowed union tags from Switch or BrIf.
      var edgeNarrow = new Dictionary<int, (OperandKey Key, int VariantIndex)>();
      if (term is Switch sw
          && sw.Scrutinee.IsTemp
          && tagTempToUnion.TryGetValue(sw.Scrutinee.Index, out IrOperand swUnion)
          && types.TryGetType(IrPassHelpers.GetOperandTypeId(fn, swUnion), out IrType? swType)
          && swType is IrUnionType swUt) {
        OperandKey uKey = KeyOf(swUnion);

        // Count how many distinct switch arms target each destination block.
        var targetCount = new Dictionary<int, int>();
        var coveredVariants = new HashSet<int>();
        foreach (var sc in sw.Cases) {
          targetCount[sc.Target.Index] = targetCount.GetValueOrDefault(sc.Target.Index) + 1;
          int vIdx = FindVariantIndexByTag(swUt, sc.CaseValue);
          if (vIdx >= 0) {
            coveredVariants.Add(vIdx);
          }
        }

        if (sw.DefaultTarget is { } defTarget) {
          targetCount[defTarget.Index] = targetCount.GetValueOrDefault(defTarget.Index) + 1;
        }

        foreach (var sc in sw.Cases) {
          if (targetCount.GetValueOrDefault(sc.Target.Index) == 1) {
            int vIdx = FindVariantIndexByTag(swUt, sc.CaseValue);
            if (vIdx >= 0) {
              edgeNarrow[sc.Target.Index] = (uKey, vIdx);
            }
          }
        }

        if (sw.DefaultTarget is { } defId
            && targetCount.GetValueOrDefault(defId.Index) == 1
            && swUt.Variants.Length - coveredVariants.Count == 1) {
          for (int v = 0; v < swUt.Variants.Length; v++) {
            if (!coveredVariants.Contains(v)) {
              edgeNarrow[defId.Index] = (uKey, v);
              break;
            }
          }
        }
      } else if (term is BrIf brIf
          && brIf.TrueTarget != brIf.FalseTarget
          && brIf.Condition.IsTemp
          && tagComparisons.TryGetValue(brIf.Condition.Index, out var cmpInfo)
          && types.TryGetType(IrPassHelpers.GetOperandTypeId(fn, cmpInfo.UnionOp), out IrType? cmpType)
          && cmpType is IrUnionType cmpUt) {
        int vIdx = FindVariantIndexByTag(cmpUt, cmpInfo.TagOrdinal);
        if (vIdx >= 0) {
          OperandKey uKey = KeyOf(cmpInfo.UnionOp);
          int eqTarget = cmpInfo.IsEq ? brIf.TrueTarget.Index : brIf.FalseTarget.Index;
          int neTarget = cmpInfo.IsEq ? brIf.FalseTarget.Index : brIf.TrueTarget.Index;
          edgeNarrow[eqTarget] = (uKey, vIdx);
          if (cmpUt.Variants.Length == 2) {
            edgeNarrow[neTarget] = (uKey, 1 - vIdx);
          }
        }
      }

      targets.Clear();
      term.CollectTargets(targets);
      var seen = new HashSet<int>();
      foreach (IrBlockId tId in targets) {
        int t = tId.Index;
        if ((uint) t >= (uint) blockCount || !cfg.Reachable[t] || !seen.Add(t)) {
          continue;
        }

        var outState = new Dictionary<OperandKey, int>(state);
        if (edgeNarrow.TryGetValue(t, out var narrow)) {
          outState[narrow.Key] = narrow.VariantIndex;
        }

        if (entryKnown[t] is null) {
          entryKnown[t] = outState;
          if (!inQueue[t]) {
            inQueue[t] = true;
            worklist.Enqueue(t);
          }
        } else {
          // Intersect known tags across all incoming edges.
          Dictionary<OperandKey, int> existing = entryKnown[t]!;
          List<OperandKey>? toRemove = null;
          foreach ((OperandKey k, int existingVar) in existing) {
            if (!outState.TryGetValue(k, out int incomingVar) || incomingVar != existingVar) {
              toRemove ??= [];
              toRemove.Add(k);
            }
          }

          if (toRemove is not null) {
            foreach (OperandKey k in toRemove) {
              existing.Remove(k);
            }

            if (!inQueue[t]) {
              inQueue[t] = true;
              worklist.Enqueue(t);
            }
          }
        }
      }
    }

    var finalEntry = new Dictionary<OperandKey, int>[blockCount];
    for (int b = 0; b < blockCount; b++) {
      finalEntry[b] = entryKnown[b] ?? [];
    }

    return new FunctionTagInfo {
      EntryKnownVariants = finalEntry,
      TagTempToUnion = tagTempToUnion,
      ConstInts = constInts,
      TagComparisons = tagComparisons,
    };
  }

  /// <summary>
  /// Marks instruction indices of <see cref="RcDec"/> instructions that belong to atomic
  /// slot/pointer/cell overwrite or drop idioms (Verifier Idioms A–E) so passes do not split them.
  /// </summary>
  internal static HashSet<int> FindProtectedIdiomDecIndices(IrModule module, IrFunction fn, IrBasicBlock block) {
    IrTypeTable types = module.Types;
    bool isShutdownFn = module.ShutdownFuncId == fn.Id;
    var protectedDecs = new HashSet<int>();
    List<IrInstruction> instrs = block.Instructions;

    int i = 0;
    while (i < instrs.Count) {
      IrInstruction instr = instrs[i];

      // Idiom A: Slot overwrite `%old = load $s; store $s, %new; rc_dec %old`
      if (instr is LoadSlot owLoad
          && types.GetType(fn.Slots[owLoad.Slot.Index].Type).IsRcManaged
          && i + 2 < instrs.Count
          && instrs[i + 1] is StoreSlot owStore && owStore.Slot == owLoad.Slot
          && instrs[i + 2] is RcDec owDec && owDec.Value.IsTemp && owDec.Value.Index == owLoad.Dest.Index) {
        protectedDecs.Add(i + 2);
        i += 3;
        continue;
      }

      // Idiom B: Slot drop `%d = load $s; rc_dec %d`
      if (instr is LoadSlot dropLoad
          && types.GetType(fn.Slots[dropLoad.Slot.Index].Type).IsRcManaged
          && i + 1 < instrs.Count
          && instrs[i + 1] is RcDec slotDec && slotDec.Value.IsTemp && slotDec.Value.Index == dropLoad.Dest.Index) {
        protectedDecs.Add(i + 1);
        i += 2;
        continue;
      }

      // Idiom C: Pointer overwrite `%old = load_ptr %p; store_ptr %p, %new; rc_dec %old`
      if (instr is LoadPtr owPtrLoad
          && types.GetType(fn.Temps[owPtrLoad.Dest.Index].Type).IsRcManaged
          && i + 2 < instrs.Count
          && instrs[i + 1] is StorePtr owPtrStore && owPtrStore.Ptr == owPtrLoad.Ptr
          && instrs[i + 2] is RcDec owPtrDec && owPtrDec.Value.IsTemp && owPtrDec.Value.Index == owPtrLoad.Dest.Index) {
        protectedDecs.Add(i + 2);
        i += 3;
        continue;
      }

      // Idiom D: Cell overwrite `%old = cell.get %c; cell.set %c, %new; rc_dec %old`
      if (instr is CellGet owCellGet
          && types.GetType(fn.Temps[owCellGet.Dest.Index].Type).IsRcManaged
          && i + 2 < instrs.Count
          && instrs[i + 1] is CellSet owCellSet && owCellSet.Cell == owCellGet.Cell
          && instrs[i + 2] is RcDec owCellDec && owCellDec.Value.IsTemp && owCellDec.Value.Index == owCellGet.Dest.Index) {
        protectedDecs.Add(i + 2);
        i += 3;
        continue;
      }

      // Idiom E: Global shutdown drop `%v = load_ptr %addrGlobal; rc_dec %v`
      if (isShutdownFn
          && instr is LoadPtr gDropLoad
          && types.GetType(fn.Temps[gDropLoad.Dest.Index].Type).IsRcManaged
          && i + 1 < instrs.Count
          && instrs[i + 1] is RcDec gDropDec && gDropDec.Value.IsTemp && gDropDec.Value.Index == gDropLoad.Dest.Index) {
        protectedDecs.Add(i + 1);
        i += 2;
        continue;
      }

      i++;
    }

    return protectedDecs;
  }

  /// <summary>
  /// Returns <see langword="true"/> when <paramref name="op"/> has no uses after
  /// <c>(blockIdx, instrIdx)</c> along any reachable non-panic path within the current
  /// definition's lifetime (never crossing a re-definition of <paramref name="op"/>).
  /// </summary>
  internal static bool IsDeadAfter(IrFunction fn, IrCfg cfg, int blockIdx, int instrIdx, IrOperand op) {
    List<IrInstruction> startInstrs = fn.Blocks[blockIdx].Instructions;
    var readOps = new List<IrOperand>();

    // Check remaining instructions and terminator in blockIdx.
    for (int i = instrIdx + 1; i < startInstrs.Count; i++) {
      readOps.Clear();
      startInstrs[i].CollectReadOperands(readOps);
      if (readOps.Contains(op)) {
        return false;
      }
    }

    if (fn.Blocks[blockIdx].Terminator is { } startTerm) {
      readOps.Clear();
      startTerm.CollectReadOperands(readOps);
      if (readOps.Contains(op)) {
        return false;
      }
    }

    // Locate the defining block for temps (params are defined at entry before bb0).
    int defBlock = -1;
    if (op.IsTemp) {
      for (int b = 0; b < fn.Blocks.Count; b++) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
          if (instr.DefinedTemp is { } d && d.Index == op.Index) {
            defBlock = b;
            break;
          }
        }

        if (defBlock >= 0) {
          break;
        }
      }
    }

    // Forward BFS over successors; stop at defBlock because reaching defBlock starts a fresh value.
    var visited = new bool[cfg.BlockCount];
    var queue = new Queue<int>();
    foreach (int succ in cfg.Succs[blockIdx]) {
      if (cfg.Reachable[succ] && !cfg.PanicOnly[succ] && succ != defBlock && !visited[succ]) {
        visited[succ] = true;
        queue.Enqueue(succ);
      }
    }

    while (queue.Count > 0) {
      int cur = queue.Dequeue();
      IrBasicBlock blk = fn.Blocks[cur];
      foreach (IrInstruction instr in blk.Instructions) {
        readOps.Clear();
        instr.CollectReadOperands(readOps);
        if (readOps.Contains(op)) {
          return false;
        }
      }

      if (blk.Terminator is { } term) {
        readOps.Clear();
        term.CollectReadOperands(readOps);
        if (readOps.Contains(op)) {
          return false;
        }
      }

      foreach (int succ in cfg.Succs[cur]) {
        if (cfg.Reachable[succ] && !cfg.PanicOnly[succ] && succ != defBlock && !visited[succ]) {
          visited[succ] = true;
          queue.Enqueue(succ);
        }
      }
    }

    return true;
  }

  /// <summary>
  /// Hoists <see cref="RcDec"/> instructions for dead union values (recursive unions for Pass 2e,
  /// inline unions for Pass 2d) out of post-<c>match</c> merge blocks into their <c>match</c>/<c>is</c>
  /// arms and upward to immediately after the union's last use (and after any defining <c>rc_inc</c>
  /// on its projected fields), enabling in-place <c>reset</c>/<c>reuse</c> and drop specialization.
  /// </summary>
  internal static void HoistUnionDropsIntoMatchArms(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      FunctionTagInfo tagInfo,
      bool recursiveUnions) {
    IrTypeTable types = module.Types;
    var readOps = new List<IrOperand>();

    // Collect every temp defined by a ReadOrProjection, its source operand, and whether it has an
    // immediately following defining RcInc at (block, incIdx).
    var projSource = new Dictionary<int, IrOperand>();
    var projHasDefiningInc = new HashSet<int>();
    var definingIncLocations = new Dictionary<int, (int Block, int Instr)>();

    for (int b = 0; b < cfg.BlockCount; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction instr = instrs[i];
        if (instr.DefinedTemp is { } defId
            && types.GetType(fn.Temps[defId.Index].Type).IsRcManaged
            && RcInsertPass.IsReadOrProjection(instr)) {
          IrOperand? src = TryGetProjectionSource(instr);
          if (src is { } s) {
            projSource[defId.Index] = s;
          }

          if (i + 1 < instrs.Count
              && instrs[i + 1] is RcInc nextInc
              && nextInc.Value.IsTemp
              && nextInc.Value.Index == defId.Index) {
            projHasDefiningInc.Add(defId.Index);
            definingIncLocations[defId.Index] = (b, i + 1);
          }
        }
      }
    }

    // Iterate a few rounds so drops can step across nested merge blocks into match arms.
    for (int round = 0; round < 6; round++) {
      bool anyMoved = false;

      // Step 1: Intra-block upward hoist of qualifying union RcDecs to right after their last use.
      foreach (int b in cfg.Rpo) {
        if (cfg.PanicOnly[b]) {
          continue;
        }

        IrBasicBlock block = fn.Blocks[b];
        List<IrInstruction> instrs = block.Instructions;
        if (instrs.Count < 2) {
          continue;
        }

        HashSet<int> protectedDecs = FindProtectedIdiomDecIndices(module, fn, block);
        bool[] unsafeInsertBefore = ComputeUnsafeInsertBeforeMask(module, fn, block);

        for (int i = 1; i < instrs.Count; i++) {
          if (instrs[i] is not RcDec rcDec || protectedDecs.Contains(i)) {
            continue;
          }

          if (!IsTargetUnionOperand(fn, types, rcDec.Value, recursiveUnions)) {
            continue;
          }

          if (!IsDeadAfter(fn, cfg, b, i, rcDec.Value)) {
            continue;
          }

          (HashSet<int> borrowedDerived, HashSet<int> definingIncIndicesInBlock) =
              CollectBlockDerivedConstraints(b, rcDec.Value, projSource, projHasDefiningInc, definingIncLocations);

          int targetIdx = i;
          for (int j = i - 1; j >= 0; j--) {
            IrInstruction cur = instrs[j];
            if (BlocksHoistPast(cur, j, rcDec.Value, borrowedDerived, definingIncIndicesInBlock, readOps)) {
              break;
            }

            if (!unsafeInsertBefore[j]) {
              targetIdx = j;
            }
          }

          if (targetIdx < i) {
            instrs.RemoveAt(i);
            instrs.Insert(targetIdx, rcDec);
            // Recompute local masks for any remaining RcDecs in this block.
            protectedDecs = FindProtectedIdiomDecIndices(module, fn, block);
            unsafeInsertBefore = ComputeUnsafeInsertBeforeMask(module, fn, block);
            anyMoved = true;
          }
        }
      }

      // Step 2: Cross-block hoist of leading RcDec(u) from merge block M into all reachable Br(M) predecessors
      //         when at least one predecessor (or ancestor) knows u's variant tag while M does not.
      for (int m = 1; m < cfg.BlockCount; m++) {
        if (!cfg.Reachable[m] || cfg.PanicOnly[m]) {
          continue;
        }

        List<IrInstruction> mInstrs = fn.Blocks[m].Instructions;
        if (mInstrs.Count == 0 || mInstrs[0] is not RcDec leadingDec) {
          continue;
        }

        IrOperand val = leadingDec.Value;
        if (!IsTargetUnionOperand(fn, types, val, recursiveUnions)) {
          continue;
        }

        OperandKey uKey = KeyOf(val);
        if (tagInfo.EntryKnownVariants[m].ContainsKey(uKey)) {
          continue;
        }

        if (!IsDeadAfter(fn, cfg, m, 0, val)) {
          continue;
        }

        var reachablePreds = new List<int>();
        bool canHoistToPreds = true;
        foreach (int p in cfg.Preds[m]) {
          if (!cfg.Reachable[p]) {
            continue;
          }

          if (p == m || cfg.Dominates(m, p) || fn.Blocks[p].Terminator is not Br br || br.Target.Index != m) {
            canHoistToPreds = false;
            break;
          }

          reachablePreds.Add(p);
        }

        if (!canHoistToPreds || reachablePreds.Count == 0) {
          continue;
        }

        // Only duplicate across merge if some predecessor path has a narrowed tag for val.
        if (!AnyPredecessorHasKnownTag(cfg, tagInfo, reachablePreds, uKey)) {
          continue;
        }

        mInstrs.RemoveAt(0);
        foreach (int p in reachablePreds) {
          fn.Blocks[p].Instructions.Add(new RcDec(val, leadingDec.Span));
        }

        anyMoved = true;
      }

      if (!anyMoved) {
        break;
      }
    }
  }

  private static bool IsTargetUnionOperand(IrFunction fn, IrTypeTable types, IrOperand op, bool recursiveUnions) {
    if (op.IsParam && fn.Parameters[op.Index].Ownership != IrParamOwnership.Owned) {
      return false;
    }

    IrTypeId typeId = IrPassHelpers.GetOperandTypeId(fn, op);
    return types.TryGetType(typeId, out IrType? t)
        && t is IrUnionType ut
        && ut.IsRcManaged
        && ut.IsRecursiveUnion == recursiveUnions;
  }

  private static bool AnyPredecessorHasKnownTag(
      IrCfg cfg,
      FunctionTagInfo tagInfo,
      List<int> startPreds,
      OperandKey uKey) {
    var visited = new bool[cfg.BlockCount];
    var queue = new Queue<(int Block, int Depth)>();
    foreach (int p in startPreds) {
      if (tagInfo.EntryKnownVariants[p].ContainsKey(uKey)) {
        return true;
      }

      if (!visited[p]) {
        visited[p] = true;
        queue.Enqueue((p, 0));
      }
    }

    while (queue.Count > 0) {
      (int cur, int depth) = queue.Dequeue();
      if (depth >= 4) {
        continue;
      }

      foreach (int pp in cfg.Preds[cur]) {
        if (!cfg.Reachable[pp] || visited[pp]) {
          continue;
        }

        if (tagInfo.EntryKnownVariants[pp].ContainsKey(uKey)) {
          return true;
        }

        if (fn_HasUnconditionalBr(cfg, pp, cur)) {
          visited[pp] = true;
          queue.Enqueue((pp, depth + 1));
        }
      }
    }

    return false;
  }

  private static bool fn_HasUnconditionalBr(IrCfg cfg, int from, int to) =>
      cfg.Succs[from].Count == 1 && cfg.Succs[from][0] == to && !cfg.Dominates(to, from);

  private static IrOperand? TryGetProjectionSource(IrInstruction instr) => instr switch {
    FieldGet f => f.Target,
    UnionField u => u.Union,
    TupleField t => t.Tuple,
    CellGet c => c.Cell,
    EnvFieldGet e => e.Env,
    IfaceFieldGet g => g.Iface,
    VecGet v => v.Vec,
    MapGet m => m.Map,
    PoolGetOrPanic p => p.Pool,
    PoolSlotValue p => p.Pool,
    MapSlotKey m => m.Map,
    MapSlotValue m => m.Map,
    SetSlotElem s => s.Set,
    Copy c => c.Source,
    _ => null,
  };

  private static (HashSet<int> BorrowedDerived, HashSet<int> DefiningIncIndicesInBlock) CollectBlockDerivedConstraints(
      int blockIdx,
      IrOperand root,
      Dictionary<int, IrOperand> projSource,
      HashSet<int> projHasDefiningInc,
      Dictionary<int, (int Block, int Instr)> definingIncLocations) {
    var borrowedDerived = new HashSet<int>();
    var definingIncIndicesInBlock = new HashSet<int>();

    bool changed = true;
    while (changed) {
      changed = false;
      foreach ((int tIdx, IrOperand src) in projSource) {
        bool dependsOnRoot = src == root || (src.IsTemp && borrowedDerived.Contains(src.Index));
        if (!dependsOnRoot) {
          continue;
        }

        if (projHasDefiningInc.Contains(tIdx)) {
          if (definingIncLocations.TryGetValue(tIdx, out (int Block, int Instr) loc) && loc.Block == blockIdx) {
            definingIncIndicesInBlock.Add(loc.Instr);
          }
        } else if (borrowedDerived.Add(tIdx)) {
          changed = true;
        }
      }
    }

    return (borrowedDerived, definingIncIndicesInBlock);
  }

  private static bool BlocksHoistPast(
      IrInstruction cur,
      int curIdx,
      IrOperand u,
      HashSet<int> borrowedDerived,
      HashSet<int> definingIncIndicesInBlock,
      List<IrOperand> readOps) {
    if (definingIncIndicesInBlock.Contains(curIdx)) {
      return true;
    }

    if (u.IsTemp && cur.DefinedTemp is { } defId && defId.Index == u.Index) {
      return true;
    }

    readOps.Clear();
    cur.CollectReadOperands(readOps);
    foreach (IrOperand op in readOps) {
      if (op == u || (op.IsTemp && borrowedDerived.Contains(op.Index))) {
        return true;
      }
    }

    return false;
  }

  /// <summary>
  /// Marks instruction indices where inserting a hoisted instruction immediately BEFORE that index
  /// would split an atomic multi-instruction idiom (Idioms A–F or ReadOrProjection + defining RcInc).
  /// </summary>
  private static bool[] ComputeUnsafeInsertBeforeMask(IrModule module, IrFunction fn, IrBasicBlock block) {
    IrTypeTable types = module.Types;
    List<IrInstruction> instrs = block.Instructions;
    var mask = new bool[instrs.Count];

    for (int i = 0; i < instrs.Count; i++) {
      IrInstruction instr = instrs[i];

      // Never split ReadOrProjection + defining RcInc.
      if (instr.DefinedTemp is { } defId
          && RcInsertPass.IsReadOrProjection(instr)
          && i + 1 < instrs.Count
          && instrs[i + 1] is RcInc ri && ri.Value.IsTemp && ri.Value.Index == defId.Index) {
        mask[i + 1] = true;
      }

      // Never split Idiom A (load; store; rc_dec), Idiom B (load; rc_dec), Idiom F (load; move).
      if (instr is LoadSlot ls && types.GetType(fn.Slots[ls.Slot.Index].Type).IsRcManaged) {
        if (i + 2 < instrs.Count
            && instrs[i + 1] is StoreSlot ss && ss.Slot == ls.Slot
            && instrs[i + 2] is RcDec rdA && rdA.Value.IsTemp && rdA.Value.Index == ls.Dest.Index) {
          mask[i + 1] = true;
          mask[i + 2] = true;
        } else if (i + 1 < instrs.Count
            && ((instrs[i + 1] is RcDec rdB && rdB.Value.IsTemp && rdB.Value.Index == ls.Dest.Index)
                || (instrs[i + 1] is Move mvF && mvF.Source.IsTemp && mvF.Source.Index == ls.Dest.Index))) {
          mask[i + 1] = true;
        }
      }

      // Never split Idiom C (load_ptr; store_ptr; rc_dec).
      if (instr is LoadPtr lp && types.GetType(fn.Temps[lp.Dest.Index].Type).IsRcManaged
          && i + 2 < instrs.Count
          && instrs[i + 1] is StorePtr sp && sp.Ptr == lp.Ptr
          && instrs[i + 2] is RcDec rdC && rdC.Value.IsTemp && rdC.Value.Index == lp.Dest.Index) {
        mask[i + 1] = true;
        mask[i + 2] = true;
      }

      // Never split Idiom D (cell.get; cell.set; rc_dec).
      if (instr is CellGet cg && types.GetType(fn.Temps[cg.Dest.Index].Type).IsRcManaged
          && i + 2 < instrs.Count
          && instrs[i + 1] is CellSet cs && cs.Cell == cg.Cell
          && instrs[i + 2] is RcDec rdD && rdD.Value.IsTemp && rdD.Value.Index == cg.Dest.Index) {
        mask[i + 1] = true;
        mask[i + 2] = true;
      }
    }

    return mask;
  }
}

/// <summary>
/// Pass 2d — Perceus drop specialization (<c>056-re-ir-design</c> §4.4).
/// When an owned inline union value is <see cref="RcDec"/>'d inside a <c>match</c>/<c>is</c> arm
/// where its active variant tag is statically known, specializes the drop directly:
/// <list type="bullet">
///   <item>0 RC-managed fields (e.g., <c>Option::None</c>, <c>Atom::EOF</c>): elides <c>rc_dec</c> when the value is dead.</item>
///   <item>1 RC-managed field with immediately preceding <c>union.field; rc_inc</c>: fuses into a zero-RC <c>union.field; move</c>.</item>
///   <item>1+ RC-managed fields (general): replaces <c>rc_dec %u</c> with direct <c>union.field</c> + <c>rc_dec</c> for each RC-managed field, avoiding the generic <c>switch</c> in <c>pino_drop_U</c>.</item>
/// </list>
/// </summary>
public static class DropSpecPass {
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
    UnionTagAnalysis.HoistUnionDropsIntoMatchArms(module, fn, cfg, tagInfo, recursiveUnions: false);

    var rcFieldIndices = new List<int>();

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
      var rebuilt = new List<IrInstruction>(instrs.Count);
      bool blockChanged = false;

      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction instr = instrs[i];
        if (instr is RcDec rcDec && !protectedDecs.Contains(i)) {
          IrTypeId opTypeId = IrPassHelpers.GetOperandTypeId(fn, rcDec.Value);
          if (types.TryGetType(opTypeId, out IrType? opType)
              && opType is IrUnionType { IsRecursiveUnion: false, IsRcManaged: true } ut
              && known.TryGetValue(UnionTagAnalysis.KeyOf(rcDec.Value), out int vIdx)) {
            IrUnionVariant variant = ut.Variants[vIdx];
            rcFieldIndices.Clear();
            for (int f = 0; f < variant.Fields.Length; f++) {
              if (types.TryGetType(variant.Fields[f].Type, out IrType? ft) && ft.IsRcManaged) {
                rcFieldIndices.Add(f);
              }
            }

            if (rcFieldIndices.Count == 0) {
              // Variant carries no RC-managed fields: drop is a no-op if %u is dead afterward.
              if (UnionTagAnalysis.IsDeadAfter(fn, cfg, b, i, rcDec.Value)) {
                blockChanged = true;
                continue;
              }
            } else if (rcFieldIndices.Count == 1
                && rebuilt.Count >= 2
                && rebuilt[^2] is UnionField prevUf
                && prevUf.Union == rcDec.Value
                && prevUf.VariantIndex == vIdx
                && prevUf.FieldIndex == rcFieldIndices[0]
                && rebuilt[^1] is RcInc prevInc
                && prevInc.Value.IsTemp
                && prevInc.Value.Index == prevUf.Dest.Index) {
              // Adjacent 1-RC-field extraction + inc + union drop: fuse into move-out (Idiom H).
              IrTypeId fieldType = variant.Fields[rcFieldIndices[0]].Type;
              IrTempId rawTemp = fn.AddTemp(fieldType, "drop_move_raw");
              rebuilt[^2] = new UnionField(rawTemp, rcDec.Value, vIdx, rcFieldIndices[0], prevUf.Span);
              rebuilt[^1] = new Move(prevUf.Dest, IrOperand.FromTemp(rawTemp), rcDec.Span);
              blockChanged = true;
              continue;
            } else {
              // General specialized drop: inline direct UnionField + RcDec for each RC-managed field (Idiom G).
              foreach (int fi in rcFieldIndices) {
                IrTypeId fieldType = variant.Fields[fi].Type;
                IrTempId dropTemp = fn.AddTemp(fieldType, "drop_fld");
                rebuilt.Add(new UnionField(dropTemp, rcDec.Value, vIdx, fi, rcDec.Span));
                rebuilt.Add(new RcDec(IrOperand.FromTemp(dropTemp), rcDec.Span));
              }

              blockChanged = true;
              continue;
            }
          }
        }

        UnionTagAnalysis.UpdateKnownTagsForInstruction(fn, types, instr, known);
        rebuilt.Add(instr);
      }

      if (blockChanged) {
        instrs.Clear();
        instrs.AddRange(rebuilt);
      }
    }
  }
}
