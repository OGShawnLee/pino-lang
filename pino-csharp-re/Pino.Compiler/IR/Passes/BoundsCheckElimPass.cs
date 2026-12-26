namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Forward dominator/CFG-based Bounds-Check Elimination (BCE) pass for vector indexing, swaps and UTF-8 byte access.
/// </summary>
/// <remarks>
/// Proves <c>0 &lt;= idx &lt; vec_len(v)</c> on every reaching CFG path using flow-sensitive
/// lower bounds, vector-length upper bounds, known minimum vector lengths, branch-edge refinement,
/// and dominated-check propagation, while soundly invalidating length facts on any vector resize
/// (<see cref="VecPush"/>, <see cref="VecPop"/>, container overwrites, resizing <c>@mut</c> calls,
/// or <c>WritesModuleState</c> calls for globals). Marks provably safe <see cref="VecGet"/>,
/// <see cref="VecElemAddr"/>, <see cref="VecSwap"/> and <see cref="StrByteAt"/> instructions with <c>Unchecked = true</c>.
/// </remarks>
public static class BoundsCheckElimPass {
  private const int MinVecOffset = -16;
  private const long MaxSafeVecStep = 65536;

  // A key identifies a typed location or value. For strings it tracks only the byte
  // length, never the rune count. Replacing the string kills the same facts as a resize.
  private enum VecKeyKind : byte {
    Param,
    MutParam,
    Slot,
    Global,
    Temp,
    FieldOfParam,
    FieldOfMutParam,
    FieldOfSlot,
  }

  private readonly record struct VecKey(VecKeyKind Kind, int Id, int FieldIndex = -1) {
    public static VecKey Param(int idx) => new(VecKeyKind.Param, idx);
    public static VecKey MutParam(int idx) => new(VecKeyKind.MutParam, idx);
    public static VecKey Slot(int idx) => new(VecKeyKind.Slot, idx);
    public static VecKey Global(int idx) => new(VecKeyKind.Global, idx);
    public static VecKey Temp(int idx) => new(VecKeyKind.Temp, idx);
    public static VecKey FieldOfParam(int pIdx, int fieldIdx) => new(VecKeyKind.FieldOfParam, pIdx, fieldIdx);
    public static VecKey FieldOfMutParam(int pIdx, int fieldIdx) => new(VecKeyKind.FieldOfMutParam, pIdx, fieldIdx);
    public static VecKey FieldOfSlot(int sIdx, int fieldIdx) => new(VecKeyKind.FieldOfSlot, sIdx, fieldIdx);
  }

  private enum IntVarKind : byte {
    Param,
    Slot,
    Temp,
  }

  private readonly record struct IntVar(IntVarKind Kind, int Id) {
    public static IntVar Param(int idx) => new(IntVarKind.Param, idx);
    public static IntVar Slot(int idx) => new(IntVarKind.Slot, idx);
    public static IntVar Temp(int idx) => new(IntVarKind.Temp, idx);

    public static IntVar FromOperand(IrOperand op) =>
        op.IsParam ? Param(op.Index) : Temp(op.Index);
  }

  private readonly record struct IntFactSnapshot(
      bool HasLower,
      long Lower,
      bool HasConst,
      long Const,
      bool LessThanMax,
      VecKey? VecLenOf,
      List<(VecKey Vec, int Offset)>? VecUpperBounds);

  private sealed class FactState {
    public Dictionary<IntVar, long> LowerBound { get; } = [];
    public Dictionary<IntVar, long> ConstValue { get; } = [];
    public HashSet<IntVar> LessThanMaxInt { get; } = [];
    public Dictionary<IntVar, Dictionary<VecKey, int>> VecUpperBound { get; } = [];
    public Dictionary<IntVar, VecKey> VecLenOf { get; } = [];
    public Dictionary<VecKey, long> MinVecLen { get; } = [];
    public Dictionary<int, IntVar> TempIntAlias { get; } = [];
    public Dictionary<int, VecKey> TempVecKey { get; } = [];
    public Dictionary<IntVar, IntVar> SlotCopiesTemp { get; } = [];
    public HashSet<VecKey> KnownVecs { get; } = [];

    public FactState Clone() {
      var copy = new FactState();
      foreach ((IntVar k, long v) in LowerBound) {
        copy.LowerBound[k] = v;
      }

      foreach ((IntVar k, long v) in ConstValue) {
        copy.ConstValue[k] = v;
      }

      foreach (IntVar k in LessThanMaxInt) {
        copy.LessThanMaxInt.Add(k);
      }

      foreach ((IntVar k, Dictionary<VecKey, int> map) in VecUpperBound) {
        var inner = new Dictionary<VecKey, int>(map.Count);
        foreach ((VecKey vk, int off) in map) {
          inner[vk] = off;
        }

        copy.VecUpperBound[k] = inner;
      }

      foreach ((IntVar k, VecKey vk) in VecLenOf) {
        copy.VecLenOf[k] = vk;
      }

      foreach ((VecKey vk, long len) in MinVecLen) {
        copy.MinVecLen[vk] = len;
      }

      foreach ((int t, IntVar slot) in TempIntAlias) {
        copy.TempIntAlias[t] = slot;
      }

      foreach ((int t, VecKey vk) in TempVecKey) {
        copy.TempVecKey[t] = vk;
      }

      foreach ((IntVar slot, IntVar src) in SlotCopiesTemp) {
        copy.SlotCopiesTemp[slot] = src;
      }

      foreach (VecKey vk in KnownVecs) {
        copy.KnownVecs.Add(vk);
      }

      return copy;
    }

    public bool JoinFrom(FactState incoming) {
      bool changed = false;

      // 1. LowerBound: intersection; unequal non-negative lower bounds widen directly to 0 (height <= 2).
      List<IntVar>? removeLower = null;
      List<(IntVar Key, long Val)>? updateLower = null;
      foreach ((IntVar k, long lb1) in LowerBound) {
        if (!incoming.LowerBound.TryGetValue(k, out long lb2)) {
          (removeLower ??= []).Add(k);
        } else if (lb1 != lb2) {
          if (lb1 >= 0 && lb2 >= 0) {
            if (lb1 != 0) {
              (updateLower ??= []).Add((k, 0));
            }
          } else {
            (removeLower ??= []).Add(k);
          }
        }
      }

      if (removeLower is not null) {
        foreach (IntVar k in removeLower) {
          LowerBound.Remove(k);
          changed = true;
        }
      }

      if (updateLower is not null) {
        foreach ((IntVar k, long v) in updateLower) {
          LowerBound[k] = v;
          changed = true;
        }
      }

      // 4. VecUpperBound: intersection of keys, max of offsets (bounded in [MinVecOffset, 0]).
      // Also honor the universal `0 <= len(vk) + 0` invariant when one side has ConstValue == 0
      // and the other side has `k <= len(vk) + off` (enables `for n { v:push(...) }` length induction).
      List<IntVar>? removeVecUbVar = null;
      foreach ((IntVar k, Dictionary<VecKey, int> map1) in VecUpperBound) {
        bool incomingIsZero = incoming.ConstValue.TryGetValue(k, out long incC) && incC == 0;
        if (!incoming.VecUpperBound.TryGetValue(k, out Dictionary<VecKey, int>? map2)) {
          if (incomingIsZero) {
            List<VecKey>? widenZero = null;
            foreach ((VecKey vk, int off1) in map1) {
              if (off1 < 0) {
                (widenZero ??= []).Add(vk);
              }
            }

            if (widenZero is not null) {
              foreach (VecKey vk in widenZero) {
                map1[vk] = 0;
                changed = true;
              }
            }
          } else {
            (removeVecUbVar ??= []).Add(k);
          }

          continue;
        }

        List<VecKey>? removeVk = null;
        List<(VecKey Key, int Val)>? updateVk = null;
        foreach ((VecKey vk, int off1) in map1) {
          if (!map2.TryGetValue(vk, out int off2)) {
            if (incomingIsZero) {
              if (off1 < 0) {
                (updateVk ??= []).Add((vk, 0));
              }
            } else {
              (removeVk ??= []).Add(vk);
            }
          } else if (off2 > off1) {
            (updateVk ??= []).Add((vk, off2));
          }
        }

        if (removeVk is not null) {
          foreach (VecKey vk in removeVk) {
            map1.Remove(vk);
            changed = true;
          }
        }

        if (updateVk is not null) {
          foreach ((VecKey vk, int off) in updateVk) {
            map1[vk] = off;
            changed = true;
          }
        }

        if (map1.Count == 0) {
          (removeVecUbVar ??= []).Add(k);
        }
      }

      if (removeVecUbVar is not null) {
        foreach (IntVar k in removeVecUbVar) {
          VecUpperBound.Remove(k);
          changed = true;
        }
      }

      // Symmetric case: `this` has ConstValue[k] == 0 (which is about to be widened/removed if incoming differs)
      // while `incoming` has VecUpperBound[k][vk] <= 0 -> preserve `k <= len(vk) + 0`!
      foreach ((IntVar k, Dictionary<VecKey, int> incMap) in incoming.VecUpperBound) {
        if (!ConstValue.TryGetValue(k, out long thisC) || thisC != 0) {
          continue;
        }

        foreach (VecKey vk in incMap.Keys) {
          if (!TryGetVecUpperBound(k, vk, out _)) {
            SetVecUpperBound(k, vk, 0);
            changed = true;
          }
        }
      }

      // 2. ConstValue: exact match intersection (height 1).
      List<IntVar>? removeConst = null;
      foreach ((IntVar k, long c1) in ConstValue) {
        if (!incoming.ConstValue.TryGetValue(k, out long c2) || c1 != c2) {
          (removeConst ??= []).Add(k);
        }
      }

      if (removeConst is not null) {
        foreach (IntVar k in removeConst) {
          ConstValue.Remove(k);
          changed = true;
        }
      }

      // 3. LessThanMaxInt: set intersection (height 1).
      int prevLtMax = LessThanMaxInt.Count;
      LessThanMaxInt.IntersectWith(incoming.LessThanMaxInt);
      if (LessThanMaxInt.Count != prevLtMax) {
        changed = true;
      }

      // 5. VecLenOf: exact match intersection.
      List<IntVar>? removeLenOf = null;
      foreach ((IntVar k, VecKey vk1) in VecLenOf) {
        if (!incoming.VecLenOf.TryGetValue(k, out VecKey vk2) || vk1 != vk2) {
          (removeLenOf ??= []).Add(k);
        }
      }

      if (removeLenOf is not null) {
        foreach (IntVar k in removeLenOf) {
          VecLenOf.Remove(k);
          changed = true;
        }
      }

      // 6. MinVecLen: intersection with min; if unequal, keep min (or widen down cleanly).
      List<VecKey>? removeMinLen = null;
      List<(VecKey Key, long Val)>? updateMinLen = null;
      foreach ((VecKey vk, long m1) in MinVecLen) {
        if (!incoming.MinVecLen.TryGetValue(vk, out long m2)) {
          (removeMinLen ??= []).Add(vk);
        } else if (m2 < m1) {
          (updateMinLen ??= []).Add((vk, m2));
        }
      }

      if (removeMinLen is not null) {
        foreach (VecKey vk in removeMinLen) {
          MinVecLen.Remove(vk);
          changed = true;
        }
      }

      if (updateMinLen is not null) {
        foreach ((VecKey vk, long m) in updateMinLen) {
          MinVecLen[vk] = m;
          changed = true;
        }
      }

      // 7. TempIntAlias: exact match intersection.
      List<int>? removeIntAlias = null;
      foreach ((int t, IntVar a1) in TempIntAlias) {
        if (!incoming.TempIntAlias.TryGetValue(t, out IntVar a2) || a1 != a2) {
          (removeIntAlias ??= []).Add(t);
        }
      }

      if (removeIntAlias is not null) {
        foreach (int t in removeIntAlias) {
          TempIntAlias.Remove(t);
          changed = true;
        }
      }

      // 8. TempVecKey: exact match intersection.
      List<int>? removeVecAlias = null;
      foreach ((int t, VecKey v1) in TempVecKey) {
        if (!incoming.TempVecKey.TryGetValue(t, out VecKey v2) || v1 != v2) {
          (removeVecAlias ??= []).Add(t);
        }
      }

      if (removeVecAlias is not null) {
        foreach (int t in removeVecAlias) {
          TempVecKey.Remove(t);
          changed = true;
        }
      }

      // 9. SlotCopiesTemp: exact match intersection.
      List<IntVar>? removeSlotCopy = null;
      foreach ((IntVar s, IntVar orig1) in SlotCopiesTemp) {
        if (!incoming.SlotCopiesTemp.TryGetValue(s, out IntVar orig2) || orig1 != orig2) {
          (removeSlotCopy ??= []).Add(s);
        }
      }

      if (removeSlotCopy is not null) {
        foreach (IntVar s in removeSlotCopy) {
          SlotCopiesTemp.Remove(s);
          changed = true;
        }
      }

      // 10. KnownVecs: intersection.
      int prevKnown = KnownVecs.Count;
      KnownVecs.IntersectWith(incoming.KnownVecs);
      if (KnownVecs.Count != prevKnown) {
        changed = true;
      }

      return changed;
    }

    public void SetConst(IntVar v, long c) {
      ConstValue[v] = c;
      if (c >= 0) {
        SetLowerBound(v, c);
      }

      if (c == 0) {
        foreach (VecKey vk in KnownVecs) {
          SetVecUpperBound(v, vk, 0);
        }
      }

      if (c < long.MaxValue) {
        LessThanMaxInt.Add(v);
      }
    }

    public void RegisterKnownVec(VecKey vk) {
      if (KnownVecs.Add(vk)) {
        foreach ((IntVar v, long c) in ConstValue) {
          if (c == 0) {
            SetVecUpperBound(v, vk, 0);
          }
        }
      }
    }

    public void SetLowerBound(IntVar v, long lb) {
      if (lb < 0) {
        return;
      }

      if (!LowerBound.TryGetValue(v, out long existing) || lb > existing) {
        LowerBound[v] = lb;
      }
    }

    public void SetVecUpperBound(IntVar v, VecKey vk, int offset) {
      if (offset > 0) {
        return;
      }

      if (offset < MinVecOffset) {
        offset = MinVecOffset;
      }

      if (!VecUpperBound.TryGetValue(v, out Dictionary<VecKey, int>? map)) {
        map = [];
        VecUpperBound[v] = map;
      }

      if (!map.TryGetValue(vk, out int existing) || offset < existing) {
        map[vk] = offset;
      }

      if (offset <= -1) {
        LessThanMaxInt.Add(v);
      }
    }

    public void SetMinVecLen(VecKey vk, long minLen) {
      if (minLen <= 0) {
        return;
      }

      if (!MinVecLen.TryGetValue(vk, out long existing) || minLen > existing) {
        MinVecLen[vk] = minLen;
      }
    }

    public bool TryGetVecUpperBound(IntVar v, VecKey vk, out int offset) {
      if (VecUpperBound.TryGetValue(v, out Dictionary<VecKey, int>? map) && map.TryGetValue(vk, out offset)) {
        return true;
      }

      offset = 0;
      return false;
    }

    public bool HasAnyStrictVecUpperBound(IntVar v) {
      if (!VecUpperBound.TryGetValue(v, out Dictionary<VecKey, int>? map)) {
        return false;
      }

      foreach (int off in map.Values) {
        if (off <= -1) {
          return true;
        }
      }

      return false;
    }

    public IntFactSnapshot CaptureIntFacts(IntVar src) {
      bool hasLower = LowerBound.TryGetValue(src, out long lb);
      bool hasConst = ConstValue.TryGetValue(src, out long c);
      bool ltMax = LessThanMaxInt.Contains(src);
      VecKey? lenOf = VecLenOf.TryGetValue(src, out VecKey vk) ? vk : null;
      List<(VecKey, int)>? ubs = null;
      if (VecUpperBound.TryGetValue(src, out Dictionary<VecKey, int>? map) && map.Count > 0) {
        ubs = new List<(VecKey, int)>(map.Count);
        foreach ((VecKey key, int off) in map) {
          ubs.Add((key, off));
        }
      }

      return new IntFactSnapshot(hasLower, lb, hasConst, c, ltMax, lenOf, ubs);
    }

    public void ApplyIntFacts(IntVar dst, IntFactSnapshot snap) {
      if (snap.HasLower) {
        SetLowerBound(dst, snap.Lower);
      }

      if (snap.HasConst) {
        SetConst(dst, snap.Const);
      }

      if (snap.LessThanMax) {
        LessThanMaxInt.Add(dst);
      }

      if (snap.VecLenOf is { } lenOf) {
        VecLenOf[dst] = lenOf;
      }

      if (snap.VecUpperBounds is not null) {
        foreach ((VecKey vk, int off) in snap.VecUpperBounds) {
          SetVecUpperBound(dst, vk, off);
        }
      }
    }

    public void InvalidateIntVar(IntVar target) {
      LowerBound.Remove(target);
      ConstValue.Remove(target);
      LessThanMaxInt.Remove(target);
      VecUpperBound.Remove(target);
      VecLenOf.Remove(target);

      if (target.Kind == IntVarKind.Slot) {
        SlotCopiesTemp.Remove(target);
        List<int>? toRemove = null;
        foreach ((int t, IntVar slot) in TempIntAlias) {
          if (slot == target) {
            (toRemove ??= []).Add(t);
          }
        }

        if (toRemove is not null) {
          foreach (int t in toRemove) {
            TempIntAlias.Remove(t);
          }
        }
      }
    }

    public void InvalidateVecKey(VecKey target) {
      MinVecLen.Remove(target);

      List<int>? detachTemps = null;
      foreach ((int t, VecKey vk) in TempVecKey) {
        if (vk == target) {
          (detachTemps ??= []).Add(t);
        }
      }

      if (detachTemps is not null) {
        foreach (int t in detachTemps) {
          TempVecKey.Remove(t);
        }
      }

      List<IntVar>? removeLenOf = null;
      foreach ((IntVar v, VecKey vk) in VecLenOf) {
        if (vk == target) {
          (removeLenOf ??= []).Add(v);
        }
      }

      if (removeLenOf is not null) {
        foreach (IntVar v in removeLenOf) {
          VecLenOf.Remove(v);
        }
      }

      List<IntVar>? emptyUb = null;
      foreach ((IntVar v, Dictionary<VecKey, int> map) in VecUpperBound) {
        map.Remove(target);
        if (map.Count == 0) {
          (emptyUb ??= []).Add(v);
        }
      }

      if (emptyUb is not null) {
        foreach (IntVar v in emptyUb) {
          VecUpperBound.Remove(v);
        }
      }
    }

    public void InvalidateVecKeysMatching(Func<VecKey, bool> predicate) {
      var matching = new HashSet<VecKey>();
      foreach (VecKey vk in MinVecLen.Keys) {
        if (predicate(vk)) {
          matching.Add(vk);
        }
      }

      foreach (VecKey vk in TempVecKey.Values) {
        if (predicate(vk)) {
          matching.Add(vk);
        }
      }

      foreach (VecKey vk in VecLenOf.Values) {
        if (predicate(vk)) {
          matching.Add(vk);
        }
      }

      foreach (Dictionary<VecKey, int> map in VecUpperBound.Values) {
        foreach (VecKey vk in map.Keys) {
          if (predicate(vk)) {
            matching.Add(vk);
          }
        }
      }

      foreach (VecKey vk in matching) {
        InvalidateVecKey(vk);
      }
    }

    public VecKey ResolveVecValue(IrOperand op) {
      if (op.IsParam) {
        return VecKey.Param(op.Index);
      }

      if (TempVecKey.TryGetValue(op.Index, out VecKey vk)) {
        return vk;
      }

      return VecKey.Temp(op.Index);
    }
  }

  public static IrModule Run(IrModule module) {
    ArgumentNullException.ThrowIfNull(module);
    int n = module.Functions.Count;
    if (n == 0) {
      return module;
    }

    bool[][] mayResizeMutParam = ComputeMayResizeMutParam(module);
    bool[] pinned = CollectPinnedFunctions(module);

    // Order SCCs top-down (callers before callees) for sound inter-procedural length-relation summaries.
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

    var interprocEntryStates = new FactState?[n];
    var interprocCallCount = new int[n];

    for (int sIdx = sccs.Count - 1; sIdx >= 0; sIdx--) {
      foreach (int fIdx in sccs[sIdx]) {
        IrFunction fn = module.Functions[fIdx];
        if (module.ShutdownFuncId == fn.Id || fn.Blocks.Count == 0) {
          continue;
        }

        FactState? seed = !pinned[fIdx] && !isRecursive[fIdx] && interprocCallCount[fIdx] > 0
            ? interprocEntryStates[fIdx]
            : null;

        OptimizeFunction(
            module,
            fn,
            mayResizeMutParam,
            seed,
            pinned,
            isRecursive,
            interprocEntryStates,
            interprocCallCount);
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

  // ---------------------------------------------------------------------------
  // Inter-procedural @mut vector resize summary (fixed point over direct calls)
  // ---------------------------------------------------------------------------

  private static bool[][] ComputeMayResizeMutParam(IrModule module) {
    int n = module.Functions.Count;
    var mayResize = new bool[n][];
    var aliasesPerFn = new PointerAliasInfo[n];

    for (int f = 0; f < n; f++) {
      IrFunction fn = module.Functions[f];
      int pCount = fn.Parameters.Length;
      mayResize[f] = new bool[pCount];
      aliasesPerFn[f] = PointerAliasInfo.Analyze(fn);

      for (int p = 0; p < pCount; p++) {
        IrParam param = fn.Parameters[p];
        if (param.Ownership != IrParamOwnership.Mut) {
          continue;
        }

        // Non-vector @mut params (e.g. structs containing vectors) default to conservative true.
        if (module.Types.GetType(param.Type) is not IrPtrType pt
            || module.Types.GetType(pt.TargetType).Kind != IrTypeKind.Vector) {
          mayResize[f][p] = true;
        }
      }

      PointerAliasInfo aliases = aliasesPerFn[f];
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case CollectionMutation mutation:
              MarkDirectMutParam(mutation.PlacePtr, aliases, mayResize[f]);
              break;

            case VecPush vp:
              MarkDirectMutParam(vp.VecPtr, aliases, mayResize[f]);
              break;

            case VecPop vpop:
              MarkDirectMutParam(vpop.VecPtr, aliases, mayResize[f]);
              break;

            case StorePtr sp:
              MarkDirectMutParam(sp.Ptr, aliases, mayResize[f]);
              break;

            case CallClosure cc:
              foreach (IrOperand arg in cc.Arguments) {
                MarkAnyAliasedMutParam(arg, aliases, mayResize[f]);
              }
              break;

            case CallIface ci:
              MarkAnyAliasedMutParam(ci.Receiver, aliases, mayResize[f]);
              foreach (IrOperand arg in ci.Arguments) {
                MarkAnyAliasedMutParam(arg, aliases, mayResize[f]);
              }
              break;

            case CallRuntime crt when !crt.Op.IsPureMath():
              foreach (IrOperand arg in crt.Arguments) {
                MarkAnyAliasedMutParam(arg, aliases, mayResize[f]);
              }
              break;
          }
        }
      }
    }

    bool changed = true;
    while (changed) {
      changed = false;
      for (int f = 0; f < n; f++) {
        IrFunction fn = module.Functions[f];
        PointerAliasInfo aliases = aliasesPerFn[f];
        foreach (IrBasicBlock block in fn.Blocks) {
          foreach (IrInstruction instr in block.Instructions) {
            if (instr is not CallDirect cd) {
              continue;
            }

            int calleeIdx = cd.Callee.Index;
            bool[] calleeFlags = mayResize[calleeIdx];
            for (int a = 0; a < cd.Arguments.Length; a++) {
              if (!calleeFlags[a]) {
                continue;
              }

              if (TryGetDirectMutParam(cd.Arguments[a], aliases, out int mp) && !mayResize[f][mp]) {
                mayResize[f][mp] = true;
                changed = true;
              }
            }
          }
        }
      }
    }

    return mayResize;
  }

  private static void MarkDirectMutParam(IrOperand ptrOp, PointerAliasInfo aliases, bool[] flags) {
    if (TryGetDirectMutParam(ptrOp, aliases, out int mp) && (uint) mp < (uint) flags.Length) {
      flags[mp] = true;
    }
  }

  private static void MarkAnyAliasedMutParam(IrOperand op, PointerAliasInfo aliases, bool[] flags) {
    if (op.IsParam && (uint) op.Index < (uint) flags.Length) {
      flags[op.Index] = true;
      return;
    }

    if (op.IsTemp && aliases.PtrToMutParams.TryGetValue(op.Index, out HashSet<int>? set)) {
      foreach (int mp in set) {
        if ((uint) mp < (uint) flags.Length) {
          flags[mp] = true;
        }
      }
    }
  }

  // ---------------------------------------------------------------------------
  // Per-function forward dataflow & rewrite
  // ---------------------------------------------------------------------------

  private static void OptimizeFunction(
      IrModule module,
      IrFunction fn,
      bool[][] mayResizeMutParam,
      FactState? initialEntryState,
      bool[] pinned,
      bool[] isRecursive,
      FactState?[] interprocEntryStates,
      int[] interprocCallCount) {
    bool hasCandidate = false;
    bool hasDirectCall = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is StrByteAt { Unchecked: false }
            || (instr is VecGet vg && !vg.Unchecked)
            || (instr is VecElemAddr vea && !vea.Unchecked)
            || (instr is VecSwap vs && !vs.Unchecked)) {
          hasCandidate = true;
        } else if (instr is CallDirect) {
          hasDirectCall = true;
        }
      }
    }

    if (!hasCandidate && !hasDirectCall) {
      return;
    }

    IrCfg cfg = IrCfg.Build(fn);
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);

    // Precompute SSA defining instructions and derived pointer metadata for fast lookups.
    var tempDef = new IrInstruction?[fn.Temps.Count];
    var isDerivedSubobjectPtr = new bool[fn.Temps.Count];
    var fieldPtrOrigin = new Dictionary<int, VecKey>();

    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr.DefinedTemp is { } d && (uint) d.Index < (uint) tempDef.Length) {
          tempDef[d.Index] = instr;
        }
      }
    }

    // Propagate derived-subobject pointer classification (FieldAddr, VecElemAddr, MapElemAddr,
    // PoolElemAddr, IfaceFieldAddr, CellAddr) and direct struct-field vector pointers.
    bool ptrChanged = true;
    while (ptrChanged) {
      ptrChanged = false;
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case FieldAddr fa:
              if (!isDerivedSubobjectPtr[fa.Dest.Index]) {
                isDerivedSubobjectPtr[fa.Dest.Index] = true;
                ptrChanged = true;
              }

              if (!fieldPtrOrigin.ContainsKey(fa.Dest.Index)) {
                if (TryGetDirectMutParam(fa.TargetPtr, aliases, out int mp)) {
                  fieldPtrOrigin[fa.Dest.Index] = VecKey.FieldOfMutParam(mp, fa.FieldIndex);
                  ptrChanged = true;
                } else if (TryGetDirectSlot(fa.TargetPtr, aliases, out int s)) {
                  fieldPtrOrigin[fa.Dest.Index] = VecKey.FieldOfSlot(s, fa.FieldIndex);
                  ptrChanged = true;
                }
              }
              break;

            case VecElemAddr va:
              if (!isDerivedSubobjectPtr[va.Dest.Index]) {
                isDerivedSubobjectPtr[va.Dest.Index] = true;
                ptrChanged = true;
              }
              break;

            case MapElemAddr ma:
              if (!isDerivedSubobjectPtr[ma.Dest.Index]) {
                isDerivedSubobjectPtr[ma.Dest.Index] = true;
                ptrChanged = true;
              }
              break;

            case PoolElemAddr pa:
              if (!isDerivedSubobjectPtr[pa.Dest.Index]) {
                isDerivedSubobjectPtr[pa.Dest.Index] = true;
                ptrChanged = true;
              }
              break;

            case IfaceFieldAddr ia:
              if (!isDerivedSubobjectPtr[ia.Dest.Index]) {
                isDerivedSubobjectPtr[ia.Dest.Index] = true;
                ptrChanged = true;
              }
              break;

            case CellAddr ca:
              if (!isDerivedSubobjectPtr[ca.Dest.Index]) {
                isDerivedSubobjectPtr[ca.Dest.Index] = true;
                ptrChanged = true;
              }
              break;

            case Copy cp when cp.Source.IsTemp:
              if (isDerivedSubobjectPtr[cp.Source.Index] && !isDerivedSubobjectPtr[cp.Dest.Index]) {
                isDerivedSubobjectPtr[cp.Dest.Index] = true;
                ptrChanged = true;
              }

              if (fieldPtrOrigin.TryGetValue(cp.Source.Index, out VecKey cfk) && !fieldPtrOrigin.ContainsKey(cp.Dest.Index)) {
                fieldPtrOrigin[cp.Dest.Index] = cfk;
                ptrChanged = true;
              }
              break;

            case Move mv when mv.Source.IsTemp:
              if (isDerivedSubobjectPtr[mv.Source.Index] && !isDerivedSubobjectPtr[mv.Dest.Index]) {
                isDerivedSubobjectPtr[mv.Dest.Index] = true;
                ptrChanged = true;
              }

              if (fieldPtrOrigin.TryGetValue(mv.Source.Index, out VecKey mfk) && !fieldPtrOrigin.ContainsKey(mv.Dest.Index)) {
                fieldPtrOrigin[mv.Dest.Index] = mfk;
                ptrChanged = true;
              }
              break;
          }
        }
      }
    }

    var entryStates = new FactState?[cfg.BlockCount];
    entryStates[0] = initialEntryState is not null ? initialEntryState.Clone() : new FactState();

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

      FactState state = entryStates[b]!.Clone();
      TransferBlock(
          module,
          fn,
          fn.Blocks[b],
          state,
          aliases,
          isDerivedSubobjectPtr,
          fieldPtrOrigin,
          mayResizeMutParam,
          rewrite: false,
          pinned: null,
          isRecursive: null,
          interprocEntryStates: null,
          interprocCallCount: null);

      PropagateTerminatorEdges(
          module,
          fn,
          fn.Blocks[b].Terminator,
          state,
          cfg,
          tempDef,
          entryStates,
          worklist,
          inQueue);
    }

    // Final replay pass using converged fixed-point entry states to mark provably safe checks
    // and propagate inter-procedural length relations to callees.
    foreach (int b in cfg.Rpo) {
      if (entryStates[b] is null) {
        continue;
      }

      FactState state = entryStates[b]!.Clone();
      TransferBlock(
          module,
          fn,
          fn.Blocks[b],
          state,
          aliases,
          isDerivedSubobjectPtr,
          fieldPtrOrigin,
          mayResizeMutParam,
          rewrite: true,
          pinned: pinned,
          isRecursive: isRecursive,
          interprocEntryStates: interprocEntryStates,
          interprocCallCount: interprocCallCount);
    }
  }

  private static void PropagateTerminatorEdges(
      IrModule module,
      IrFunction fn,
      IrTerminator? term,
      FactState exitState,
      IrCfg cfg,
      IrInstruction?[] tempDef,
      FactState?[] entryStates,
      Queue<int> worklist,
      bool[] inQueue) {
    switch (term) {
      case Br br:
        PushEdge(br.Target.Index, exitState, cfg, entryStates, worklist, inQueue);
        break;

      case BrIf brIf: {
          IrOperand cond = brIf.Condition;
          bool inverted = false;
          while (cond.IsTemp && (uint) cond.Index < (uint) tempDef.Length && tempDef[cond.Index] is Not notInstr) {
            inverted = !inverted;
            cond = notInstr.Operand;
          }

          if (cond.IsTemp
              && (uint) cond.Index < (uint) tempDef.Length
              && tempDef[cond.Index] is Cmp cmp
              && IrPassHelpers.GetOperandTypeId(fn, cmp.Left) == module.Types.Int) {
            IrCmpOp trueOp = inverted ? NegateCmp(cmp.Op) : cmp.Op;
            IrCmpOp falseOp = NegateCmp(trueOp);

            FactState trueState = exitState.Clone();
            ApplyIntComparison(trueState, trueOp, cmp.Left, cmp.Right);
            PushEdge(brIf.TrueTarget.Index, trueState, cfg, entryStates, worklist, inQueue);

            FactState falseState = exitState.Clone();
            ApplyIntComparison(falseState, falseOp, cmp.Left, cmp.Right);
            PushEdge(brIf.FalseTarget.Index, falseState, cfg, entryStates, worklist, inQueue);
          } else {
            PushEdge(brIf.TrueTarget.Index, exitState, cfg, entryStates, worklist, inQueue);
            PushEdge(brIf.FalseTarget.Index, exitState, cfg, entryStates, worklist, inQueue);
          }
          break;
        }

      case Switch sw: {
          bool isIntScrutinee = IrPassHelpers.GetOperandTypeId(fn, sw.Scrutinee) == module.Types.Int;
          foreach ((int caseValue, IrBlockId target) in sw.Cases) {
            if (isIntScrutinee) {
              FactState caseState = exitState.Clone();
              SetConstOnOperandAndAlias(caseState, sw.Scrutinee, caseValue);
              PushEdge(target.Index, caseState, cfg, entryStates, worklist, inQueue);
            } else {
              PushEdge(target.Index, exitState, cfg, entryStates, worklist, inQueue);
            }
          }

          if (sw.DefaultTarget is { } defaultTarget) {
            PushEdge(defaultTarget.Index, exitState, cfg, entryStates, worklist, inQueue);
          }
          break;
        }
    }
  }

  private static void PushEdge(
      int succ,
      FactState edgeState,
      IrCfg cfg,
      FactState?[] entryStates,
      Queue<int> worklist,
      bool[] inQueue) {
    if ((uint) succ >= (uint) cfg.BlockCount || !cfg.Reachable[succ]) {
      return;
    }

    if (entryStates[succ] is null) {
      entryStates[succ] = edgeState.Clone();
      if (!inQueue[succ]) {
        inQueue[succ] = true;
        worklist.Enqueue(succ);
      }
    } else if (entryStates[succ]!.JoinFrom(edgeState)) {
      if (!inQueue[succ]) {
        inQueue[succ] = true;
        worklist.Enqueue(succ);
      }
    }
  }

  private static void TransferBlock(
      IrModule module,
      IrFunction fn,
      IrBasicBlock block,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin,
      bool[][] mayResizeMutParam,
      bool rewrite,
      bool[]? pinned,
      bool[]? isRecursive,
      FactState?[]? interprocEntryStates,
      int[]? interprocCallCount) {
    IrTypeTable types = module.Types;
    List<IrInstruction> instrs = block.Instructions;

    for (int i = 0; i < instrs.Count; i++) {
      IrInstruction instr = instrs[i];

      switch (instr) {
        case ConstInt ci:
          state.SetConst(IntVar.Temp(ci.Dest.Index), ci.Value);
          break;

        case Copy cp:
          TransferCopyOrMove(fn, types, cp.Dest, cp.Source, state);
          break;

        case Move mv:
          TransferCopyOrMove(fn, types, mv.Dest, mv.Source, state);
          break;

        case LoadSlot ls: {
            IrTypeId slotType = fn.Slots[ls.Slot.Index].Type;
            if (slotType == types.Int) {
              IntVar slotVar = IntVar.Slot(ls.Slot.Index);
              IntFactSnapshot snap = state.CaptureIntFacts(slotVar);
              state.ApplyIntFacts(IntVar.Temp(ls.Dest.Index), snap);
              state.TempIntAlias[ls.Dest.Index] = slotVar;
            } else if (types.GetType(slotType).Kind is IrTypeKind.Vector or IrTypeKind.String) {
              state.TempVecKey[ls.Dest.Index] = VecKey.Slot(ls.Slot.Index);
            }
            break;
          }

        case StoreSlot ss: {
            IrTypeId slotType = fn.Slots[ss.Slot.Index].Type;
            if (slotType == types.Int) {
              IntVar srcVar = IntVar.FromOperand(ss.Value);
              IntFactSnapshot snap = state.CaptureIntFacts(srcVar);
              IntVar slotVar = IntVar.Slot(ss.Slot.Index);
              state.InvalidateIntVar(slotVar);
              state.ApplyIntFacts(slotVar, snap);
              state.SlotCopiesTemp[slotVar] = srcVar;
            } else if (types.GetType(slotType).Kind is IrTypeKind.Vector or IrTypeKind.String) {
              VecKey srcKey = state.ResolveVecValue(ss.Value);
              bool hasMinLen = state.MinVecLen.TryGetValue(srcKey, out long minLen);
              VecKey dstKey = VecKey.Slot(ss.Slot.Index);
              state.InvalidateVecKey(dstKey);
              state.RegisterKnownVec(dstKey);
              if (hasMinLen) {
                state.SetMinVecLen(dstKey, minLen);
              }
            } else if (types.GetType(slotType).Kind == IrTypeKind.Struct) {
              int sIdx = ss.Slot.Index;
              state.InvalidateVecKeysMatching(vk => vk.Kind == VecKeyKind.FieldOfSlot && vk.Id == sIdx);
            }
            break;
          }

        case LoadPtr lp: {
            IrTypeId destType = fn.Temps[lp.Dest.Index].Type;
            if (destType == types.Int) {
              if (TryGetDirectSlot(lp.Ptr, aliases, out int s)) {
                IntVar slotVar = IntVar.Slot(s);
                IntFactSnapshot snap = state.CaptureIntFacts(slotVar);
                state.ApplyIntFacts(IntVar.Temp(lp.Dest.Index), snap);
                state.TempIntAlias[lp.Dest.Index] = slotVar;
              }
            } else if (types.GetType(destType).Kind is IrTypeKind.Vector or IrTypeKind.String) {
              if (ResolveVecPtr(lp.Ptr, aliases, fieldPtrOrigin) is { } vk) {
                state.TempVecKey[lp.Dest.Index] = vk;
              }
            }
            break;
          }

        case FieldGet fg: {
            IrTypeId destType = fn.Temps[fg.Dest.Index].Type;
            if (types.GetType(destType).Kind is IrTypeKind.Vector or IrTypeKind.String) {
              if (fg.Target.IsParam) {
                state.TempVecKey[fg.Dest.Index] = VecKey.FieldOfParam(fg.Target.Index, fg.FieldIndex);
              }
            }
            break;
          }

        case StorePtr sp:
          HandleStorePtr(fn, types, sp, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case Add add when fn.Temps[add.Dest.Index].Type == types.Int:
          TransferIntAdd(add.Dest, add.Left, add.Right, state);
          break;

        case Sub sub when fn.Temps[sub.Dest.Index].Type == types.Int:
          TransferIntSub(sub.Dest, sub.Left, sub.Right, state);
          break;

        case VecNew vn:
          if (vn.Elements.Length > 0) {
            state.SetMinVecLen(VecKey.Temp(vn.Dest.Index), vn.Elements.Length);
          }
          break;

        case VecLen vl:
          LearnLength(state, vl.Dest, vl.Vec);
          break;

        case StrByteLen sl:
          LearnLength(state, sl.Dest, sl.Str);
          break;

        case StrAppendSlot append:
          state.InvalidateVecKey(VecKey.Slot(append.Slot.Index));
          break;

        case StrAppendPtr append:
          InvalidateVecPtrTarget(fn, append.Ptr, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case StrByteAt read: {
            VecKey vk = state.ResolveVecValue(read.Str);
            if (rewrite && !read.Unchecked && IsProvenInBounds(state, vk, read.ByteIndex)) {
              instrs[i] = read with { Unchecked = true };
            }

            LearnValidIndexAccess(state, vk, read.ByteIndex);
            break;
          }

        case VecGet vg: {
            VecKey vk = state.ResolveVecValue(vg.Vec);
            if (rewrite && !vg.Unchecked && IsProvenInBounds(state, vk, vg.Index)) {
              instrs[i] = vg with { Unchecked = true };
            }

            LearnValidIndexAccess(state, vk, vg.Index);
            break;
          }

        case VecElemAddr vea: {
            VecKey? vkOpt = ResolveVecPtr(vea.VecPtr, aliases, fieldPtrOrigin);
            if (vkOpt is { } vk) {
              if (rewrite && !vea.Unchecked && IsProvenInBounds(state, vk, vea.Index)) {
                instrs[i] = vea with { Unchecked = true };
              }

              LearnValidIndexAccess(state, vk, vea.Index);
            }
            break;
          }

        case VecSwap vs: {
            VecKey? vkOpt = ResolveVecPtr(vs.VecPtr, aliases, fieldPtrOrigin);
            if (vkOpt is { } vk) {
              if (rewrite
                  && !vs.Unchecked
                  && IsProvenInBounds(state, vk, vs.IndexA)
                  && IsProvenInBounds(state, vk, vs.IndexB)) {
                instrs[i] = vs with { Unchecked = true };
              }

              LearnValidIndexAccess(state, vk, vs.IndexA);
              LearnValidIndexAccess(state, vk, vs.IndexB);
            }
            break;
          }

        case CollectionMutation mutation:
          InvalidateVecPtrTarget(fn, mutation.PlacePtr, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case VecPush vp:
          HandleVecPush(fn, vp.VecPtr, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case VecPop vpop:
          InvalidateVecPtrTarget(fn, vpop.VecPtr, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case CallDirect cd:
          if (rewrite && pinned is not null && isRecursive is not null && interprocEntryStates is not null && interprocCallCount is not null) {
            RecordInterprocCallFacts(module, fn, cd, state, aliases, fieldPtrOrigin, pinned, isRecursive, interprocEntryStates, interprocCallCount);
          }

          HandleCallDirect(module, fn, cd, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin, mayResizeMutParam);
          break;

        case CallClosure cc:
          HandleOpaqueCall(fn, types, cc.Arguments, receiver: null, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case CallIface ci:
          HandleOpaqueCall(fn, types, ci.Arguments, ci.Receiver, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
          break;

        case CallRuntime crt when !crt.Op.IsPureMath():
          foreach (IrOperand arg in crt.Arguments) {
            if (types.GetType(IrPassHelpers.GetOperandTypeId(fn, arg)).Kind == IrTypeKind.Ptr) {
              InvalidateOpaquePointerArg(fn, types, arg, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
            }
          }
          break;
      }
    }
  }

  private static void TransferCopyOrMove(
      IrFunction fn,
      IrTypeTable types,
      IrTempId dest,
      IrOperand source,
      FactState state) {
    IrTypeId destType = fn.Temps[dest.Index].Type;
    if (destType == types.Int) {
      IntVar srcVar = IntVar.FromOperand(source);
      IntFactSnapshot snap = state.CaptureIntFacts(srcVar);
      state.ApplyIntFacts(IntVar.Temp(dest.Index), snap);
      if (source.IsTemp && state.TempIntAlias.TryGetValue(source.Index, out IntVar aliasSlot)) {
        state.TempIntAlias[dest.Index] = aliasSlot;
      }
    } else if (types.GetType(destType).Kind is IrTypeKind.Vector or IrTypeKind.String) {
      VecKey srcKey = state.ResolveVecValue(source);
      if (srcKey.Kind != VecKeyKind.Temp) {
        state.TempVecKey[dest.Index] = srcKey;
      } else if (state.MinVecLen.TryGetValue(srcKey, out long minL)) {
        state.SetMinVecLen(VecKey.Temp(dest.Index), minL);
      }
    }
  }

  private static void TransferIntAdd(IrTempId dest, IrOperand left, IrOperand right, FactState state) {
    IntVar lv = IntVar.FromOperand(left);
    IntVar rv = IntVar.FromOperand(right);
    IntVar dv = IntVar.Temp(dest.Index);

    bool lIsConst = state.ConstValue.TryGetValue(lv, out long lc);
    bool rIsConst = state.ConstValue.TryGetValue(rv, out long rc);

    if (lIsConst && rIsConst) {
      state.SetConst(dv, unchecked(lc + rc));
    }

    if (rIsConst) {
      TransferIntAddConst(dv, lv, rc, state);
    } else if (lIsConst) {
      TransferIntAddConst(dv, rv, lc, state);
    }
  }

  private static void TransferIntSub(IrTempId dest, IrOperand left, IrOperand right, FactState state) {
    IntVar lv = IntVar.FromOperand(left);
    IntVar rv = IntVar.FromOperand(right);
    IntVar dv = IntVar.Temp(dest.Index);

    bool lIsConst = state.ConstValue.TryGetValue(lv, out long lc);
    bool rIsConst = state.ConstValue.TryGetValue(rv, out long rc);

    if (lIsConst && rIsConst) {
      state.SetConst(dv, unchecked(lc - rc));
    }

    if (rIsConst) {
      if (rc == 0) {
        state.ApplyIntFacts(dv, state.CaptureIntFacts(lv));
      } else if (rc > 0) {
        TransferIntSubPosConst(dv, lv, rc, state);
      } else if (rc > long.MinValue) {
        TransferIntAddConst(dv, lv, -rc, state);
      }
    }
  }

  private static void TransferIntAddConst(IntVar dv, IntVar x, long c, FactState state) {
    if (c == 0) {
      state.ApplyIntFacts(dv, state.CaptureIntFacts(x));
      return;
    }

    if (c < 0) {
      if (c > long.MinValue) {
        TransferIntSubPosConst(dv, x, -c, state);
      }
      return;
    }

    // c > 0: strictly check that x + c cannot wrap past INT64_MAX.
    bool cannotOverflow = (c == 1 && state.LessThanMaxInt.Contains(x))
        || (c <= MaxSafeVecStep && state.HasAnyStrictVecUpperBound(x));

    if (!cannotOverflow) {
      return;
    }

    if (state.LowerBound.TryGetValue(x, out long lb) && lb >= 0) {
      long newLb = lb <= long.MaxValue - c ? lb + c : long.MaxValue;
      state.SetLowerBound(dv, newLb);
    }

    if (state.VecUpperBound.TryGetValue(x, out Dictionary<VecKey, int>? map)) {
      foreach ((VecKey vk, int off) in map) {
        long newOff = off + c;
        if (newOff <= 0) {
          state.SetVecUpperBound(dv, vk, (int) newOff);
        }
      }
    }
  }

  private static void TransferIntSubPosConst(IntVar dv, IntVar x, long c, FactState state) {
    // c > 0: only propagate if x >= 0, which strictly rules out INT64_MIN underflow.
    if (!state.LowerBound.TryGetValue(x, out long lb) || lb < 0) {
      return;
    }

    if (lb >= c) {
      state.SetLowerBound(dv, lb - c);
    }

    if (state.VecUpperBound.TryGetValue(x, out Dictionary<VecKey, int>? map)) {
      foreach ((VecKey vk, int off) in map) {
        long newOff = off - c;
        if (newOff >= MinVecOffset) {
          state.SetVecUpperBound(dv, vk, (int) newOff);
        }
      }
    }
  }

  private static void HandleStorePtr(
      IrFunction fn,
      IrTypeTable types,
      StorePtr sp,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin) {
    IrTypeId valType = IrPassHelpers.GetOperandTypeId(fn, sp.Value);
    bool isIntStore = valType == types.Int;
    bool isVecStore = types.GetType(valType).Kind is IrTypeKind.Vector or IrTypeKind.String;
    bool isStructStore = types.GetType(valType).Kind == IrTypeKind.Struct;

    if (TryGetDirectSlot(sp.Ptr, aliases, out int directSlot)) {
      if (isIntStore) {
        IntFactSnapshot snap = state.CaptureIntFacts(IntVar.FromOperand(sp.Value));
        IntVar slotVar = IntVar.Slot(directSlot);
        state.InvalidateIntVar(slotVar);
        state.ApplyIntFacts(slotVar, snap);
      } else if (isVecStore) {
        VecKey srcKey = state.ResolveVecValue(sp.Value);
        bool hasMin = state.MinVecLen.TryGetValue(srcKey, out long minL);
        VecKey dstKey = VecKey.Slot(directSlot);
        state.InvalidateVecKey(dstKey);
        if (hasMin) {
          state.SetMinVecLen(dstKey, minL);
        }
      } else if (isStructStore) {
        state.InvalidateVecKeysMatching(vk => vk.Kind == VecKeyKind.FieldOfSlot && vk.Id == directSlot);
      }
      return;
    }

    if (TryGetDirectMutParam(sp.Ptr, aliases, out int directMutParam)) {
      if (isVecStore) {
        VecKey srcKey = state.ResolveVecValue(sp.Value);
        bool hasMin = state.MinVecLen.TryGetValue(srcKey, out long minL);
        VecKey dstKey = VecKey.MutParam(directMutParam);
        state.InvalidateVecKey(dstKey);
        if (hasMin) {
          state.SetMinVecLen(dstKey, minL);
        }

        InvalidateGlobalsIfFunctionObservesState(fn, state);
      } else if (isStructStore) {
        state.InvalidateVecKeysMatching(vk => vk.Kind == VecKeyKind.FieldOfMutParam && vk.Id == directMutParam);
        InvalidateGlobalsIfFunctionObservesState(fn, state);
      }
      return;
    }

    if (TryGetDirectGlobal(sp.Ptr, aliases, out IrGlobalId directGlobal)) {
      if (isVecStore) {
        VecKey srcKey = state.ResolveVecValue(sp.Value);
        bool hasMin = state.MinVecLen.TryGetValue(srcKey, out long minL);
        VecKey dstKey = VecKey.Global(directGlobal.Index);
        state.InvalidateVecKey(dstKey);
        if (hasMin) {
          state.SetMinVecLen(dstKey, minL);
        }
      }
      return;
    }

    if (sp.Ptr.IsTemp && fieldPtrOrigin.TryGetValue(sp.Ptr.Index, out VecKey fieldKey)) {
      if (isVecStore) {
        VecKey srcKey = state.ResolveVecValue(sp.Value);
        bool hasMin = state.MinVecLen.TryGetValue(srcKey, out long minL);
        state.InvalidateVecKey(fieldKey);
        if (hasMin) {
          state.SetMinVecLen(fieldKey, minL);
        }
      }
      return;
    }

    // Writing to an element/sub-field via VecElemAddr/FieldAddr/MapElemAddr/PoolElemAddr/IfaceFieldAddr/CellAddr
    // cannot overwrite a top-level int slot or resize a top-level vector slot/param/global.
    if (sp.Ptr.IsTemp && isDerivedSubobjectPtr[sp.Ptr.Index]) {
      return;
    }

    // Conservative fallback for any unknown pointer store.
    if (isIntStore) {
      foreach (int sIdx in aliases.AddressTakenSlots) {
        if (fn.Slots[sIdx].Type == types.Int) {
          state.InvalidateIntVar(IntVar.Slot(sIdx));
        }
      }
    }

    if (isVecStore || isStructStore) {
      state.InvalidateVecKeysMatching(static vk => vk.Kind != VecKeyKind.Param);
    }
  }

  private static void HandleVecPush(
      IrFunction fn,
      IrOperand vecPtr,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin) {
    VecKey? targetOpt = ResolveVecPtr(vecPtr, aliases, fieldPtrOrigin);
    if (targetOpt is not { } target) {
      InvalidateVecPtrTarget(fn, vecPtr, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
      return;
    }

    // 1. Detach previously loaded temp snapshots of `target` (their old CoW copy did not grow).
    List<int>? detachTemps = null;
    foreach ((int t, VecKey vk) in state.TempVecKey) {
      if (vk == target) {
        (detachTemps ??= []).Add(t);
      }
    }

    if (detachTemps is not null) {
      foreach (int t in detachTemps) {
        state.TempVecKey.Remove(t);
      }
    }

    // 2. Old cached lengths of `target` are now strictly less than new len (`<= new_len - 1`).
    List<IntVar>? oldLenVars = null;
    foreach ((IntVar v, VecKey vk) in state.VecLenOf) {
      if (vk == target) {
        (oldLenVars ??= []).Add(v);
      }
    }

    if (oldLenVars is not null) {
      foreach (IntVar v in oldLenVars) {
        state.VecLenOf.Remove(v);
      }
    }

    // 3. Pushing 1 element increases len(target) by 1. Preserve exact push-builder induction
    // (`v <= len(target) + 0` -> `v <= new_len - 1`) and conservatively invalidate other bounds
    // (`off != 0`) and cached minimum lengths so push-before-read after `< v:len` stays checked.
    state.MinVecLen.Remove(target);
    foreach ((IntVar v, Dictionary<VecKey, int> map) in state.VecUpperBound) {
      if (map.TryGetValue(target, out int off)) {
        if (off == 0) {
          map[target] = -1;
          state.LessThanMaxInt.Add(v);
        } else {
          map.Remove(target);
        }
      }
    }

    if (target.Kind is VecKeyKind.MutParam or VecKeyKind.FieldOfMutParam) {
      InvalidateGlobalsIfFunctionObservesState(fn, state);
    }
  }

  private static void RecordInterprocCallFacts(
      IrModule module,
      IrFunction caller,
      CallDirect cd,
      FactState callerState,
      PointerAliasInfo aliases,
      Dictionary<int, VecKey> fieldPtrOrigin,
      bool[] pinned,
      bool[] isRecursive,
      FactState?[] interprocEntryStates,
      int[] interprocCallCount) {
    int calleeIdx = cd.Callee.Index;
    if (pinned[calleeIdx] || isRecursive[calleeIdx]) {
      return;
    }

    IrFunction callee = module.Functions[calleeIdx];
    IrTypeTable types = module.Types;
    var callFacts = new FactState();

    // Map each vector/string parameter of `callee` to the caller's resolved VecKey at this call site.
    var calleeVecParams = new List<(VecKey CalleeKey, VecKey CallerKey)>();
    for (int p = 0; p < cd.Arguments.Length && p < callee.Parameters.Length; p++) {
      IrParam param = callee.Parameters[p];
      IrType pType = types.GetType(param.Type);
      if (param.Ownership == IrParamOwnership.Mut) {
        if (pType is IrPtrType pt && types.GetType(pt.TargetType).Kind is IrTypeKind.Vector or IrTypeKind.String
            && ResolveVecPtr(cd.Arguments[p], aliases, fieldPtrOrigin) is { } callerPtrKey) {
          calleeVecParams.Add((VecKey.MutParam(p), callerPtrKey));
        }
      } else if (pType.Kind is IrTypeKind.Vector or IrTypeKind.String) {
        VecKey callerValKey = callerState.ResolveVecValue(cd.Arguments[p]);
        calleeVecParams.Add((VecKey.Param(p), callerValKey));
      }
    }

    // Propagate symbolic `param_i <= len(param_v) + offset` relations (offset <= 0),
    // and only seed `0 <= param_i` when accompanied by a proven length relation against a
    // vector/string parameter of `callee` (never widen unrelated index parameters).
    for (int p = 0; p < cd.Arguments.Length && p < callee.Parameters.Length; p++) {
      IrParam param = callee.Parameters[p];
      if (param.Ownership == IrParamOwnership.Mut || param.Type != types.Int) {
        continue;
      }

      IntVar callerInt = IntVar.FromOperand(cd.Arguments[p]);
      IntVar calleeParam = IntVar.Param(p);

      // Do not treat the trivial constant `0 <= len(v)` as an inter-procedural length relation.
      if (callerState.ConstValue.TryGetValue(callerInt, out long constArg) && constArg == 0) {
        continue;
      }

      bool hasVecUpperBound = false;
      foreach ((VecKey calleeVk, VecKey callerVk) in calleeVecParams) {
        if (callerState.TryGetVecUpperBound(callerInt, callerVk, out int off) && off <= 0) {
          callFacts.SetVecUpperBound(calleeParam, calleeVk, off);
          hasVecUpperBound = true;
        }
      }

      if (hasVecUpperBound && callerState.LowerBound.TryGetValue(callerInt, out long lb) && lb >= 0) {
        callFacts.SetLowerBound(calleeParam, lb);
      }
    }

    interprocCallCount[calleeIdx]++;
    if (interprocEntryStates[calleeIdx] is null) {
      interprocEntryStates[calleeIdx] = callFacts;
    } else {
      interprocEntryStates[calleeIdx]!.JoinFrom(callFacts);
    }
  }

  private static void InvalidateVecPtrTarget(
      IrFunction fn,
      IrOperand vecPtr,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin) {
    if (TryGetDirectSlot(vecPtr, aliases, out int directSlot)) {
      state.InvalidateVecKey(VecKey.Slot(directSlot));
      return;
    }

    if (TryGetDirectMutParam(vecPtr, aliases, out int directMutParam)) {
      state.InvalidateVecKey(VecKey.MutParam(directMutParam));
      InvalidateGlobalsIfFunctionObservesState(fn, state);
      return;
    }

    if (TryGetDirectGlobal(vecPtr, aliases, out IrGlobalId directGlobal)) {
      state.InvalidateVecKey(VecKey.Global(directGlobal.Index));
      return;
    }

    if (vecPtr.IsTemp && fieldPtrOrigin.TryGetValue(vecPtr.Index, out VecKey fieldKey)) {
      state.InvalidateVecKey(fieldKey);
      if (fieldKey.Kind == VecKeyKind.FieldOfMutParam) {
        InvalidateGlobalsIfFunctionObservesState(fn, state);
      }
      return;
    }

    if (vecPtr.IsTemp && isDerivedSubobjectPtr[vecPtr.Index]) {
      // Resizing a nested vector element (e.g. matrix[i]:push(x)) cannot resize top-level vectors,
      // only any temp loaded from that inner element.
      state.InvalidateVecKeysMatching(static vk => vk.Kind == VecKeyKind.Temp);
      return;
    }

    state.InvalidateVecKeysMatching(static vk => vk.Kind != VecKeyKind.Param);
  }

  private static void HandleCallDirect(
      IrModule module,
      IrFunction fn,
      CallDirect cd,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin,
      bool[][] mayResizeMutParam) {
    IrFunction callee = module.Functions[cd.Callee.Index];
    bool[] calleeMayResize = mayResizeMutParam[cd.Callee.Index];
    IrTypeTable types = module.Types;

    for (int a = 0; a < cd.Arguments.Length; a++) {
      IrParam param = callee.Parameters[a];
      if (param.Ownership != IrParamOwnership.Mut) {
        continue;
      }

      IrOperand arg = cd.Arguments[a];
      IrType argType = types.GetType(IrPassHelpers.GetOperandTypeId(fn, arg));
      if (argType is IrPtrType pt && pt.TargetType == types.Int) {
        if (TryGetDirectSlot(arg, aliases, out int s)) {
          state.InvalidateIntVar(IntVar.Slot(s));
        } else if (!arg.IsTemp || !isDerivedSubobjectPtr[arg.Index]) {
          foreach (int sIdx in aliases.AddressTakenSlots) {
            if (fn.Slots[sIdx].Type == types.Int) {
              state.InvalidateIntVar(IntVar.Slot(sIdx));
            }
          }
        }
      } else if (calleeMayResize[a]) {
        if (argType is IrPtrType ptStruct && types.GetType(ptStruct.TargetType).Kind == IrTypeKind.Struct) {
          InvalidateStructPtrFieldVecs(fn, arg, state, aliases, isDerivedSubobjectPtr);
        } else {
          InvalidateVecPtrTarget(fn, arg, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
        }
      }
    }

    if (callee.ModuleStateEffects.WritesModuleState) {
      state.InvalidateVecKeysMatching(static vk => vk.Kind == VecKeyKind.Global);
    }
  }

  private static void HandleOpaqueCall(
      IrFunction fn,
      IrTypeTable types,
      System.Collections.Immutable.ImmutableArray<IrOperand> args,
      IrOperand? receiver,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin) {
    if (receiver is { } recv && types.GetType(IrPassHelpers.GetOperandTypeId(fn, recv)).Kind == IrTypeKind.Ptr) {
      InvalidateOpaquePointerArg(fn, types, recv, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
    }

    foreach (IrOperand arg in args) {
      if (types.GetType(IrPassHelpers.GetOperandTypeId(fn, arg)).Kind == IrTypeKind.Ptr) {
        InvalidateOpaquePointerArg(fn, types, arg, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
      }
    }

    // Closures and interface methods may write module globals.
    state.InvalidateVecKeysMatching(static vk => vk.Kind == VecKeyKind.Global);
  }

  private static void InvalidateOpaquePointerArg(
      IrFunction fn,
      IrTypeTable types,
      IrOperand arg,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr,
      Dictionary<int, VecKey> fieldPtrOrigin) {
    IrType argType = types.GetType(IrPassHelpers.GetOperandTypeId(fn, arg));
    if (argType is IrPtrType pt && pt.TargetType == types.Int) {
      if (TryGetDirectSlot(arg, aliases, out int s)) {
        state.InvalidateIntVar(IntVar.Slot(s));
      } else if (!arg.IsTemp || !isDerivedSubobjectPtr[arg.Index]) {
        foreach (int sIdx in aliases.AddressTakenSlots) {
          if (fn.Slots[sIdx].Type == types.Int) {
            state.InvalidateIntVar(IntVar.Slot(sIdx));
          }
        }
      }
    } else if (argType is IrPtrType ptStruct && types.GetType(ptStruct.TargetType).Kind == IrTypeKind.Struct) {
      InvalidateStructPtrFieldVecs(fn, arg, state, aliases, isDerivedSubobjectPtr);
    } else {
      InvalidateVecPtrTarget(fn, arg, state, aliases, isDerivedSubobjectPtr, fieldPtrOrigin);
    }
  }

  private static void InvalidateStructPtrFieldVecs(
      IrFunction fn,
      IrOperand structPtr,
      FactState state,
      PointerAliasInfo aliases,
      bool[] isDerivedSubobjectPtr) {
    if (TryGetDirectSlot(structPtr, aliases, out int s)) {
      state.InvalidateVecKeysMatching(vk => vk.Kind == VecKeyKind.FieldOfSlot && vk.Id == s);
      return;
    }

    if (TryGetDirectMutParam(structPtr, aliases, out int mp)) {
      state.InvalidateVecKeysMatching(vk => vk.Kind == VecKeyKind.FieldOfMutParam && vk.Id == mp);
      InvalidateGlobalsIfFunctionObservesState(fn, state);
      return;
    }

    if (structPtr.IsTemp && isDerivedSubobjectPtr[structPtr.Index]) {
      return;
    }

    state.InvalidateVecKeysMatching(static vk =>
        vk.Kind is VecKeyKind.FieldOfSlot or VecKeyKind.FieldOfMutParam or VecKeyKind.Global or VecKeyKind.Temp);
  }

  private static void InvalidateGlobalsIfFunctionObservesState(IrFunction fn, FactState state) {
    if (fn.ModuleStateEffects.ReadsModuleState || fn.ModuleStateEffects.WritesModuleState) {
      state.InvalidateVecKeysMatching(static vk => vk.Kind == VecKeyKind.Global);
    }
  }

  // ---------------------------------------------------------------------------
  // Bounds checking query, post-access learning, and branch refinement
  // ---------------------------------------------------------------------------

  private static void LearnLength(FactState state, IrTempId dest, IrOperand value) {
    VecKey vk = state.ResolveVecValue(value);
    IntVar dv = IntVar.Temp(dest.Index);
    state.SetLowerBound(dv, state.MinVecLen.GetValueOrDefault(vk));
    state.SetVecUpperBound(dv, vk, 0);
    state.VecLenOf[dv] = vk;
  }

  private static bool IsProvenInBounds(FactState state, VecKey vk, IrOperand indexOp) {
    IntVar iv = IntVar.FromOperand(indexOp);
    if (!state.LowerBound.TryGetValue(iv, out long lb) || lb < 0) {
      return false;
    }

    if (state.TryGetVecUpperBound(iv, vk, out int offset) && offset <= -1) {
      return true;
    }

    if (state.ConstValue.TryGetValue(iv, out long c)
        && c >= 0
        && state.MinVecLen.TryGetValue(vk, out long minLen)
        && c < minLen) {
      return true;
    }

    return false;
  }

  private static void LearnValidIndexAccess(FactState state, VecKey vk, IrOperand indexOp) {
    IntVar iv = IntVar.FromOperand(indexOp);
    state.SetLowerBound(iv, 0);
    state.SetVecUpperBound(iv, vk, -1);

    if (indexOp.IsTemp && state.TempIntAlias.TryGetValue(indexOp.Index, out IntVar aliasSlot)) {
      state.SetLowerBound(aliasSlot, 0);
      state.SetVecUpperBound(aliasSlot, vk, -1);
    }

    if (state.LowerBound.TryGetValue(iv, out long lb) && lb >= 0 && lb < long.MaxValue) {
      state.SetMinVecLen(vk, lb + 1);
    } else {
      state.SetMinVecLen(vk, 1);
    }
  }

  private static void ApplyIntComparison(FactState state, IrCmpOp op, IrOperand leftOp, IrOperand rightOp) {
    IntVar lPrimary = IntVar.FromOperand(leftOp);
    IntVar rPrimary = IntVar.FromOperand(rightOp);

    IntVar? lAlias = leftOp.IsTemp && state.TempIntAlias.TryGetValue(leftOp.Index, out IntVar la) ? la : null;
    IntVar? rAlias = rightOp.IsTemp && state.TempIntAlias.TryGetValue(rightOp.Index, out IntVar ra) ? ra : null;

    // Capture right/left facts before mutation so both directions see consistent snapshots.
    IntFactSnapshot lSnap = state.CaptureIntFacts(lPrimary);
    IntFactSnapshot rSnap = state.CaptureIntFacts(rPrimary);

    ApplyDirectedComparison(state, op, lPrimary, lAlias, rSnap);
    ApplyDirectedComparison(state, FlipCmp(op), rPrimary, rAlias, lSnap);
  }

  private static void ApplyDirectedComparison(
      FactState state,
      IrCmpOp op,
      IntVar lhs,
      IntVar? lhsAlias,
      IntFactSnapshot rhs) {
    IntVar? lhsOrigin = lhsAlias is { } slotAlias && state.SlotCopiesTemp.TryGetValue(slotAlias, out IntVar orig)
        ? orig
        : null;

    switch (op) {
      case IrCmpOp.Lt:
        // lhs < rhs
        state.LessThanMaxInt.Add(lhs);
        if (lhsAlias is { } la1) {
          state.LessThanMaxInt.Add(la1);
        }

        if (lhsOrigin is { } lo1) {
          state.LessThanMaxInt.Add(lo1);
        }

        if (rhs.VecUpperBounds is not null) {
          foreach ((VecKey vk, int rOff) in rhs.VecUpperBounds) {
            int newOff = rOff > MinVecOffset ? rOff - 1 : MinVecOffset;
            state.SetVecUpperBound(lhs, vk, newOff);
            if (lhsAlias is { } la) {
              state.SetVecUpperBound(la, vk, newOff);
            }

            if (lhsOrigin is { } lo) {
              state.SetVecUpperBound(lo, vk, newOff);
            }
          }
        }
        break;

      case IrCmpOp.Le:
        // lhs <= rhs
        if (rhs.LessThanMax) {
          state.LessThanMaxInt.Add(lhs);
          if (lhsAlias is { } laLe) {
            state.LessThanMaxInt.Add(laLe);
          }

          if (lhsOrigin is { } loLe) {
            state.LessThanMaxInt.Add(loLe);
          }
        }

        if (rhs.VecUpperBounds is not null) {
          foreach ((VecKey vk, int rOff) in rhs.VecUpperBounds) {
            state.SetVecUpperBound(lhs, vk, rOff);
            if (lhsAlias is { } la) {
              state.SetVecUpperBound(la, vk, rOff);
            }

            if (lhsOrigin is { } lo) {
              state.SetVecUpperBound(lo, vk, rOff);
            }
          }
        }
        break;

      case IrCmpOp.Gt:
        // lhs > rhs  ==>  lhs >= rhs + 1
        if (rhs.HasConst && rhs.Const < long.MaxValue && rhs.Const + 1 >= 0) {
          long lb = rhs.Const + 1;
          SetLowerAndVecLen(state, lhs, lhsAlias, lb);
        } else if (rhs.HasLower && rhs.Lower < long.MaxValue && rhs.Lower + 1 >= 0) {
          long lb = rhs.Lower + 1;
          SetLowerAndVecLen(state, lhs, lhsAlias, lb);
        }
        break;

      case IrCmpOp.Ge:
        // lhs >= rhs
        if (rhs.HasConst && rhs.Const >= 0) {
          SetLowerAndVecLen(state, lhs, lhsAlias, rhs.Const);
        } else if (rhs.HasLower && rhs.Lower >= 0) {
          SetLowerAndVecLen(state, lhs, lhsAlias, rhs.Lower);
        }
        break;

      case IrCmpOp.Eq:
        // lhs == rhs: apply both <= and >= plus constant equality.
        if (rhs.HasConst) {
          state.SetConst(lhs, rhs.Const);
          if (lhsAlias is { } laConst) {
            state.SetConst(laConst, rhs.Const);
          }

          if (rhs.Const > 0) {
            SetMinLenIfVecLenVar(state, lhs, lhsAlias, rhs.Const);
          }
        } else {
          if (rhs.HasLower && rhs.Lower >= 0) {
            SetLowerAndVecLen(state, lhs, lhsAlias, rhs.Lower);
          }

          if (rhs.LessThanMax) {
            state.LessThanMaxInt.Add(lhs);
            if (lhsAlias is { } laLt) {
              state.LessThanMaxInt.Add(laLt);
            }
          }
        }

        if (rhs.VecUpperBounds is not null) {
          foreach ((VecKey vk, int rOff) in rhs.VecUpperBounds) {
            state.SetVecUpperBound(lhs, vk, rOff);
            if (lhsAlias is { } la) {
              state.SetVecUpperBound(la, vk, rOff);
            }
          }
        }

        if (rhs.VecLenOf is { } rhsLenVk) {
          state.VecLenOf[lhs] = rhsLenVk;
          if (lhsAlias is { } la) {
            state.VecLenOf[la] = rhsLenVk;
          }
        }
        break;

      case IrCmpOp.Ne:
        // lhs != 0 when lhs >= 0  ==>  lhs >= 1
        if (rhs.HasConst && rhs.Const < long.MaxValue) {
          long c = rhs.Const;
          if (state.LowerBound.TryGetValue(lhs, out long curLb) && curLb == c && c + 1 >= 0) {
            SetLowerAndVecLen(state, lhs, lhsAlias, c + 1);
          } else if (c == 0 && state.VecLenOf.TryGetValue(lhs, out VecKey vk)) {
            state.SetLowerBound(lhs, 1);
            if (lhsAlias is { } la) {
              state.SetLowerBound(la, 1);
            }
            state.SetMinVecLen(vk, 1);
          }
        }
        break;
    }
  }

  private static void SetLowerAndVecLen(FactState state, IntVar lhs, IntVar? lhsAlias, long lb) {
    state.SetLowerBound(lhs, lb);
    if (lhsAlias is { } la) {
      state.SetLowerBound(la, lb);
    }

    if (lb > 0) {
      SetMinLenIfVecLenVar(state, lhs, lhsAlias, lb);
    }
  }

  private static void SetMinLenIfVecLenVar(FactState state, IntVar lhs, IntVar? lhsAlias, long minLen) {
    if (state.VecLenOf.TryGetValue(lhs, out VecKey vk)) {
      state.SetMinVecLen(vk, minLen);
    }

    if (lhsAlias is { } la && state.VecLenOf.TryGetValue(la, out VecKey vkAlias)) {
      state.SetMinVecLen(vkAlias, minLen);
    }
  }

  private static void SetConstOnOperandAndAlias(FactState state, IrOperand op, long value) {
    IntVar iv = IntVar.FromOperand(op);
    state.SetConst(iv, value);
    if (op.IsTemp && state.TempIntAlias.TryGetValue(op.Index, out IntVar aliasSlot)) {
      state.SetConst(aliasSlot, value);
    }

    if (value > 0) {
      SetMinLenIfVecLenVar(
          state,
          iv,
          op.IsTemp && state.TempIntAlias.TryGetValue(op.Index, out IntVar la) ? la : null,
          value);
    }
  }

  private static IrCmpOp NegateCmp(IrCmpOp op) => op switch {
    IrCmpOp.Eq => IrCmpOp.Ne,
    IrCmpOp.Ne => IrCmpOp.Eq,
    IrCmpOp.Lt => IrCmpOp.Ge,
    IrCmpOp.Le => IrCmpOp.Gt,
    IrCmpOp.Gt => IrCmpOp.Le,
    IrCmpOp.Ge => IrCmpOp.Lt,
    _ => op,
  };

  private static IrCmpOp FlipCmp(IrCmpOp op) => op switch {
    IrCmpOp.Eq => IrCmpOp.Eq,
    IrCmpOp.Ne => IrCmpOp.Ne,
    IrCmpOp.Lt => IrCmpOp.Gt,
    IrCmpOp.Le => IrCmpOp.Ge,
    IrCmpOp.Gt => IrCmpOp.Lt,
    IrCmpOp.Ge => IrCmpOp.Le,
    _ => op,
  };

  // ---------------------------------------------------------------------------
  // Pointer target resolution helpers
  // ---------------------------------------------------------------------------

  private static VecKey? ResolveVecPtr(
      IrOperand ptrOp,
      PointerAliasInfo aliases,
      Dictionary<int, VecKey> fieldPtrOrigin) {
    if (TryGetDirectMutParam(ptrOp, aliases, out int mp)) {
      return VecKey.MutParam(mp);
    }

    if (TryGetDirectSlot(ptrOp, aliases, out int s)) {
      return VecKey.Slot(s);
    }

    if (TryGetDirectGlobal(ptrOp, aliases, out IrGlobalId g)) {
      return VecKey.Global(g.Index);
    }

    if (ptrOp.IsTemp && fieldPtrOrigin.TryGetValue(ptrOp.Index, out VecKey fk)) {
      return fk;
    }

    return null;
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

  private static bool TryGetDirectGlobal(IrOperand ptrOp, PointerAliasInfo aliases, out IrGlobalId globalId) {
    if (ptrOp.IsTemp && aliases.PtrToDirectGlobal.TryGetValue(ptrOp.Index, out globalId)) {
      return true;
    }

    globalId = default;
    return false;
  }
}
