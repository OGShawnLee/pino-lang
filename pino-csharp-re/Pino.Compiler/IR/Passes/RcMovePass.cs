namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pass 2a — Perceus last-use move conversion (<c>056-re-ir-design</c> §4.4).
/// </summary>
/// <remarks>
/// Uses backward CFG value liveness to replace <c>rc_inc %x</c> + consuming use + dead-use
/// <c>rc_dec %x</c> with a zero-RC <see cref="Move"/> for:
/// <list type="bullet">
///   <item><c>@owned</c> RC-managed parameters (e.g., <c>Log::record</c> moves <c>%msg</c> directly into <c>vec.push</c> with 0 RC ops),</item>
///   <item>unaliased local RC slots on their last read before drop or overwrite (<c>%raw = load $s; %t = move %raw</c>),</item>
///   <item>owned temporaries whose last use is a consuming operation.</item>
/// </list>
/// Preserves <see cref="StrAppendSlot"/> and <see cref="StrAppendPtr"/> ownership/aliasing semantics.
/// </remarks>
public static class RcMovePass {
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
    IrCfg cfg = IrCfg.Build(fn);
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);
    FunctionLiveness liveness = FunctionLiveness.Compute(fn, cfg, aliases, ignoreRcDec: true);

    bool changed = false;
    changed |= ConvertOwnedParamMoves(module, fn, cfg, liveness);
    if (changed) {
      liveness = FunctionLiveness.Compute(fn, cfg, aliases, ignoreRcDec: true);
    }

    changed |= ConvertLocalSlotMoves(module, fn, cfg, aliases, liveness);
    if (changed) {
      liveness = FunctionLiveness.Compute(fn, cfg, aliases, ignoreRcDec: true);
    }

    ConvertTempMoves(module, fn, cfg, liveness);
  }

  // ---------------------------------------------------------------------------
  // 1. Owned parameter last-use moves (e.g., Log::record)
  // ---------------------------------------------------------------------------

  private static bool ConvertOwnedParamMoves(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      FunctionLiveness liveness) {
    IrTypeTable types = module.Types;
    bool anyChanged = false;

    for (int pIdx = 0; pIdx < fn.Parameters.Length; pIdx++) {
      IrParam param = fn.Parameters[pIdx];
      if (param.Ownership != IrParamOwnership.Owned || !types.GetType(param.Type).IsRcManaged) {
        continue;
      }

      IrOperand paramOp = IrOperand.FromParam(pIdx);
      if (TryMoveParam(module, fn, cfg, liveness, pIdx, paramOp, param.Type)) {
        anyChanged = true;
      }
    }

    return anyChanged;
  }

  private static bool TryMoveParam(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      FunctionLiveness liveness,
      int pIdx,
      IrOperand paramOp,
      IrTypeId paramType) {
    // Only move a parameter at a site that is NOT already preceded by another move/drop of the param
    // along any path. To keep this simple and 100% sound, find blocks where paramOp has a consuming
    // use with a matching RcInc(paramOp) before it, no real uses after it, and either an intra-block
    // RcDec(paramOp) or dominated cross-block RcDec(paramOp)s.
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();
    var readOps = new List<IrOperand>();
    var movedInAnyBlock = false;

    for (int r = 0; r < cfg.Rpo.Length; r++) {
      int b = cfg.Rpo[r];
      if (cfg.PanicOnly[b]) {
        continue;
      }

      // If any predecessor already moved or dropped paramOp, skip this block.
      if (HasParamMoveOrDropBefore(fn, cfg, b, pIdx)) {
        continue;
      }

      IrBasicBlock block = fn.Blocks[b];
      List<IrInstruction> instrs = block.Instructions;

      // Scan backward for the last consuming use of paramOp in this block.
      for (int useIdx = instrs.Count - 1; useIdx >= 0; useIdx--) {
        IrInstruction instr = instrs[useIdx];
        if (instr is Move or RcInc or RcDec) {
          continue;
        }

        consuming.Clear();
        borrowing.Clear();
        RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
        if (!consuming.Contains(paramOp) || borrowing.Contains(paramOp)) {
          continue;
        }

        // Verify paramOp has NO real (non-RcDec) uses after useIdx in this block or terminator.
        if (HasRealOperandUseAfterInBlock(block, useIdx, paramOp, readOps)) {
          break;
        }

        // Find matching RcInc(paramOp) in this block before useIdx with no intervening RcDec(paramOp)
        // or consuming use of paramOp.
        int incIdx = FindMatchingRcIncBefore(module, fn, instrs, useIdx, paramOp, consuming, borrowing);
        if (incIdx < 0) {
          continue;
        }

        // Case A: Intra-block RcDec(paramOp) after useIdx.
        int decIdx = FindMatchingRcDecAfter(instrs, useIdx, paramOp);
        if (decIdx >= 0) {
          IrInstruction? rewritten = IrPassHelpers.ReplaceLastConsumingOperand(
              module,
              fn,
              instr,
              paramOp,
              IrOperand.FromTemp(new IrTempId(fn.Temps.Count)));
          if (rewritten is null) {
            continue;
          }

          IrTempId moveDest = fn.AddTemp(paramType);
          int moveInsertIdx = GetSafeMoveInsertIndex(instrs, useIdx);
          instrs[useIdx] = rewritten;
          instrs.RemoveAt(decIdx);
          instrs.Insert(moveInsertIdx, new Move(moveDest, paramOp, instr.Span));
          instrs.RemoveAt(incIdx);
          movedInAnyBlock = true;
          break;
        }

        // Case B: Cross-block dominated RcDec(paramOp)s.
        if (liveness.ParamLiveOut[b].Contains(pIdx)) {
          break;
        }

        if (TryCollectDominatedParamDrops(fn, cfg, b, paramOp, out List<(int BlockIdx, int InstrIdx)> drops)) {
          IrTempId moveDest = fn.AddTemp(paramType);
          IrInstruction? rewritten = IrPassHelpers.ReplaceLastConsumingOperand(
              module,
              fn,
              instr,
              paramOp,
              moveDest);
          if (rewritten is null) {
            continue;
          }

          int moveInsertIdx = GetSafeMoveInsertIndex(instrs, useIdx);
          instrs[useIdx] = rewritten;
          instrs.Insert(moveInsertIdx, new Move(moveDest, paramOp, instr.Span));
          instrs.RemoveAt(incIdx);

          // Delete dominated drops in descending instruction order per block.
          foreach ((int dropBlock, int dropInstr) in drops.OrderByDescending(static d => d.InstrIdx)) {
            fn.Blocks[dropBlock].Instructions.RemoveAt(dropInstr);
          }

          movedInAnyBlock = true;
          break;
        }

        break;
      }
    }

    return movedInAnyBlock;
  }

  /// <summary>
  /// Returns the index at which to insert <see cref="Move"/> before <paramref name="useIdx"/>
  /// without splitting atomic 3-instruction overwrite idioms (Idiom A <c>LoadSlot+StoreSlot+RcDec</c>,
  /// Idiom C <c>LoadPtr+StorePtr+RcDec</c>, or Idiom D <c>CellGet+CellSet+RcDec</c>).
  /// </summary>
  private static int GetSafeMoveInsertIndex(List<IrInstruction> instrs, int useIdx) {
    if (useIdx >= 1 && useIdx + 1 < instrs.Count && instrs[useIdx + 1] is RcDec nextDec && nextDec.Value.IsTemp) {
      if (instrs[useIdx] is StoreSlot ss
          && instrs[useIdx - 1] is LoadSlot ls
          && ls.Slot == ss.Slot
          && nextDec.Value.Index == ls.Dest.Index) {
        return useIdx - 1;
      }

      if (instrs[useIdx] is StorePtr sp
          && instrs[useIdx - 1] is LoadPtr lp
          && lp.Ptr == sp.Ptr
          && nextDec.Value.Index == lp.Dest.Index) {
        return useIdx - 1;
      }

      if (instrs[useIdx] is CellSet cs
          && instrs[useIdx - 1] is CellGet cg
          && cg.Cell == cs.Cell
          && nextDec.Value.Index == cg.Dest.Index) {
        return useIdx - 1;
      }
    }

    return useIdx;
  }

  private static bool HasParamMoveOrDropBefore(IrFunction fn, IrCfg cfg, int targetBlock, int pIdx) {
    // Walk backwards from targetBlock predecessors to entry; if any predecessor block on a path
    // already moved or dropped paramOp, return true.
    IrOperand paramOp = IrOperand.FromParam(pIdx);
    var visited = new HashSet<int>();
    var work = new Stack<int>();
    foreach (int p in cfg.Preds[targetBlock]) {
      if (cfg.Reachable[p] && visited.Add(p)) {
        work.Push(p);
      }
    }

    while (work.Count > 0) {
      int cur = work.Pop();
      foreach (IrInstruction instr in fn.Blocks[cur].Instructions) {
        if ((instr is RcDec rd && rd.Value == paramOp)
            || (instr is Move mv && mv.Source == paramOp)) {
          return true;
        }
      }

      foreach (int p in cfg.Preds[cur]) {
        if (cfg.Reachable[p] && visited.Add(p)) {
          work.Push(p);
        }
      }
    }

    return false;
  }

  private static bool TryCollectDominatedParamDrops(
      IrFunction fn,
      IrCfg cfg,
      int defBlock,
      IrOperand paramOp,
      out List<(int BlockIdx, int InstrIdx)> drops) {
    drops = [];

    // BFS all blocks reachable from defBlock's successors.
    var reachableFromDef = new HashSet<int>();
    var queue = new Queue<int>();
    foreach (int s in cfg.Succs[defBlock]) {
      if (cfg.Reachable[s] && reachableFromDef.Add(s)) {
        queue.Enqueue(s);
      }
    }

    while (queue.Count > 0) {
      int cur = queue.Dequeue();
      if (cur == defBlock) {
        // Loop back-edge to defBlock: cannot move entry param inside a loop!
        return false;
      }

      foreach (int s in cfg.Succs[cur]) {
        if (cfg.Reachable[s] && reachableFromDef.Add(s)) {
          queue.Enqueue(s);
        }
      }
    }

    var readOps = new List<IrOperand>();
    bool hasAnyNonPanicReturn = false;

    foreach (int rb in reachableFromDef) {
      IrBasicBlock block = fn.Blocks[rb];
      List<IrInstruction> instrs = block.Instructions;

      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction instr = instrs[i];
        if (instr is RcDec rd && rd.Value == paramOp) {
          if (!cfg.Dominates(defBlock, rb)) {
            return false;
          }

          drops.Add((rb, i));
          continue;
        }

        // Any other mention of paramOp (including RcInc or Move) in reachable blocks aborts.
        readOps.Clear();
        instr.CollectReadOperands(readOps);
        if (readOps.Contains(paramOp)) {
          return false;
        }
      }

      if (block.Terminator is { } term) {
        readOps.Clear();
        term.CollectReadOperands(readOps);
        if (readOps.Contains(paramOp)) {
          return false;
        }

        if (term is Ret or RetVoid) {
          hasAnyNonPanicReturn = true;
        }
      }
    }

    // Also ensure every non-panic block reachable from defBlock that reaches a drop is dominated
    // by defBlock (already checked for each drop block) and that we actually found drops if any
    // non-panic return is reachable.
    return drops.Count > 0 || !hasAnyNonPanicReturn;
  }

  // ---------------------------------------------------------------------------
  // 2. Local slot last-use moves (%raw = load $s; %t = move %raw)
  // ---------------------------------------------------------------------------

  private static bool ConvertLocalSlotMoves(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases,
      FunctionLiveness liveness) {
    IrTypeTable types = module.Types;
    bool anyChanged = false;

    for (int sIdx = 0; sIdx < fn.Slots.Count; sIdx++) {
      IrLocalSlot slot = fn.Slots[sIdx];
      if (!types.GetType(slot.Type).IsRcManaged
          || slot.InitFlagSlot is not null
          || aliases.AddressTakenSlots.Contains(sIdx)) {
        continue;
      }

      int[] tempUseCounts = FunctionLiveness.CountTempUses(fn);

      for (int r = 0; r < cfg.Rpo.Length; r++) {
        int b = cfg.Rpo[r];
        if (cfg.PanicOnly[b]) {
          continue;
        }

        IrBasicBlock block = fn.Blocks[b];
        List<IrInstruction> instrs = block.Instructions;

        // Scan for `%t = load $s; rc_inc %t` followed (in-block or cross-block) by a drop or overwrite of $s.
        for (int loadIdx = 0; loadIdx + 1 < instrs.Count; loadIdx++) {
          if (instrs[loadIdx] is not LoadSlot load
              || load.Slot.Index != sIdx
              || instrs[loadIdx + 1] is not RcInc inc
              || !inc.Value.IsTemp
              || inc.Value.Index != load.Dest.Index) {
            continue;
          }

          // Find next reference to $s in this block.
          int nextSlotRefIdx = FindNextSlotReference(instrs, loadIdx + 2, sIdx);
          if (nextSlotRefIdx >= 0) {
            // Case 2A: Intra-block slot drop `%d = load $s; rc_dec %d`
            if (IsPureSlotDropAt(instrs, nextSlotRefIdx, sIdx, tempUseCounts)) {
              IrTempId rawTmp = fn.AddTemp(slot.Type);
              instrs[loadIdx] = new LoadSlot(rawTmp, load.Slot, load.Span);
              instrs[loadIdx + 1] = new Move(load.Dest, rawTmp, load.Span);
              instrs.RemoveRange(nextSlotRefIdx, 2);
              anyChanged = true;
              tempUseCounts = FunctionLiveness.CountTempUses(fn);
              continue;
            }

            // Case 2B: Intra-block slot overwrite `%old = load $s; store $s, %new; rc_dec %old`
            if (IsPureSlotOverwriteAt(instrs, nextSlotRefIdx, sIdx, tempUseCounts)) {
              var owStore = (StoreSlot) instrs[nextSlotRefIdx + 1];
              IrTempId rawTmp = fn.AddTemp(slot.Type);
              instrs[loadIdx] = new LoadSlot(rawTmp, load.Slot, load.Span);
              instrs[loadIdx + 1] = new Move(load.Dest, rawTmp, load.Span);
              // Replace 3-instr overwrite idiom with plain StoreSlot (slot is now Uninit!).
              instrs[nextSlotRefIdx] = owStore;
              instrs.RemoveRange(nextSlotRefIdx + 1, 2);
              anyChanged = true;
              tempUseCounts = FunctionLiveness.CountTempUses(fn);
              continue;
            }

            // Otherwise $s is read again (or appended with StrAppendSlot) in this block -> cannot move.
            continue;
          }

          // Case 2C: Cross-block dominated slot drops (no more refs to $s in block `b`, and $s is dead out of `b`).
          if (liveness.SlotLiveOut[b].Contains(sIdx)) {
            continue;
          }

          if (TryCollectDominatedSlotDrops(fn, cfg, b, sIdx, tempUseCounts, out List<(int BlockIdx, int InstrIdx)> slotDrops)) {
            IrTempId rawTmp = fn.AddTemp(slot.Type);
            instrs[loadIdx] = new LoadSlot(rawTmp, load.Slot, load.Span);
            instrs[loadIdx + 1] = new Move(load.Dest, rawTmp, load.Span);

            foreach ((int dropBlock, int dropInstr) in slotDrops.OrderByDescending(static d => d.InstrIdx)) {
              fn.Blocks[dropBlock].Instructions.RemoveRange(dropInstr, 2);
            }

            anyChanged = true;
            tempUseCounts = FunctionLiveness.CountTempUses(fn);
          }
        }
      }
    }

    return anyChanged;
  }

  private static int FindNextSlotReference(List<IrInstruction> instrs, int startIdx, int sIdx) {
    for (int i = startIdx; i < instrs.Count; i++) {
      switch (instrs[i]) {
        case LoadSlot ls when ls.Slot.Index == sIdx:
        case StoreSlot ss when ss.Slot.Index == sIdx:
        case AddrLocal al when al.Slot.Index == sIdx:
        case StrAppendSlot sas when sas.Slot.Index == sIdx:
          return i;
      }
    }

    return -1;
  }

  private static bool IsPureSlotDropAt(List<IrInstruction> instrs, int idx, int sIdx, int[] tempUseCounts) =>
      idx + 1 < instrs.Count
      && instrs[idx] is LoadSlot dropLoad && dropLoad.Slot.Index == sIdx
      && instrs[idx + 1] is RcDec slotDec
      && slotDec.Value.IsTemp && slotDec.Value.Index == dropLoad.Dest.Index
      && (uint) dropLoad.Dest.Index < (uint) tempUseCounts.Length
      && tempUseCounts[dropLoad.Dest.Index] == 1;

  private static bool IsPureSlotOverwriteAt(List<IrInstruction> instrs, int idx, int sIdx, int[] tempUseCounts) =>
      idx + 2 < instrs.Count
      && instrs[idx] is LoadSlot owLoad && owLoad.Slot.Index == sIdx
      && instrs[idx + 1] is StoreSlot owStore && owStore.Slot.Index == sIdx
      && instrs[idx + 2] is RcDec owDec
      && owDec.Value.IsTemp && owDec.Value.Index == owLoad.Dest.Index
      && (uint) owLoad.Dest.Index < (uint) tempUseCounts.Length
      && tempUseCounts[owLoad.Dest.Index] == 1;

  private static bool TryCollectDominatedSlotDrops(
      IrFunction fn,
      IrCfg cfg,
      int defBlock,
      int sIdx,
      int[] tempUseCounts,
      out List<(int BlockIdx, int InstrIdx)> drops) {
    drops = [];

    var reachableFromDef = new HashSet<int>();
    var queue = new Queue<int>();
    foreach (int s in cfg.Succs[defBlock]) {
      if (cfg.Reachable[s] && reachableFromDef.Add(s)) {
        queue.Enqueue(s);
      }
    }

    while (queue.Count > 0) {
      int cur = queue.Dequeue();
      if (cur == defBlock) {
        return false;
      }

      foreach (int s in cfg.Succs[cur]) {
        if (cfg.Reachable[s] && reachableFromDef.Add(s)) {
          queue.Enqueue(s);
        }
      }
    }

    foreach (int rb in reachableFromDef) {
      List<IrInstruction> instrs = fn.Blocks[rb].Instructions;
      int i = 0;
      while (i < instrs.Count) {
        if (IsPureSlotDropAt(instrs, i, sIdx, tempUseCounts)) {
          if (!cfg.Dominates(defBlock, rb)) {
            return false;
          }

          drops.Add((rb, i));
          i += 2;
          continue;
        }

        // Any other reference to $s (read, store, overwrite, StrAppendSlot, AddrLocal) aborts cross-block move.
        if (instrs[i] is LoadSlot ls && ls.Slot.Index == sIdx
            || instrs[i] is StoreSlot ss && ss.Slot.Index == sIdx
            || instrs[i] is AddrLocal al && al.Slot.Index == sIdx
            || instrs[i] is StrAppendSlot sas && sas.Slot.Index == sIdx) {
          return false;
        }

        i++;
      }
    }

    return drops.Count > 0;
  }

  // ---------------------------------------------------------------------------
  // 3. Owned temporary last-use moves (rc_inc %t; <consume %t>; rc_dec %t)
  // ---------------------------------------------------------------------------

  private static void ConvertTempMoves(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      FunctionLiveness liveness) {
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();
    var tmpConsuming = new List<IrOperand>();
    var tmpBorrowing = new List<IrOperand>();
    var readOps = new List<IrOperand>();

    for (int r = 0; r < cfg.Rpo.Length; r++) {
      int b = cfg.Rpo[r];
      if (cfg.PanicOnly[b]) {
        continue;
      }

      IrBasicBlock block = fn.Blocks[b];
      List<IrInstruction> instrs = block.Instructions;

      for (int useIdx = instrs.Count - 1; useIdx >= 0; useIdx--) {
        IrInstruction instr = instrs[useIdx];
        if (instr is RcInc or RcDec || instr is CallRuntime rt && rt.Op.IsPureMath()) {
          continue;
        }

        consuming.Clear();
        borrowing.Clear();
        RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
        if (consuming.Count == 0) {
          continue;
        }

        IrOperand[] distinctConsuming = [.. consuming.Distinct()];
        foreach (IrOperand op in distinctConsuming) {
          if (!op.IsTemp || borrowing.Contains(op)) {
            continue;
          }

          if (liveness.TempLiveOut[b].Contains(op.Index)
              || HasRealOperandUseAfterInBlock(block, useIdx, op, readOps)) {
            continue;
          }

          int incIdx = FindMatchingRcIncBefore(module, fn, instrs, useIdx, op, tmpConsuming, tmpBorrowing);
          if (incIdx < 0) {
            continue;
          }

          // Do NOT delete the defining RcInc immediately following a ReadOrProjection instruction!
          if (incIdx > 0
              && instrs[incIdx - 1].DefinedTemp is { } prevDef
              && prevDef.Index == op.Index
              && RcInsertPass.IsReadOrProjection(instrs[incIdx - 1])) {
            continue;
          }

          int decIdx = FindMatchingRcDecAfter(instrs, useIdx, op);
          if (decIdx < 0) {
            continue;
          }

          // Cancel the redundant RcInc + RcDec around this last-use consuming operation.
          instrs.RemoveAt(decIdx);
          instrs.RemoveAt(incIdx);
          useIdx--; // incIdx < useIdx shifted useIdx down by 1.
        }
      }
    }
  }

  private static bool HasRealOperandUseAfterInBlock(
      IrBasicBlock block,
      int afterIdx,
      IrOperand op,
      List<IrOperand> readOps) {
    List<IrInstruction> instrs = block.Instructions;
    for (int i = afterIdx + 1; i < instrs.Count; i++) {
      if (instrs[i] is RcDec) {
        continue;
      }

      readOps.Clear();
      instrs[i].CollectReadOperands(readOps);
      if (readOps.Contains(op)) {
        return true;
      }
    }

    if (block.Terminator is { } term) {
      readOps.Clear();
      term.CollectReadOperands(readOps);
      if (readOps.Contains(op)) {
        return true;
      }
    }

    return false;
  }

  private static int FindMatchingRcIncBefore(
      IrModule module,
      IrFunction fn,
      List<IrInstruction> instrs,
      int useIdx,
      IrOperand op,
      List<IrOperand> tmpConsuming,
      List<IrOperand> tmpBorrowing) {
    for (int i = useIdx - 1; i >= 0; i--) {
      IrInstruction cur = instrs[i];
      if (cur is RcInc ri && ri.Value == op) {
        return i;
      }

      if (cur is RcDec rd && rd.Value == op) {
        return -1;
      }

      if (cur is Move mv && mv.Source == op) {
        return -1;
      }

      tmpConsuming.Clear();
      tmpBorrowing.Clear();
      RcInsertPass.ClassifyInstructionRcOperands(module, fn, cur, tmpConsuming, tmpBorrowing);
      if (tmpConsuming.Contains(op)) {
        return -1;
      }
    }

    return -1;
  }

  private static int FindMatchingRcDecAfter(List<IrInstruction> instrs, int useIdx, IrOperand op) {
    for (int i = useIdx + 1; i < instrs.Count; i++) {
      if (instrs[i] is RcDec rd && rd.Value == op) {
        return i;
      }

      if (instrs[i] is RcInc ri && ri.Value == op) {
        return -1;
      }
    }

    return -1;
  }
}
