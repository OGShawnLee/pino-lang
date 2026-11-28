using System.Collections.Immutable;

namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pass 2b — Lean 4-style inter-procedural borrowed-parameter inference over call-graph SCCs
/// (<c>056-re-ir-design</c> §2.1, §4.4).
/// </summary>
/// <remarks>
/// Builds the direct call graph across <see cref="IrModule"/>, computes Tarjan SCCs in reverse
/// topological order (callees before callers), and runs a monotone fixed point within each SCC:
/// any non-<c>mut</c> parameter (of RC-managed or <c>PassByConstPtr</c> type) in a non-ABI-pinned
/// function that is never returned, never stored into an escaping aggregate/collection/global/cell/
/// <c>@mut</c> place, and never passed to an <c>@owned</c> parameter is inferred as <c>@borrowed</c>.
/// Callee exit drops and caller <c>rc_inc</c>/<c>rc_dec</c> pairs are rewritten while keeping every
/// intermediate IR state valid under <see cref="IrVerifier.VerifyAfterRc"/>.
/// </remarks>
public static class BorrowInferencePass {
  public static IrModule Run(IrModule module) {
    ArgumentNullException.ThrowIfNull(module);
    if (module.Stage < IrPassStage.PostRcStep1 || module.Functions.Count == 0) {
      return module;
    }

    int n = module.Functions.Count;
    IrTypeTable types = module.Types;

    // 1. Identify ABI-pinned functions whose parameter ownership must stay fixed
    //    (closure targets, interface vtable targets, and module entry/init/test/shutdown functions).
    bool[] pinned = CollectPinnedFunctions(module);

    // 2. Build direct call graph and compute Tarjan SCCs (callees before callers).
    List<int>[] callees = BuildDirectCallGraph(module);
    List<List<int>> sccs = ComputeTarjanSccs(n, callees);

    // 3. Initialize mustBeOwned[fn][p].
    //    Candidates (non-pinned, Owned, IsRcManaged || PassByConstPtr) start optimistic (false).
    //    All other parameters stay fixed (true).
    var mustBeOwned = new bool[n][];
    var isCandidate = new bool[n][];
    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      int pCount = fn.Parameters.Length;
      mustBeOwned[f] = new bool[pCount];
      isCandidate[f] = new bool[pCount];

      for (int p = 0; p < pCount; p++) {
        IrParam param = fn.Parameters[p];
        IrType pType = types.GetType(param.Type);
        bool candidate = !pinned[f]
            && param.Ownership == IrParamOwnership.Owned
            && (pType.IsRcManaged || pType.PassByConstPtr);
        isCandidate[f][p] = candidate;
        mustBeOwned[f][p] = !candidate;
      }
    }

    // 4. Solve each SCC in reverse topological order (callees before callers).
    var paramFlowCache = new ParamOriginFlow?[n];
    foreach (List<int> scc in sccs) {
      bool changed = true;
      while (changed) {
        changed = false;
        foreach (int fIdx in scc) {
          IrFunction fn = module.Functions[fIdx];
          if (!HasAnyCandidate(isCandidate[fIdx], mustBeOwned[fIdx])) {
            continue;
          }

          ParamOriginFlow flow = paramFlowCache[fIdx] ??= ParamOriginFlow.Compute(fn);
          if (AnalyzeFunctionOwnershipNeeds(module, fn, flow, mustBeOwned)) {
            changed = true;
          }
        }
      }
    }

    // 5. Collect flipped (fnIdx, pIdx) parameters and update function signatures.
    var flipped = new bool[n][];
    bool anyFlipped = false;
    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      int pCount = fn.Parameters.Length;
      flipped[f] = new bool[pCount];

      bool fnChanged = false;
      for (int p = 0; p < pCount; p++) {
        if (isCandidate[f][p] && !mustBeOwned[f][p]) {
          flipped[f][p] = true;
          fnChanged = true;
          anyFlipped = true;
        }
      }

      if (fnChanged) {
        var newParams = ImmutableArray.CreateBuilder<IrParam>(pCount);
        for (int p = 0; p < pCount; p++) {
          IrParam oldParam = fn.Parameters[p];
          newParams.Add(flipped[f][p]
              ? oldParam with { Ownership = IrParamOwnership.Borrowed }
              : oldParam);
        }

        var updatedFn = new IrFunction(
            fn.Id,
            fn.Name,
            newParams.MoveToImmutable(),
            fn.ReturnType,
            fn.ModuleStateEffects) {
          Source = fn.Source,
        };
        updatedFn.Slots.AddRange(fn.Slots);
        updatedFn.Temps.AddRange(fn.Temps);
        updatedFn.Blocks.AddRange(fn.Blocks);
        module.Functions[f] = updatedFn;
      }
    }

    if (!anyFlipped) {
      return module;
    }

    // 6. Rewrite callee bodies for flipped RC-managed parameters (remove entry-ref RcDec / restore moved entry ref).
    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      for (int p = 0; p < fn.Parameters.Length; p++) {
        if (flipped[f][p] && types.GetType(fn.Parameters[p].Type).IsRcManaged) {
          RewriteCalleeForBorrowedParam(module, fn, p, flipped);
        }
      }
    }

    // 7. Rewrite all direct call sites passing RC-managed arguments to newly @borrowed parameters.
    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
        continue;
      }

      RewriteCallerDirectCalls(module, fn, flipped);
    }

    return module;
  }

  private static bool[] CollectPinnedFunctions(IrModule module) {
    int n = module.Functions.Count;
    var pinned = new bool[n];

    void Pin(IrFuncId? id) {
      if (id is { } fid && (uint) fid.Index < (uint) n) {
        pinned[fid.Index] = true;
      }
    }

    Pin(module.EntryFuncId);
    Pin(module.TestSetupFuncId);
    Pin(module.ShutdownFuncId);
    foreach (IrFuncId initId in module.InitFuncIds) {
      Pin(initId);
    }

    foreach (IrTestEntry test in module.Tests) {
      Pin(test.FuncId);
    }

    foreach (IrVTable vt in module.VTables) {
      foreach (IrFuncId mId in vt.MethodFuncIds) {
        Pin(mId);
      }

      if (!vt.PropertyGetterFuncIds.IsDefault) {
        foreach (IrFuncId gId in vt.PropertyGetterFuncIds) {
          Pin(gId);
        }
      }

      if (!vt.PropertySetterFuncIds.IsDefault) {
        foreach (IrFuncId? sId in vt.PropertySetterFuncIds) {
          Pin(sId);
        }
      }

      Pin(vt.DropFuncId);
      Pin(vt.CloneFuncId);
      Pin(vt.EqFuncId);
      Pin(vt.ToStrFuncId);
    }

    foreach (IrFunction fn in module.Functions) {
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          if (instr is ClosureMake cm) {
            Pin(cm.Function);
          }
        }
      }
    }

    return pinned;
  }

  private static List<int>[] BuildDirectCallGraph(IrModule module) {
    int n = module.Functions.Count;
    var callees = new List<int>[n];
    for (int i = 0; i < n; i++) {
      var set = new HashSet<int>();
      foreach (IrBasicBlock block in module.Functions[i].Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          if (instr is CallDirect cd && (uint) cd.Callee.Index < (uint) n) {
            set.Add(cd.Callee.Index);
          }
        }
      }

      callees[i] = [.. set];
    }

    return callees;
  }

  private static List<List<int>> ComputeTarjanSccs(int n, List<int>[] callees) {
    int[] index = new int[n];
    int[] lowlink = new int[n];
    bool[] onStack = new bool[n];
    Array.Fill(index, -1);

    var tarjanStack = new Stack<int>();
    var callStack = new Stack<(int Node, int EdgeIndex)>();
    var sccs = new List<List<int>>();
    int nextIndex = 0;

    for (int start = 0; start < n; start++) {
      if (index[start] != -1) {
        continue;
      }

      index[start] = lowlink[start] = nextIndex++;
      onStack[start] = true;
      tarjanStack.Push(start);
      callStack.Push((start, 0));

      while (callStack.Count > 0) {
        (int v, int edgeIdx) = callStack.Pop();
        List<int> edges = callees[v];

        if (edgeIdx < edges.Count) {
          callStack.Push((v, edgeIdx + 1));
          int w = edges[edgeIdx];
          if (index[w] == -1) {
            index[w] = lowlink[w] = nextIndex++;
            onStack[w] = true;
            tarjanStack.Push(w);
            callStack.Push((w, 0));
          } else if (onStack[w] && index[w] < lowlink[v]) {
            lowlink[v] = index[w];
          }
        } else {
          if (lowlink[v] == index[v]) {
            var component = new List<int>();
            while (true) {
              int w = tarjanStack.Pop();
              onStack[w] = false;
              component.Add(w);
              if (w == v) {
                break;
              }
            }

            sccs.Add(component);
          }

          if (callStack.Count > 0) {
            int parent = callStack.Peek().Node;
            if (lowlink[v] < lowlink[parent]) {
              lowlink[parent] = lowlink[v];
            }
          }
        }
      }
    }

    return sccs;
  }

  private static bool HasAnyCandidate(bool[] isCandidate, bool[] mustBeOwned) {
    for (int p = 0; p < isCandidate.Length; p++) {
      if (isCandidate[p] && !mustBeOwned[p]) {
        return true;
      }
    }

    return false;
  }

  /// <summary>
  /// Tracks direct value aliasing of function parameters through <see cref="Copy"/>,
  /// <see cref="Move"/>, <see cref="StoreSlot"/>, and <see cref="LoadSlot"/>.
  /// </summary>
  private sealed class ParamOriginFlow {
    public required HashSet<int>[] TempOrigins { get; init; }
    public required HashSet<int>[] SlotOrigins { get; init; }
    public required HashSet<int> AddressTakenOrAppendedSlots { get; init; }

    public static ParamOriginFlow Compute(IrFunction fn) {
      int tCount = fn.Temps.Count;
      int sCount = fn.Slots.Count;
      var tempOrigins = new HashSet<int>[tCount];
      var slotOrigins = new HashSet<int>[sCount];
      var addrOrAppended = new HashSet<int>();

      for (int i = 0; i < tCount; i++) {
        tempOrigins[i] = [];
      }

      for (int i = 0; i < sCount; i++) {
        slotOrigins[i] = [];
      }

      void AddOperandOriginTo(IrOperand op, HashSet<int> target, ref bool changed) {
        if (op.IsParam) {
          if (target.Add(op.Index)) {
            changed = true;
          }
        } else if (op.IsTemp && (uint) op.Index < (uint) tCount) {
          foreach (int p in tempOrigins[op.Index]) {
            if (target.Add(p)) {
              changed = true;
            }
          }
        }
      }

      bool changed = true;
      while (changed) {
        changed = false;
        foreach (IrBasicBlock block in fn.Blocks) {
          foreach (IrInstruction instr in block.Instructions) {
            switch (instr) {
              case Copy cp:
                AddOperandOriginTo(cp.Source, tempOrigins[cp.Dest.Index], ref changed);
                break;

              case Move mv:
                AddOperandOriginTo(mv.Source, tempOrigins[mv.Dest.Index], ref changed);
                break;

              case StoreSlot ss:
                AddOperandOriginTo(ss.Value, slotOrigins[ss.Slot.Index], ref changed);
                break;

              case LoadSlot ls:
                foreach (int p in slotOrigins[ls.Slot.Index]) {
                  if (tempOrigins[ls.Dest.Index].Add(p)) {
                    changed = true;
                  }
                }
                break;

              case AddrLocal al:
                addrOrAppended.Add(al.Slot.Index);
                break;

              case StrAppendSlot sas:
                addrOrAppended.Add(sas.Slot.Index);
                break;
            }
          }
        }
      }

      return new ParamOriginFlow {
        TempOrigins = tempOrigins,
        SlotOrigins = slotOrigins,
        AddressTakenOrAppendedSlots = addrOrAppended,
      };
    }

    public bool MarkEscaping(IrOperand op, bool[] fnMustBeOwned) {
      bool changed = false;
      if (op.IsParam) {
        if (!fnMustBeOwned[op.Index]) {
          fnMustBeOwned[op.Index] = true;
          changed = true;
        }
      } else if (op.IsTemp && (uint) op.Index < (uint) TempOrigins.Length) {
        foreach (int p in TempOrigins[op.Index]) {
          if (!fnMustBeOwned[p]) {
            fnMustBeOwned[p] = true;
            changed = true;
          }
        }
      }

      return changed;
    }
  }

  private static bool AnalyzeFunctionOwnershipNeeds(
      IrModule module,
      IrFunction fn,
      ParamOriginFlow flow,
      bool[][] mustBeOwned) {
    bool[] fnOwned = mustBeOwned[fn.Id.Index];
    bool changed = false;

    // Any parameter stored into an address-taken or StrAppendSlot local slot stays @owned.
    foreach (int sIdx in flow.AddressTakenOrAppendedSlots) {
      foreach (int p in flow.SlotOrigins[sIdx]) {
        if (!fnOwned[p]) {
          fnOwned[p] = true;
          changed = true;
        }
      }
    }

    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        switch (instr) {
          case StorePtr sp:
            changed |= flow.MarkEscaping(sp.Value, fnOwned);
            break;

          case CellSet cs:
            changed |= flow.MarkEscaping(cs.Value, fnOwned);
            break;

          case StructNew sn:
            foreach (IrOperand f in sn.Fields) {
              changed |= flow.MarkEscaping(f, fnOwned);
            }
            break;

          case TupleNew tn:
            foreach (IrOperand f in tn.Fields) {
              changed |= flow.MarkEscaping(f, fnOwned);
            }
            break;

          case UnionNew un:
            foreach (IrOperand f in un.Fields) {
              changed |= flow.MarkEscaping(f, fnOwned);
            }
            break;

          case Reuse r:
            foreach (IrOperand f in r.Fields) {
              changed |= flow.MarkEscaping(f, fnOwned);
            }
            break;

          case IfaceBox ib:
            changed |= flow.MarkEscaping(ib.Value, fnOwned);
            break;

          case CellNew cn:
            changed |= flow.MarkEscaping(cn.InitialValue, fnOwned);
            break;

          case EnvNew en:
            foreach (IrOperand cap in en.Captures) {
              changed |= flow.MarkEscaping(cap, fnOwned);
            }
            break;

          case ClosureMake cm when cm.Env is { } envOp:
            changed |= flow.MarkEscaping(envOp, fnOwned);
            break;

          case VecNew vn:
            foreach (IrOperand el in vn.Elements) {
              changed |= flow.MarkEscaping(el, fnOwned);
            }
            break;

          case VecPush vp:
            changed |= flow.MarkEscaping(vp.Value, fnOwned);
            break;

          case MapNew mn:
            foreach ((IrOperand k, IrOperand v) in mn.Entries) {
              changed |= flow.MarkEscaping(k, fnOwned);
              changed |= flow.MarkEscaping(v, fnOwned);
            }
            break;

          case MapSet ms:
            changed |= flow.MarkEscaping(ms.Key, fnOwned);
            changed |= flow.MarkEscaping(ms.Value, fnOwned);
            break;

          case SetNew sn:
            foreach (IrOperand el in sn.Elements) {
              changed |= flow.MarkEscaping(el, fnOwned);
            }
            break;

          case SetAdd sa:
            changed |= flow.MarkEscaping(sa.Value, fnOwned);
            break;

          case PoolAdd pa:
            changed |= flow.MarkEscaping(pa.Value, fnOwned);
            break;

          case Reset r:
            changed |= flow.MarkEscaping(r.Value, fnOwned);
            break;

          case CallDirect cd: {
              bool[] calleeOwned = mustBeOwned[cd.Callee.Index];
              IrFunction callee = module.Functions[cd.Callee.Index];
              for (int a = 0; a < cd.Arguments.Length && a < callee.Parameters.Length; a++) {
                if (callee.Parameters[a].Ownership == IrParamOwnership.Owned && calleeOwned[a]) {
                  changed |= flow.MarkEscaping(cd.Arguments[a], fnOwned);
                }
              }
              break;
            }

          case CallClosure cc: {
              IrTypeId closTypeId = IrPassHelpers.GetOperandTypeId(fn, cc.Closure);
              if (module.Types.TryGetType(closTypeId, out IrType? ctObj) && ctObj is IrClosureType ct) {
                for (int a = 0; a < cc.Arguments.Length && a < ct.Parameters.Length; a++) {
                  if (ct.Parameters[a].Ownership == IrParamOwnership.Owned) {
                    changed |= flow.MarkEscaping(cc.Arguments[a], fnOwned);
                  }
                }
              }
              break;
            }

          case CallIface ci: {
              IrTypeId recvTypeId = IrPassHelpers.GetOperandTypeId(fn, ci.Receiver);
              if (module.Types.TryGetType(recvTypeId, out IrType? recvType)) {
                IrInterfaceType? iface = ci.IsMutating
                    ? (recvType is IrPtrType pt && module.Types.TryGetType(pt.TargetType, out IrType? t) ? t as IrInterfaceType : null)
                    : recvType as IrInterfaceType;
                if (iface is not null && (uint) ci.MethodIndex < (uint) iface.Methods.Length) {
                  IrInterfaceMethod method = iface.Methods[ci.MethodIndex];
                  for (int a = 0; a < ci.Arguments.Length && a < method.Parameters.Length; a++) {
                    if (method.Parameters[a].Ownership == IrParamOwnership.Owned) {
                      changed |= flow.MarkEscaping(ci.Arguments[a], fnOwned);
                    }
                  }
                }
              }
              break;
            }
        }
      }

      if (block.Terminator is Ret retTerm) {
        changed |= flow.MarkEscaping(retTerm.Value, fnOwned);
      }
    }

    return changed;
  }

  // ---------------------------------------------------------------------------
  // Callee rewrite: adjust entry-ref balance from 1 -> 0 for a flipped param
  // ---------------------------------------------------------------------------

  private static void RewriteCalleeForBorrowedParam(
      IrModule module,
      IrFunction fn,
      int pIdx,
      bool[][] flipped) {
    IrCfg cfg = IrCfg.Build(fn);
    if (cfg.BlockCount == 0) {
      return;
    }

    IrOperand paramOp = IrOperand.FromParam(pIdx);

    // Forward balance simulation using the PRE-flip entry balance (1) and PRE-flip CallDirect ownerships.
    var entryBal = new int?[cfg.BlockCount];
    entryBal[0] = 1;
    var worklist = new Queue<int>();
    worklist.Enqueue(0);

    var deleteDecs = new HashSet<(int Block, int Instr)>();
    var insertIncBefore = new HashSet<(int Block, int Instr)>();
    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();

    while (worklist.Count > 0) {
      int b = worklist.Dequeue();
      if (!cfg.Reachable[b] || entryBal[b] is not { } startBal) {
        continue;
      }

      int bal = startBal;
      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction instr = instrs[i];
        if (instr is RcInc ri && ri.Value == paramOp) {
          bal++;
          continue;
        }

        if (instr is RcDec rd && rd.Value == paramOp) {
          if (bal == 1) {
            deleteDecs.Add((b, i));
          }

          if (bal > 0) {
            bal--;
          }

          continue;
        }

        int consumedCount = CountPreFlipConsumesOfParam(module, fn, instr, paramOp, flipped, consuming, borrowing);
        for (int c = 0; c < consumedCount; c++) {
          if (bal == 1) {
            insertIncBefore.Add((b, i));
          }

          if (bal > 0) {
            bal--;
          }
        }
      }

      foreach (int succ in cfg.Succs[b]) {
        if (!cfg.Reachable[succ]) {
          continue;
        }

        if (entryBal[succ] is null) {
          entryBal[succ] = bal;
          worklist.Enqueue(succ);
        }
      }
    }

    // Apply edits per block in reverse instruction order so indices stay valid.
    for (int b = 0; b < fn.Blocks.Count; b++) {
      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = instrs.Count - 1; i >= 0; i--) {
        if (deleteDecs.Contains((b, i))) {
          instrs.RemoveAt(i);
        } else if (insertIncBefore.Contains((b, i))) {
          instrs.Insert(i, new RcInc(paramOp, instrs[i].Span));
        }
      }
    }
  }

  private static int CountPreFlipConsumesOfParam(
      IrModule module,
      IrFunction fn,
      IrInstruction instr,
      IrOperand paramOp,
      bool[][] flipped,
      List<IrOperand> consuming,
      List<IrOperand> borrowing) {
    if (instr is CallDirect cd) {
      IrFunction callee = module.Functions[cd.Callee.Index];
      int count = 0;
      for (int a = 0; a < cd.Arguments.Length && a < callee.Parameters.Length; a++) {
        if (cd.Arguments[a] != paramOp) {
          continue;
        }

        bool wasOwned = callee.Parameters[a].Ownership == IrParamOwnership.Owned
            || flipped[cd.Callee.Index][a];
        if (wasOwned) {
          count++;
        }
      }

      return count;
    }

    consuming.Clear();
    borrowing.Clear();
    RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
    int c = 0;
    foreach (IrOperand op in consuming) {
      if (op == paramOp) {
        c++;
      }
    }

    return c;
  }

  // ---------------------------------------------------------------------------
  // Caller rewrite: eliminate redundant RcInc or insert RcDec after CallDirect
  // ---------------------------------------------------------------------------

  private static void RewriteCallerDirectCalls(
      IrModule module,
      IrFunction fn,
      bool[][] flipped) {
    IrTypeTable types = module.Types;
    IrCfg cfg = IrCfg.Build(fn);
    if (cfg.BlockCount == 0) {
      return;
    }

    // Quick check: does this function even call any function with a flipped RC param?
    bool hasRelevantCall = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is CallDirect cd && HasFlippedRcArg(module, cd, flipped)) {
          hasRelevantCall = true;
          break;
        }
      }

      if (hasRelevantCall) {
        break;
      }
    }

    if (!hasRelevantCall) {
      return;
    }

    // Track exact entry balances per block (using POST-flip param ownership for `fn`,
    // and rewriting calls in forward order so balances remain exact throughout).
    var entryParamBal = new int[cfg.BlockCount][];
    var entryTempBal = new Dictionary<int, int>[cfg.BlockCount];
    var visited = new bool[cfg.BlockCount];

    var initParamBal = new int[fn.Parameters.Length];
    for (int p = 0; p < fn.Parameters.Length; p++) {
      IrParam param = fn.Parameters[p];
      if (param.Ownership == IrParamOwnership.Owned && types.GetType(param.Type).IsRcManaged) {
        initParamBal[p] = 1;
      }
    }

    entryParamBal[0] = initParamBal;
    entryTempBal[0] = [];
    visited[0] = true;

    var consuming = new List<IrOperand>();
    var borrowing = new List<IrOperand>();

    // Walk blocks in RPO so dominators (and temp definitions) are visited first.
    foreach (int b in cfg.Rpo) {
      if (!visited[b]) {
        continue;
      }

      IrBasicBlock block = fn.Blocks[b];
      List<IrInstruction> instrs = block.Instructions;
      int[] paramBal = (int[]) entryParamBal[b].Clone();
      var tempBal = new Dictionary<int, int>(entryTempBal[b]);

      int i = 0;
      while (i < instrs.Count) {
        IrInstruction instr = instrs[i];

        // Skip over atomic drop/overwrite/move idioms cleanly.
        if (instr is LoadSlot owLoad
            && types.GetType(fn.Slots[owLoad.Slot.Index].Type).IsRcManaged
            && i + 2 < instrs.Count
            && instrs[i + 1] is StoreSlot owStore && owStore.Slot == owLoad.Slot
            && instrs[i + 2] is RcDec owDec && owDec.Value.IsTemp && owDec.Value.Index == owLoad.Dest.Index) {
          DecBalance(fn, types, owStore.Value, paramBal, tempBal);
          tempBal[owLoad.Dest.Index] = 0;
          i += 3;
          continue;
        }

        if (instr is LoadSlot dropLoad
            && types.GetType(fn.Slots[dropLoad.Slot.Index].Type).IsRcManaged
            && i + 1 < instrs.Count
            && instrs[i + 1] is RcDec slotDec && slotDec.Value.IsTemp && slotDec.Value.Index == dropLoad.Dest.Index) {
          tempBal[dropLoad.Dest.Index] = 0;
          i += 2;
          continue;
        }

        if (instr is LoadSlot moveLoad
            && types.GetType(fn.Slots[moveLoad.Slot.Index].Type).IsRcManaged
            && i + 1 < instrs.Count
            && instrs[i + 1] is Move slotMove && slotMove.Source.IsTemp && slotMove.Source.Index == moveLoad.Dest.Index) {
          tempBal[moveLoad.Dest.Index] = 0;
          tempBal[slotMove.Dest.Index] = 1;
          i += 2;
          continue;
        }

        if (instr is LoadPtr owPtrLoad
            && types.GetType(fn.Temps[owPtrLoad.Dest.Index].Type).IsRcManaged
            && i + 2 < instrs.Count
            && instrs[i + 1] is StorePtr owPtrStore && owPtrStore.Ptr == owPtrLoad.Ptr
            && instrs[i + 2] is RcDec owPtrDec && owPtrDec.Value.IsTemp && owPtrDec.Value.Index == owPtrLoad.Dest.Index) {
          DecBalance(fn, types, owPtrStore.Value, paramBal, tempBal);
          tempBal[owPtrLoad.Dest.Index] = 0;
          i += 3;
          continue;
        }

        if (instr is CellGet owCellGet
            && types.GetType(fn.Temps[owCellGet.Dest.Index].Type).IsRcManaged
            && i + 2 < instrs.Count
            && instrs[i + 1] is CellSet owCellSet && owCellSet.Cell == owCellGet.Cell
            && instrs[i + 2] is RcDec owCellDec && owCellDec.Value.IsTemp && owCellDec.Value.Index == owCellGet.Dest.Index) {
          DecBalance(fn, types, owCellSet.Value, paramBal, tempBal);
          tempBal[owCellGet.Dest.Index] = 0;
          i += 3;
          continue;
        }

        if (instr is RcInc ri) {
          IncBalance(fn, types, ri.Value, paramBal, tempBal);
          i++;
          continue;
        }

        if (instr is RcDec rd) {
          DecBalance(fn, types, rd.Value, paramBal, tempBal);
          i++;
          continue;
        }

        if (instr is CallDirect cd && HasFlippedRcArg(module, cd, flipped)) {
          IrFunction callee = module.Functions[cd.Callee.Index];
          var flippedCounts = new Dictionary<IrOperand, int>();
          var stillOwnedCounts = new Dictionary<IrOperand, int>();
          var argOrder = new List<IrOperand>();

          for (int a = 0; a < cd.Arguments.Length && a < callee.Parameters.Length; a++) {
            IrOperand arg = cd.Arguments[a];
            if (!IrPassHelpers.IsOperandRcManaged(fn, types, arg)) {
              continue;
            }

            if (flipped[cd.Callee.Index][a]) {
              if (!flippedCounts.ContainsKey(arg)) {
                argOrder.Add(arg);
              }

              flippedCounts[arg] = flippedCounts.GetValueOrDefault(arg) + 1;
            } else if (callee.Parameters[a].Ownership == IrParamOwnership.Owned) {
              stillOwnedCounts[arg] = stillOwnedCounts.GetValueOrDefault(arg) + 1;
            }
          }

          var postCallDecs = new List<IrOperand>();
          foreach (IrOperand arg in argOrder) {
            int kFlipped = flippedCounts[arg];
            int kStillOwned = stillOwnedCounts.GetValueOrDefault(arg);
            int curBal = GetBalance(arg, paramBal, tempBal);
            bool isCallerBorrowedParam = arg.IsParam && fn.Parameters[arg.Index].Ownership == IrParamOwnership.Borrowed;
            int minKeep = kStillOwned + (isCallerBorrowedParam ? 0 : 1);
            int maxDeletable = Math.Min(kFlipped, Math.Max(0, curBal - minKeep));

            int deleted = 0;
            if (maxDeletable > 0) {
              deleted = DeletePrecedingRcIncs(module, fn, instrs, ref i, arg, maxDeletable, consuming, borrowing);
              for (int d = 0; d < deleted; d++) {
                DecBalance(fn, types, arg, paramBal, tempBal);
              }
            }

            int needDrop = kFlipped - deleted;
            bool skipDropOnNever = callee.ReturnType == types.Never && cfg.PanicOnly[b];
            if (!skipDropOnNever) {
              for (int d = 0; d < needDrop; d++) {
                postCallDecs.Add(arg);
              }
            }
          }

          // Account for arguments that remain @owned.
          for (int a = 0; a < cd.Arguments.Length && a < callee.Parameters.Length; a++) {
            if (callee.Parameters[a].Ownership == IrParamOwnership.Owned) {
              DecBalance(fn, types, cd.Arguments[a], paramBal, tempBal);
            }
          }

          if (cd.Dest is { } destId && types.GetType(fn.Temps[destId.Index].Type).IsRcManaged) {
            tempBal[destId.Index] = 1;
          }

          // Insert any needed post-call RcDecs right after CallDirect.
          foreach (IrOperand dropArg in postCallDecs) {
            instrs.Insert(++i, new RcDec(dropArg, cd.Span));
            DecBalance(fn, types, dropArg, paramBal, tempBal);
          }

          i++;
          continue;
        }

        consuming.Clear();
        borrowing.Clear();
        RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
        foreach (IrOperand op in consuming) {
          DecBalance(fn, types, op, paramBal, tempBal);
        }

        if (instr.DefinedTemp is { } defId && types.GetType(fn.Temps[defId.Index].Type).IsRcManaged) {
          tempBal[defId.Index] = RcInsertPass.IsReadOrProjection(instr) ? 0 : 1;
        }

        i++;
      }

      foreach (int succ in cfg.Succs[b]) {
        if (!cfg.Reachable[succ] || visited[succ]) {
          continue;
        }

        entryParamBal[succ] = (int[]) paramBal.Clone();
        entryTempBal[succ] = new Dictionary<int, int>(tempBal);
        visited[succ] = true;
      }
    }
  }

  private static bool HasFlippedRcArg(IrModule module, CallDirect cd, bool[][] flipped) {
    bool[] calleeFlipped = flipped[cd.Callee.Index];
    IrFunction callee = module.Functions[cd.Callee.Index];
    for (int a = 0; a < cd.Arguments.Length && a < calleeFlipped.Length; a++) {
      if (calleeFlipped[a] && module.Types.GetType(callee.Parameters[a].Type).IsRcManaged) {
        return true;
      }
    }

    return false;
  }

  private static int DeletePrecedingRcIncs(
      IrModule module,
      IrFunction fn,
      List<IrInstruction> instrs,
      ref int callIdx,
      IrOperand arg,
      int maxDeletable,
      List<IrOperand> tmpConsuming,
      List<IrOperand> tmpBorrowing) {
    int deleted = 0;
    for (int k = callIdx - 1; k >= 0 && deleted < maxDeletable; k--) {
      IrInstruction cur = instrs[k];
      if (cur is RcInc ri && ri.Value == arg) {
        // Never delete the defining RcInc immediately after a ReadOrProjection for `arg`.
        if (arg.IsTemp
            && k > 0
            && instrs[k - 1].DefinedTemp is { } prevDef
            && prevDef.Index == arg.Index
            && RcInsertPass.IsReadOrProjection(instrs[k - 1])) {
          break;
        }

        instrs.RemoveAt(k);
        callIdx--;
        deleted++;
        continue;
      }

      if (cur is RcDec rd && rd.Value == arg) {
        break;
      }

      if (cur is Move mv && mv.Source == arg) {
        break;
      }

      tmpConsuming.Clear();
      tmpBorrowing.Clear();
      RcInsertPass.ClassifyInstructionRcOperands(module, fn, cur, tmpConsuming, tmpBorrowing);
      if (tmpConsuming.Contains(arg)) {
        break;
      }
    }

    return deleted;
  }

  private static int GetBalance(IrOperand op, int[] paramBal, Dictionary<int, int> tempBal) =>
      op.IsParam ? paramBal[op.Index] : tempBal.GetValueOrDefault(op.Index, 0);

  private static void IncBalance(IrFunction fn, IrTypeTable types, IrOperand op, int[] paramBal, Dictionary<int, int> tempBal) {
    if (!IrPassHelpers.IsOperandRcManaged(fn, types, op)) {
      return;
    }

    if (op.IsParam) {
      paramBal[op.Index]++;
    } else if (op.IsTemp) {
      tempBal[op.Index] = tempBal.GetValueOrDefault(op.Index, 0) + 1;
    }
  }

  private static void DecBalance(IrFunction fn, IrTypeTable types, IrOperand op, int[] paramBal, Dictionary<int, int> tempBal) {
    if (!IrPassHelpers.IsOperandRcManaged(fn, types, op)) {
      return;
    }

    if (op.IsParam) {
      if (paramBal[op.Index] > 0) {
        paramBal[op.Index]--;
      }
    } else if (op.IsTemp) {
      int cur = tempBal.GetValueOrDefault(op.Index, 0);
      if (cur > 0) {
        tempBal[op.Index] = cur - 1;
      }
    }
  }
}
