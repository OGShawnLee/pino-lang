using System.Collections.Immutable;

namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Natural loop discovered by back-edge dominance on an <see cref="IrCfg"/>.
/// </summary>
internal sealed record IrNaturalLoop(int Header, HashSet<int> Body);

/// <summary>
/// Per-function CFG metadata (reachability, predecessors, successors, dominators, RPO, panic-only blocks).
/// Shared across Perceus optimization passes (2a, 2b, 2c, 2f).
/// </summary>
internal sealed class IrCfg {
  public required int BlockCount { get; init; }
  public required bool[] Reachable { get; init; }
  public required List<int>[] Preds { get; init; }
  public required List<int>[] Succs { get; init; }
  public required int[] Idom { get; init; }
  public required int[] Rpo { get; init; }
  public required bool[] PanicOnly { get; init; }

  public bool Dominates(int dominator, int block) {
    if (dominator == block) {
      return true;
    }

    if ((uint) block >= (uint) BlockCount || !Reachable[block] || !Reachable[dominator]) {
      return false;
    }

    int cur = block;
    while (cur != dominator && cur != 0 && cur >= 0) {
      int next = Idom[cur];
      if (next == cur) {
        break;
      }

      cur = next;
    }

    return cur == dominator;
  }

  public List<IrNaturalLoop> ComputeNaturalLoops() {
    var loopsByHeader = new Dictionary<int, HashSet<int>>();
    for (int u = 0; u < BlockCount; u++) {
      if (!Reachable[u]) {
        continue;
      }

      foreach (int h in Succs[u]) {
        if (!Reachable[h] || !Dominates(h, u)) {
          continue;
        }

        if (!loopsByHeader.TryGetValue(h, out HashSet<int>? body)) {
          body = [h];
          loopsByHeader[h] = body;
        }

        if (body.Add(u)) {
          var work = new Stack<int>();
          work.Push(u);
          while (work.Count > 0) {
            int cur = work.Pop();
            foreach (int p in Preds[cur]) {
              if (Reachable[p] && body.Add(p)) {
                work.Push(p);
              }
            }
          }
        }
      }
    }

    var result = new List<IrNaturalLoop>(loopsByHeader.Count);
    foreach ((int header, HashSet<int> body) in loopsByHeader) {
      result.Add(new IrNaturalLoop(header, body));
    }

    return result;
  }

  public static IrCfg Build(IrFunction fn) {
    int n = fn.Blocks.Count;
    var reachable = new bool[n];
    var preds = new List<int>[n];
    var succs = new List<int>[n];
    for (int i = 0; i < n; i++) {
      preds[i] = [];
      succs[i] = [];
    }

    if (n == 0) {
      return new IrCfg {
        BlockCount = 0,
        Reachable = reachable,
        Preds = preds,
        Succs = succs,
        Idom = [],
        Rpo = [],
        PanicOnly = [],
      };
    }

    var targets = new List<IrBlockId>();
    for (int b = 0; b < n; b++) {
      targets.Clear();
      fn.Blocks[b].Terminator?.CollectTargets(targets);
      var seen = new HashSet<int>();
      foreach (IrBlockId t in targets) {
        if ((uint) t.Index < (uint) n && seen.Add(t.Index)) {
          succs[b].Add(t.Index);
        }
      }
    }

    var postOrder = new List<int>(n);
    var visited = new bool[n];
    var stack = new Stack<(int Node, int EdgeIdx)>();
    visited[0] = true;
    stack.Push((0, 0));

    while (stack.Count > 0) {
      (int u, int eIdx) = stack.Pop();
      if (eIdx < succs[u].Count) {
        stack.Push((u, eIdx + 1));
        int v = succs[u][eIdx];
        preds[v].Add(u);
        if (!visited[v]) {
          visited[v] = true;
          stack.Push((v, 0));
        }
      } else {
        reachable[u] = true;
        postOrder.Add(u);
      }
    }

    var rpo = new int[postOrder.Count];
    var rpoIdx = new int[n];
    Array.Fill(rpoIdx, -1);
    for (int i = 0; i < postOrder.Count; i++) {
      int b = postOrder[postOrder.Count - 1 - i];
      rpo[i] = b;
      rpoIdx[b] = i;
    }

    var idom = new int[n];
    Array.Fill(idom, -1);
    idom[0] = 0;

    bool changed = true;
    while (changed) {
      changed = false;
      for (int i = 1; i < rpo.Length; i++) {
        int b = rpo[i];
        int newIdom = -1;
        foreach (int p in preds[b]) {
          if (idom[p] == -1) {
            continue;
          }

          newIdom = newIdom == -1 ? p : IntersectDom(idom, rpoIdx, p, newIdom);
        }

        if (newIdom != -1 && idom[b] != newIdom) {
          idom[b] = newIdom;
          changed = true;
        }
      }
    }

    bool[] panicOnly = ComputePanicOnlyBlocks(fn, reachable, succs);

    return new IrCfg {
      BlockCount = n,
      Reachable = reachable,
      Preds = preds,
      Succs = succs,
      Idom = idom,
      Rpo = rpo,
      PanicOnly = panicOnly,
    };
  }

  private static int IntersectDom(int[] idom, int[] rpoIdx, int b1, int b2) {
    int f1 = b1;
    int f2 = b2;
    while (f1 != f2) {
      while (rpoIdx[f1] > rpoIdx[f2]) {
        f1 = idom[f1];
      }

      while (rpoIdx[f2] > rpoIdx[f1]) {
        f2 = idom[f2];
      }
    }

    return f1;
  }

  internal static bool[] ComputePanicOnlyBlocks(IrFunction fn, bool[] reachable, List<int>[] succs) {
    int n = fn.Blocks.Count;
    var canReachNonPanic = new bool[n];
    var canReachPanic = new bool[n];

    for (int b = 0; b < n; b++) {
      if (!reachable[b]) {
        continue;
      }

      if (fn.Blocks[b].Terminator is Panic) {
        canReachPanic[b] = true;
      } else if (fn.Blocks[b].Terminator is Ret or RetVoid or Unreachable) {
        canReachNonPanic[b] = true;
      }
    }

    bool changed = true;
    while (changed) {
      changed = false;
      for (int b = 0; b < n; b++) {
        if (!reachable[b]) {
          continue;
        }

        foreach (int s in succs[b]) {
          if (canReachNonPanic[s] && !canReachNonPanic[b]) {
            canReachNonPanic[b] = true;
            changed = true;
          }

          if (canReachPanic[s] && !canReachPanic[b]) {
            canReachPanic[b] = true;
            changed = true;
          }
        }
      }
    }

    var panicOnly = new bool[n];
    for (int b = 0; b < n; b++) {
      panicOnly[b] = reachable[b] && canReachPanic[b] && !canReachNonPanic[b];
    }

    return panicOnly;
  }
}

/// <summary>
/// Flow-insensitive pointer alias summary for local slots, <c>@mut</c> params, globals, and boxed cells.
/// </summary>
internal sealed class PointerAliasInfo {
  public required Dictionary<int, HashSet<int>> PtrToSlots { get; init; }
  public required Dictionary<int, int> PtrToDirectSlot { get; init; }
  public required Dictionary<int, int> PtrToDirectMutParam { get; init; }
  public required Dictionary<int, HashSet<int>> PtrToMutParams { get; init; }
  public required Dictionary<int, HashSet<int>> PtrToPinnedCellTemps { get; init; }
  public required Dictionary<int, IrGlobalId> PtrToDirectGlobal { get; init; }
  public required HashSet<int> AddressTakenSlots { get; init; }

  public static PointerAliasInfo Analyze(IrFunction fn) {
    var ptrToSlots = new Dictionary<int, HashSet<int>>();
    var ptrToDirectSlot = new Dictionary<int, int>();
    var ptrToDirectMutParam = new Dictionary<int, int>();
    var ptrToMutParams = new Dictionary<int, HashSet<int>>();
    var ptrToPinnedCellTemps = new Dictionary<int, HashSet<int>>();
    var ptrToDirectGlobal = new Dictionary<int, IrGlobalId>();
    var addressTakenSlots = new HashSet<int>();

    bool changed = true;
    while (changed) {
      changed = false;
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case AddrLocal al:
              addressTakenSlots.Add(al.Slot.Index);
              if (AddAlias(ptrToSlots, al.Dest.Index, al.Slot.Index)) {
                changed = true;
              }

              if (!ptrToDirectSlot.ContainsKey(al.Dest.Index)) {
                ptrToDirectSlot[al.Dest.Index] = al.Slot.Index;
                changed = true;
              }
              break;

            case AddrGlobal ag:
              if (!ptrToDirectGlobal.ContainsKey(ag.Dest.Index)) {
                ptrToDirectGlobal[ag.Dest.Index] = ag.Global;
                changed = true;
              }
              break;

            case CellAddr ca when ca.Cell.IsTemp:
              if (AddAlias(ptrToPinnedCellTemps, ca.Dest.Index, ca.Cell.Index)) {
                changed = true;
              }
              break;

            case FieldAddr fa:
              changed |= PropagatePtrOperand(fa.TargetPtr, fa.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              break;

            case VecElemAddr va:
              changed |= PropagatePtrOperand(va.VecPtr, va.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              break;

            case MapElemAddr ma:
              changed |= PropagatePtrOperand(ma.MapPtr, ma.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              break;

            case PoolElemAddr pa:
              changed |= PropagatePtrOperand(pa.PoolPtr, pa.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              break;

            case IfaceFieldAddr ia:
              changed |= PropagatePtrOperand(ia.IfacePtr, ia.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              break;

            case Copy cp:
              changed |= PropagatePtrOperand(cp.Source, cp.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              changed |= PropagateDirect(cp.Source, cp.Dest.Index, ptrToDirectSlot, ptrToDirectMutParam);
              break;

            case Move mv:
              changed |= PropagatePtrOperand(mv.Source, mv.Dest.Index, ptrToSlots, ptrToMutParams, ptrToPinnedCellTemps);
              changed |= PropagateDirect(mv.Source, mv.Dest.Index, ptrToDirectSlot, ptrToDirectMutParam);
              break;
          }
        }
      }
    }

    return new PointerAliasInfo {
      PtrToSlots = ptrToSlots,
      PtrToDirectSlot = ptrToDirectSlot,
      PtrToDirectMutParam = ptrToDirectMutParam,
      PtrToMutParams = ptrToMutParams,
      PtrToPinnedCellTemps = ptrToPinnedCellTemps,
      PtrToDirectGlobal = ptrToDirectGlobal,
      AddressTakenSlots = addressTakenSlots,
    };
  }

  private static bool PropagatePtrOperand(
      IrOperand src,
      int dstTemp,
      Dictionary<int, HashSet<int>> ptrToSlots,
      Dictionary<int, HashSet<int>> ptrToMutParams,
      Dictionary<int, HashSet<int>> ptrToPinnedCellTemps) {
    bool changed = false;
    if (src.IsParam) {
      changed |= AddAlias(ptrToMutParams, dstTemp, src.Index);
    } else if (src.IsTemp) {
      changed |= PropagateSet(ptrToSlots, src.Index, dstTemp);
      changed |= PropagateSet(ptrToMutParams, src.Index, dstTemp);
      changed |= PropagateSet(ptrToPinnedCellTemps, src.Index, dstTemp);
    }

    return changed;
  }

  private static bool PropagateDirect(
      IrOperand src,
      int dstTemp,
      Dictionary<int, int> ptrToDirectSlot,
      Dictionary<int, int> ptrToDirectMutParam) {
    bool changed = false;
    if (src.IsParam) {
      if (!ptrToDirectMutParam.ContainsKey(dstTemp)) {
        ptrToDirectMutParam[dstTemp] = src.Index;
        changed = true;
      }
    } else if (src.IsTemp) {
      if (ptrToDirectSlot.TryGetValue(src.Index, out int s) && !ptrToDirectSlot.ContainsKey(dstTemp)) {
        ptrToDirectSlot[dstTemp] = s;
        changed = true;
      }

      if (ptrToDirectMutParam.TryGetValue(src.Index, out int p) && !ptrToDirectMutParam.ContainsKey(dstTemp)) {
        ptrToDirectMutParam[dstTemp] = p;
        changed = true;
      }
    }

    return changed;
  }

  private static bool AddAlias(Dictionary<int, HashSet<int>> map, int key, int value) {
    if (!map.TryGetValue(key, out HashSet<int>? set)) {
      set = [];
      map[key] = set;
    }

    return set.Add(value);
  }

  private static bool PropagateSet(Dictionary<int, HashSet<int>> map, int srcTemp, int dstTemp) {
    if (!map.TryGetValue(srcTemp, out HashSet<int>? srcSet)) {
      return false;
    }

    if (!map.TryGetValue(dstTemp, out HashSet<int>? dstSet)) {
      dstSet = [];
      map[dstTemp] = dstSet;
    }

    bool changed = false;
    foreach (int item in srcSet) {
      if (dstSet.Add(item)) {
        changed = true;
      }
    }

    return changed;
  }
}

/// <summary>
/// Backward CFG liveness (<c>LiveIn</c>/<c>LiveOut</c>) over parameters, temporaries, and local slots.
/// When <c>ignoreRcDec</c> is <c>true</c>, computes semantic value liveness (treating <see cref="RcDec"/>
/// and pure slot-drop idioms as cleanup rather than real value uses).
/// </summary>
internal sealed class FunctionLiveness {
  public required HashSet<int>[] ParamLiveIn { get; init; }
  public required HashSet<int>[] ParamLiveOut { get; init; }
  public required HashSet<int>[] TempLiveIn { get; init; }
  public required HashSet<int>[] TempLiveOut { get; init; }
  public required HashSet<int>[] SlotLiveIn { get; init; }
  public required HashSet<int>[] SlotLiveOut { get; init; }

  public static FunctionLiveness Compute(
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases,
      bool ignoreRcDec = false) {
    int n = cfg.BlockCount;
    var paramUse = new HashSet<int>[n];
    var paramLiveIn = new HashSet<int>[n];
    var paramLiveOut = new HashSet<int>[n];

    var tempUse = new HashSet<int>[n];
    var tempDef = new HashSet<int>[n];
    var tempLiveIn = new HashSet<int>[n];
    var tempLiveOut = new HashSet<int>[n];

    var slotUse = new HashSet<int>[n];
    var slotDef = new HashSet<int>[n];
    var slotLiveIn = new HashSet<int>[n];
    var slotLiveOut = new HashSet<int>[n];

    int[]? tempUseCounts = ignoreRcDec ? CountTempUses(fn) : null;
    var ops = new List<IrOperand>();

    for (int b = 0; b < n; b++) {
      paramUse[b] = [];
      paramLiveIn[b] = [];
      paramLiveOut[b] = [];
      tempUse[b] = [];
      tempDef[b] = [];
      tempLiveIn[b] = [];
      tempLiveOut[b] = [];
      slotUse[b] = [];
      slotDef[b] = [];
      slotLiveIn[b] = [];
      slotLiveOut[b] = [];

      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      int i = 0;
      while (i < instrs.Count) {
        IrInstruction instr = instrs[i];

        if (ignoreRcDec) {
          // Skip pure slot drop idiom `%d = load $s; rc_dec %d` (not a semantic use of $s).
          if (instr is LoadSlot dropLoad
              && i + 1 < instrs.Count
              && instrs[i + 1] is RcDec slotDec
              && slotDec.Value.IsTemp && slotDec.Value.Index == dropLoad.Dest.Index
              && tempUseCounts![dropLoad.Dest.Index] == 1) {
            tempDef[b].Add(dropLoad.Dest.Index);
            i += 2;
            continue;
          }

          // Treat slot overwrite idiom `%old = load $s; store $s, %new; rc_dec %old` as a store kill on $s.
          if (instr is LoadSlot owLoad
              && i + 2 < instrs.Count
              && instrs[i + 1] is StoreSlot owStore && owStore.Slot == owLoad.Slot
              && instrs[i + 2] is RcDec owDec
              && owDec.Value.IsTemp && owDec.Value.Index == owLoad.Dest.Index
              && tempUseCounts![owLoad.Dest.Index] == 1) {
            tempDef[b].Add(owLoad.Dest.Index);
            RecordOperandUse(owStore.Value, b, paramUse, tempUse, tempDef, slotUse, slotDef, aliases);
            slotDef[b].Add(owStore.Slot.Index);
            i += 3;
            continue;
          }

          if (instr is RcDec) {
            i++;
            continue;
          }
        }

        switch (instr) {
          case LoadSlot ls:
            if (!slotDef[b].Contains(ls.Slot.Index)) {
              slotUse[b].Add(ls.Slot.Index);
            }
            break;

          case AddrLocal al:
            if (!slotDef[b].Contains(al.Slot.Index)) {
              slotUse[b].Add(al.Slot.Index);
            }
            break;

          case StrAppendSlot sas:
            if (!slotDef[b].Contains(sas.Slot.Index)) {
              slotUse[b].Add(sas.Slot.Index);
            }
            break;
        }

        ops.Clear();
        instr.CollectReadOperands(ops);
        foreach (IrOperand op in ops) {
          RecordOperandUse(op, b, paramUse, tempUse, tempDef, slotUse, slotDef, aliases);
        }

        if (instr.DefinedTemp is { } d) {
          tempDef[b].Add(d.Index);
        }

        if (instr is StoreSlot ss) {
          slotDef[b].Add(ss.Slot.Index);
        } else if (instr is StrAppendSlot sasDef) {
          slotDef[b].Add(sasDef.Slot.Index);
        }

        i++;
      }

      if (fn.Blocks[b].Terminator is { } term) {
        ops.Clear();
        term.CollectReadOperands(ops);
        foreach (IrOperand op in ops) {
          RecordOperandUse(op, b, paramUse, tempUse, tempDef, slotUse, slotDef, aliases);
        }
      }
    }

    SolveBackward(n, cfg, paramUse, def: null, paramLiveIn, paramLiveOut);
    SolveBackward(n, cfg, tempUse, tempDef, tempLiveIn, tempLiveOut);
    SolveBackward(n, cfg, slotUse, slotDef, slotLiveIn, slotLiveOut);

    return new FunctionLiveness {
      ParamLiveIn = paramLiveIn,
      ParamLiveOut = paramLiveOut,
      TempLiveIn = tempLiveIn,
      TempLiveOut = tempLiveOut,
      SlotLiveIn = slotLiveIn,
      SlotLiveOut = slotLiveOut,
    };
  }

  private static void RecordOperandUse(
      IrOperand op,
      int b,
      HashSet<int>[] paramUse,
      HashSet<int>[] tempUse,
      HashSet<int>[] tempDef,
      HashSet<int>[] slotUse,
      HashSet<int>[] slotDef,
      PointerAliasInfo aliases) {
    if (op.IsParam) {
      paramUse[b].Add(op.Index);
      return;
    }

    if (!op.IsTemp) {
      return;
    }

    if (!tempDef[b].Contains(op.Index)) {
      tempUse[b].Add(op.Index);
    }

    if (aliases.PtrToPinnedCellTemps.TryGetValue(op.Index, out HashSet<int>? pinnedCells)) {
      foreach (int cellTemp in pinnedCells) {
        if (!tempDef[b].Contains(cellTemp)) {
          tempUse[b].Add(cellTemp);
        }
      }
    }

    if (aliases.PtrToSlots.TryGetValue(op.Index, out HashSet<int>? aliasedSlots)) {
      foreach (int sIdx in aliasedSlots) {
        if (!slotDef[b].Contains(sIdx)) {
          slotUse[b].Add(sIdx);
        }
      }
    }
  }

  private static void SolveBackward(
      int n,
      IrCfg cfg,
      HashSet<int>[] use,
      HashSet<int>[]? def,
      HashSet<int>[] liveIn,
      HashSet<int>[] liveOut) {
    bool changed = true;
    while (changed) {
      changed = false;
      for (int i = cfg.Rpo.Length - 1; i >= 0; i--) {
        int b = cfg.Rpo[i];
        foreach (int s in cfg.Succs[b]) {
          if (!cfg.Reachable[s]) {
            continue;
          }

          foreach (int v in liveIn[s]) {
            if (liveOut[b].Add(v)) {
              changed = true;
            }
          }
        }

        foreach (int v in use[b]) {
          if (liveIn[b].Add(v)) {
            changed = true;
          }
        }

        foreach (int v in liveOut[b]) {
          if ((def is null || !def[b].Contains(v)) && liveIn[b].Add(v)) {
            changed = true;
          }
        }
      }
    }
  }

  internal static int[] CountTempUses(IrFunction fn) {
    var counts = new int[fn.Temps.Count];
    var ops = new List<IrOperand>();
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        ops.Clear();
        instr.CollectReadOperands(ops);
        foreach (IrOperand op in ops) {
          if (op.IsTemp && (uint) op.Index < (uint) counts.Length) {
            counts[op.Index]++;
          }
        }
      }

      if (block.Terminator is { } term) {
        ops.Clear();
        term.CollectReadOperands(ops);
        foreach (IrOperand op in ops) {
          if (op.IsTemp && (uint) op.Index < (uint) counts.Length) {
            counts[op.Index]++;
          }
        }
      }
    }

    return counts;
  }
}

/// <summary>
/// Shared helpers for operand replacement and purity classification across IR optimization passes.
/// </summary>
internal static class IrPassHelpers {
  public static bool IsOperandRcManaged(IrFunction fn, IrTypeTable types, IrOperand op) {
    IrTypeId typeId = GetOperandTypeId(fn, op);
    return types.TryGetType(typeId, out IrType? t) && t.IsRcManaged;
  }

  public static IrTypeId GetOperandTypeId(IrFunction fn, IrOperand op) => op.Kind switch {
    IrOperandKind.Temp when (uint) op.Index < (uint) fn.Temps.Count => fn.Temps[op.Index].Type,
    IrOperandKind.Param when (uint) op.Index < (uint) fn.Parameters.Length => fn.Parameters[op.Index].Type,
    _ => IrTypeId.Invalid,
  };

  /// <summary>
  /// Computes functions that cannot mutate any heap/global/cell/@mut state and cannot trigger
  /// CoW detachment on caller-visible objects (greatest fixed point over direct calls).
  /// </summary>
  public static bool[] ComputeStrictlyReadOnlyFunctions(IrModule module) {
    int n = module.Functions.Count;
    var readOnly = new bool[n];

    for (int i = 0; i < n; i++) {
      IrFunction fn = module.Functions[i];
      if (fn.ModuleStateEffects.WritesModuleState) {
        continue;
      }

      bool hasMutParam = false;
      foreach (IrParam p in fn.Parameters) {
        if (p.Ownership == IrParamOwnership.Mut) {
          hasMutParam = true;
          break;
        }
      }

      if (hasMutParam) {
        continue;
      }

      bool locallyClean = true;
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          if (instr is StorePtr or CellSet or StrAppendPtr or EnsureUnique
              or CollectionMutation or VecPush or VecPop or VecSwap
              or MapSet or MapRemove
              or SetAdd or SetRemove
              or PoolAdd or PoolRemove or PoolClear
              or CallClosure or CallIface or Reset) {
            locallyClean = false;
            break;
          }
        }

        if (!locallyClean) {
          break;
        }
      }

      readOnly[i] = locallyClean;
    }

    bool changed = true;
    while (changed) {
      changed = false;
      for (int i = 0; i < n; i++) {
        if (!readOnly[i]) {
          continue;
        }

        IrFunction fn = module.Functions[i];
        foreach (IrBasicBlock block in fn.Blocks) {
          foreach (IrInstruction instr in block.Instructions) {
            if (instr is CallDirect cd && !readOnly[cd.Callee.Index]) {
              readOnly[i] = false;
              changed = true;
              break;
            }
          }

          if (!readOnly[i]) {
            break;
          }
        }
      }
    }

    return readOnly;
  }

  /// <summary>
  /// Returns <c>true</c> when <paramref name="instr"/> may mutate a pointer/cell/container/global
  /// or observe <c>rc == 1</c> (CoW / in-place string append). Pointer-free <see cref="StoreSlot"/>
  /// writes never mutate RC state; RC-managed <see cref="StoreSlot"/> writes are checked separately
  /// by callers that track slot specificity.
  /// </summary>
  public static bool MayMutateMemoryOrObserveRc(
      IrModule module,
      IrInstruction instr,
      bool[] strictlyReadOnly) => instr switch {
        CallRuntime rt when rt.Op.IsPureMath() => false,
        EnsureUnique => true,
        StorePtr => true,
        CellSet => true,
        StrAppendSlot => true,
        StrAppendPtr => true,
        CollectionMutation or VecPush or VecPop or VecSwap => true,
        MapSet or MapRemove => true,
        SetAdd or SetRemove => true,
        PoolAdd or PoolRemove or PoolClear => true,
        CallClosure or CallIface => true,
        Reset => true,
        CallDirect cd => (uint) cd.Callee.Index >= (uint) strictlyReadOnly.Length || !strictlyReadOnly[cd.Callee.Index],
        _ => false,
      };

  /// <summary>
  /// Replaces the last consuming occurrence of <paramref name="oldOp"/> in <paramref name="instr"/>
  /// with <paramref name="newOp"/>. Returns <c>null</c> if <paramref name="oldOp"/> was not found
  /// in a consuming position.
  /// </summary>
  public static IrInstruction? ReplaceLastConsumingOperand(
      IrModule module,
      IrFunction fn,
      IrInstruction instr,
      IrOperand oldOp,
      IrOperand newOp) {
    switch (instr) {
      case StoreSlot s when s.Value == oldOp:
        return s with { Value = newOp };

      case StorePtr s when s.Value == oldOp:
        return s with { Value = newOp };

      case CellSet c when c.Value == oldOp:
        return c with { Value = newOp };

      case Move m when m.Source == oldOp:
        return m with { Source = newOp };

      case StructNew s:
        return ReplaceLastInArray(s.Fields, oldOp, newOp, out ImmutableArray<IrOperand> snFields)
            ? s with { Fields = snFields }
            : null;

      case TupleNew t:
        return ReplaceLastInArray(t.Fields, oldOp, newOp, out ImmutableArray<IrOperand> tnFields)
            ? t with { Fields = tnFields }
            : null;

      case UnionNew u:
        return ReplaceLastInArray(u.Fields, oldOp, newOp, out ImmutableArray<IrOperand> unFields)
            ? u with { Fields = unFields }
            : null;

      case Reuse r:
        return ReplaceLastInArray(r.Fields, oldOp, newOp, out ImmutableArray<IrOperand> rFields)
            ? r with { Fields = rFields }
            : null;

      case IfaceBox b when b.Value == oldOp:
        return b with { Value = newOp };

      case CellNew c when c.InitialValue == oldOp:
        return c with { InitialValue = newOp };

      case EnvNew e:
        return ReplaceLastInArray(e.Captures, oldOp, newOp, out ImmutableArray<IrOperand> envCaps)
            ? e with { Captures = envCaps }
            : null;

      case ClosureMake c when c.Env == oldOp:
        return c with { Env = newOp };

      case VecNew v:
        return ReplaceLastInArray(v.Elements, oldOp, newOp, out ImmutableArray<IrOperand> vElems)
            ? v with { Elements = vElems }
            : null;

      case VecPush v when v.Value == oldOp:
        return v with { Value = newOp };

      case MapNew m: {
          int lastIdx = -1;
          bool isVal = false;
          for (int i = 0; i < m.Entries.Length; i++) {
            if (m.Entries[i].Key == oldOp) {
              lastIdx = i;
              isVal = false;
            }

            if (m.Entries[i].Value == oldOp) {
              lastIdx = i;
              isVal = true;
            }
          }

          if (lastIdx < 0) {
            return null;
          }

          var builder = m.Entries.ToBuilder();
          (IrOperand k, IrOperand v) = builder[lastIdx];
          builder[lastIdx] = isVal ? (k, newOp) : (newOp, v);
          return m with { Entries = builder.ToImmutable() };
        }

      case MapSet m when m.Value == oldOp:
        return m with { Value = newOp };

      case MapSet m when m.Key == oldOp:
        return m with { Key = newOp };

      case SetNew s:
        return ReplaceLastInArray(s.Elements, oldOp, newOp, out ImmutableArray<IrOperand> sElems)
            ? s with { Elements = sElems }
            : null;

      case SetAdd s when s.Value == oldOp:
        return s with { Value = newOp };

      case PoolAdd p when p.Value == oldOp:
        return p with { Value = newOp };

      case Reset r when r.Value == oldOp:
        return r with { Value = newOp };

      case CallDirect c: {
          IrFunction callee = module.Functions[c.Callee.Index];
          int lastIdx = -1;
          for (int i = 0; i < c.Arguments.Length && i < callee.Parameters.Length; i++) {
            if (callee.Parameters[i].Ownership == IrParamOwnership.Owned && c.Arguments[i] == oldOp) {
              lastIdx = i;
            }
          }

          if (lastIdx < 0) {
            return null;
          }

          var builder = c.Arguments.ToBuilder();
          builder[lastIdx] = newOp;
          return c with { Arguments = builder.ToImmutable() };
        }

      case CallClosure c: {
          IrTypeId closTypeId = GetOperandTypeId(fn, c.Closure);
          if (!module.Types.TryGetType(closTypeId, out IrType? ctObj) || ctObj is not IrClosureType ct) {
            return null;
          }

          int lastIdx = -1;
          for (int i = 0; i < c.Arguments.Length && i < ct.Parameters.Length; i++) {
            if (ct.Parameters[i].Ownership == IrParamOwnership.Owned && c.Arguments[i] == oldOp) {
              lastIdx = i;
            }
          }

          if (lastIdx < 0) {
            return null;
          }

          var builder = c.Arguments.ToBuilder();
          builder[lastIdx] = newOp;
          return c with { Arguments = builder.ToImmutable() };
        }

      case CallIface c: {
          IrTypeId recvTypeId = GetOperandTypeId(fn, c.Receiver);
          if (!module.Types.TryGetType(recvTypeId, out IrType? recvType)) {
            return null;
          }

          IrInterfaceType? iface = c.IsMutating
              ? (recvType is IrPtrType pt && module.Types.TryGetType(pt.TargetType, out IrType? target) ? target as IrInterfaceType : null)
              : recvType as IrInterfaceType;
          if (iface is null || (uint) c.MethodIndex >= (uint) iface.Methods.Length) {
            return null;
          }

          IrInterfaceMethod method = iface.Methods[c.MethodIndex];
          int lastIdx = -1;
          for (int i = 0; i < c.Arguments.Length && i < method.Parameters.Length; i++) {
            if (method.Parameters[i].Ownership == IrParamOwnership.Owned && c.Arguments[i] == oldOp) {
              lastIdx = i;
            }
          }

          if (lastIdx < 0) {
            return null;
          }

          var builder = c.Arguments.ToBuilder();
          builder[lastIdx] = newOp;
          return c with { Arguments = builder.ToImmutable() };
        }

      default:
        return null;
    }
  }

  private static bool ReplaceLastInArray(
      ImmutableArray<IrOperand> array,
      IrOperand oldOp,
      IrOperand newOp,
      out ImmutableArray<IrOperand> updated) {
    int lastIdx = -1;
    for (int i = 0; i < array.Length; i++) {
      if (array[i] == oldOp) {
        lastIdx = i;
      }
    }

    if (lastIdx < 0) {
      updated = array;
      return false;
    }

    var builder = array.ToBuilder();
    builder[lastIdx] = newOp;
    updated = builder.ToImmutable();
    return true;
  }

  /// <summary>
  /// Replaces every occurrence of <paramref name="oldOp"/> in <paramref name="instr"/> with
  /// <paramref name="newOp"/>.
  /// </summary>
  public static IrInstruction ReplaceAllOperands(IrInstruction instr, IrOperand oldOp, IrOperand newOp) {
    IrOperand Sub(IrOperand op) => op == oldOp ? newOp : op;

    ImmutableArray<IrOperand> SubArr(ImmutableArray<IrOperand> arr) {
      bool any = false;
      for (int i = 0; i < arr.Length; i++) {
        if (arr[i] == oldOp) {
          any = true;
          break;
        }
      }

      if (!any) {
        return arr;
      }

      var b = arr.ToBuilder();
      for (int i = 0; i < b.Count; i++) {
        if (b[i] == oldOp) {
          b[i] = newOp;
        }
      }

      return b.ToImmutable();
    }

    return instr switch {
      Copy c => c.Source == oldOp ? c with { Source = newOp } : c,
      Move m => m.Source == oldOp ? m with { Source = newOp } : m,
      StoreSlot s => s.Value == oldOp ? s with { Value = newOp } : s,
      FieldGet f => f.Target == oldOp ? f with { Target = newOp } : f,
      FieldAddr f => f.TargetPtr == oldOp ? f with { TargetPtr = newOp } : f,
      LoadPtr l => l.Ptr == oldOp ? l with { Ptr = newOp } : l,
      StorePtr s => s.Ptr == oldOp || s.Value == oldOp ? s with { Ptr = Sub(s.Ptr), Value = Sub(s.Value) } : s,
      PtrEq p => p.LeftPtr == oldOp || p.RightPtr == oldOp ? p with { LeftPtr = Sub(p.LeftPtr), RightPtr = Sub(p.RightPtr) } : p,
      Add a => a.Left == oldOp || a.Right == oldOp ? a with { Left = Sub(a.Left), Right = Sub(a.Right) } : a,
      Sub s => s.Left == oldOp || s.Right == oldOp ? s with { Left = Sub(s.Left), Right = Sub(s.Right) } : s,
      Mul m => m.Left == oldOp || m.Right == oldOp ? m with { Left = Sub(m.Left), Right = Sub(m.Right) } : m,
      DivF64 d => d.Left == oldOp || d.Right == oldOp ? d with { Left = Sub(d.Left), Right = Sub(d.Right) } : d,
      FloorDiv d => d.Left == oldOp || d.Right == oldOp ? d with { Left = Sub(d.Left), Right = Sub(d.Right) } : d,
      FloorMod m => m.Left == oldOp || m.Right == oldOp ? m with { Left = Sub(m.Left), Right = Sub(m.Right) } : m,
      Neg n => n.Operand == oldOp ? n with { Operand = newOp } : n,
      Not n => n.Operand == oldOp ? n with { Operand = newOp } : n,
      Cmp c => c.Left == oldOp || c.Right == oldOp ? c with { Left = Sub(c.Left), Right = Sub(c.Right) } : c,
      CastI64ToF64 c => c.Source == oldOp ? c with { Source = newOp } : c,
      CastF64ToI64 c => c.Source == oldOp ? c with { Source = newOp } : c,
      CastI64ToRune c => c.Source == oldOp ? c with { Source = newOp } : c,
      CastToByte c => c.Source == oldOp ? c with { Source = newOp } : c,
      WidenByte c => c.Source == oldOp ? c with { Source = newOp } : c,
      CastRuneToI64 c => c.Source == oldOp ? c with { Source = newOp } : c,
      StructEq s => s.Left == oldOp || s.Right == oldOp ? s with { Left = Sub(s.Left), Right = Sub(s.Right) } : s,
      StructNew s => s with { Fields = SubArr(s.Fields) },
      TupleNew t => t with { Fields = SubArr(t.Fields) },
      TupleField t => t.Tuple == oldOp ? t with { Tuple = newOp } : t,
      UnionNew u => u with { Fields = SubArr(u.Fields) },
      UnionTag u => u.Union == oldOp ? u with { Union = newOp } : u,
      UnionField u => u.Union == oldOp ? u with { Union = newOp } : u,
      IfaceBox b => b.Value == oldOp ? b with { Value = newOp } : b,
      IfaceFieldGet g => g.Iface == oldOp ? g with { Iface = newOp } : g,
      IfaceFieldAddr a => a.IfacePtr == oldOp ? a with { IfacePtr = newOp } : a,
      CellNew c => c.InitialValue == oldOp ? c with { InitialValue = newOp } : c,
      CellGet c => c.Cell == oldOp ? c with { Cell = newOp } : c,
      CellSet c => c.Cell == oldOp || c.Value == oldOp ? c with { Cell = Sub(c.Cell), Value = Sub(c.Value) } : c,
      CellAddr c => c.Cell == oldOp ? c with { Cell = newOp } : c,
      EnvNew e => e with { Captures = SubArr(e.Captures) },
      EnvFieldGet e => e.Env == oldOp ? e with { Env = newOp } : e,
      ClosureMake c => c.Env == oldOp ? c with { Env = newOp } : c,
      VecNew v => v with { Elements = SubArr(v.Elements) },
      VecWithCap v => v.Capacity == oldOp ? v with { Capacity = newOp } : v,
      VecLen v => v.Vec == oldOp ? v with { Vec = newOp } : v,
      VecCap v => v.Vec == oldOp ? v with { Vec = newOp } : v,
      VecGet v => v.Vec == oldOp || v.Index == oldOp ? v with { Vec = Sub(v.Vec), Index = Sub(v.Index) } : v,
      VecElemAddr v => v.VecPtr == oldOp || v.Index == oldOp ? v with { VecPtr = Sub(v.VecPtr), Index = Sub(v.Index) } : v,
      CollectionClear c => c.PlacePtr == oldOp ? c with { PlacePtr = newOp } : c,
      CollectionReserve r => r with { PlacePtr = Sub(r.PlacePtr), Capacity = Sub(r.Capacity) },
      VecPush v => v.VecPtr == oldOp || v.Value == oldOp ? v with { VecPtr = Sub(v.VecPtr), Value = Sub(v.Value) } : v,
      VecPop v => v.VecPtr == oldOp ? v with { VecPtr = newOp } : v,
      VecSwap v => v.VecPtr == oldOp || v.IndexA == oldOp || v.IndexB == oldOp
          ? v with { VecPtr = Sub(v.VecPtr), IndexA = Sub(v.IndexA), IndexB = Sub(v.IndexB) }
          : v,
      VecContains v => v.Vec == oldOp || v.Value == oldOp ? v with { Vec = Sub(v.Vec), Value = Sub(v.Value) } : v,
      MapNew m => m with {
        Entries = [.. m.Entries.Select(e => (Sub(e.Key), Sub(e.Value)))],
      },
      MapLen m => m.Map == oldOp ? m with { Map = newOp } : m,
      MapGet m => m.Map == oldOp || m.Key == oldOp ? m with { Map = Sub(m.Map), Key = Sub(m.Key) } : m,
      MapElemAddr m => m.MapPtr == oldOp || m.Key == oldOp ? m with { MapPtr = Sub(m.MapPtr), Key = Sub(m.Key) } : m,
      MapSet m => m.MapPtr == oldOp || m.Key == oldOp || m.Value == oldOp
          ? m with { MapPtr = Sub(m.MapPtr), Key = Sub(m.Key), Value = Sub(m.Value) }
          : m,
      MapRemove m => m.MapPtr == oldOp || m.Key == oldOp ? m with { MapPtr = Sub(m.MapPtr), Key = Sub(m.Key) } : m,
      MapContains m => m.Map == oldOp || m.Key == oldOp ? m with { Map = Sub(m.Map), Key = Sub(m.Key) } : m,
      MapKeys m => m.Map == oldOp ? m with { Map = newOp } : m,
      MapValues m => m.Map == oldOp ? m with { Map = newOp } : m,
      MapSlotLen m => m.Map == oldOp ? m with { Map = newOp } : m,
      MapSlotIsLive m => m.Map == oldOp || m.SlotIndex == oldOp ? m with { Map = Sub(m.Map), SlotIndex = Sub(m.SlotIndex) } : m,
      MapSlotKey m => m.Map == oldOp || m.SlotIndex == oldOp ? m with { Map = Sub(m.Map), SlotIndex = Sub(m.SlotIndex) } : m,
      MapSlotValue m => m.Map == oldOp || m.SlotIndex == oldOp ? m with { Map = Sub(m.Map), SlotIndex = Sub(m.SlotIndex) } : m,
      SetNew s => s with { Elements = SubArr(s.Elements) },
      SetLen s => s.Set == oldOp ? s with { Set = newOp } : s,
      SetAdd s => s.SetPtr == oldOp || s.Value == oldOp ? s with { SetPtr = Sub(s.SetPtr), Value = Sub(s.Value) } : s,
      SetRemove s => s.SetPtr == oldOp || s.Value == oldOp ? s with { SetPtr = Sub(s.SetPtr), Value = Sub(s.Value) } : s,
      SetContains s => s.Set == oldOp || s.Value == oldOp ? s with { Set = Sub(s.Set), Value = Sub(s.Value) } : s,
      SetSlotLen s => s.Set == oldOp ? s with { Set = newOp } : s,
      SetSlotIsLive s => s.Set == oldOp || s.SlotIndex == oldOp ? s with { Set = Sub(s.Set), SlotIndex = Sub(s.SlotIndex) } : s,
      SetSlotElem s => s.Set == oldOp || s.SlotIndex == oldOp ? s with { Set = Sub(s.Set), SlotIndex = Sub(s.SlotIndex) } : s,
      PoolLen p => p.Pool == oldOp ? p with { Pool = newOp } : p,
      PoolAdd p => p.PoolPtr == oldOp || p.Value == oldOp ? p with { PoolPtr = Sub(p.PoolPtr), Value = Sub(p.Value) } : p,
      PoolRemove p => p.PoolPtr == oldOp || p.Handle == oldOp ? p with { PoolPtr = Sub(p.PoolPtr), Handle = Sub(p.Handle) } : p,
      PoolGet p => p.Pool == oldOp || p.Handle == oldOp ? p with { Pool = Sub(p.Pool), Handle = Sub(p.Handle) } : p,
      PoolGetOrPanic p => p.Pool == oldOp || p.Handle == oldOp ? p with { Pool = Sub(p.Pool), Handle = Sub(p.Handle) } : p,
      PoolElemAddr p => p.PoolPtr == oldOp || p.Handle == oldOp ? p with { PoolPtr = Sub(p.PoolPtr), Handle = Sub(p.Handle) } : p,
      PoolHandles p => p.Pool == oldOp ? p with { Pool = newOp } : p,
      PoolClear p => p.PoolPtr == oldOp ? p with { PoolPtr = newOp } : p,
      PoolContains p => p.Pool == oldOp || p.Handle == oldOp ? p with { Pool = Sub(p.Pool), Handle = Sub(p.Handle) } : p,
      PoolSlotLen p => p.Pool == oldOp ? p with { Pool = newOp } : p,
      PoolSlotIsLive p => p.Pool == oldOp || p.SlotIndex == oldOp ? p with { Pool = Sub(p.Pool), SlotIndex = Sub(p.SlotIndex) } : p,
      PoolSlotHandle p => p.Pool == oldOp || p.SlotIndex == oldOp ? p with { Pool = Sub(p.Pool), SlotIndex = Sub(p.SlotIndex) } : p,
      PoolSlotValue p => p.Pool == oldOp || p.SlotIndex == oldOp ? p with { Pool = Sub(p.Pool), SlotIndex = Sub(p.SlotIndex) } : p,
      StrLen s => s.Str == oldOp ? s with { Str = newOp } : s,
      StrGetRune s => s.Str == oldOp || s.Index == oldOp ? s with { Str = Sub(s.Str), Index = Sub(s.Index) } : s,
      StrByteAt s => s.Str == oldOp || s.ByteIndex == oldOp ? s with { Str = Sub(s.Str), ByteIndex = Sub(s.ByteIndex) } : s,
      StrBytes s => s.Str == oldOp ? s with { Str = newOp } : s,
      StrByteLen s => s.Str == oldOp ? s with { Str = newOp } : s,
      StrDecodeRune s => s.Str == oldOp || s.BytePos == oldOp ? s with { Str = Sub(s.Str), BytePos = Sub(s.BytePos) } : s,
      StrNextBytePos s => s.Str == oldOp || s.BytePos == oldOp ? s with { Str = Sub(s.Str), BytePos = Sub(s.BytePos) } : s,
      StrEq s => s.Left == oldOp || s.Right == oldOp ? s with { Left = Sub(s.Left), Right = Sub(s.Right) } : s,
      StrCmp s => s.Left == oldOp || s.Right == oldOp ? s with { Left = Sub(s.Left), Right = Sub(s.Right) } : s,
      StrConcat s => s.Left == oldOp || s.Right == oldOp ? s with { Left = Sub(s.Left), Right = Sub(s.Right) } : s,
      StrAppendSlot s => s.Right == oldOp ? s with { Right = newOp } : s,
      StrAppendPtr s => s.Ptr == oldOp || s.Right == oldOp ? s with { Ptr = Sub(s.Ptr), Right = Sub(s.Right) } : s,
      StrConcatN s => s with { Parts = SubArr(s.Parts) },
      StrConcatRune s => s.Str == oldOp || s.RuneValue == oldOp ? s with { Str = Sub(s.Str), RuneValue = Sub(s.RuneValue) } : s,
      RuneConcatStr s => s.RuneValue == oldOp || s.Str == oldOp ? s with { RuneValue = Sub(s.RuneValue), Str = Sub(s.Str) } : s,
      CallDirect c => c with { Arguments = SubArr(c.Arguments) },
      CallClosure c => c with { Closure = Sub(c.Closure), Arguments = SubArr(c.Arguments) },
      CallIface c => c with { Receiver = Sub(c.Receiver), Arguments = SubArr(c.Arguments) },
      CallRuntime c => c with { Arguments = SubArr(c.Arguments) },
      RcInc r => r.Value == oldOp ? r with { Value = newOp } : r,
      RcDec r => r.Value == oldOp ? r with { Value = newOp } : r,
      EnsureUnique e => e.PlacePtr == oldOp ? e with { PlacePtr = newOp } : e,
      Reset r => r.Value == oldOp ? r with { Value = newOp } : r,
      Reuse r => r with { Token = Sub(r.Token), Fields = SubArr(r.Fields) },
      _ => instr,
    };
  }
}
