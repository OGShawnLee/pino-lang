using Pino.Compiler.Text;

namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pass 2f — Forward must-be-unique dataflow, inter-procedural <c>@mut</c> uniqueness propagation,
/// loop-invariant guarded-preheader <see cref="EnsureUnique"/> hoisting, and redundant
/// <see cref="EnsureUnique"/> elision (<c>056-re-ir-design</c> §3.2, §4.4).
/// </summary>
/// <remarks>
/// Freshly created local CoW collections (<see cref="VecNew"/>, <see cref="VecWithCap"/>,
/// <see cref="MapNew"/>, <see cref="SetNew"/>, <see cref="PoolNew"/>, <see cref="MapKeys"/>,
/// <see cref="MapValues"/>, <see cref="PoolHandles"/>, <see cref="IfaceBox"/>) start
/// <c>Unique</c>, transition to <c>MaybeShared</c> on any <see cref="RcInc"/>, aliasing copy, or
/// escape, and allow eliding <see cref="EnsureUnique"/> while <c>Unique</c>. Also propagates
/// uniqueness across direct <c>@mut</c> calls that preserve uniqueness, avoids false poisoning on
/// element/field subobject stores, and hoists loop-invariant <see cref="EnsureUnique"/> checks into
/// loop-entry-guarded preheaders so zero-trip loops never prematurely detach shared containers.
/// </remarks>
public static class UniquenessPass {
  private enum UniqueLattice : byte {
    Bottom = 0,
    Unique = 1,
    MaybeShared = 2,
  }

  private enum TargetKind : byte {
    Slot,
    MutParam,
  }

  private readonly record struct UniqueTarget(TargetKind Kind, int Index);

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
    if (module.Stage < IrPassStage.PostRcStep1 || module.Functions.Count == 0) {
      return module;
    }

    int n = module.Functions.Count;
    bool[] strictlyReadOnly = IrPassHelpers.ComputeStrictlyReadOnlyFunctions(module);
    bool[] pinned = CollectPinnedFunctions(module);
    bool[][] preservesMutUnique = ComputePreservesMutUnique(module);

    // Order SCCs top-down (callers before callees) so inter-procedural @mut uniqueness flows
    // cleanly along acyclic call chains in a single pass.
    List<int>[] callees = BuildDirectCallGraph(module);
    List<List<int>> sccs = GraphAlgorithms.StronglyConnectedComponents(callees, out _);
    var isRecursive = new bool[n];
    foreach (List<int> scc in sccs) {
      if (scc.Count > 1) {
        foreach (int f in scc) {
          isRecursive[f] = true;
        }
      } else {
        int f = scc[0];
        if (callees[f].Contains(f)) {
          isRecursive[f] = true;
        }
      }
    }

    var callSiteCount = new int[n];
    var interprocMutUnique = new UniqueLattice[n][];
    for (int f = 0; f < n; f++) {
      interprocMutUnique[f] = new UniqueLattice[module.Functions[f].Parameters.Length];
    }

    // Walk SCCs in reverse Tarjan order (callers before callees).
    for (int sIdx = sccs.Count - 1; sIdx >= 0; sIdx--) {
      foreach (int fIdx in sccs[sIdx]) {
        IrFunction fn = module.Functions[fIdx];
        if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
          continue;
        }

        bool[]? entryUniqueParams = null;
        if (!pinned[fIdx] && callSiteCount[fIdx] > 0) {
          int pCount = fn.Parameters.Length;
          if (!isRecursive[fIdx]) {
            entryUniqueParams = new bool[pCount];
            for (int p = 0; p < pCount; p++) {
              entryUniqueParams[p] = interprocMutUnique[fIdx][p] == UniqueLattice.Unique;
            }
          } else if (sccs[sIdx].Count == 1) {
            // Self-recursive induction: if every external call passes a Unique container for @mut param `p`,
            // `fn` preserves `p`'s uniqueness, and every self-call passes `p` directly without aliasing,
            // then `p` is guaranteed Unique on every recursive entry too (e.g., quicksort).
            PointerAliasInfo selfAliases = PointerAliasInfo.Analyze(fn);
            ComputeLoadOrigins(fn, selfAliases, out Dictionary<int, int> selfTempSlot, out Dictionary<int, int> selfTempParam);
            for (int p = 0; p < pCount; p++) {
              if (interprocMutUnique[fIdx][p] == UniqueLattice.Unique
                  && preservesMutUnique[fIdx][p]
                  && AllSelfCallsForwardMutParamDirectly(fn, p, selfAliases, selfTempSlot, selfTempParam)) {
                entryUniqueParams ??= new bool[pCount];
                entryUniqueParams[p] = true;
              }
            }
          }
        }

        OptimizeFunction(
            module,
            fn,
            strictlyReadOnly,
            preservesMutUnique,
            entryUniqueParams,
            pinned,
            isRecursive,
            callSiteCount,
            interprocMutUnique);
      }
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

  /// <summary>
  /// Greatest fixed point over direct calls computing <c>preservesMutUnique[fn][p]</c>:
  /// <see langword="true"/> when <c>@mut</c> CoW-container parameter <c>p</c> cannot be aliased,
  /// incremented, replaced with a potentially shared value, or escaped by <c>fn</c>.
  /// </summary>
  private static bool[][] ComputePreservesMutUnique(IrModule module) {
    int n = module.Functions.Count;
    IrTypeTable types = module.Types;
    var preserves = new bool[n][];
    var aliasesPerFn = new PointerAliasInfo[n];

    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      int pCount = fn.Parameters.Length;
      preserves[f] = new bool[pCount];
      PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);
      aliasesPerFn[f] = aliases;

      for (int p = 0; p < pCount; p++) {
        IrParam param = fn.Parameters[p];
        preserves[f][p] = param.Ownership == IrParamOwnership.Mut
            && types.GetType(param.Type) is IrPtrType pt
            && types.GetType(pt.TargetType).IsCoWContainer;
      }

      ComputeLoadOrigins(fn, aliases, out _, out Dictionary<int, int> tempFromMutParam);
      bool[] isDerivedSubobject = ComputeDerivedSubobjectPointers(fn);
      var consuming = new List<IrOperand>();
      var borrowing = new List<IrOperand>();

      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case RcInc ri when ri.Value.IsTemp && tempFromMutParam.TryGetValue(ri.Value.Index, out int rp):
              preserves[f][rp] = false;
              break;

            case StorePtr sp:
              if (TryGetDirectMutParam(sp.Ptr, aliases, out int spParam)) {
                preserves[f][spParam] = false;
              } else if (!(sp.Ptr.IsTemp && isDerivedSubobject[sp.Ptr.Index])) {
                MarkAliasedMutParamsFalse(sp.Ptr, aliases, preserves[f]);
              }
              break;

            case CallClosure cc:
              foreach (IrOperand arg in cc.Arguments) {
                MarkAliasedMutParamsFalse(arg, aliases, preserves[f]);
                if (arg.IsTemp && tempFromMutParam.TryGetValue(arg.Index, out int cp)) {
                  preserves[f][cp] = false;
                }
              }
              break;

            case CallIface ci:
              MarkAliasedMutParamsFalse(ci.Receiver, aliases, preserves[f]);
              foreach (IrOperand arg in ci.Arguments) {
                MarkAliasedMutParamsFalse(arg, aliases, preserves[f]);
                if (arg.IsTemp && tempFromMutParam.TryGetValue(arg.Index, out int ip)) {
                  preserves[f][ip] = false;
                }
              }
              break;

            case CallRuntime crt when !crt.Op.IsPureMath():
              foreach (IrOperand arg in crt.Arguments) {
                if (types.GetType(IrPassHelpers.GetOperandTypeId(fn, arg)).Kind == IrTypeKind.Ptr) {
                  MarkAliasedMutParamsFalse(arg, aliases, preserves[f]);
                }
              }
              break;

            default:
              // Any consuming use of a temp loaded from @mut param `p` may retain an extra reference.
              consuming.Clear();
              borrowing.Clear();
              RcInsertPass.ClassifyInstructionRcOperands(module, fn, instr, consuming, borrowing);
              foreach (IrOperand cOp in consuming) {
                if (cOp.IsTemp && tempFromMutParam.TryGetValue(cOp.Index, out int mp)) {
                  preserves[f][mp] = false;
                }
              }
              break;
          }
        }

        if (block.Terminator is Ret ret && ret.Value.IsTemp && tempFromMutParam.TryGetValue(ret.Value.Index, out int retMp)) {
          preserves[f][retMp] = false;
        }
      }
    }

    bool changed = true;
    while (changed) {
      changed = false;
      for (int f = 0; f < n; f++) {
        IrFunction fn = module.Functions[f];
        PointerAliasInfo aliases = aliasesPerFn[f];
        bool[] isDerivedSubobject = ComputeDerivedSubobjectPointers(fn);
        foreach (IrBasicBlock block in fn.Blocks) {
          foreach (IrInstruction instr in block.Instructions) {
            if (instr is not CallDirect cd) {
              continue;
            }

            int calleeIdx = cd.Callee.Index;
            bool[] calleePreserves = preserves[calleeIdx];
            IrFunction callee = module.Functions[calleeIdx];
            for (int a = 0; a < cd.Arguments.Length && a < callee.Parameters.Length; a++) {
              IrOperand arg = cd.Arguments[a];
              if (callee.Parameters[a].Ownership == IrParamOwnership.Mut) {
                if (TryGetDirectMutParam(arg, aliases, out int mp)) {
                  if (!calleePreserves[a] && preserves[f][mp]) {
                    preserves[f][mp] = false;
                    changed = true;
                  }
                } else if (!(arg.IsTemp && isDerivedSubobject[arg.Index])) {
                  changed |= MarkAliasedMutParamsFalse(arg, aliases, preserves[f]);
                }
              }
            }
          }
        }
      }
    }

    return preserves;
  }

  private static bool MarkAliasedMutParamsFalse(IrOperand op, PointerAliasInfo aliases, bool[] flags) {
    bool changed = false;
    if (op.IsParam && (uint) op.Index < (uint) flags.Length) {
      if (flags[op.Index]) {
        flags[op.Index] = false;
        changed = true;
      }

      return changed;
    }

    if (op.IsTemp && aliases.PtrToMutParams.TryGetValue(op.Index, out HashSet<int>? set)) {
      foreach (int p in set) {
        if ((uint) p < (uint) flags.Length && flags[p]) {
          flags[p] = false;
          changed = true;
        }
      }
    }

    return changed;
  }

  private static bool[] ComputeDerivedSubobjectPointers(IrFunction fn) {
    var derived = new bool[fn.Temps.Count];
    bool changed = true;
    while (changed) {
      changed = false;
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case FieldAddr fa:
              if (!derived[fa.Dest.Index]) {
                derived[fa.Dest.Index] = true;
                changed = true;
              }
              break;

            case VecElemAddr va:
              if (!derived[va.Dest.Index]) {
                derived[va.Dest.Index] = true;
                changed = true;
              }
              break;

            case MapElemAddr ma:
              if (!derived[ma.Dest.Index]) {
                derived[ma.Dest.Index] = true;
                changed = true;
              }
              break;

            case PoolElemAddr pa:
              if (!derived[pa.Dest.Index]) {
                derived[pa.Dest.Index] = true;
                changed = true;
              }
              break;

            case IfaceFieldAddr ia:
              if (!derived[ia.Dest.Index]) {
                derived[ia.Dest.Index] = true;
                changed = true;
              }
              break;

            case CellAddr ca:
              if (!derived[ca.Dest.Index]) {
                derived[ca.Dest.Index] = true;
                changed = true;
              }
              break;

            case Copy cp when cp.Source.IsTemp:
              if (derived[cp.Source.Index] && !derived[cp.Dest.Index]) {
                derived[cp.Dest.Index] = true;
                changed = true;
              }
              break;

            case Move mv when mv.Source.IsTemp:
              if (derived[mv.Source.Index] && !derived[mv.Dest.Index]) {
                derived[mv.Dest.Index] = true;
                changed = true;
              }
              break;
          }
        }
      }
    }

    return derived;
  }

  private static void OptimizeFunction(
      IrModule module,
      IrFunction fn,
      bool[] strictlyReadOnly,
      bool[][] preservesMutUnique,
      bool[]? entryUniqueParams,
      bool[] pinned,
      bool[] isRecursive,
      int[] callSiteCount,
      UniqueLattice[][] interprocMutUnique) {
    bool hasEnsureUnique = false;
    bool hasSwap = false;
    bool hasDirectCall = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is EnsureUnique) {
          hasEnsureUnique = true;
        } else if (instr is VecSwap) {
          hasSwap = true;
        } else if (instr is CallDirect) {
          hasDirectCall = true;
        }
      }
    }

    if (!hasEnsureUnique && !hasSwap && !hasDirectCall) {
      return;
    }

    IrCfg cfg = IrCfg.Build(fn);
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);
    bool[] isDerivedSubobject = ComputeDerivedSubobjectPointers(fn);
    ComputeLoadOrigins(fn, aliases, out Dictionary<int, int> tempFromSlot, out Dictionary<int, int> tempFromMutParam);

    // 1. Run initial uniqueness dataflow.
    BlockUniqueState?[] entryStates = SolveDataflow(
        module,
        fn,
        cfg,
        aliases,
        isDerivedSubobject,
        tempFromSlot,
        tempFromMutParam,
        strictlyReadOnly,
        preservesMutUnique,
        entryUniqueParams);

    // 2. Hoist loop-invariant EnsureUnique checks out of natural loops into guarded preheaders
    //    when a target is MaybeShared entering a loop, never poisoned in the loop, and unconditionally
    //    mutated on every loop iteration (guarded by loop condition so 0-trip loops never detach).
    if (hasEnsureUnique && HoistLoopInvariantEnsureUnique(
            module,
            fn,
            cfg,
            aliases,
            isDerivedSubobject,
            tempFromSlot,
            tempFromMutParam,
            strictlyReadOnly,
            preservesMutUnique,
            entryStates)) {
      cfg = IrCfg.Build(fn);
      aliases = PointerAliasInfo.Analyze(fn);
      isDerivedSubobject = ComputeDerivedSubobjectPointers(fn);
      ComputeLoadOrigins(fn, aliases, out tempFromSlot, out tempFromMutParam);
      entryStates = SolveDataflow(
          module,
          fn,
          cfg,
          aliases,
          isDerivedSubobject,
          tempFromSlot,
          tempFromMutParam,
          strictlyReadOnly,
          preservesMutUnique,
          entryUniqueParams);
    }

    // 3. Final replay pass: elide redundant EnsureUnique and record call-site uniqueness facts.
    foreach (int b in cfg.Rpo) {
      if (entryStates[b] is null) {
        continue;
      }

      BlockUniqueState state = entryStates[b]!.Clone();
      TransferBlock(
          module,
          fn,
          fn.Blocks[b],
          state,
          aliases,
          isDerivedSubobject,
          tempFromSlot,
          tempFromMutParam,
          strictlyReadOnly,
          preservesMutUnique,
          elide: true,
          recordCalls: true,
          pinned: pinned,
          isRecursive: isRecursive,
          callSiteCount: callSiteCount,
          interprocMutUnique: interprocMutUnique);
    }
  }

  private static BlockUniqueState?[] SolveDataflow(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobject,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam,
      bool[] strictlyReadOnly,
      bool[][] preservesMutUnique,
      bool[]? entryUniqueParams) {
    int slotCount = fn.Slots.Count;
    int paramCount = fn.Parameters.Length;
    int tempCount = fn.Temps.Count;

    var entryStates = new BlockUniqueState?[cfg.BlockCount];
    var initSlots = new UniqueLattice[slotCount];
    var initMutParams = new UniqueLattice[paramCount];
    var initTemps = new UniqueLattice[tempCount];
    for (int p = 0; p < paramCount; p++) {
      initMutParams[p] = entryUniqueParams is not null && entryUniqueParams[p]
          ? UniqueLattice.Unique
          : UniqueLattice.MaybeShared;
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
      TransferBlock(
          module,
          fn,
          fn.Blocks[b],
          state,
          aliases,
          isDerivedSubobject,
          tempFromSlot,
          tempFromMutParam,
          strictlyReadOnly,
          preservesMutUnique,
          elide: false,
          recordCalls: false,
          pinned: null,
          isRecursive: null,
          callSiteCount: null,
          interprocMutUnique: null);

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

    return entryStates;
  }

  // ---------------------------------------------------------------------------
  // Loop-invariant EnsureUnique hoisting (with loop-entry guard for 0-trip safety)
  // ---------------------------------------------------------------------------

  private static bool HoistLoopInvariantEnsureUnique(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobject,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam,
      bool[] strictlyReadOnly,
      bool[][] preservesMutUnique,
      BlockUniqueState?[] entryStates) {
    List<IrNaturalLoop> loops = cfg.ComputeNaturalLoops();
    if (loops.Count == 0) {
      return false;
    }

    // Process outermost loops first so hoisting out of an outer loop covers nested loops too.
    loops.Sort(static (a, b) => b.Body.Count.CompareTo(a.Body.Count));

    IrTypeTable types = module.Types;
    bool anyHoisted = false;
    var hoistedHeaders = new HashSet<int>();

    foreach (IrNaturalLoop loop in loops) {
      int header = loop.Header;
      if (header == 0 || !cfg.Reachable[header] || entryStates[header] is null || !hoistedHeaders.Add(header)) {
        continue;
      }

      // Collect all non-loop predecessors entering `header`.
      var entryPreds = new List<int>();
      foreach (int p in cfg.Preds[header]) {
        if (cfg.Reachable[p] && !loop.Body.Contains(p)) {
          entryPreds.Add(p);
        }
      }

      if (entryPreds.Count == 0) {
        continue;
      }

      // Collect candidate EnsureUnique targets inside the loop that are NOT already Unique at header entry.
      var candidates = new List<(UniqueTarget Target, SourceSpan Span)>();
      var seenTargets = new HashSet<UniqueTarget>();
      foreach (int b in loop.Body) {
        if (!cfg.Reachable[b] || cfg.PanicOnly[b]) {
          continue;
        }

        foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
          if (instr is not EnsureUnique eu) {
            continue;
          }

          if (TryResolveCoWTarget(fn, types, eu.PlacePtr, aliases, out UniqueTarget target)
              && GetTargetState(entryStates[header]!, target) != UniqueLattice.Unique
              && seenTargets.Add(target)) {
            // For local slots, only hoist when the slot has no InitFlagSlot and is definitely stored before header.
            if (target.Kind == TargetKind.Slot
                && (fn.Slots[target.Index].InitFlagSlot is not null
                    || !IsSlotStoredDominatingBlock(fn, cfg, target.Index, header))) {
              continue;
            }

            candidates.Add((target, eu.Span));
          }
        }
      }

      if (candidates.Count == 0) {
        continue;
      }

      IrBasicBlock headerBlock = fn.Blocks[header];
      bool headerIsGuardedBrIf = TryAnalyzePureLoopHeader(fn, types, cfg, loop, out int bodyBlock, out int exitBlock);

      var unconditionalHoist = new List<(UniqueTarget Target, SourceSpan Span)>();
      var guardedHoist = new List<(UniqueTarget Target, SourceSpan Span)>();

      foreach ((UniqueTarget target, SourceSpan span) in candidates) {
        if (!IsTargetNeverPoisonedInLoop(
                module,
                fn,
                cfg,
                loop,
                target,
                aliases,
                isDerivedSubobject,
                tempFromSlot,
                tempFromMutParam,
                strictlyReadOnly,
                preservesMutUnique)) {
          continue;
        }

        if (BlockUnconditionallyEnsuresTarget(fn, types, cfg, loop, header, target, aliases)) {
          unconditionalHoist.Add((target, span));
        } else if (headerIsGuardedBrIf
            && BlockUnconditionallyEnsuresTarget(fn, types, cfg, loop, bodyBlock, target, aliases)) {
          guardedHoist.Add((target, span));
        }
      }

      if (unconditionalHoist.Count == 0 && guardedHoist.Count == 0) {
        continue;
      }

      if (unconditionalHoist.Count > 0) {
        // Every non-panic path from `header` executes EnsureUnique: hoist directly into a plain preheader.
        IrBasicBlock preheader = fn.AddBlock();
        foreach ((UniqueTarget target, SourceSpan span) in unconditionalHoist) {
          EmitEnsureUniqueForTarget(fn, types, preheader, target, span);
        }

        preheader.Terminator = new Br(headerBlock.Id);
        foreach (int ep in entryPreds) {
          RetargetTerminator(fn.Blocks[ep], headerBlock.Id, preheader.Id);
        }

        anyHoisted = true;
      } else if (guardedHoist.Count > 0) {
        // Header is a pure pointer-free `br_if cond, bbBody, bbExit` and every iteration unconditionally
        // runs EnsureUnique(target): emit a loop-entry-guarded preheader that skips EnsureUnique on 0-trip loops!
        IrBasicBlock preGuard = fn.AddBlock();
        IrBasicBlock bbDetach = fn.AddBlock();
        ClonePureHeaderGuard(fn, headerBlock, preGuard, bbDetach.Id, fn.Blocks[exitBlock].Id);

        foreach ((UniqueTarget target, SourceSpan span) in guardedHoist) {
          EmitEnsureUniqueForTarget(fn, types, bbDetach, target, span);
        }

        bbDetach.Terminator = new Br(headerBlock.Id);
        foreach (int ep in entryPreds) {
          RetargetTerminator(fn.Blocks[ep], headerBlock.Id, preGuard.Id);
        }

        anyHoisted = true;
      }
    }

    return anyHoisted;
  }

  private static bool IsTargetNeverPoisonedInLoop(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      IrNaturalLoop loop,
      UniqueTarget target,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobject,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam,
      bool[] strictlyReadOnly,
      bool[][] preservesMutUnique) {
    // Test whether starting every block in `loop.Body` with `target = Unique` ever transitions `target`
    // to non-Unique (MaybeShared or Bottom) inside any reachable non-panic block of the loop.
    var seed = new BlockUniqueState {
      Slots = new UniqueLattice[fn.Slots.Count],
      MutParams = new UniqueLattice[fn.Parameters.Length],
      Temps = new UniqueLattice[fn.Temps.Count],
    };
    Array.Fill(seed.Slots, UniqueLattice.MaybeShared);
    Array.Fill(seed.MutParams, UniqueLattice.MaybeShared);
    Array.Fill(seed.Temps, UniqueLattice.MaybeShared);
    SetTargetState(seed, target, UniqueLattice.Unique);

    foreach (int b in loop.Body) {
      if (!cfg.Reachable[b] || cfg.PanicOnly[b]) {
        continue;
      }

      BlockUniqueState probe = seed.Clone();
      TransferBlock(
          module,
          fn,
          fn.Blocks[b],
          probe,
          aliases,
          isDerivedSubobject,
          tempFromSlot,
          tempFromMutParam,
          strictlyReadOnly,
          preservesMutUnique,
          elide: false,
          recordCalls: false,
          pinned: null,
          isRecursive: null,
          callSiteCount: null,
          interprocMutUnique: null);

      if (GetTargetState(probe, target) != UniqueLattice.Unique) {
        return false;
      }
    }

    return true;
  }

  /// <summary>
  /// Returns <see langword="true"/> when EVERY non-panic path starting at <paramref name="startBlock"/>
  /// executes <see cref="EnsureUnique"/> on <paramref name="target"/> before returning to
  /// <c>loop.Header</c> or exiting <c>loop.Body</c>.
  /// </summary>
  private static bool BlockUnconditionallyEnsuresTarget(
      IrFunction fn,
      IrTypeTable types,
      IrCfg cfg,
      IrNaturalLoop loop,
      int startBlock,
      UniqueTarget target,
      PointerAliasInfo aliases) {
    var blockEnsures = new HashSet<int>();
    foreach (int b in loop.Body) {
      if (!cfg.Reachable[b] || cfg.PanicOnly[b]) {
        continue;
      }

      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        if (instr is EnsureUnique eu
            && TryResolveCoWTarget(fn, types, eu.PlacePtr, aliases, out UniqueTarget euTarget)
            && euTarget == target) {
          blockEnsures.Add(b);
          break;
        }
      }
    }

    if (blockEnsures.Contains(startBlock)) {
      return true;
    }

    // DFS over non-panic blocks inside `loop.Body` starting from `startBlock`;
    // fail if any path reaches `loop.Header`, leaves `loop.Body`, terminates in Ret/RetVoid, or cycles without ensuring.
    var visited = new HashSet<int>();
    var stack = new Stack<int>();
    visited.Add(startBlock);
    stack.Push(startBlock);

    while (stack.Count > 0) {
      int cur = stack.Pop();
      if (blockEnsures.Contains(cur)) {
        continue;
      }

      if (fn.Blocks[cur].Terminator is Ret or RetVoid or Unreachable) {
        return false;
      }

      bool anyNonPanicSucc = false;
      foreach (int s in cfg.Succs[cur]) {
        if (!cfg.Reachable[s] || cfg.PanicOnly[s]) {
          continue;
        }

        anyNonPanicSucc = true;
        if (s == loop.Header || !loop.Body.Contains(s)) {
          return false;
        }

        if (visited.Add(s)) {
          stack.Push(s);
        } else if (!blockEnsures.Contains(s)) {
          // Cycle inside loop body that doesn't pass through an ensuring block.
          return false;
        }
      }

      if (!anyNonPanicSucc) {
        return false;
      }
    }

    return true;
  }

  /// <summary>
  /// Checks whether <c>loop.Header</c> is a pure, pointer-free loop guard
  /// (<c>br_if cond, bbBody, bbExit</c>) that can be safely cloned into a guarded preheader
  /// without violating SSA dominance or RC invariants.
  /// </summary>
  private static bool TryAnalyzePureLoopHeader(
      IrFunction fn,
      IrTypeTable types,
      IrCfg cfg,
      IrNaturalLoop loop,
      out int bodyBlock,
      out int exitBlock) {
    bodyBlock = -1;
    exitBlock = -1;
    IrBasicBlock header = fn.Blocks[loop.Header];
    if (header.Terminator is not BrIf brIf || brIf.TrueTarget == brIf.FalseTarget) {
      return false;
    }

    int tIdx = brIf.TrueTarget.Index;
    int fIdx = brIf.FalseTarget.Index;
    if (loop.Body.Contains(tIdx) && !loop.Body.Contains(fIdx)) {
      bodyBlock = tIdx;
      exitBlock = fIdx;
    } else if (loop.Body.Contains(fIdx) && !loop.Body.Contains(tIdx)) {
      bodyBlock = fIdx;
      exitBlock = tIdx;
    } else {
      return false;
    }

    if (!cfg.Reachable[bodyBlock] || cfg.PanicOnly[bodyBlock]) {
      return false;
    }

    var headerDefinedTemps = new HashSet<int>();
    foreach (IrInstruction instr in header.Instructions) {
      switch (instr) {
        case ConstInt:
        case ConstFloat:
        case ConstBool:
        case ConstByte:
        case ConstRune:
        case ConstEnum:
        case LoadSlot ls when !types.GetType(fn.Slots[ls.Slot.Index].Type).IsRcManaged:
        case Cmp:
        case Add:
        case Sub:
        case Mul:
        case Neg:
        case Not:
        case Copy cp when !IrPassHelpers.IsOperandRcManaged(fn, types, cp.Source):
          if (instr.DefinedTemp is { } d) {
            if (types.GetType(fn.Temps[d.Index].Type).IsRcManaged) {
              return false;
            }

            headerDefinedTemps.Add(d.Index);
          }
          break;

        default:
          return false;
      }
    }

    // Ensure no temp defined in `header` is used outside `loop.Body` (e.g. in `exitBlock`),
    // because bypassing `header` on the 0-trip preheader edge would break dominance for that use.
    if (headerDefinedTemps.Count > 0) {
      var readOps = new List<IrOperand>();
      for (int b = 0; b < cfg.BlockCount; b++) {
        if (!cfg.Reachable[b] || loop.Body.Contains(b)) {
          continue;
        }

        IrBasicBlock blk = fn.Blocks[b];
        foreach (IrInstruction instr in blk.Instructions) {
          readOps.Clear();
          instr.CollectReadOperands(readOps);
          foreach (IrOperand op in readOps) {
            if (op.IsTemp && headerDefinedTemps.Contains(op.Index)) {
              return false;
            }
          }
        }

        if (blk.Terminator is { } term) {
          readOps.Clear();
          term.CollectReadOperands(readOps);
          foreach (IrOperand op in readOps) {
            if (op.IsTemp && headerDefinedTemps.Contains(op.Index)) {
              return false;
            }
          }
        }
      }
    }

    return true;
  }

  private static void ClonePureHeaderGuard(
      IrFunction fn,
      IrBasicBlock header,
      IrBasicBlock preGuard,
      IrBlockId detachTarget,
      IrBlockId exitTarget) {
    var tempMap = new Dictionary<int, IrOperand>();

    IrOperand Remap(IrOperand op) =>
        op.IsTemp && tempMap.TryGetValue(op.Index, out IrOperand mapped) ? mapped : op;

    foreach (IrInstruction instr in header.Instructions) {
      IrTempId oldDest = instr.DefinedTemp!.Value;
      IrTempId newDest = fn.AddTemp(fn.Temps[oldDest.Index].Type);
      tempMap[oldDest.Index] = IrOperand.FromTemp(newDest);

      IrInstruction cloned = instr switch {
        ConstInt ci => ci with { Dest = newDest },
        ConstFloat cf => cf with { Dest = newDest },
        ConstBool cb => cb with { Dest = newDest },
        ConstByte cb => cb with { Dest = newDest },
        ConstRune cr => cr with { Dest = newDest },
        ConstEnum ce => ce with { Dest = newDest },
        LoadSlot ls => ls with { Dest = newDest },
        Cmp cmp => cmp with { Dest = newDest, Left = Remap(cmp.Left), Right = Remap(cmp.Right) },
        Add add => add with { Dest = newDest, Left = Remap(add.Left), Right = Remap(add.Right) },
        Sub sub => sub with { Dest = newDest, Left = Remap(sub.Left), Right = Remap(sub.Right) },
        Mul mul => mul with { Dest = newDest, Left = Remap(mul.Left), Right = Remap(mul.Right) },
        Neg neg => neg with { Dest = newDest, Operand = Remap(neg.Operand) },
        Not not => not with { Dest = newDest, Operand = Remap(not.Operand) },
        Copy cp => cp with { Dest = newDest, Source = Remap(cp.Source) },
        _ => throw new InvalidOperationException($"Unexpected instruction in pure loop header: {instr.GetType().Name}"),
      };
      preGuard.Instructions.Add(cloned);
    }

    var origBr = (BrIf) header.Terminator!;
    bool bodyIsTrue = origBr.FalseTarget == exitTarget;
    preGuard.Terminator = new BrIf(
        Remap(origBr.Condition),
        bodyIsTrue ? detachTarget : exitTarget,
        bodyIsTrue ? exitTarget : detachTarget,
        origBr.Span);
  }

  private static void EmitEnsureUniqueForTarget(
      IrFunction fn,
      IrTypeTable types,
      IrBasicBlock targetBlock,
      UniqueTarget target,
      SourceSpan span) {
    if (target.Kind == TargetKind.MutParam) {
      targetBlock.Instructions.Add(new EnsureUnique(IrOperand.FromParam(target.Index), span));
    } else {
      IrSlotId slotId = new(target.Index);
      IrTempId ptrTmp = fn.AddTemp(types.GetPtr(fn.Slots[target.Index].Type));
      targetBlock.Instructions.Add(new AddrLocal(ptrTmp, slotId, span));
      targetBlock.Instructions.Add(new EnsureUnique(IrOperand.FromTemp(ptrTmp), span));
    }
  }

  private static void RetargetTerminator(IrBasicBlock block, IrBlockId oldTarget, IrBlockId newTarget) {
    block.Terminator = block.Terminator switch {
      Br br when br.Target == oldTarget => br with { Target = newTarget },
      BrIf brIf => brIf with {
        TrueTarget = brIf.TrueTarget == oldTarget ? newTarget : brIf.TrueTarget,
        FalseTarget = brIf.FalseTarget == oldTarget ? newTarget : brIf.FalseTarget,
      },
      Switch sw => sw with {
        Cases = [.. sw.Cases.Select(c => c.Target == oldTarget ? (c.CaseValue, newTarget) : c)],
        DefaultTarget = sw.DefaultTarget == oldTarget ? newTarget : sw.DefaultTarget,
      },
      var other => other,
    };
  }

  private static bool IsSlotStoredDominatingBlock(IrFunction fn, IrCfg cfg, int slotIdx, int targetBlock) {
    for (int b = 0; b < cfg.BlockCount; b++) {
      if (!cfg.Reachable[b] || !cfg.Dominates(b, targetBlock) || b == targetBlock) {
        continue;
      }

      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        if (instr is StoreSlot ss && ss.Slot.Index == slotIdx) {
          return true;
        }
      }
    }

    return false;
  }

  private static bool TryResolveCoWTarget(
      IrFunction fn,
      IrTypeTable types,
      IrOperand ptrOp,
      PointerAliasInfo aliases,
      out UniqueTarget target) {
    if (TryGetDirectSlot(ptrOp, aliases, out int sIdx)
        && types.GetType(fn.Slots[sIdx].Type).IsCoWContainer) {
      target = new UniqueTarget(TargetKind.Slot, sIdx);
      return true;
    }

    if (TryGetDirectMutParam(ptrOp, aliases, out int pIdx)
        && types.GetType(fn.Parameters[pIdx].Type) is IrPtrType pt
        && types.GetType(pt.TargetType).IsCoWContainer) {
      target = new UniqueTarget(TargetKind.MutParam, pIdx);
      return true;
    }

    target = default;
    return false;
  }

  private static UniqueLattice GetTargetState(BlockUniqueState state, UniqueTarget target) =>
      target.Kind == TargetKind.Slot ? state.Slots[target.Index] : state.MutParams[target.Index];

  private static void SetTargetState(BlockUniqueState state, UniqueTarget target, UniqueLattice val) {
    if (target.Kind == TargetKind.Slot) {
      state.Slots[target.Index] = val;
    } else {
      state.MutParams[target.Index] = val;
    }
  }

  // ---------------------------------------------------------------------------
  // Basic-block transfer function
  // ---------------------------------------------------------------------------

  private static void TransferBlock(
      IrModule module,
      IrFunction fn,
      IrBasicBlock block,
      BlockUniqueState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobject,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam,
      bool[] strictlyReadOnly,
      bool[][] preservesMutUnique,
      bool elide,
      bool recordCalls,
      bool[]? pinned,
      bool[]? isRecursive,
      int[]? callSiteCount,
      UniqueLattice[][]? interprocMutUnique) {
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
          } else if (!(sp.Ptr.IsTemp && isDerivedSubobject[sp.Ptr.Index])) {
            // Element/field writes via VecElemAddr/FieldAddr cannot replace or share the outer container.
            PoisonPointerAliases(sp.Ptr, state, aliases);
          }
          break;

        // Attach proofs only during final replay, never from a provisional loop entry.
        case VecSwap swap when elide:
          bool unique = TryResolveCoWTarget(fn, types, swap.VecPtr, aliases, out UniqueTarget target)
              && GetTargetState(state, target) == UniqueLattice.Unique;
          if (swap.KnownUnique != unique) {
            instrs[i] = swap with { KnownUnique = unique };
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
            int calleeIdx = cd.Callee.Index;
            IrFunction callee = module.Functions[calleeIdx];

            // Record inter-procedural @mut uniqueness summary BEFORE applying post-call effects
            // (skip self-calls so external callers establish the base case for self-recursive induction).
            if (recordCalls && pinned is not null && isRecursive is not null && callSiteCount is not null && interprocMutUnique is not null
                && !pinned[calleeIdx] && calleeIdx != fn.Id.Index) {
              callSiteCount[calleeIdx]++;
              UniqueLattice[] calleeEntry = interprocMutUnique[calleeIdx];
              for (int a = 0; a < cd.Arguments.Length && a < callee.Parameters.Length; a++) {
                IrParam cParam = callee.Parameters[a];
                if (cParam.Ownership != IrParamOwnership.Mut
                    || types.GetType(cParam.Type) is not IrPtrType cpt
                    || !types.GetType(cpt.TargetType).IsCoWContainer) {
                  continue;
                }

                UniqueLattice argState = UniqueLattice.MaybeShared;
                if (TryResolveCoWTarget(fn, types, cd.Arguments[a], aliases, out UniqueTarget argTarget)
                    && GetTargetState(state, argTarget) == UniqueLattice.Unique
                    && !OtherArgAliasesTarget(cd, a, argTarget, aliases, tempFromSlot, tempFromMutParam)) {
                  argState = UniqueLattice.Unique;
                }

                calleeEntry[a] = Join(calleeEntry[a], argState);
              }
            }

            bool isReadOnly = (uint) calleeIdx < (uint) strictlyReadOnly.Length && strictlyReadOnly[calleeIdx];
            bool[] calleePreserves = preservesMutUnique[calleeIdx];
            for (int a = 0; a < cd.Arguments.Length; a++) {
              IrOperand arg = cd.Arguments[a];
              bool preservedDirectMut = a < callee.Parameters.Length
                  && callee.Parameters[a].Ownership == IrParamOwnership.Mut
                  && calleePreserves[a]
                  && (TryGetDirectSlot(arg, aliases, out _) || TryGetDirectMutParam(arg, aliases, out _));

              if (!preservedDirectMut) {
                PoisonPointerAliases(arg, state, aliases);
              }

              if (!isReadOnly && arg.IsTemp) {
                // Only poison temp origins when passed by value (not preserved @mut pointer).
                if (!preservedDirectMut) {
                  PoisonTempOrigins(arg.Index, state, tempFromSlot, tempFromMutParam);
                }
              }
            }

            if (!isReadOnly && callee.ModuleStateEffects.WritesModuleState) {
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

  private static bool AllSelfCallsForwardMutParamDirectly(
      IrFunction fn,
      int pIdx,
      PointerAliasInfo aliases,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam) {
    var target = new UniqueTarget(TargetKind.MutParam, pIdx);
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is not CallDirect cd || cd.Callee != fn.Id) {
          continue;
        }

        if (pIdx >= cd.Arguments.Length
            || !TryGetDirectMutParam(cd.Arguments[pIdx], aliases, out int forwarded)
            || forwarded != pIdx
            || OtherArgAliasesTarget(cd, pIdx, target, aliases, tempFromSlot, tempFromMutParam)) {
          return false;
        }
      }
    }

    return true;
  }

  private static bool OtherArgAliasesTarget(
      CallDirect cd,
      int argIndex,
      UniqueTarget target,
      PointerAliasInfo aliases,
      Dictionary<int, int> tempFromSlot,
      Dictionary<int, int> tempFromMutParam) {
    for (int k = 0; k < cd.Arguments.Length; k++) {
      if (k == argIndex) {
        continue;
      }

      IrOperand other = cd.Arguments[k];
      if (target.Kind == TargetKind.Slot) {
        if (other.IsTemp) {
          if (tempFromSlot.TryGetValue(other.Index, out int s) && s == target.Index) {
            return true;
          }

          if (aliases.PtrToSlots.TryGetValue(other.Index, out HashSet<int>? ps) && ps.Contains(target.Index)) {
            return true;
          }
        }
      } else {
        if (other.IsParam && other.Index == target.Index) {
          return true;
        }

        if (other.IsTemp) {
          if (tempFromMutParam.TryGetValue(other.Index, out int p) && p == target.Index) {
            return true;
          }

          if (aliases.PtrToMutParams.TryGetValue(other.Index, out HashSet<int>? mp) && mp.Contains(target.Index)) {
            return true;
          }
        }
      }
    }

    return false;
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

            case Move mv when mv.Source.IsTemp:
              if (tempFromSlot.TryGetValue(mv.Source.Index, out int ms) && !tempFromSlot.ContainsKey(mv.Dest.Index)) {
                tempFromSlot[mv.Dest.Index] = ms;
                changed = true;
              }

              if (tempFromMutParam.TryGetValue(mv.Source.Index, out int mpIdx) && !tempFromMutParam.ContainsKey(mv.Dest.Index)) {
                tempFromMutParam[mv.Dest.Index] = mpIdx;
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
