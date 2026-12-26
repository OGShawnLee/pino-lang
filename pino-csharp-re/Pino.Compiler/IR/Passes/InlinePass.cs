using System.Collections.Immutable;

namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Pre-RC direct-callback devirtualization and small non-panicking function inlining pass.
/// </summary>
/// <remarks>
/// Runs an iterative fixpoint (up to 3 rounds) on <see cref="IrPassStage.PreRc"/> modules immediately
/// before <see cref="RcInsertPass"/>:
/// <list type="number">
///   <item>Devirtualizes <see cref="CallClosure"/> sites whose closure operand originates from a local
///         <see cref="ClosureMake"/> into <see cref="CallDirect"/> (prepending <c>Env</c> as
///         <c>Arguments[0]</c> only when non-null).</item>
///   <item>Inlines small, non-recursive, non-panicking <see cref="CallDirect"/> callees (preserving
///         exact panic backtrace frames by never inlining any callee that may panic, directly or
///         transitively, or invokes an unknown/panicking closure parameter).</item>
///   <item>Folds <see cref="EnvFieldGet"/> from inlined <see cref="EnvNew"/> environments and removes
///         dead <see cref="ClosureMake"/> / <see cref="EnvNew"/> instructions.</item>
/// </list>
/// </remarks>
public static class InlinePass {
  private const int MaxRounds = 3;
  private const int MaxInlineInstructions = 25;
  private const int MaxLoopInlineBlocks = 4;
  private const int MaxAcyclicInlineBlocks = 10;
  private const int MaxCallerInstructions = 600;
  private const int MaxInlinesPerCallerPerRound = 16;

  private sealed class CalleeSummary {
    public required int InstructionCount { get; init; }
    public required int BlockCount { get; init; }
    public required bool HasLoop { get; init; }
    public required int ReturnBlockCount { get; init; }
    public required bool HasUnsupportedInstr { get; init; }
    public required bool AlwaysCanPanic { get; set; }
    public required HashSet<int> ClosureParamCalls { get; init; }
    public required bool CallsClosureParamCallee { get; set; }
  }

  public static IrModule Run(IrModule module) {
    ArgumentNullException.ThrowIfNull(module);
    if (module.Stage != IrPassStage.PreRc || module.Functions.Count == 0) {
      return module;
    }

    HashSet<int> nonInlinableIds = CollectLifecycleFuncIds(module);

    for (int round = 0; round < MaxRounds; round++) {
      bool changed = false;
      changed |= DevirtualizeAllFunctions(module);
      changed |= InlineAllFunctions(module, nonInlinableIds);
      changed |= CleanupClosuresAndEnvs(module);

      if (!changed) {
        break;
      }
    }

    return module;
  }

  private static HashSet<int> CollectLifecycleFuncIds(IrModule module) {
    var ids = new HashSet<int>();
    if (module.EntryFuncId is { } entryId) {
      ids.Add(entryId.Index);
    }

    if (module.TestSetupFuncId is { } setupId) {
      ids.Add(setupId.Index);
    }

    if (module.ShutdownFuncId is { } shutdownId) {
      ids.Add(shutdownId.Index);
    }

    foreach (IrFuncId initId in module.InitFuncIds) {
      ids.Add(initId.Index);
    }

    foreach (IrTestEntry test in module.Tests) {
      ids.Add(test.FuncId.Index);
    }

    return ids;
  }

  // ---------------------------------------------------------------------------
  // 1. Direct-callback devirtualization: CallClosure(ClosureMake) -> CallDirect
  // ---------------------------------------------------------------------------

  private static bool DevirtualizeAllFunctions(IrModule module) {
    bool anyChanged = false;
    foreach (IrFunction fn in module.Functions) {
      if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
        continue;
      }

      if (DevirtualizeFunction(module, fn)) {
        anyChanged = true;
      }
    }

    return anyChanged;
  }

  private static bool DevirtualizeFunction(IrModule module, IrFunction fn) {
    bool hasCallClosure = false;
    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrInstruction instr in bb.Instructions) {
        if (instr is CallClosure) {
          hasCallClosure = true;
          break;
        }
      }

      if (hasCallClosure) {
        break;
      }
    }

    if (!hasCallClosure) {
      return false;
    }

    IrCfg cfg = IrCfg.Build(fn);
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);
    Dictionary<int, (ClosureMake Make, int DefBlock)> closureOrigin = ComputeClosureOrigins(module, fn, cfg, aliases);
    if (closureOrigin.Count == 0) {
      return false;
    }

    bool changed = false;
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        if (instrs[i] is not CallClosure cc || !cc.Closure.IsTemp) {
          continue;
        }

        if (!closureOrigin.TryGetValue(cc.Closure.Index, out (ClosureMake Make, int DefBlock) origin)) {
          continue;
        }

        if (!cfg.Dominates(origin.DefBlock, b)) {
          continue;
        }

        ClosureMake cm = origin.Make;
        if ((uint) cm.Function.Index >= (uint) module.Functions.Count) {
          continue;
        }

        IrFunction targetFn = module.Functions[cm.Function.Index];
        ImmutableArray<IrOperand> directArgs;
        if (cm.Env is { } envOp) {
          if (targetFn.Parameters.Length != cc.Arguments.Length + 1
              || module.Types.GetType(targetFn.Parameters[0].Type).Kind != IrTypeKind.Env) {
            continue;
          }

          var builder = ImmutableArray.CreateBuilder<IrOperand>(cc.Arguments.Length + 1);
          builder.Add(envOp);
          builder.AddRange(cc.Arguments);
          directArgs = builder.MoveToImmutable();
        } else {
          if (targetFn.Parameters.Length != cc.Arguments.Length) {
            continue;
          }

          directArgs = cc.Arguments;
        }

        instrs[i] = new CallDirect(cc.Dest, cm.Function, directArgs, cc.Span);
        changed = true;
      }
    }

    return changed;
  }

  private static Dictionary<int, (ClosureMake Make, int DefBlock)> ComputeClosureOrigins(
      IrModule module,
      IrFunction fn,
      IrCfg cfg,
      PointerAliasInfo aliases) {
    var tempOrigin = new Dictionary<int, (ClosureMake Make, int DefBlock)>();

    // Collect single-store non-address-taken closure slots and single-store immutable globals.
    var slotStoreCount = new int[fn.Slots.Count];
    var slotSingleStore = new (IrOperand Value, int Block)?[fn.Slots.Count];
    var globalStoreCount = new int[module.Globals.Count];
    var globalSingleStore = new (IrOperand Value, int Block)?[module.Globals.Count];
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        if (instr is ClosureMake cm) {
          tempOrigin[cm.Dest.Index] = (cm, b);
        } else if (instr is StoreSlot ss) {
          slotStoreCount[ss.Slot.Index]++;
          slotSingleStore[ss.Slot.Index] = (ss.Value, b);
        } else if (instr is StorePtr sp
            && sp.Ptr.IsTemp
            && aliases.PtrToDirectGlobal.TryGetValue(sp.Ptr.Index, out IrGlobalId gId)) {
          globalStoreCount[gId.Index]++;
          globalSingleStore[gId.Index] = (sp.Value, b);
        }
      }
    }

    if (tempOrigin.Count == 0) {
      return tempOrigin;
    }

    bool changed = true;
    while (changed) {
      changed = false;
      for (int b = 0; b < fn.Blocks.Count; b++) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
          switch (instr) {
            case Copy cp when cp.Source.IsTemp
                && tempOrigin.TryGetValue(cp.Source.Index, out (ClosureMake Make, int DefBlock) cpOrig)
                && !tempOrigin.ContainsKey(cp.Dest.Index):
              tempOrigin[cp.Dest.Index] = cpOrig;
              changed = true;
              break;

            case Move mv when mv.Source.IsTemp
                && tempOrigin.TryGetValue(mv.Source.Index, out (ClosureMake Make, int DefBlock) mvOrig)
                && !tempOrigin.ContainsKey(mv.Dest.Index):
              tempOrigin[mv.Dest.Index] = mvOrig;
              changed = true;
              break;

            case LoadSlot ls when !aliases.AddressTakenSlots.Contains(ls.Slot.Index)
                && slotStoreCount[ls.Slot.Index] == 1
                && slotSingleStore[ls.Slot.Index] is { } single
                && cfg.Dominates(single.Block, b)
                && single.Value.IsTemp
                && tempOrigin.TryGetValue(single.Value.Index, out (ClosureMake Make, int DefBlock) slotOrig)
                && !tempOrigin.ContainsKey(ls.Dest.Index):
              tempOrigin[ls.Dest.Index] = slotOrig;
              changed = true;
              break;

            case LoadPtr lp when lp.Ptr.IsTemp
                && aliases.PtrToDirectGlobal.TryGetValue(lp.Ptr.Index, out IrGlobalId gId)
                && !module.Globals[gId.Index].IsMutable
                && globalStoreCount[gId.Index] == 1
                && globalSingleStore[gId.Index] is { } gSingle
                && cfg.Dominates(gSingle.Block, b)
                && gSingle.Value.IsTemp
                && tempOrigin.TryGetValue(gSingle.Value.Index, out (ClosureMake Make, int DefBlock) gOrig)
                && !tempOrigin.ContainsKey(lp.Dest.Index):
              tempOrigin[lp.Dest.Index] = gOrig;
              changed = true;
              break;
          }
        }
      }
    }

    return tempOrigin;
  }

  // ---------------------------------------------------------------------------
  // 2. Small non-recursive, non-panicking CallDirect inlining
  // ---------------------------------------------------------------------------

  private static bool InlineAllFunctions(IrModule module, HashSet<int> nonInlinableIds) {
    int n = module.Functions.Count;
    bool[] isRecursive = ComputeRecursiveFunctions(module);
    CalleeSummary[] summaries = ComputeCalleeSummaries(module);

    bool anyChanged = false;
    for (int f = 0; f < n; f++) {
      IrFunction caller = module.Functions[f];
      if (module.ShutdownFuncId == caller.Id || caller.Blocks.Count == 0) {
        continue;
      }

      if (InlineIntoCaller(module, caller, nonInlinableIds, isRecursive, summaries)) {
        anyChanged = true;
      }
    }

    return anyChanged;
  }

  private static bool InlineIntoCaller(
      IrModule module,
      IrFunction caller,
      HashSet<int> nonInlinableIds,
      bool[] isRecursive,
      CalleeSummary[] summaries) {
    int callerInstrs = CountInstructions(caller);
    if (callerInstrs >= MaxCallerInstructions) {
      return false;
    }

    bool anyInlined = false;
    int inlinedCount = 0;

    while (inlinedCount < MaxInlinesPerCallerPerRound && callerInstrs < MaxCallerInstructions) {
      IrCfg cfg = IrCfg.Build(caller);
      PointerAliasInfo aliases = PointerAliasInfo.Analyze(caller);
      Dictionary<int, (ClosureMake Make, int DefBlock)>? closureOrigins = null;

      bool found = false;
      for (int b = 0; b < caller.Blocks.Count && !found; b++) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        List<IrInstruction> instrs = caller.Blocks[b].Instructions;
        for (int i = 0; i < instrs.Count; i++) {
          if (instrs[i] is not CallDirect cd) {
            continue;
          }

          int calleeIdx = cd.Callee.Index;
          if (calleeIdx == caller.Id.Index
              || nonInlinableIds.Contains(calleeIdx)
              || isRecursive[calleeIdx]) {
            continue;
          }

          IrFunction callee = module.Functions[calleeIdx];
          CalleeSummary summary = summaries[calleeIdx];
          if (!IsCalleeEligibleForSite(module, caller, b, cd, callee, summary, summaries, cfg, aliases, ref closureOrigins)) {
            continue;
          }

          InlineCallSite(caller, b, i, cd, callee, summary);
          callerInstrs += summary.InstructionCount;
          inlinedCount++;
          anyInlined = true;
          found = true;
          break;
        }
      }

      if (!found) {
        break;
      }
    }

    return anyInlined;
  }

  private static bool IsCalleeEligibleForSite(
      IrModule module,
      IrFunction caller,
      int callBlockIdx,
      CallDirect call,
      IrFunction callee,
      CalleeSummary summary,
      CalleeSummary[] allSummaries,
      IrCfg callerCfg,
      PointerAliasInfo callerAliases,
      ref Dictionary<int, (ClosureMake Make, int DefBlock)>? callerClosureOrigins) {
    if (callee.Blocks.Count == 0
        || summary.HasUnsupportedInstr
        || summary.ReturnBlockCount == 0
        || summary.AlwaysCanPanic
        || summary.CallsClosureParamCallee
        || callee.Parameters.Length != call.Arguments.Length) {
      return false;
    }

    if (summary.InstructionCount > MaxInlineInstructions) {
      return false;
    }

    int maxBlocks = summary.HasLoop ? MaxLoopInlineBlocks : MaxAcyclicInlineBlocks;
    if (summary.BlockCount > maxBlocks) {
      return false;
    }

    // If callee returns a value but the call site discarded Dest, skip when non-void.
    if (call.Dest is null && callee.ReturnType != module.Types.Void && callee.ReturnType != module.Types.Never) {
      return false;
    }

    // If callee invokes a closure parameter, only inline when this call site supplies a
    // statically known ClosureMake whose target function cannot panic!
    if (summary.ClosureParamCalls.Count > 0) {
      callerClosureOrigins ??= ComputeClosureOrigins(module, caller, callerCfg, callerAliases);
      foreach (int pIdx in summary.ClosureParamCalls) {
        if ((uint) pIdx >= (uint) call.Arguments.Length) {
          return false;
        }

        IrOperand arg = call.Arguments[pIdx];
        if (!arg.IsTemp
            || !callerClosureOrigins.TryGetValue(arg.Index, out (ClosureMake Make, int DefBlock) origin)
            || !callerCfg.Dominates(origin.DefBlock, callBlockIdx)) {
          return false;
        }

        int targetIdx = origin.Make.Function.Index;
        if ((uint) targetIdx >= (uint) allSummaries.Length) {
          return false;
        }

        CalleeSummary targetSummary = allSummaries[targetIdx];
        if (targetSummary.AlwaysCanPanic || targetSummary.ClosureParamCalls.Count > 0 || targetSummary.CallsClosureParamCallee) {
          return false;
        }
      }
    }

    return true;
  }

  private static void InlineCallSite(
      IrFunction caller,
      int callBlockIdx,
      int callInstrIdx,
      CallDirect call,
      IrFunction callee,
      CalleeSummary summary) {
    IrBasicBlock callBlock = caller.Blocks[callBlockIdx];

    // 1. Split callBlock into pre-call prefix (stays in callBlock) and post-call tail (contBlock).
    IrBasicBlock contBlock = caller.AddBlock();
    for (int i = callInstrIdx + 1; i < callBlock.Instructions.Count; i++) {
      contBlock.Instructions.Add(callBlock.Instructions[i]);
    }

    contBlock.Terminator = callBlock.Terminator;
    callBlock.Instructions.RemoveRange(callInstrIdx, callBlock.Instructions.Count - callInstrIdx);

    // 2. Clone callee slots into caller.
    var slotMap = new IrSlotId[callee.Slots.Count];
    for (int s = 0; s < callee.Slots.Count; s++) {
      IrLocalSlot srcSlot = callee.Slots[s];
      slotMap[s] = caller.AddSlot($"inl_{srcSlot.Name}", srcSlot.Type, srcSlot.IsMutSlot, srcSlot.IsBoxedCell);
    }

    for (int s = 0; s < callee.Slots.Count; s++) {
      if (callee.Slots[s].InitFlagSlot is { } flagSlot) {
        IrSlotId mapped = slotMap[s];
        caller.Slots[mapped.Index] = caller.Slots[mapped.Index] with { InitFlagSlot = slotMap[flagSlot.Index] };
      }
    }

    // 3. Clone callee temps into caller.
    var tempMap = new IrTempId[callee.Temps.Count];
    for (int t = 0; t < callee.Temps.Count; t++) {
      IrTemp srcTemp = callee.Temps[t];
      tempMap[t] = caller.AddTemp(srcTemp.Type, srcTemp.Name);
    }

    // 4. Allocate cloned blocks for callee.
    var blockMap = new IrBlockId[callee.Blocks.Count];
    for (int b = 0; b < callee.Blocks.Count; b++) {
      blockMap[b] = caller.AddBlock().Id;
    }

    // 5. Return value plumbing: direct Copy when single Ret, or a fresh return slot when multiple Rets.
    bool hasReturnValue = call.Dest is not null;
    bool useRetSlot = hasReturnValue && summary.ReturnBlockCount > 1;
    IrSlotId retSlot = default;
    if (useRetSlot) {
      retSlot = caller.AddSlot("inl_ret", callee.ReturnType, isMutSlot: true);
      contBlock.Instructions.Insert(0, new LoadSlot(call.Dest!.Value, retSlot, call.Span));
    }

    // 6. Wire callBlock -> callee entry.
    callBlock.Terminator = new Br(blockMap[0], call.Span);

    // 7. Remap every block's instructions and terminator.
    ImmutableArray<IrOperand> paramArgs = call.Arguments;

    for (int b = 0; b < callee.Blocks.Count; b++) {
      IrBasicBlock srcBlock = callee.Blocks[b];
      IrBasicBlock dstBlock = caller.Blocks[blockMap[b].Index];

      foreach (IrInstruction srcInstr in srcBlock.Instructions) {
        dstBlock.Instructions.Add(RemapInstruction(srcInstr, paramArgs, slotMap, tempMap));
      }

      switch (srcBlock.Terminator) {
        case Ret ret:
          if (hasReturnValue) {
            IrOperand mappedVal = RemapOperand(ret.Value, paramArgs, tempMap);
            if (useRetSlot) {
              dstBlock.Instructions.Add(new StoreSlot(retSlot, mappedVal, ret.Span));
            } else {
              dstBlock.Instructions.Add(new Copy(call.Dest!.Value, mappedVal, ret.Span));
            }
          }

          dstBlock.Terminator = new Br(contBlock.Id, ret.Span);
          break;

        case RetVoid rv:
          dstBlock.Terminator = new Br(contBlock.Id, rv.Span);
          break;

        case Br br:
          dstBlock.Terminator = new Br(blockMap[br.Target.Index], br.Span);
          break;

        case BrIf brIf:
          dstBlock.Terminator = new BrIf(
              RemapOperand(brIf.Condition, paramArgs, tempMap),
              blockMap[brIf.TrueTarget.Index],
              blockMap[brIf.FalseTarget.Index],
              brIf.Span);
          break;

        case Switch sw: {
            var casesBuilder = ImmutableArray.CreateBuilder<(int, IrBlockId)>(sw.Cases.Length);
            foreach ((int caseVal, IrBlockId target) in sw.Cases) {
              casesBuilder.Add((caseVal, blockMap[target.Index]));
            }

            dstBlock.Terminator = new Switch(
                RemapOperand(sw.Scrutinee, paramArgs, tempMap),
                casesBuilder.MoveToImmutable(),
                sw.DefaultTarget is { } defTarget ? blockMap[defTarget.Index] : null,
                sw.Span);
            break;
          }

        case Panic panic:
          dstBlock.Terminator = new Panic(RemapOperand(panic.Message, paramArgs, tempMap), panic.Span, panic.IsAssert);
          break;

        case Unreachable unreach:
          dstBlock.Terminator = unreach;
          break;

        case null:
          dstBlock.Terminator = null;
          break;

        default:
          throw new InvalidOperationException($"Unsupported terminator '{srcBlock.Terminator.GetType().Name}' in InlinePass.");
      }
    }
  }

  // ---------------------------------------------------------------------------
  // 3. EnvFieldGet folding & dead ClosureMake / EnvNew cleanup
  // ---------------------------------------------------------------------------

  private static bool CleanupClosuresAndEnvs(IrModule module) {
    bool anyChanged = false;
    foreach (IrFunction fn in module.Functions) {
      if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
        continue;
      }

      if (CleanupFunctionClosuresAndEnvs(fn)) {
        anyChanged = true;
      }
    }

    return anyChanged;
  }

  private static bool CleanupFunctionClosuresAndEnvs(IrFunction fn) {
    bool anyChanged = false;

    // 3a. Fold EnvFieldGet(%env, fieldIdx) -> Copy(dest, envNew.Captures[fieldIdx]) when %env is local EnvNew.
    var envNewByTemp = new Dictionary<int, EnvNew>();
    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrInstruction instr in bb.Instructions) {
        if (instr is EnvNew en) {
          envNewByTemp[en.Dest.Index] = en;
        }
      }
    }

    if (envNewByTemp.Count > 0) {
      foreach (IrBasicBlock bb in fn.Blocks) {
        List<IrInstruction> instrs = bb.Instructions;
        for (int i = 0; i < instrs.Count; i++) {
          if (instrs[i] is EnvFieldGet efg
              && efg.Env.IsTemp
              && envNewByTemp.TryGetValue(efg.Env.Index, out EnvNew? en)
              && (uint) efg.FieldIndex < (uint) en.Captures.Length) {
            instrs[i] = new Copy(efg.Dest, en.Captures[efg.FieldIndex], efg.Span);
            anyChanged = true;
          }
        }
      }
    }

    // 3b. Iteratively delete dead stores to unread closure slots, dead Copy/Move of closures,
    //     dead ClosureMake, and dead EnvNew instructions.
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);
    var slotLoadCount = new int[fn.Slots.Count];
    var slotHasAppend = new bool[fn.Slots.Count];
    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrInstruction instr in bb.Instructions) {
        if (instr is LoadSlot ls) {
          slotLoadCount[ls.Slot.Index]++;
        } else if (instr is StrAppendSlot sas) {
          slotHasAppend[sas.Slot.Index] = true;
        }
      }
    }

    bool localChanged = true;
    while (localChanged) {
      localChanged = false;
      int[] useCounts = FunctionLiveness.CountTempUses(fn);

      foreach (IrBasicBlock bb in fn.Blocks) {
        List<IrInstruction> instrs = bb.Instructions;
        for (int i = instrs.Count - 1; i >= 0; i--) {
          IrInstruction instr = instrs[i];
          bool remove = instr switch {
            ClosureMake cm => useCounts[cm.Dest.Index] == 0,
            EnvNew en => useCounts[en.Dest.Index] == 0,
            Copy cp => useCounts[cp.Dest.Index] == 0,
            StoreSlot ss when !aliases.AddressTakenSlots.Contains(ss.Slot.Index)
                && slotLoadCount[ss.Slot.Index] == 0
                && !slotHasAppend[ss.Slot.Index]
                && ss.Value.IsTemp
                && IsClosureTemp(fn, ss.Value.Index) => true,
            _ => false,
          };

          if (remove) {
            instrs.RemoveAt(i);
            localChanged = true;
            anyChanged = true;
          }
        }
      }
    }

    return anyChanged;
  }

  private static bool IsClosureTemp(IrFunction fn, int tempIdx) {
    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrInstruction instr in bb.Instructions) {
        if (instr is ClosureMake cm && cm.Dest.Index == tempIdx) {
          return true;
        }
      }
    }

    return false;
  }

  // ---------------------------------------------------------------------------
  // Call-graph recursion & panic-safety analysis
  // ---------------------------------------------------------------------------

  private static bool[] ComputeRecursiveFunctions(IrModule module) {
    int n = module.Functions.Count;
    var callees = new List<int>[n];
    for (int f = 0; f < n; f++) {
      var edges = new HashSet<int>();
      foreach (IrBasicBlock bb in module.Functions[f].Blocks) {
        foreach (IrInstruction instr in bb.Instructions) {
          if (instr is CallDirect cd && (uint) cd.Callee.Index < (uint) n) {
            edges.Add(cd.Callee.Index);
          }
        }
      }

      callees[f] = [.. edges];
    }

    // Tarjan SCC: any SCC with size > 1 or a self-loop is recursive.
    var index = new int[n];
    var lowlink = new int[n];
    var onStack = new bool[n];
    Array.Fill(index, -1);
    var stack = new Stack<int>();
    var isRecursive = new bool[n];
    int nextIndex = 0;

    void StrongConnect(int v) {
      index[v] = lowlink[v] = nextIndex++;
      stack.Push(v);
      onStack[v] = true;

      foreach (int w in callees[v]) {
        if (index[w] == -1) {
          StrongConnect(w);
          lowlink[v] = Math.Min(lowlink[v], lowlink[w]);
        } else if (onStack[w]) {
          lowlink[v] = Math.Min(lowlink[v], index[w]);
        }
      }

      if (lowlink[v] == index[v]) {
        var scc = new List<int>();
        while (true) {
          int w = stack.Pop();
          onStack[w] = false;
          scc.Add(w);
          if (w == v) {
            break;
          }
        }

        if (scc.Count > 1) {
          foreach (int m in scc) {
            isRecursive[m] = true;
          }
        } else if (callees[v].Contains(v)) {
          isRecursive[v] = true;
        }
      }
    }

    for (int f = 0; f < n; f++) {
      if (index[f] == -1) {
        StrongConnect(f);
      }
    }

    return isRecursive;
  }

  private static CalleeSummary[] ComputeCalleeSummaries(IrModule module) {
    int n = module.Functions.Count;
    var summaries = new CalleeSummary[n];
    var directCallees = new HashSet<int>[n];

    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      IrCfg cfg = IrCfg.Build(fn);
      bool hasLoop = cfg.ComputeNaturalLoops().Count > 0;
      var paramCopyOrigin = ComputeDirectParamCopyOrigins(fn);
      var constInts = new Dictionary<int, long>();
      var constFloats = new Dictionary<int, double>();
      foreach (IrBasicBlock bb in fn.Blocks) {
        foreach (IrInstruction instr in bb.Instructions) {
          if (instr is ConstInt ci) {
            constInts[ci.Dest.Index] = ci.Value;
          } else if (instr is ConstFloat cf) {
            constFloats[cf.Dest.Index] = cf.Value;
          }
        }
      }

      int instrCount = 0;
      int retCount = 0;
      bool alwaysPanic = false;
      bool unsupported = false;
      var closureParams = new HashSet<int>();
      var callees = new HashSet<int>();

      for (int b = 0; b < fn.Blocks.Count; b++) {
        IrBasicBlock bb = fn.Blocks[b];
        instrCount += bb.Instructions.Count;

        if (!cfg.Reachable[b]) {
          continue;
        }

        foreach (IrInstruction instr in bb.Instructions) {
          switch (instr) {
            case ArenaEnter or ArenaExit:
              unsupported = true;
              break;

            case DivF64 d:
              if (!(d.Right.IsTemp && constFloats.TryGetValue(d.Right.Index, out double df) && df != 0.0)) {
                alwaysPanic = true;
              }
              break;

            case FloorDiv fd: {
                IrTypeId tId = IrPassHelpers.GetOperandTypeId(fn, fd.Right);
                bool safeInt = tId == module.Types.Int
                    && fd.Right.IsTemp && constInts.TryGetValue(fd.Right.Index, out long ci) && ci != 0 && ci != -1;
                bool safeFlt = tId == module.Types.Float
                    && fd.Right.IsTemp && constFloats.TryGetValue(fd.Right.Index, out double cf) && cf != 0.0;
                if (!safeInt && !safeFlt) {
                  alwaysPanic = true;
                }
                break;
              }

            case FloorMod fm: {
                IrTypeId tId = IrPassHelpers.GetOperandTypeId(fn, fm.Right);
                bool safeInt = tId == module.Types.Int
                    && fm.Right.IsTemp && constInts.TryGetValue(fm.Right.Index, out long ci) && ci != 0 && ci != -1;
                bool safeFlt = tId == module.Types.Float
                    && fm.Right.IsTemp && constFloats.TryGetValue(fm.Right.Index, out double cf) && cf != 0.0;
                if (!safeInt && !safeFlt) {
                  alwaysPanic = true;
                }
                break;
              }

            case CollectionReserve:
            case VecGet vg when !vg.Unchecked:
            case VecElemAddr vea when !vea.Unchecked:
            case VecSwap vs when !vs.Unchecked:
            case MapGet:
            case MapElemAddr:
            case PoolGetOrPanic:
            case PoolElemAddr:
            case StrByteAt { Unchecked: false }:
            case StrGetRune:
            case CallIface:
              alwaysPanic = true;
              break;

            case CallRuntime crt when CanRuntimeOpPanic(crt.Op):
              alwaysPanic = true;
              break;

            case CallClosure cc:
              if (cc.Closure.IsParam) {
                closureParams.Add(cc.Closure.Index);
              } else if (cc.Closure.IsTemp && paramCopyOrigin.TryGetValue(cc.Closure.Index, out int origParam)) {
                closureParams.Add(origParam);
              } else {
                alwaysPanic = true;
              }
              break;

            case CallDirect cd:
              if ((uint) cd.Callee.Index < (uint) n) {
                callees.Add(cd.Callee.Index);
              }
              break;
          }
        }

        switch (bb.Terminator) {
          case Ret or RetVoid:
            retCount++;
            break;

          case Panic:
            alwaysPanic = true;
            break;

          case Switch sw when sw.DefaultTarget is null:
            alwaysPanic = true;
            break;
        }
      }

      summaries[f] = new CalleeSummary {
        InstructionCount = instrCount,
        BlockCount = fn.Blocks.Count,
        HasLoop = hasLoop,
        ReturnBlockCount = retCount,
        HasUnsupportedInstr = unsupported,
        AlwaysCanPanic = alwaysPanic,
        ClosureParamCalls = closureParams,
        CallsClosureParamCallee = false,
      };
      directCallees[f] = callees;
    }

    // Propagate AlwaysCanPanic and CallsClosureParamCallee transitively over CallDirect edges.
    bool changed = true;
    while (changed) {
      changed = false;
      for (int f = 0; f < n; f++) {
        foreach (int c in directCallees[f]) {
          if (summaries[c].AlwaysCanPanic && !summaries[f].AlwaysCanPanic) {
            summaries[f].AlwaysCanPanic = true;
            changed = true;
          }

          if ((summaries[c].ClosureParamCalls.Count > 0 || summaries[c].CallsClosureParamCallee)
              && !summaries[f].CallsClosureParamCallee) {
            summaries[f].CallsClosureParamCallee = true;
            changed = true;
          }
        }
      }
    }

    return summaries;
  }

  private static Dictionary<int, int> ComputeDirectParamCopyOrigins(IrFunction fn) {
    var origins = new Dictionary<int, int>();
    bool changed = true;
    while (changed) {
      changed = false;
      foreach (IrBasicBlock bb in fn.Blocks) {
        foreach (IrInstruction instr in bb.Instructions) {
          if (instr is Copy cp && !origins.ContainsKey(cp.Dest.Index)) {
            if (cp.Source.IsParam) {
              origins[cp.Dest.Index] = cp.Source.Index;
              changed = true;
            } else if (cp.Source.IsTemp && origins.TryGetValue(cp.Source.Index, out int p)) {
              origins[cp.Dest.Index] = p;
              changed = true;
            }
          } else if (instr is Move mv && !origins.ContainsKey(mv.Dest.Index)) {
            if (mv.Source.IsParam) {
              origins[mv.Dest.Index] = mv.Source.Index;
              changed = true;
            } else if (mv.Source.IsTemp && origins.TryGetValue(mv.Source.Index, out int p)) {
              origins[mv.Dest.Index] = p;
              changed = true;
            }
          }
        }
      }
    }

    return origins;
  }

  private static bool CanRuntimeOpPanic(IrRuntimeOp op) => !op.IsPureMath() && op is
      IrRuntimeOp.RegexCompile
      or IrRuntimeOp.StrSubstring
      or IrRuntimeOp.RandInt
      or IrRuntimeOp.Exit;

  private static int CountInstructions(IrFunction fn) {
    int count = 0;
    foreach (IrBasicBlock bb in fn.Blocks) {
      count += bb.Instructions.Count;
    }

    return count;
  }

  // ---------------------------------------------------------------------------
  // Exhaustive instruction & operand remapping
  // ---------------------------------------------------------------------------

  private static IrOperand RemapOperand(
      IrOperand op,
      ImmutableArray<IrOperand> paramArgs,
      IrTempId[] tempMap) =>
      op.IsParam ? paramArgs[op.Index] : IrOperand.FromTemp(tempMap[op.Index]);

  private static ImmutableArray<IrOperand> RemapOperands(
      ImmutableArray<IrOperand> ops,
      ImmutableArray<IrOperand> paramArgs,
      IrTempId[] tempMap) {
    if (ops.IsEmpty) {
      return ops;
    }

    var builder = ImmutableArray.CreateBuilder<IrOperand>(ops.Length);
    for (int i = 0; i < ops.Length; i++) {
      builder.Add(RemapOperand(ops[i], paramArgs, tempMap));
    }

    return builder.MoveToImmutable();
  }

  private static IrInstruction RemapInstruction(
      IrInstruction instr,
      ImmutableArray<IrOperand> paramArgs,
      IrSlotId[] slotMap,
      IrTempId[] tempMap) {
    IrTempId T(IrTempId t) => tempMap[t.Index];
    IrSlotId S(IrSlotId s) => slotMap[s.Index];
    IrOperand O(IrOperand o) => RemapOperand(o, paramArgs, tempMap);
    ImmutableArray<IrOperand> Os(ImmutableArray<IrOperand> os) => RemapOperands(os, paramArgs, tempMap);

    return instr switch {
      ConstInt c => c with { Dest = T(c.Dest) },
      ConstFloat c => c with { Dest = T(c.Dest) },
      ConstBool c => c with { Dest = T(c.Dest) },
      ConstByte c => c with { Dest = T(c.Dest) },
      ConstRune c => c with { Dest = T(c.Dest) },
      ConstString c => c with { Dest = T(c.Dest) },
      ConstEnum c => c with { Dest = T(c.Dest) },
      Copy c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      Move m => m with { Dest = T(m.Dest), Source = O(m.Source) },
      LoadSlot l => l with { Dest = T(l.Dest), Slot = S(l.Slot) },
      StoreSlot s => s with { Slot = S(s.Slot), Value = O(s.Value) },
      AddrLocal a => a with { Dest = T(a.Dest), Slot = S(a.Slot) },
      AddrGlobal a => a with { Dest = T(a.Dest) },
      FieldGet f => f with { Dest = T(f.Dest), Target = O(f.Target) },
      FieldAddr f => f with { Dest = T(f.Dest), TargetPtr = O(f.TargetPtr) },
      LoadPtr l => l with { Dest = T(l.Dest), Ptr = O(l.Ptr) },
      StorePtr s => s with { Ptr = O(s.Ptr), Value = O(s.Value) },
      PtrEq p => p with { Dest = T(p.Dest), LeftPtr = O(p.LeftPtr), RightPtr = O(p.RightPtr) },
      Add a => a with { Dest = T(a.Dest), Left = O(a.Left), Right = O(a.Right) },
      Sub s => s with { Dest = T(s.Dest), Left = O(s.Left), Right = O(s.Right) },
      Mul m => m with { Dest = T(m.Dest), Left = O(m.Left), Right = O(m.Right) },
      DivF64 d => d with { Dest = T(d.Dest), Left = O(d.Left), Right = O(d.Right) },
      FloorDiv d => d with { Dest = T(d.Dest), Left = O(d.Left), Right = O(d.Right) },
      FloorMod m => m with { Dest = T(m.Dest), Left = O(m.Left), Right = O(m.Right) },
      Neg n => n with { Dest = T(n.Dest), Operand = O(n.Operand) },
      Not n => n with { Dest = T(n.Dest), Operand = O(n.Operand) },
      Cmp c => c with { Dest = T(c.Dest), Left = O(c.Left), Right = O(c.Right) },
      CastI64ToF64 c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      CastF64ToI64 c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      CastI64ToRune c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      CastToByte c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      WidenByte c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      CastRuneToI64 c => c with { Dest = T(c.Dest), Source = O(c.Source) },
      StructEq s => s with { Dest = T(s.Dest), Left = O(s.Left), Right = O(s.Right) },
      StructNew s => s with { Dest = T(s.Dest), Fields = Os(s.Fields) },
      TupleNew t => t with { Dest = T(t.Dest), Fields = Os(t.Fields) },
      TupleField t => t with { Dest = T(t.Dest), Tuple = O(t.Tuple) },
      UnionNew u => u with { Dest = T(u.Dest), Fields = Os(u.Fields) },
      UnionTag u => u with { Dest = T(u.Dest), Union = O(u.Union) },
      UnionField u => u with { Dest = T(u.Dest), Union = O(u.Union) },
      IfaceBox b => b with { Dest = T(b.Dest), Value = O(b.Value) },
      IfaceFieldGet g => g with { Dest = T(g.Dest), Iface = O(g.Iface) },
      IfaceFieldAddr a => a with { Dest = T(a.Dest), IfacePtr = O(a.IfacePtr) },
      CellNew c => c with { Dest = T(c.Dest), InitialValue = O(c.InitialValue) },
      CellGet c => c with { Dest = T(c.Dest), Cell = O(c.Cell) },
      CellSet c => c with { Cell = O(c.Cell), Value = O(c.Value) },
      CellAddr c => c with { Dest = T(c.Dest), Cell = O(c.Cell) },
      EnvNew e => e with { Dest = T(e.Dest), Captures = Os(e.Captures) },
      EnvFieldGet e => e with { Dest = T(e.Dest), Env = O(e.Env) },
      ClosureMake c => c with { Dest = T(c.Dest), Env = c.Env is { } env ? O(env) : null },
      VecNew v => v with { Dest = T(v.Dest), Elements = Os(v.Elements) },
      VecWithCap v => v with { Dest = T(v.Dest), Capacity = O(v.Capacity) },
      VecLen v => v with { Dest = T(v.Dest), Vec = O(v.Vec) },
      VecCap v => v with { Dest = T(v.Dest), Vec = O(v.Vec) },
      VecGet v => v with { Dest = T(v.Dest), Vec = O(v.Vec), Index = O(v.Index) },
      VecElemAddr v => v with { Dest = T(v.Dest), VecPtr = O(v.VecPtr), Index = O(v.Index) },
      CollectionClear c => c with { PlacePtr = O(c.PlacePtr) },
      CollectionReserve r => r with { PlacePtr = O(r.PlacePtr), Capacity = O(r.Capacity) },
      VecPush v => v with { VecPtr = O(v.VecPtr), Value = O(v.Value) },
      VecPop v => v with { Dest = T(v.Dest), VecPtr = O(v.VecPtr) },
      VecSwap v => v with { VecPtr = O(v.VecPtr), IndexA = O(v.IndexA), IndexB = O(v.IndexB) },
      VecContains v => v with { Dest = T(v.Dest), Vec = O(v.Vec), Value = O(v.Value) },
      MapNew m => m with {
        Dest = T(m.Dest),
        Entries = [.. m.Entries.Select(e => (O(e.Key), O(e.Value)))],
      },
      MapLen m => m with { Dest = T(m.Dest), Map = O(m.Map) },
      MapGet m => m with { Dest = T(m.Dest), Map = O(m.Map), Key = O(m.Key) },
      MapElemAddr m => m with { Dest = T(m.Dest), MapPtr = O(m.MapPtr), Key = O(m.Key) },
      MapSet m => m with { MapPtr = O(m.MapPtr), Key = O(m.Key), Value = O(m.Value) },
      MapRemove m => m with { Dest = T(m.Dest), MapPtr = O(m.MapPtr), Key = O(m.Key) },
      MapContains m => m with { Dest = T(m.Dest), Map = O(m.Map), Key = O(m.Key) },
      MapKeys m => m with { Dest = T(m.Dest), Map = O(m.Map) },
      MapValues m => m with { Dest = T(m.Dest), Map = O(m.Map) },
      MapSlotLen m => m with { Dest = T(m.Dest), Map = O(m.Map) },
      MapSlotIsLive m => m with { Dest = T(m.Dest), Map = O(m.Map), SlotIndex = O(m.SlotIndex) },
      MapSlotKey m => m with { Dest = T(m.Dest), Map = O(m.Map), SlotIndex = O(m.SlotIndex) },
      MapSlotValue m => m with { Dest = T(m.Dest), Map = O(m.Map), SlotIndex = O(m.SlotIndex) },
      SetNew s => s with { Dest = T(s.Dest), Elements = Os(s.Elements) },
      SetLen s => s with { Dest = T(s.Dest), Set = O(s.Set) },
      SetAdd s => s with { SetPtr = O(s.SetPtr), Value = O(s.Value) },
      SetRemove s => s with { SetPtr = O(s.SetPtr), Value = O(s.Value) },
      SetContains s => s with { Dest = T(s.Dest), Set = O(s.Set), Value = O(s.Value) },
      SetSlotLen s => s with { Dest = T(s.Dest), Set = O(s.Set) },
      SetSlotIsLive s => s with { Dest = T(s.Dest), Set = O(s.Set), SlotIndex = O(s.SlotIndex) },
      SetSlotElem s => s with { Dest = T(s.Dest), Set = O(s.Set), SlotIndex = O(s.SlotIndex) },
      PoolNew p => p with { Dest = T(p.Dest) },
      PoolLen p => p with { Dest = T(p.Dest), Pool = O(p.Pool) },
      PoolAdd p => p with { Dest = T(p.Dest), PoolPtr = O(p.PoolPtr), Value = O(p.Value) },
      PoolRemove p => p with { Dest = T(p.Dest), PoolPtr = O(p.PoolPtr), Handle = O(p.Handle) },
      PoolGet p => p with { Dest = T(p.Dest), Pool = O(p.Pool), Handle = O(p.Handle) },
      PoolGetOrPanic p => p with { Dest = T(p.Dest), Pool = O(p.Pool), Handle = O(p.Handle) },
      PoolElemAddr p => p with { Dest = T(p.Dest), PoolPtr = O(p.PoolPtr), Handle = O(p.Handle) },
      PoolHandles p => p with { Dest = T(p.Dest), Pool = O(p.Pool) },
      PoolClear p => p with { PoolPtr = O(p.PoolPtr) },
      PoolContains p => p with { Dest = T(p.Dest), Pool = O(p.Pool), Handle = O(p.Handle) },
      PoolSlotLen p => p with { Dest = T(p.Dest), Pool = O(p.Pool) },
      PoolSlotIsLive p => p with { Dest = T(p.Dest), Pool = O(p.Pool), SlotIndex = O(p.SlotIndex) },
      PoolSlotHandle p => p with { Dest = T(p.Dest), Pool = O(p.Pool), SlotIndex = O(p.SlotIndex) },
      PoolSlotValue p => p with { Dest = T(p.Dest), Pool = O(p.Pool), SlotIndex = O(p.SlotIndex) },
      StrLen s => s with { Dest = T(s.Dest), Str = O(s.Str) },
      StrGetRune s => s with { Dest = T(s.Dest), Str = O(s.Str), Index = O(s.Index) },
      StrByteAt s => s with { Dest = T(s.Dest), Str = O(s.Str), ByteIndex = O(s.ByteIndex) },
      StrBytes s => s with { Dest = T(s.Dest), Str = O(s.Str) },
      StrByteLen s => s with { Dest = T(s.Dest), Str = O(s.Str) },
      StrDecodeRune s => s with { Dest = T(s.Dest), Str = O(s.Str), BytePos = O(s.BytePos) },
      StrNextBytePos s => s with { Dest = T(s.Dest), Str = O(s.Str), BytePos = O(s.BytePos) },
      StrEq s => s with { Dest = T(s.Dest), Left = O(s.Left), Right = O(s.Right) },
      StrCmp s => s with { Dest = T(s.Dest), Left = O(s.Left), Right = O(s.Right) },
      StrConcat s => s with { Dest = T(s.Dest), Left = O(s.Left), Right = O(s.Right) },
      StrAppendSlot s => s with { Slot = S(s.Slot), Right = O(s.Right) },
      StrAppendPtr s => s with { Ptr = O(s.Ptr), Right = O(s.Right) },
      StrConcatN s => s with { Dest = T(s.Dest), Parts = Os(s.Parts) },
      StrConcatRune s => s with { Dest = T(s.Dest), Str = O(s.Str), RuneValue = O(s.RuneValue) },
      RuneConcatStr s => s with { Dest = T(s.Dest), RuneValue = O(s.RuneValue), Str = O(s.Str) },
      CallDirect c => c with { Dest = c.Dest is { } cd ? T(cd) : null, Arguments = Os(c.Arguments) },
      CallClosure c => c with { Dest = c.Dest is { } cd ? T(cd) : null, Closure = O(c.Closure), Arguments = Os(c.Arguments) },
      CallIface c => c with { Dest = c.Dest is { } cd ? T(cd) : null, Receiver = O(c.Receiver), Arguments = Os(c.Arguments) },
      CallRuntime c => c with { Dest = c.Dest is { } cd ? T(cd) : null, Arguments = Os(c.Arguments) },
      EnsureUnique e => e with { PlacePtr = O(e.PlacePtr) },
      _ => throw new InvalidOperationException($"Unsupported instruction '{instr.GetType().Name}' in PreRc InlinePass."),
    };
  }
}
