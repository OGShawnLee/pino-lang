namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pass 2f — Forward must-be-unique dataflow and redundant <see cref="EnsureUnique"/> elision
/// (<c>056-re-ir-design</c> §3.2, §4.4).
/// </summary>
/// <remarks>
/// Freshly created local CoW collections (<see cref="VecNew"/>, <see cref="VecWithCap"/>,
/// <see cref="MapNew"/>, <see cref="SetNew"/>, <see cref="PoolNew"/>, <see cref="MapKeys"/>,
/// <see cref="MapValues"/>, <see cref="PoolHandles"/>, <see cref="IfaceBox"/>) start
/// <c>Unique</c>, transition to <c>MaybeShared</c> on any <see cref="RcInc"/>, aliasing copy, or
/// escape, and allow eliding <see cref="EnsureUnique"/> while <c>Unique</c>. Also elides repeated
/// <see cref="EnsureUnique"/> checks on an already-detached <c>@mut</c> container parameter while
/// no intervening copy or escaping call occurs.
/// </remarks>
public static class UniquenessPass {
  private enum UniqueLattice : byte {
    Bottom = 0,
    Unique = 1,
    MaybeShared = 2,
  }

  private sealed class BlockUniqueState {
    public required UniqueLattice[] Slots { get; init; }
    public required UniqueLattice[] MutParams { get; init; }
    public required UniqueLattice[] Temps { get; init; }

    public BlockUniqueState Clone() => new() {
      Slots = (UniqueLattice[]) Slots.Clone(),
      MutParams = (UniqueLattice[]) MutParams.Clone(),
      Temps = (UniqueLattice[]) Temps.Clone(),
    };
  }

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
    // Quick bailout if function contains no EnsureUnique instructions.
    bool hasEnsureUnique = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is EnsureUnique) {
          hasEnsureUnique = true;
          break;
        }
      }

      if (hasEnsureUnique) {
        break;
      }
    }

    if (!hasEnsureUnique) {
      return;
    }

    IrTypeTable types = module.Types;
    IrCfg cfg = IrCfg.Build(fn);
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);

    // Track flow-insensitive load origins: which local slot or @mut param each temp was loaded from
    // so an RcInc on a loaded temp immediately poisons its backing slot / @mut param to MaybeShared.
    ComputeLoadOrigins(fn, aliases, out Dictionary<int, int> tempFromSlot, out Dictionary<int, int> tempFromMutParam);

    int slotCount = fn.Slots.Count;
    int paramCount = fn.Parameters.Length;
    int tempCount = fn.Temps.Count;

    var entryStates = new BlockUniqueState?[cfg.BlockCount];
    var initSlots = new UniqueLattice[slotCount];
    var initMutParams = new UniqueLattice[paramCount];
    var initTemps = new UniqueLattice[tempCount];
    for (int p = 0; p < paramCount; p++) {
      initMutParams[p] = UniqueLattice.MaybeShared;
    }

    for (int t = 0; t < tempCount; t++) {
      initTemps[t] = UniqueLattice.MaybeShared;
    }

    entryStates[0] = new BlockUniqueState {
      Slots = initSlots,
      MutParams = initMutParams,
      Temps = initTemps,
    };

    var worklist = new Queue<int>();
    var inQueue = new bool[cfg.BlockCount];
    worklist.Enqueue(0);
    inQueue[0] = true;

    while (worklist.Count > 0) {
      int b = worklist.Dequeue();
      inQueue[b] = false;
      if (!cfg.Reachable[b] || entryStates[b] is null) {
        continue;
      }

      BlockUniqueState state = entryStates[b]!.Clone();
      TransferBlock(module, fn, fn.Blocks[b], state, aliases, tempFromSlot, tempFromMutParam, strictlyReadOnly, elide: false);

      foreach (int succ in cfg.Succs[b]) {
        if (!cfg.Reachable[succ]) {
          continue;
        }

        if (entryStates[succ] is null) {
          entryStates[succ] = state.Clone();
          if (!inQueue[succ]) {
            inQueue[succ] = true;
            worklist.Enqueue(succ);
          }
        } else if (JoinInto(entryStates[succ]!, state)) {
          if (!inQueue[succ]) {
            inQueue[succ] = true;
            worklist.Enqueue(succ);
          }
        }
      }
    }

    // Final replay pass: delete every EnsureUnique whose target is provably Unique.
    foreach (int b in cfg.Rpo) {
      if (entryStates[b] is null) {
        continue;
      }

      BlockUniqueState state = entryStates[b]!.Clone();
      TransferBlock(module, fn, fn.Blocks[b], state, aliases, tempFromSlot, tempFromMutParam, strictlyReadOnly, elide: true);
    }
  }

  private static void TransferBlock(
      IrModule module,
      IrFunction fn,
      IrBasicBlock block,
      BlockUniqueState state,
      PointerAliasInfo aliases,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam,
      bool[] strictlyReadOnly,
      bool elide) {
    IrTypeTable types = module.Types;
    List<IrInstruction> instrs = block.Instructions;
    List<int>? toDelete = elide ? [] : null;

    int i = 0;
    while (i < instrs.Count) {
      IrInstruction instr = instrs[i];

      // Recognize Idiom F: slot move `%raw = load $s; %t = move %raw` (preserves uniqueness without sharing).
      if (instr is LoadSlot moveLoad
          && i + 1 < instrs.Count
          && instrs[i + 1] is Move slotMove
          && slotMove.Source.IsTemp && slotMove.Source.Index == moveLoad.Dest.Index) {
        state.Temps[moveLoad.Dest.Index] = UniqueLattice.MaybeShared;
        state.Temps[slotMove.Dest.Index] = state.Slots[moveLoad.Slot.Index];
        state.Slots[moveLoad.Slot.Index] = UniqueLattice.Bottom;
        i += 2;
        continue;
      }

      // Recognize Idiom B: slot drop `%d = load $s; rc_dec %d`
      if (instr is LoadSlot dropLoad
          && i + 1 < instrs.Count
          && instrs[i + 1] is RcDec slotDec
          && slotDec.Value.IsTemp && slotDec.Value.Index == dropLoad.Dest.Index) {
        state.Slots[dropLoad.Slot.Index] = UniqueLattice.Bottom;
        i += 2;
        continue;
      }

      switch (instr) {
        case VecNew vn:
          state.Temps[vn.Dest.Index] = UniqueLattice.Unique;
          break;

        case StrBytes bytes:
          state.Temps[bytes.Dest.Index] = UniqueLattice.Unique;
          break;

        case VecWithCap vwc:
          state.Temps[vwc.Dest.Index] = UniqueLattice.Unique;
          break;

        case MapNew mn:
          state.Temps[mn.Dest.Index] = UniqueLattice.Unique;
          break;

        case SetNew sn:
          state.Temps[sn.Dest.Index] = UniqueLattice.Unique;
          break;

        case PoolNew pn:
          state.Temps[pn.Dest.Index] = UniqueLattice.Unique;
          break;

        case MapKeys mk:
          state.Temps[mk.Dest.Index] = UniqueLattice.Unique;
          break;

        case MapValues mv:
          state.Temps[mv.Dest.Index] = UniqueLattice.Unique;
          break;

        case PoolHandles ph:
          state.Temps[ph.Dest.Index] = UniqueLattice.Unique;
          break;

        case IfaceBox ib:
          state.Temps[ib.Dest.Index] = UniqueLattice.Unique;
          break;

        case Move mv:
          state.Temps[mv.Dest.Index] = GetOperandUnique(mv.Source, state);
          break;

        case Copy cp:
          state.Temps[cp.Dest.Index] = UniqueLattice.MaybeShared;
          break;

        case RcInc ri:
          if (ri.Value.IsTemp) {
            int tIdx = ri.Value.Index;
            state.Temps[tIdx] = UniqueLattice.MaybeShared;
            if (tempFromSlot.TryGetValue(tIdx, out int srcSlot)) {
              state.Slots[srcSlot] = UniqueLattice.MaybeShared;
            }

            if (tempFromMutParam.TryGetValue(tIdx, out int srcParam)) {
              state.MutParams[srcParam] = UniqueLattice.MaybeShared;
            }
          }
          break;

        case StoreSlot ss:
          state.Slots[ss.Slot.Index] = GetOperandUnique(ss.Value, state);
          break;

        case StorePtr sp:
          if (TryGetDirectSlot(sp.Ptr, aliases, out int directSlot)) {
            state.Slots[directSlot] = GetOperandUnique(sp.Value, state);
          } else if (TryGetDirectMutParam(sp.Ptr, aliases, out int directParam)) {
            state.MutParams[directParam] = GetOperandUnique(sp.Value, state);
          } else {
            PoisonPointerAliases(sp.Ptr, state, aliases);
          }
          break;

        case EnsureUnique eu: {
            if (TryGetDirectSlot(eu.PlacePtr, aliases, out int sIdx)
                && types.GetType(fn.Slots[sIdx].Type).IsCoWContainer) {
              if (state.Slots[sIdx] == UniqueLattice.Unique) {
                toDelete?.Add(i);
              } else {
                state.Slots[sIdx] = UniqueLattice.Unique;
              }
            } else if (TryGetDirectMutParam(eu.PlacePtr, aliases, out int pIdx)
                && types.GetType(fn.Parameters[pIdx].Type) is IrPtrType pt
                && types.GetType(pt.TargetType).IsCoWContainer) {
              if (state.MutParams[pIdx] == UniqueLattice.Unique) {
                toDelete?.Add(i);
              } else {
                state.MutParams[pIdx] = UniqueLattice.Unique;
              }
            }

            break;
          }

        case CallRuntime rt when rt.Op.IsPureMath():
          break;

        case CallDirect cd: {
            bool isReadOnly = (uint) cd.Callee.Index < (uint) strictlyReadOnly.Length && strictlyReadOnly[cd.Callee.Index];
            foreach (IrOperand arg in cd.Arguments) {
              PoisonPointerAliases(arg, state, aliases);
              if (!isReadOnly && arg.IsTemp) {
                PoisonTempOrigins(arg.Index, state, tempFromSlot, tempFromMutParam);
              }
            }

            if (!isReadOnly && module.Functions[cd.Callee.Index].ModuleStateEffects.WritesModuleState) {
              PoisonAllMutParams(state);
            }

            if (cd.Dest is { } cdDest) {
              state.Temps[cdDest.Index] = UniqueLattice.MaybeShared;
            }

            break;
          }

        case CallClosure cc:
          foreach (IrOperand arg in cc.Arguments) {
            PoisonPointerAliases(arg, state, aliases);
            if (arg.IsTemp) {
              PoisonTempOrigins(arg.Index, state, tempFromSlot, tempFromMutParam);
            }
          }

          PoisonAllMutParams(state);
          if (cc.Dest is { } ccDest) {
            state.Temps[ccDest.Index] = UniqueLattice.MaybeShared;
          }
          break;

        case CallIface ci:
          PoisonPointerAliases(ci.Receiver, state, aliases);
          foreach (IrOperand arg in ci.Arguments) {
            PoisonPointerAliases(arg, state, aliases);
            if (arg.IsTemp) {
              PoisonTempOrigins(arg.Index, state, tempFromSlot, tempFromMutParam);
            }
          }

          PoisonAllMutParams(state);
          if (ci.Dest is { } ciDest) {
            state.Temps[ciDest.Index] = UniqueLattice.MaybeShared;
          }
          break;

        default:
          if (instr.DefinedTemp is { } defId) {
            state.Temps[defId.Index] = UniqueLattice.MaybeShared;
          }
          break;
      }

      i++;
    }

    if (toDelete is { Count: > 0 }) {
      for (int k = toDelete.Count - 1; k >= 0; k--) {
        instrs.RemoveAt(toDelete[k]);
      }
    }
  }

  private static void ComputeLoadOrigins(
      IrFunction fn,
      PointerAliasInfo aliases,
      out Dictionary<int, int> tempFromSlot,
      out Dictionary<int, int> tempFromMutParam) {
    tempFromSlot = [];
    tempFromMutParam = [];

    bool changed = true;
    while (changed) {
      changed = false;
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case LoadSlot ls:
              if (!tempFromSlot.ContainsKey(ls.Dest.Index)) {
                tempFromSlot[ls.Dest.Index] = ls.Slot.Index;
                changed = true;
              }
              break;

            case LoadPtr lp:
              if (TryGetDirectSlot(lp.Ptr, aliases, out int s) && !tempFromSlot.ContainsKey(lp.Dest.Index)) {
                tempFromSlot[lp.Dest.Index] = s;
                changed = true;
              } else if (TryGetDirectMutParam(lp.Ptr, aliases, out int p) && !tempFromMutParam.ContainsKey(lp.Dest.Index)) {
                tempFromMutParam[lp.Dest.Index] = p;
                changed = true;
              }
              break;

            case Copy cp when cp.Source.IsTemp:
              if (tempFromSlot.TryGetValue(cp.Source.Index, out int cs) && !tempFromSlot.ContainsKey(cp.Dest.Index)) {
                tempFromSlot[cp.Dest.Index] = cs;
                changed = true;
              }

              if (tempFromMutParam.TryGetValue(cp.Source.Index, out int cpIdx) && !tempFromMutParam.ContainsKey(cp.Dest.Index)) {
                tempFromMutParam[cp.Dest.Index] = cpIdx;
                changed = true;
              }
              break;
          }
        }
      }
    }
  }

  private static bool TryGetDirectSlot(IrOperand ptrOp, PointerAliasInfo aliases, out int slotIdx) {
    if (ptrOp.IsTemp && aliases.PtrToDirectSlot.TryGetValue(ptrOp.Index, out slotIdx)) {
      return true;
    }

    slotIdx = -1;
    return false;
  }

  private static bool TryGetDirectMutParam(IrOperand ptrOp, PointerAliasInfo aliases, out int paramIdx) {
    if (ptrOp.IsParam) {
      paramIdx = ptrOp.Index;
      return true;
    }

    if (ptrOp.IsTemp && aliases.PtrToDirectMutParam.TryGetValue(ptrOp.Index, out paramIdx)) {
      return true;
    }

    paramIdx = -1;
    return false;
  }

  private static UniqueLattice GetOperandUnique(IrOperand op, BlockUniqueState state) =>
      op.IsTemp ? state.Temps[op.Index] : UniqueLattice.MaybeShared;

  private static void PoisonPointerAliases(IrOperand op, BlockUniqueState state, PointerAliasInfo aliases) {
    if (op.IsParam) {
      state.MutParams[op.Index] = UniqueLattice.MaybeShared;
      return;
    }

    if (!op.IsTemp) {
      return;
    }

    if (aliases.PtrToSlots.TryGetValue(op.Index, out HashSet<int>? slots)) {
      foreach (int s in slots) {
        state.Slots[s] = UniqueLattice.MaybeShared;
      }
    }

    if (aliases.PtrToMutParams.TryGetValue(op.Index, out HashSet<int>? mutParams)) {
      foreach (int p in mutParams) {
        state.MutParams[p] = UniqueLattice.MaybeShared;
      }
    }
  }

  private static void PoisonTempOrigins(
      int tempIdx,
      BlockUniqueState state,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam) {
    state.Temps[tempIdx] = UniqueLattice.MaybeShared;
    if (tempFromSlot.TryGetValue(tempIdx, out int s)) {
      state.Slots[s] = UniqueLattice.MaybeShared;
    }

    if (tempFromMutParam.TryGetValue(tempIdx, out int p)) {
      state.MutParams[p] = UniqueLattice.MaybeShared;
    }
  }

  private static void PoisonAllMutParams(BlockUniqueState state) {
    for (int p = 0; p < state.MutParams.Length; p++) {
      state.MutParams[p] = UniqueLattice.MaybeShared;
    }
  }

  private static bool JoinInto(BlockUniqueState target, BlockUniqueState incoming) {
    bool changed = false;
    for (int s = 0; s < target.Slots.Length; s++) {
      UniqueLattice joined = Join(target.Slots[s], incoming.Slots[s]);
      if (joined != target.Slots[s]) {
        target.Slots[s] = joined;
        changed = true;
      }
    }

    for (int p = 0; p < target.MutParams.Length; p++) {
      UniqueLattice joined = Join(target.MutParams[p], incoming.MutParams[p]);
      if (joined != target.MutParams[p]) {
        target.MutParams[p] = joined;
        changed = true;
      }
    }

    for (int t = 0; t < target.Temps.Length; t++) {
      UniqueLattice joined = Join(target.Temps[t], incoming.Temps[t]);
      if (joined != target.Temps[t]) {
        target.Temps[t] = joined;
        changed = true;
      }
    }

    return changed;
  }

  private static UniqueLattice Join(UniqueLattice a, UniqueLattice b) {
    if (a == UniqueLattice.Bottom) {
      return b;
    }

    if (b == UniqueLattice.Bottom) {
      return a;
    }

    return a == UniqueLattice.Unique && b == UniqueLattice.Unique
        ? UniqueLattice.Unique
        : UniqueLattice.MaybeShared;
  }
}
