namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pass 2c — Dup/drop fusion, branch <c>rc_dec</c> sinking, borrowed read/projection elision,
/// and loop-invariant RC elimination (<c>056-re-ir-design</c> §4.4).
/// </summary>
/// <remarks>
/// <list type="bullet">
///   <item>Collapses single-store read-only local slots (e.g., <c>for x in xs</c> <c>$snap</c> slots) initialized from a <c>@borrowed</c> parameter.</item>
///   <item>Eliminates <c>rc_inc</c>/<c>rc_dec</c> pairs on read/projection temporaries (both intra-block and cross-block/loop-body) whenever every use is a borrow and the backing owner (slot, pointer, or live operand) is never mutated or dropped across the temp's live range.</item>
///   <item>Cancels adjacent/local <c>rc_inc %x</c> + <c>rc_dec %x</c> pairs with no intervening aliasing mutation or CoW observation.</item>
///   <item>Sinks <c>rc_dec</c> from merge blocks into predecessors when doing so enables cancellation, and past branches into single-predecessor non-panic targets.</item>
/// </list>
/// </remarks>
public static class RcFusionPass {
  public static IrModule Run(IrModule module) {
    ArgumentNullException.ThrowIfNull(module);
    if (module.Stage < IrPassStage.PostRcStep1) {
      return module;
    }

    bool[] strictlyReadOnly = IrPassHelpers.ComputeStrictlyReadOnlyFunctions(module);

    foreach (IrFunction fn in module.Functions) {
      if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
        continue;
      }

      OptimizeFunction(module, fn, strictlyReadOnly);
    }

    return module;
  }

  private static void OptimizeFunction(IrModule module, IrFunction fn, bool[] strictlyReadOnly) {
    for (int iter = 0; iter < 5; iter++) {
      IrCfg cfg = IrCfg.Build(fn);
      PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);

      bool changed = false;
      changed |= CollapseReadOnlyBorrowedParamSlots(module, fn, cfg, aliases, strictlyReadOnly);
      changed |= CollapseReadOnlyLoopElementSlots(module, fn, cfg, aliases);
      changed |= EliminateBorrowedReadProjectionRc(module, fn, cfg, aliases, strictlyReadOnly);
      changed |= CancelLocalIncDecPairs(module, fn, cfg, strictlyReadOnly);
      changed |= SinkBranchDrops(module, fn, cfg, strictlyReadOnly);

      if (!changed) {
        break;
      }
    }
  }

  // ---------------------------------------------------------------------------
  // 1. Collapse single-store read-only snapshot slots aliasing a @borrowed param,
  //    an unmutated local slot, or an unmutated module global (e.g., for x in xs $snap)
  // ---------------------------------------------------------------------------

  private enum SnapSourceKind : byte {
    None,
    BorrowedParam,
    LocalSlot,
    GlobalPtr,
  }

  private static bool CollapseReadOnlyBorrowedParamSlots(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases,
      bool[] strictlyReadOnly) {
    IrTypeTable types = module.Types;
    bool anyChanged = false;
    var emptyDeleted = new HashSet<(int Block, int Instr)>();
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();

    for (int sIdx = 0; sIdx < fn.Slots.Count; sIdx++) {
      IrLocalSlot slot = fn.Slots[sIdx];
      if (!types.GetType(slot.Type).IsRcManaged
          || slot.InitFlagSlot is not null
          || aliases.AddressTakenSlots.Contains(sIdx)) {
        continue;
      }

      int[] tempUseCounts = FunctionLiveness.CountTempUses(fn);

      // Find all stores, appends, moves, drops, and loads of $s.
      int storeBlock = -1;
      int storeIdx = -1;
      int storeCount = 0;
      bool disqualified = false;
      var dropSites = new List<(int Block, int LoadIdx)>();
      var loadSites = new List<(int Block, int LoadIdx)>();

      for (int b = 0; b < fn.Blocks.Count && !disqualified; b++) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        List<IrInstruction> instrs = fn.Blocks[b].Instructions;
        int i = 0;
        while (i < instrs.Count) {
          IrInstruction instr = instrs[i];
          if (instr is StrAppendSlot sas && sas.Slot.Index == sIdx) {
            disqualified = true;
            break;
          }

          if (instr is StoreSlot ss && ss.Slot.Index == sIdx) {
            storeCount++;
            storeBlock = b;
            storeIdx = i;
            i++;
            continue;
          }

          if (instr is LoadSlot ls && ls.Slot.Index == sIdx) {
            if (i + 1 < instrs.Count
                && instrs[i + 1] is RcDec rd
                && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index
                && (uint) ls.Dest.Index < (uint) tempUseCounts.Length
                && tempUseCounts[ls.Dest.Index] == 1) {
              dropSites.Add((b, i));
              i += 2;
              continue;
            }

            if (i + 1 < instrs.Count
                && instrs[i + 1] is Move mv
                && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index) {
              // Slot was moved out by Pass 2a — don't collapse.
              disqualified = true;
              break;
            }

            loadSites.Add((b, i));
          }

          i++;
        }
      }

      if (disqualified || storeCount != 1) {
        continue;
      }

      List<IrInstruction> sInstrs = fn.Blocks[storeBlock].Instructions;
      var store = (StoreSlot) sInstrs[storeIdx];
      SnapSourceKind srcKind = SnapSourceKind.None;
      int srcIndex = -1;
      IrOperand globalPtrOp = default;
      int removeStartIdx = -1;
      int removeCount = 0;

      // Case 1a: @borrowed parameter `%p` (`rc_inc %p; [move]; store $s, ...`)
      if (store.Value.IsParam
          && fn.Parameters[store.Value.Index].Ownership == IrParamOwnership.Borrowed
          && storeIdx >= 1
          && sInstrs[storeIdx - 1] is RcInc ri1
          && ri1.Value == store.Value) {
        srcKind = SnapSourceKind.BorrowedParam;
        srcIndex = store.Value.Index;
        removeStartIdx = storeIdx - 1;
        removeCount = 2;
      } else if (store.Value.IsTemp
          && (uint) store.Value.Index < (uint) tempUseCounts.Length
          && tempUseCounts[store.Value.Index] == 1
          && storeIdx >= 2
          && sInstrs[storeIdx - 1] is Move mv && mv.Dest.Index == store.Value.Index
          && mv.Source.IsParam
          && fn.Parameters[mv.Source.Index].Ownership == IrParamOwnership.Borrowed
          && sInstrs[storeIdx - 2] is RcInc ri2
          && ri2.Value == mv.Source) {
        srcKind = SnapSourceKind.BorrowedParam;
        srcIndex = mv.Source.Index;
        removeStartIdx = storeIdx - 2;
        removeCount = 3;
      } else if (store.Value.IsTemp && (uint) store.Value.Index < (uint) tempUseCounts.Length) {
        // Case 1b/1c: initialized from a local slot `$xs` or global pointer `%gp = addr_global $g`.
        int rawTempIdx = store.Value.Index;
        int incIdx = storeIdx - 1;
        int totalTail = 2; // rc_inc + store
        if (storeIdx >= 2
            && sInstrs[storeIdx - 1] is Move mvTmp
            && mvTmp.Dest.Index == store.Value.Index
            && tempUseCounts[store.Value.Index] == 1
            && mvTmp.Source.IsTemp) {
          rawTempIdx = mvTmp.Source.Index;
          incIdx = storeIdx - 2;
          totalTail = 3; // rc_inc + move + store
        }

        if (incIdx >= 1
            && sInstrs[incIdx] is RcInc riTmp
            && riTmp.Value.IsTemp && riTmp.Value.Index == rawTempIdx
            && (uint) rawTempIdx < (uint) tempUseCounts.Length
            && tempUseCounts[rawTempIdx] == 2) {
          if (sInstrs[incIdx - 1] is LoadSlot srcLoad
              && srcLoad.Dest.Index == rawTempIdx
              && srcLoad.Slot.Index != sIdx) {
            srcKind = SnapSourceKind.LocalSlot;
            srcIndex = srcLoad.Slot.Index;
            removeStartIdx = incIdx - 1;
            removeCount = totalTail + 1; // load $xs; rc_inc; [move]; store $s
          } else if (sInstrs[incIdx - 1] is LoadPtr srcLoadPtr
              && srcLoadPtr.Dest.Index == rawTempIdx
              && srcLoadPtr.Ptr.IsTemp
              && aliases.PtrToDirectGlobal.ContainsKey(srcLoadPtr.Ptr.Index)) {
            srcKind = SnapSourceKind.GlobalPtr;
            srcIndex = srcLoadPtr.Ptr.Index;
            globalPtrOp = srcLoadPtr.Ptr;
            removeStartIdx = incIdx - 1;
            removeCount = totalTail + 1; // load_ptr %gp; rc_inc; [move]; store $s
          }
        }
      }

      if (srcKind == SnapSourceKind.None) {
        continue;
      }

      // Ensure storeBlock dominates every load and drop site (and occurs before any in-block load/drop).
      bool dominatesAll = true;
      foreach ((int b, int idx) in loadSites) {
        if (!cfg.Dominates(storeBlock, b) || (b == storeBlock && idx < storeIdx)) {
          dominatesAll = false;
          break;
        }
      }

      if (dominatesAll) {
        foreach ((int b, int idx) in dropSites) {
          if (!cfg.Dominates(storeBlock, b) || (b == storeBlock && idx < storeIdx)) {
            dominatesAll = false;
            break;
          }
        }
      }

      if (!dominatesAll) {
        continue;
      }

      // For local-slot or global-pointer snapshots, prove the backing container is NEVER mutated,
      // overwritten, moved, or dropped across $s's entire live range (from store to all loads/drops).
      if (srcKind is SnapSourceKind.LocalSlot or SnapSourceKind.GlobalPtr) {
        var useBlocks = new HashSet<int>();
        var lastUseIdxInBlock = new Dictionary<int, int>();
        foreach ((int b, int idx) in loadSites) {
          useBlocks.Add(b);
          if (!lastUseIdxInBlock.TryGetValue(b, out int prev) || idx > prev) {
            lastUseIdxInBlock[b] = idx;
          }
        }

        foreach ((int b, int idx) in dropSites) {
          useBlocks.Add(b);
          if (!lastUseIdxInBlock.TryGetValue(b, out int prev) || idx + 1 > prev) {
            lastUseIdxInBlock[b] = idx + 1;
          }
        }

        if (useBlocks.Count == 0) {
          continue;
        }

        ReadOwner backingOwner = srcKind == SnapSourceKind.LocalSlot
            ? new ReadOwner(OwnerKind.Slot, srcIndex, IsCellRead: false)
            : new ReadOwner(OwnerKind.Ptr, srcIndex, IsCellRead: false);

        bool safe = useBlocks.Count == 1 && useBlocks.Contains(storeBlock)
            ? IsOwnerSafeInRange(
                module,
                fn,
                storeBlock,
                storeIdx + 1,
                lastUseIdxInBlock[storeBlock],
                backingOwner,
                aliases,
                strictlyReadOnly,
                emptyDeleted,
                consuming,
                borrowing)
            : IsOwnerSafeAcrossBlocks(
                module,
                fn,
                cfg,
                storeBlock,
                storeIdx - 1,
                useBlocks,
                lastUseIdxInBlock,
                backingOwner,
                aliases,
                strictlyReadOnly,
                emptyDeleted,
                consuming,
                borrowing);
        if (!safe) {
          continue;
        }
      }

      // Rewrite loads of $s to read directly from the backing param, local slot, or global pointer!
      foreach ((int b, int idx) in loadSites) {
        var ls = (LoadSlot) fn.Blocks[b].Instructions[idx];
        fn.Blocks[b].Instructions[idx] = srcKind switch {
          SnapSourceKind.BorrowedParam => new Copy(ls.Dest, IrOperand.FromParam(srcIndex), ls.Span),
          SnapSourceKind.LocalSlot => new LoadSlot(ls.Dest, new IrSlotId(srcIndex), ls.Span),
          SnapSourceKind.GlobalPtr => new LoadPtr(ls.Dest, globalPtrOp, ls.Span),
          _ => ls,
        };
      }

      // Collect deletions per block and apply in descending index order.
      var deletesByBlock = new Dictionary<int, List<(int Start, int Count)>>();
      void AddDel(int b, int start, int count) {
        if (!deletesByBlock.TryGetValue(b, out List<(int, int)>? list)) {
          list = [];
          deletesByBlock[b] = list;
        }

        list.Add((start, count));
      }

      AddDel(storeBlock, removeStartIdx, removeCount);
      foreach ((int b, int idx) in dropSites) {
        AddDel(b, idx, 2);
      }

      foreach ((int b, List<(int Start, int Count)> dels) in deletesByBlock) {
        dels.Sort(static (a, c) => c.Start.CompareTo(a.Start));
        List<IrInstruction> bi = fn.Blocks[b].Instructions;
        foreach ((int start, int count) in dels) {
          bi.RemoveRange(start, count);
        }
      }

      anyChanged = true;
    }

    return anyChanged;
  }

  // ---------------------------------------------------------------------------
  // 1b. Collapse single-store-per-iteration read-only loop-local element slots
  //     initialized from VecGet / MapSlotKey / MapSlotValue / SetSlotElem / PoolSlotValue
  // ---------------------------------------------------------------------------

  private static bool CollapseReadOnlyLoopElementSlots(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases) {
    IrTypeTable types = module.Types;
    bool anyChanged = false;
    List<IrNaturalLoop> loops = cfg.ComputeNaturalLoops();

    for (int sIdx = 0; sIdx < fn.Slots.Count; sIdx++) {
      IrLocalSlot slot = fn.Slots[sIdx];
      if (!types.GetType(slot.Type).IsRcManaged
          || slot.InitFlagSlot is not null
          || aliases.AddressTakenSlots.Contains(sIdx)) {
        continue;
      }

      int[] tempUseCounts = FunctionLiveness.CountTempUses(fn);

      int storeBlock = -1;
      int storeIdx = -1;
      int storeCount = 0;
      bool disqualified = false;
      var dropSites = new List<(int Block, int LoadIdx)>();
      var moveSites = new List<(int Block, int LoadIdx, IrTempId MovedDest)>();
      var loadSites = new List<(int Block, int LoadIdx)>();

      for (int b = 0; b < fn.Blocks.Count && !disqualified; b++) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        List<IrInstruction> instrs = fn.Blocks[b].Instructions;
        int i = 0;
        while (i < instrs.Count) {
          IrInstruction instr = instrs[i];
          if (instr is StrAppendSlot sas && sas.Slot.Index == sIdx) {
            disqualified = true;
            break;
          }

          // Reject Idiom A slot overwrite (`%old = load $s; store $s, %new; rc_dec %old`).
          if (instr is LoadSlot owLoad && owLoad.Slot.Index == sIdx
              && i + 2 < instrs.Count
              && instrs[i + 1] is StoreSlot owStore && owStore.Slot.Index == sIdx
              && instrs[i + 2] is RcDec owDec
              && owDec.Value.IsTemp && owDec.Value.Index == owLoad.Dest.Index) {
            disqualified = true;
            break;
          }

          if (instr is StoreSlot ss && ss.Slot.Index == sIdx) {
            storeCount++;
            storeBlock = b;
            storeIdx = i;
            i++;
            continue;
          }

          if (instr is LoadSlot ls && ls.Slot.Index == sIdx) {
            if (i + 1 < instrs.Count
                && instrs[i + 1] is RcDec rd
                && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index
                && (uint) ls.Dest.Index < (uint) tempUseCounts.Length
                && tempUseCounts[ls.Dest.Index] == 1) {
              dropSites.Add((b, i));
              i += 2;
              continue;
            }

            if (i + 1 < instrs.Count
                && instrs[i + 1] is Move mv
                && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index
                && (uint) ls.Dest.Index < (uint) tempUseCounts.Length
                && tempUseCounts[ls.Dest.Index] == 1) {
              moveSites.Add((b, i, mv.Dest));
              i += 2;
              continue;
            }

            loadSites.Add((b, i));
          }

          i++;
        }
      }

      bool isDropOnly = dropSites.Count > 0 && moveSites.Count == 0 && loadSites.Count > 0;
      bool isSingleMoveOut = moveSites.Count == 1 && dropSites.Count == 0;
      if (disqualified || storeCount != 1 || (!isDropOnly && !isSingleMoveOut)) {
        continue;
      }

      // Match single store from VecGet / MapSlotKey / MapSlotValue / SetSlotElem / PoolSlotValue (+ rc_inc [+ move]).
      List<IrInstruction> sInstrs = fn.Blocks[storeBlock].Instructions;
      var store = (StoreSlot) sInstrs[storeIdx];
      if (!store.Value.IsTemp || (uint) store.Value.Index >= (uint) tempUseCounts.Length) {
        continue;
      }

      IrTempId elemTemp = store.Value.TempId;
      int elemDefIdx = storeIdx - 2;
      int deleteStart = storeIdx;
      int deleteCount = 1; // store $x, %elem

      if (storeIdx >= 3
          && sInstrs[storeIdx - 1] is Move mvElem
          && mvElem.Dest == store.Value.TempId
          && tempUseCounts[mvElem.Dest.Index] == 1
          && mvElem.Source.IsTemp) {
        elemTemp = mvElem.Source.TempId;
        elemDefIdx = storeIdx - 3;
        deleteStart = storeIdx - 1;
        deleteCount = 2; // move + store
      }

      if (elemDefIdx < 0
          || sInstrs[elemDefIdx] is not (VecGet or MapSlotKey or MapSlotValue or SetSlotElem or PoolSlotValue)
          || sInstrs[elemDefIdx].DefinedTemp != elemTemp
          || sInstrs[elemDefIdx + 1] is not RcInc elemInc
          || elemInc.Value != IrOperand.FromTemp(elemTemp)
          || tempUseCounts[elemTemp.Index] != 2) {
        continue;
      }

      // Ensure storeBlock dominates every load, drop, and move site, and if storeBlock is in a loop,
      // all uses stay inside every enclosing loop (never read after loop exit).
      bool ok = true;
      foreach ((int b, int idx) in loadSites) {
        if (!cfg.Dominates(storeBlock, b) || (b == storeBlock && idx < storeIdx)) {
          ok = false;
          break;
        }
      }

      if (ok) {
        foreach ((int b, int idx) in dropSites) {
          if (!cfg.Dominates(storeBlock, b) || (b == storeBlock && idx < storeIdx)) {
            ok = false;
            break;
          }
        }
      }

      if (ok) {
        foreach ((int b, int idx, _) in moveSites) {
          if (!cfg.Dominates(storeBlock, b) || (b == storeBlock && idx < storeIdx)) {
            ok = false;
            break;
          }
        }
      }

      if (ok) {
        foreach (IrNaturalLoop loop in loops) {
          if (!loop.Body.Contains(storeBlock)) {
            continue;
          }

          foreach ((int b, _) in loadSites) {
            if (!loop.Body.Contains(b)) {
              ok = false;
              break;
            }
          }

          if (ok) {
            foreach ((int b, _, _) in moveSites) {
              if (!loop.Body.Contains(b)) {
                ok = false;
                break;
              }
            }
          }

          if (!ok) {
            break;
          }
        }
      }

      if (!ok) {
        continue;
      }

      // Rewrite: loads of $x -> Copy(%dest, %elem); drop sites `load $x; rc_dec %d` -> `rc_dec %elem`;
      // single move-out `load $x; %m = move %raw` -> substitute `%m -> %elem` and delete both!
      IrOperand elemOp = IrOperand.FromTemp(elemTemp);
      foreach ((int b, int idx) in loadSites) {
        var ls = (LoadSlot) fn.Blocks[b].Instructions[idx];
        fn.Blocks[b].Instructions[idx] = new Copy(ls.Dest, elemOp, ls.Span);
      }

      var deletesByBlock = new Dictionary<int, List<(int Start, int Count)>>();
      void AddDel(int b, int start, int count) {
        if (!deletesByBlock.TryGetValue(b, out List<(int, int)>? list)) {
          list = [];
          deletesByBlock[b] = list;
        }

        list.Add((start, count));
      }

      AddDel(storeBlock, deleteStart, deleteCount);
      foreach ((int b, int idx) in dropSites) {
        var rd = (RcDec) fn.Blocks[b].Instructions[idx + 1];
        fn.Blocks[b].Instructions[idx + 1] = rd with { Value = elemOp };
        AddDel(b, idx, 1); // delete only the LoadSlot, keeping the rewritten RcDec(%elem)
      }

      IrTempId? movedToSubstitute = null;
      if (isSingleMoveOut) {
        (int mb, int mIdx, IrTempId movedDest) = moveSites[0];
        AddDel(mb, mIdx, 2); // delete LoadSlot + Move
        movedToSubstitute = movedDest;
      }

      foreach ((int b, List<(int Start, int Count)> dels) in deletesByBlock) {
        dels.Sort(static (a, c) => c.Start.CompareTo(a.Start));
        List<IrInstruction> bi = fn.Blocks[b].Instructions;
        foreach ((int start, int count) in dels) {
          bi.RemoveRange(start, count);
        }
      }

      if (movedToSubstitute is { } oldMoved) {
        IrOperand oldOp = IrOperand.FromTemp(oldMoved);
        foreach (IrBasicBlock bb in fn.Blocks) {
          List<IrInstruction> bi = bb.Instructions;
          for (int k = 0; k < bi.Count; k++) {
            bi[k] = IrPassHelpers.ReplaceAllOperands(bi[k], oldOp, elemOp);
          }

          if (bb.Terminator is Ret ret && ret.Value == oldOp) {
            bb.Terminator = ret with { Value = elemOp };
          } else if (bb.Terminator is Panic panic && panic.Message == oldOp) {
            bb.Terminator = panic with { Message = elemOp };
          }
        }
      }

      anyChanged = true;
    }

    return anyChanged;
  }

  // ---------------------------------------------------------------------------
  // 2. Borrowed read/projection elimination (intra-block & cross-block / loops)
  // ---------------------------------------------------------------------------

  private enum OwnerKind : byte {
    None,
    Slot,
    Ptr,
    Param,
    Temp,
  }

  private readonly record struct ReadOwner(OwnerKind Kind, int Index, bool IsCellRead);

  private static bool EliminateBorrowedReadProjectionRc(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases,
      bool[] strictlyReadOnly) {
    IrTypeTable types = module.Types;
    bool anyChanged = false;

    // Map each defined temp to its (Block, Instr) definition site and classify its read owner.
    var tempDefSite = new (int Block, int Instr)?[fn.Temps.Count];
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        if (instrs[i].DefinedTemp is { } d) {
          tempDefSite[d.Index] = (b, i);
        }
      }
    }

    // Collect all uses of every temp once per pass iteration.
    var tempUses = new List<(int Block, int Instr)>[fn.Temps.Count];
    for (int t = 0; t < tempUses.Length; t++) {
      tempUses[t] = [];
    }

    var readOps = new List<IrOperand>();
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        readOps.Clear();
        instrs[i].CollectReadOperands(readOps);
        foreach (IrOperand op in readOps) {
          if (op.IsTemp && (uint) op.Index < (uint) tempUses.Length) {
            tempUses[op.Index].Add((b, i));
          }
        }
      }

      if (fn.Blocks[b].Terminator is { } term) {
        readOps.Clear();
        term.CollectReadOperands(readOps);
        foreach (IrOperand op in readOps) {
          if (op.IsTemp && (uint) op.Index < (uint) tempUses.Length) {
            tempUses[op.Index].Add((b, instrs.Count));
          }
        }
      }
    }

    // Process blocks in RPO so outer temps are resolved before inner projections.
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();
    var deletedInstrs = new HashSet<(int Block, int Instr)>();
    var insertedIncs = new Dictionary<(int Block, int Instr), List<RcInc>>();
    var tempBorrowedRoot = new Dictionary<int, ReadOwner>();

    foreach (int bDef in cfg.Rpo) {
      if (cfg.PanicOnly[bDef]) {
        continue;
      }

      List<IrInstruction> defInstrs = fn.Blocks[bDef].Instructions;
      for (int defIdx = 0; defIdx < defInstrs.Count; defIdx++) {
        if (deletedInstrs.Contains((bDef, defIdx))) {
          continue;
        }

        IrInstruction defInstr = defInstrs[defIdx];
        if (defInstr.DefinedTemp is not { } destId
            || !types.GetType(fn.Temps[destId.Index].Type).IsRcManaged
            || !RcInsertPass.IsReadOrProjection(defInstr)) {
          continue;
        }

        bool hasDefiningInc = defIdx + 1 < defInstrs.Count
            && !deletedInstrs.Contains((bDef, defIdx + 1))
            && defInstrs[defIdx + 1] is RcInc defInc
            && defInc.Value.IsTemp
            && defInc.Value.Index == destId.Index;
        if (!hasDefiningInc) {
          // Already a borrowed read/projection from an earlier iteration: record its root owner
          // so chained projections accurately inherit the root owner instead of assuming ownership!
          ReadOwner existingOwner = ResolveReadOwner(defInstr, tempBorrowedRoot);
          if (existingOwner.Kind != OwnerKind.None) {
            tempBorrowedRoot[destId.Index] = existingOwner;
          }

          continue;
        }

        int tIdx = destId.Index;
        IrOperand tempOp = IrOperand.FromTemp(destId);

        // Resolve the backing owner of this read/projection.
        ReadOwner owner = ResolveReadOwner(defInstr, tempBorrowedRoot);
        if (owner.Kind == OwnerKind.None) {
          continue;
        }

        // Inspect ALL uses of tempOp across the entire function.
        // Pure borrow: 0 consuming uses, 0 terminator uses, 0 extra RcIncs, >= 1 RcDec.
        // Selective borrow sinking: >= 1 RcDec AND >= 1 single-consume non-panic site (sinks RcInc
        // from loop header / read site onto only the rare consuming paths, e.g. word-count map.set).
        var decSites = new List<(int Block, int Instr)>();
        var consumeSites = new List<(int Block, int InsertIdx)>();
        var useBlocks = new HashSet<int>();
        var lastUseIdxInBlock = new Dictionary<int, int>();
        bool canOptimize = true;

        foreach ((int uBlock, int uInstr) in tempUses[tIdx]) {
          if (uBlock == bDef && uInstr == defIdx + 1) {
            // The defining RcInc itself.
            continue;
          }

          if (deletedInstrs.Contains((uBlock, uInstr))) {
            continue;
          }

          IrBasicBlock blk = fn.Blocks[uBlock];
          if (uInstr >= blk.Instructions.Count) {
            // Used in terminator (e.g., Ret %t) -> cannot borrow!
            canOptimize = false;
            break;
          }

          IrInstruction useInstr = blk.Instructions[uInstr];
          if (useInstr is RcInc or Move) {
            canOptimize = false;
            break;
          }

          if (useInstr is RcDec) {
            decSites.Add((uBlock, uInstr));
          } else {
            consuming.Clear();
            borrowing.Clear();
            RcInsertPass.ClassifyInstructionRcOperands(module, fn, useInstr, consuming, borrowing);
            int consumeCount = 0;
            foreach (IrOperand cOp in consuming) {
              if (cOp == tempOp) {
                consumeCount++;
              }
            }

            if (consumeCount > 1) {
              canOptimize = false;
              break;
            }

            if (consumeCount == 1) {
              if (cfg.PanicOnly[uBlock]) {
                canOptimize = false;
                break;
              }

              int insertIdx = ResolveSafeInsertIndexBeforeConsume(blk.Instructions, uInstr);
              if (insertIdx < 0 || (uBlock == bDef && insertIdx <= defIdx + 1)) {
                canOptimize = false;
                break;
              }

              consumeSites.Add((uBlock, insertIdx));
            }
          }

          useBlocks.Add(uBlock);
          if (!lastUseIdxInBlock.TryGetValue(uBlock, out int prevLast) || uInstr > prevLast) {
            lastUseIdxInBlock[uBlock] = uInstr;
          }
        }

        if (!canOptimize || decSites.Count == 0) {
          continue;
        }

        // Check that the backing owner is NEVER mutated/dropped/consumed along %t's live range!
        bool safe;
        if (useBlocks.Count == 1 && useBlocks.Contains(bDef)) {
          // Fast intra-block case.
          int lastIdx = lastUseIdxInBlock[bDef];
          safe = IsOwnerSafeInRange(
              module,
              fn,
              bDef,
              defIdx + 2,
              lastIdx,
              owner,
              aliases,
              strictlyReadOnly,
              deletedInstrs,
              consuming,
              borrowing);
        } else {
          safe = IsOwnerSafeAcrossBlocks(
              module,
              fn,
              cfg,
              bDef,
              defIdx,
              useBlocks,
              lastUseIdxInBlock,
              owner,
              aliases,
              strictlyReadOnly,
              deletedInstrs,
              consuming,
              borrowing);
        }

        if (!safe) {
          continue;
        }

        // Mark defining RcInc and all RcDecs of %t for deletion, and sink RcInc onto rare consuming sites!
        deletedInstrs.Add((bDef, defIdx + 1));
        foreach ((int db, int di) in decSites) {
          deletedInstrs.Add((db, di));
        }

        foreach ((int cb, int cInsertIdx) in consumeSites) {
          if (!insertedIncs.TryGetValue((cb, cInsertIdx), out List<RcInc>? list)) {
            list = [];
            insertedIncs[(cb, cInsertIdx)] = list;
          }

          list.Add(new RcInc(tempOp, fn.Blocks[cb].Instructions[cInsertIdx].Span));
        }

        tempBorrowedRoot[tIdx] = owner;
        anyChanged = true;
      }
    }

    if (!anyChanged) {
      return false;
    }

    // Apply all deletions and sunk RcInc insertions in reverse index order per block.
    for (int b = 0; b < fn.Blocks.Count; b++) {
      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = instrs.Count - 1; i >= 0; i--) {
        if (deletedInstrs.Contains((b, i))) {
          instrs.RemoveAt(i);
        }

        if (insertedIncs.TryGetValue((b, i), out List<RcInc>? incs)) {
          instrs.InsertRange(i, incs);
        }
      }
    }

    // Clean up trivial borrowed `Copy(%t, @borrowed %p)` by substituting `%t -> %p` directly!
    EliminateTrivialBorrowedParamCopies(fn, cfg, tempBorrowedRoot);

    return true;
  }

  private static int ResolveSafeInsertIndexBeforeConsume(List<IrInstruction> instrs, int consumeIdx) {
    IrInstruction cur = instrs[consumeIdx];

    // Preserve atomic 3-instruction overwrite idioms A/C/D by inserting RcInc before the idiom's load.
    if (cur is StoreSlot ss
        && consumeIdx >= 1
        && consumeIdx + 1 < instrs.Count
        && instrs[consumeIdx - 1] is LoadSlot owLoad && owLoad.Slot == ss.Slot
        && instrs[consumeIdx + 1] is RcDec owDec && owDec.Value == IrOperand.FromTemp(owLoad.Dest)) {
      return consumeIdx - 1;
    }

    if (cur is StorePtr sp
        && consumeIdx >= 1
        && consumeIdx + 1 < instrs.Count
        && instrs[consumeIdx - 1] is LoadPtr owPtr && owPtr.Ptr == sp.Ptr
        && instrs[consumeIdx + 1] is RcDec owPtrDec && owPtrDec.Value == IrOperand.FromTemp(owPtr.Dest)) {
      return consumeIdx - 1;
    }

    if (cur is CellSet cs
        && consumeIdx >= 1
        && consumeIdx + 1 < instrs.Count
        && instrs[consumeIdx - 1] is CellGet owCell && owCell.Cell == cs.Cell
        && instrs[consumeIdx + 1] is RcDec owCellDec && owCellDec.Value == IrOperand.FromTemp(owCell.Dest)) {
      return consumeIdx - 1;
    }

    return consumeIdx;
  }

  private static void EliminateTrivialBorrowedParamCopies(
      IrFunction fn,
      IrCfg cfg,
      Dictionary<int, ReadOwner> tempBorrowedRoot) {
    var substitutions = new Dictionary<int, IrOperand>();
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = instrs.Count - 1; i >= 0; i--) {
        if (instrs[i] is Copy cp
            && tempBorrowedRoot.ContainsKey(cp.Dest.Index)
            && cp.Source.IsParam
            && fn.Parameters[cp.Source.Index].Ownership == IrParamOwnership.Borrowed) {
          substitutions[cp.Dest.Index] = cp.Source;
          instrs.RemoveAt(i);
        }
      }
    }

    if (substitutions.Count == 0) {
      return;
    }

    foreach (IrBasicBlock block in fn.Blocks) {
      List<IrInstruction> instrs = block.Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction cur = instrs[i];
        foreach ((int tIdx, IrOperand paramOp) in substitutions) {
          cur = IrPassHelpers.ReplaceAllOperands(cur, IrOperand.FromTemp(new IrTempId(tIdx)), paramOp);
        }

        instrs[i] = cur;
      }
    }
  }

  private static ReadOwner ResolveReadOwner(IrInstruction instr, Dictionary<int, ReadOwner> tempBorrowedRoot) {
    switch (instr) {
      case LoadSlot ls:
        return new ReadOwner(OwnerKind.Slot, ls.Slot.Index, IsCellRead: false);

      case LoadPtr lp:
        return new ReadOwner(OwnerKind.Ptr, lp.Ptr.IsTemp ? lp.Ptr.Index : -1 - lp.Ptr.Index, IsCellRead: false);

      default: {
          bool isCell = instr is CellGet;
          IrOperand? srcOp = instr switch {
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

          if (srcOp is not { } op) {
            return new ReadOwner(OwnerKind.None, -1, false);
          }

          if (op.IsParam) {
            return new ReadOwner(OwnerKind.Param, op.Index, isCell);
          }

          if (op.IsTemp) {
            if (tempBorrowedRoot.TryGetValue(op.Index, out ReadOwner root)) {
              return root with { IsCellRead = root.IsCellRead || isCell };
            }

            return new ReadOwner(OwnerKind.Temp, op.Index, isCell);
          }

          return new ReadOwner(OwnerKind.None, -1, false);
        }
    }
  }

  private static bool IsOwnerSafeAcrossBlocks(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      int bDef,
      int defIdx,
      HashSet<int> useBlocks,
      Dictionary<int, int> lastUseIdxInBlock,
      ReadOwner owner,
      PointerAliasInfo aliases,
      bool[] strictlyReadOnly,
      HashSet<(int Block, int Instr)> deletedInstrs,
      List<IrOperand> consuming,
      List<IrOperand> borrowing) {
    // Backward BFS from all useBlocks stopping at bDef to find every block where %t may be live.
    var liveBlocks = new HashSet<int>();
    var liveOutBlocks = new HashSet<int>();
    var work = new Queue<int>();

    foreach (int ub in useBlocks) {
      if (!cfg.Dominates(bDef, ub)) {
        return false;
      }

      if (liveBlocks.Add(ub) && ub != bDef) {
        work.Enqueue(ub);
      }
    }

    while (work.Count > 0) {
      int cur = work.Dequeue();
      foreach (int p in cfg.Preds[cur]) {
        if (!cfg.Reachable[p]) {
          continue;
        }

        if (!cfg.Dominates(bDef, p)) {
          return false;
        }

        liveOutBlocks.Add(p);
        if (liveBlocks.Add(p) && p != bDef) {
          work.Enqueue(p);
        }
      }
    }

    foreach (int b in liveBlocks) {
      int start = b == bDef ? defIdx + 2 : 0;
      int end = liveOutBlocks.Contains(b)
          ? fn.Blocks[b].Instructions.Count - 1
          : lastUseIdxInBlock.GetValueOrDefault(b, fn.Blocks[b].Instructions.Count - 1);
      if (!IsOwnerSafeInRange(
          module,
          fn,
          b,
          start,
          end,
          owner,
          aliases,
          strictlyReadOnly,
          deletedInstrs,
          consuming,
          borrowing)) {
        return false;
      }
    }

    return true;
  }

  private static bool IsOwnerSafeInRange(
      IrModule module,
      IrFunction fn,
      int blockIdx,
      int startIdx,
      int endIdx,
      ReadOwner owner,
      PointerAliasInfo aliases,
      bool[] strictlyReadOnly,
      HashSet<(int Block, int Instr)> deletedInstrs,
      List<IrOperand> consuming,
      List<IrOperand> borrowing) {
    List<IrInstruction> instrs = fn.Blocks[blockIdx].Instructions;
    int limit = Math.Min(endIdx, instrs.Count - 1);

    for (int i = startIdx; i <= limit; i++) {
      if (deletedInstrs.Contains((blockIdx, i))) {
        continue;
      }

      IrInstruction instr = instrs[i];
      if (owner.IsCellRead && IrPassHelpers.MayMutateMemoryOrObserveRc(module, instr, strictlyReadOnly)) {
        return false;
      }

      switch (owner.Kind) {
        case OwnerKind.Slot: {
            int sIdx = owner.Index;
            if (instr is StoreSlot ss && ss.Slot.Index == sIdx) {
              return false;
            }

            if (instr is StrAppendSlot sas && sas.Slot.Index == sIdx) {
              return false;
            }

            // Detect slot drop (`load $s; rc_dec`) or slot move (`load $s; move`).
            if (instr is LoadSlot ls && ls.Slot.Index == sIdx
                && i + 1 < instrs.Count
                && !deletedInstrs.Contains((blockIdx, i + 1))
                && ((instrs[i + 1] is RcDec rd && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index)
                    || (instrs[i + 1] is Move mv && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index))) {
              return false;
            }

            if (aliases.AddressTakenSlots.Contains(sIdx)
                && IrPassHelpers.MayMutateMemoryOrObserveRc(module, instr, strictlyReadOnly)) {
              return false;
            }

            break;
          }

        case OwnerKind.Ptr: {
            if (IrPassHelpers.MayMutateMemoryOrObserveRc(module, instr, strictlyReadOnly)) {
              return false;
            }

            if (owner.Index >= 0) {
              if (aliases.PtrToSlots.TryGetValue(owner.Index, out HashSet<int>? aliasedSlots)) {
                if (instr is StoreSlot ss && aliasedSlots.Contains(ss.Slot.Index)) {
                  return false;
                }

                if (instr is StrAppendSlot sas && aliasedSlots.Contains(sas.Slot.Index)) {
                  return false;
                }

                if (instr is LoadSlot ls && aliasedSlots.Contains(ls.Slot.Index)
                    && i + 1 < instrs.Count
                    && !deletedInstrs.Contains((blockIdx, i + 1))
                    && ((instrs[i + 1] is RcDec rd && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index)
                        || (instrs[i + 1] is Move mv && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index))) {
                  return false;
                }
              }

              if (aliases.PtrToPinnedCellTemps.TryGetValue(owner.Index, out HashSet<int>? pinnedCells)) {
                if (instr is RcDec rd && rd.Value.IsTemp && pinnedCells.Contains(rd.Value.Index)) {
                  return false;
                }

                consuming.Clear();
                borrowing.Clear();
                RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
                foreach (IrOperand cOp in consuming) {
                  if (cOp.IsTemp && pinnedCells.Contains(cOp.Index)) {
                    return false;
                  }
                }
              }
            }

            break;
          }

        case OwnerKind.Param: {
            IrParam param = fn.Parameters[owner.Index];
            if (param.Ownership == IrParamOwnership.Borrowed) {
              // @borrowed parameter stays alive for the entire call.
              break;
            }

            IrOperand pOp = IrOperand.FromParam(owner.Index);
            if (instr is RcDec rd && rd.Value == pOp) {
              return false;
            }

            consuming.Clear();
            borrowing.Clear();
            RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
            if (consuming.Contains(pOp)) {
              return false;
            }

            break;
          }

        case OwnerKind.Temp: {
            IrOperand srcOp = IrOperand.FromTemp(new IrTempId(owner.Index));
            if (instr is RcDec rd && rd.Value == srcOp) {
              return false;
            }

            consuming.Clear();
            borrowing.Clear();
            RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
            if (consuming.Contains(srcOp)) {
              return false;
            }

            break;
          }
      }
    }

    return true;
  }

  // ---------------------------------------------------------------------------
  // 3. Adjacent / local RcInc %x; ...; RcDec %x cancellation (dup/drop fusion)
  // ---------------------------------------------------------------------------

  private static bool CancelLocalIncDecPairs(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      bool[] strictlyReadOnly) {
    bool anyChanged = false;
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();

    foreach (int b in cfg.Rpo) {
      if (cfg.PanicOnly[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      int i = 0;
      while (i < instrs.Count) {
        if (instrs[i] is not RcInc ri) {
          i++;
          continue;
        }

        IrOperand val = ri.Value;

        // Never cancel the defining RcInc immediately after a ReadOrProjection (Sub-pass 2 handles those).
        if (val.IsTemp
            && i > 0
            && instrs[i - 1].DefinedTemp is { } prevDef
            && prevDef.Index == val.Index
            && RcInsertPass.IsReadOrProjection(instrs[i - 1])) {
          i++;
          continue;
        }

        // Scan forward for a matching RcDec(val) with no intervening mutation, CoW observation, or consume/inc of val.
        int matchDec = -1;
        for (int j = i + 1; j < instrs.Count; j++) {
          IrInstruction cur = instrs[j];
          if (cur is RcDec rd && rd.Value == val) {
            matchDec = j;
            break;
          }

          if (cur is RcInc otherInc && otherInc.Value == val) {
            break;
          }

          if (IrPassHelpers.MayMutateMemoryOrObserveRc(module, cur, strictlyReadOnly)) {
            break;
          }

          consuming.Clear();
          borrowing.Clear();
          RcInsertPass.ClassifyInstructionRcOperands(module, fn, cur, consuming, borrowing);
          if (consuming.Contains(val)) {
            break;
          }
        }

        if (matchDec > i) {
          instrs.RemoveAt(matchDec);
          instrs.RemoveAt(i);
          anyChanged = true;
          continue;
        }

        i++;
      }
    }

    return anyChanged;
  }

  // ---------------------------------------------------------------------------
  // 4. Branch RcDec sinking (into predecessors for fusion, or past branches into non-panic target)
  // ---------------------------------------------------------------------------

  private static bool SinkBranchDrops(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      bool[] strictlyReadOnly) {
    bool anyChanged = false;

    // 4a. Sink leading RcDec(%x) from a merge block `m` into every predecessor `p` (when all preds end in Br(m))
    //     if doing so lets at least one predecessor fuse/cancel RcDec(%x) with an RcInc(%x)!
    for (int m = 1; m < cfg.BlockCount; m++) {
      if (!cfg.Reachable[m] || cfg.PanicOnly[m] || cfg.Preds[m].Count < 2) {
        continue;
      }

      List<IrInstruction> mInstrs = fn.Blocks[m].Instructions;
      if (mInstrs.Count == 0 || mInstrs[0] is not RcDec leadingDec) {
        continue;
      }

      IrOperand val = leadingDec.Value;
      var reachablePreds = new List<int>();
      bool allSingleSucc = true;
      foreach (int p in cfg.Preds[m]) {
        if (!cfg.Reachable[p]) {
          continue;
        }

        reachablePreds.Add(p);
        if (fn.Blocks[p].Terminator is not Br br || br.Target.Index != m) {
          allSingleSucc = false;
          break;
        }
      }

      if (!allSingleSucc || reachablePreds.Count < 2) {
        continue;
      }

      bool anyPredBenefits = false;
      foreach (int p in reachablePreds) {
        if (CanPredFuseTrailingDec(module, fn, fn.Blocks[p].Instructions, val, strictlyReadOnly)) {
          anyPredBenefits = true;
          break;
        }
      }

      if (!anyPredBenefits) {
        continue;
      }

      mInstrs.RemoveAt(0);
      foreach (int p in reachablePreds) {
        fn.Blocks[p].Instructions.Add(new RcDec(val, leadingDec.Span));
      }

      anyChanged = true;
    }

    // 4b. Sink trailing RcDec(%x) from block `b` ending in BrIf into single-pred non-panic branch
    //     when the other branch is panic-only.
    foreach (int b in cfg.Rpo) {
      if (cfg.PanicOnly[b]) {
        continue;
      }

      IrBasicBlock block = fn.Blocks[b];
      if (block.Terminator is not BrIf brIf || block.Instructions.Count == 0) {
        continue;
      }

      int lastIdx = block.Instructions.Count - 1;
      if (block.Instructions[lastIdx] is not RcDec trailDec || trailDec.Value == brIf.Condition) {
        continue;
      }

      // Never split an atomic multi-instruction drop/overwrite idiom (Idioms A–E) across blocks.
      if (UnionTagAnalysis.FindProtectedIdiomDecIndices(module, fn, block).Contains(lastIdx)) {
        continue;
      }

      int tIdx = brIf.TrueTarget.Index;
      int fIdx = brIf.FalseTarget.Index;
      if (tIdx == fIdx) {
        continue;
      }

      int nonPanicTarget = -1;
      if (cfg.PanicOnly[tIdx] && !cfg.PanicOnly[fIdx]) {
        nonPanicTarget = fIdx;
      } else if (cfg.PanicOnly[fIdx] && !cfg.PanicOnly[tIdx]) {
        nonPanicTarget = tIdx;
      }

      if (nonPanicTarget < 0 || CountReachablePreds(cfg, nonPanicTarget) != 1) {
        continue;
      }

      block.Instructions.RemoveAt(lastIdx);
      fn.Blocks[nonPanicTarget].Instructions.Insert(0, trailDec);
      anyChanged = true;
    }

    return anyChanged;
  }

  private static bool CanPredFuseTrailingDec(
      IrModule module,
      IrFunction fn,
      List<IrInstruction> instrs,
      IrOperand val,
      bool[] strictlyReadOnly) {
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();

    for (int i = instrs.Count - 1; i >= 0; i--) {
      IrInstruction cur = instrs[i];
      if (cur is RcInc ri && ri.Value == val) {
        if (val.IsTemp
            && i > 0
            && instrs[i - 1].DefinedTemp is { } prevDef
            && prevDef.Index == val.Index
            && RcInsertPass.IsReadOrProjection(instrs[i - 1])) {
          return false;
        }

        return true;
      }

      if (cur is RcDec rd && rd.Value == val) {
        return false;
      }

      if (cur is CallRuntime rt && rt.Op.IsPureMath()) {
        continue;
      }

      if (IrPassHelpers.MayMutateMemoryOrObserveRc(module, cur, strictlyReadOnly)) {
        return false;
      }

      consuming.Clear();
      borrowing.Clear();
      RcInsertPass.ClassifyInstructionRcOperands(module, fn, cur, consuming, borrowing);
      if (consuming.Contains(val)) {
        return false;
      }
    }

    return false;
  }

  private static int CountReachablePreds(IrCfg cfg, int blockIdx) {
    int count = 0;
    foreach (int p in cfg.Preds[blockIdx]) {
      if (cfg.Reachable[p]) {
        count++;
      }
    }

    return count;
  }
}
