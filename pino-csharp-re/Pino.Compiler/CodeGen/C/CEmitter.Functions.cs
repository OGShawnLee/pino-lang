using System.Globalization;
using System.Numerics;

using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Text;

namespace Pino.Compiler.CodeGen.C;

public sealed partial class CEmitter {
  // ---------------------------------------------------------------------------
  // VTables, Globals, Prototypes, Closure Thunks, Functions, and main()
  // ---------------------------------------------------------------------------

  private void EmitVTableDefinitions() {
    if (_module.VTables.Count == 0) {
      return;
    }

    _sb.Append("/* Interface VTable helper prototypes & static tables */\n");
    for (int i = 0; i < _module.VTables.Count; i++) {
      IrVTable vt = _module.VTables[i];
      var iface = (IrInterfaceType) _types.GetType(vt.InterfaceType);

      _sb.Append("static void pvt_drop_").Append(i).Append("(PinoAlloc* a, void* raw);\n");
      _sb.Append("static PinoIfaceBox* pvt_clone_").Append(i).Append("(PinoAlloc* a, const PinoIfaceBox* src);\n");
      _sb.Append("static bool pvt_eq_").Append(i).Append("(const PinoIfaceBox* a, const PinoIfaceBox* b);\n");
      _sb.Append("static PinoString pvt_tostr_").Append(i).Append("(PinoAlloc* a, const PinoIfaceBox* src);\n");

      for (int m = 0; m < iface.Methods.Length; m++) {
        IrInterfaceMethod method = iface.Methods[m];
        _sb.Append("static ").Append(CType(method.ReturnType)).Append(" pvt_m_").Append(i).Append('_').Append(m)
            .Append("(PinoIfaceBox* _box");
        for (int p = 0; p < method.Parameters.Length; p++) {
          IrClosureParam cp = method.Parameters[p];
          _sb.Append(", ").Append(CParamType(cp.Type, cp.Ownership)).Append(" a").Append(p);
        }
        _sb.Append(");\n");
      }

      for (int p = 0; p < iface.Properties.Length; p++) {
        _sb.Append("static void* pvt_prop_").Append(i).Append('_').Append(p).Append("(PinoIfaceBox* _box);\n");
      }

      string typeName = vt.TypeName ?? _types.GetType(vt.ConcreteStructType).Name;
      _sb.Append("static const ").Append(VTableStructCName(vt.InterfaceType)).Append(' ')
          .Append(VTableGlobalCName(vt.Id)).Append(" = {\n");
      _sb.Append("  \"").Append(EscapeCString(typeName)).Append("\",\n");
      _sb.Append("  pvt_drop_").Append(i).Append(",\n");
      _sb.Append("  pvt_clone_").Append(i).Append(",\n");
      _sb.Append("  pvt_eq_").Append(i).Append(",\n");
      _sb.Append("  pvt_tostr_").Append(i);
      for (int m = 0; m < iface.Methods.Length; m++) {
        _sb.Append(",\n  pvt_m_").Append(i).Append('_').Append(m);
      }
      for (int p = 0; p < iface.Properties.Length; p++) {
        _sb.Append(",\n  pvt_prop_").Append(i).Append('_').Append(p);
      }
      _sb.Append("\n};\n\n");
    }
  }

  private void EmitVTableHelperBodies() {
    if (_module.VTables.Count == 0) {
      return;
    }

    _sb.Append("/* Interface VTable thunk implementations */\n");
    for (int i = 0; i < _module.VTables.Count; i++) {
      IrVTable vt = _module.VTables[i];
      var iface = (IrInterfaceType) _types.GetType(vt.InterfaceType);
      var concreteStruct = (IrStructType) _types.GetType(vt.ConcreteStructType);
      string boxName = IfaceBoxCName(vt.ConcreteStructType);
      bool structRc = concreteStruct.IsRcManaged;

      // drop(a, raw)
      _sb.Append("static void pvt_drop_").Append(i).Append("(PinoAlloc* a, void* raw) {\n");
      _sb.Append("  ").Append(boxName).Append("* b = (").Append(boxName).Append("*)raw;\n");
      if (structRc) {
        _sb.Append("  ").Append(DropFnName(vt.ConcreteStructType)).Append("(b->value);\n");
      }
      _sb.Append("  pino_dealloc(a, b, sizeof(").Append(boxName).Append("));\n");
      _sb.Append("}\n\n");

      // clone(a, src)
      _sb.Append("static PinoIfaceBox* pvt_clone_").Append(i).Append("(PinoAlloc* a, const PinoIfaceBox* src) {\n");
      _sb.Append("  const ").Append(boxName).Append("* s = (const ").Append(boxName).Append("*)src;\n");
      _sb.Append("  ").Append(boxName).Append("* c = (").Append(boxName).Append("*)PINO_RC_ALLOC(a, sizeof(")
          .Append(boxName).Append("), ").Append(vt.ConcreteStructType.Index).Append(", 0, \"")
          .Append(EscapeCString(IrTypeTable.FormatLeakTypeName(_types, vt.InterfaceType))).Append("\");\n");
      _sb.Append("  c->value = s->value;\n");
      if (structRc) {
        _sb.Append("  ").Append(IncFnName(vt.ConcreteStructType)).Append("(c->value);\n");
      }
      _sb.Append("  return &c->base;\n");
      _sb.Append("}\n\n");

      // equals(a, b)
      _sb.Append("static bool pvt_eq_").Append(i).Append("(const PinoIfaceBox* a, const PinoIfaceBox* b) {\n");
      _sb.Append("  const ").Append(boxName).Append("* ba = (const ").Append(boxName).Append("*)a;\n");
      _sb.Append("  const ").Append(boxName).Append("* bb = (const ").Append(boxName).Append("*)b;\n");
      _sb.Append("  return ").Append(EqFnName(vt.ConcreteStructType)).Append("(ba->value, bb->value);\n");
      _sb.Append("}\n\n");

      // to_string(a, src)
      _sb.Append("static PinoString pvt_tostr_").Append(i).Append("(PinoAlloc* a, const PinoIfaceBox* src) {\n");
      _sb.Append("  (void)a;\n");
      _sb.Append("  const ").Append(boxName).Append("* s = (const ").Append(boxName).Append("*)src;\n");
      _sb.Append("  return ").Append(StrFnName(vt.ConcreteStructType)).Append("(s->value);\n");
      _sb.Append("}\n\n");

      // method thunks
      for (int m = 0; m < iface.Methods.Length; m++) {
        IrInterfaceMethod method = iface.Methods[m];
        IrFuncId thunkId = vt.MethodFuncIds[m];
        IrFunction thunkFn = _module.Functions[thunkId.Index];
        string retCType = CType(method.ReturnType);
        bool isVoid = method.ReturnType == _types.Void || method.ReturnType == _types.Never;

        _sb.Append("static ").Append(retCType).Append(" pvt_m_").Append(i).Append('_').Append(m)
            .Append("(PinoIfaceBox* _box");
        for (int p = 0; p < method.Parameters.Length; p++) {
          IrClosureParam cp = method.Parameters[p];
          _sb.Append(", ").Append(CParamType(cp.Type, cp.Ownership)).Append(" a").Append(p);
        }
        _sb.Append(") {\n");
        _sb.Append("  ").Append(boxName).Append("* b = (").Append(boxName).Append("*)_box;\n");

        if (method.IsMutating) {
          _sb.Append("  ").Append(isVoid ? string.Empty : "return ").Append(FuncCName(thunkId)).Append("(&b->value");
        } else {
          // Non-mutating CallIface borrows receiver; pass an rc_inc'd @owned copy of the boxed struct!
          _sb.Append("  ").Append(CType(vt.ConcreteStructType)).Append(" _self_copy = b->value;\n");
          if (structRc) {
            _sb.Append("  ").Append(IncFnName(vt.ConcreteStructType)).Append("(_self_copy);\n");
          }
          bool selfByConstPtr = IsPassByConstPtr(thunkFn.Parameters[0].Type, thunkFn.Parameters[0].Ownership);
          _sb.Append("  ").Append(isVoid ? string.Empty : "return ").Append(FuncCName(thunkId))
              .Append(selfByConstPtr ? "(&_self_copy" : "(_self_copy");
        }

        for (int p = 0; p < method.Parameters.Length; p++) {
          _sb.Append(", a").Append(p);
        }
        _sb.Append(");\n");
        _sb.Append("}\n\n");
      }

      // property address thunks (supports both direct fields and promoted embedded struct fields)
      for (int p = 0; p < iface.Properties.Length; p++) {
        IrInterfaceProperty prop = iface.Properties[p];
        _sb.Append("static void* pvt_prop_").Append(i).Append('_').Append(p).Append("(PinoIfaceBox* _box) {\n");
        _sb.Append("  ").Append(boxName).Append("* b = (").Append(boxName).Append("*)_box;\n");
        string accessPath = BuildFieldAccessPath(concreteStruct, prop.Name);
        _sb.Append("  return (void*)&b->value.").Append(accessPath).Append(";\n");
        _sb.Append("}\n\n");
      }
    }
  }

  private string BuildFieldAccessPath(IrStructType rootStruct, string propName) {
    // Direct field lookup first.
    for (int f = 0; f < rootStruct.Fields.Length; f++) {
      if (string.Equals(rootStruct.Fields[f].Name, propName, StringComparison.Ordinal)) {
        return FieldCName(f, rootStruct.Fields[f].Name);
      }
    }

    // BFS/DFS through embedded struct fields (promoted fields per STRUCT-8).
    var queue = new Queue<(IrStructType St, string Prefix)>();
    queue.Enqueue((rootStruct, string.Empty));
    var visited = new HashSet<IrTypeId> { rootStruct.Id };
    while (queue.Count > 0) {
      (IrStructType cur, string prefix) = queue.Dequeue();
      for (int f = 0; f < cur.Fields.Length; f++) {
        IrStructField fld = cur.Fields[f];
        string curPath = string.IsNullOrEmpty(prefix)
            ? FieldCName(f, fld.Name)
            : $"{prefix}.{FieldCName(f, fld.Name)}";
        if (string.Equals(fld.Name, propName, StringComparison.Ordinal)) {
          return curPath;
        }

        if (_types.GetType(fld.Type) is IrStructType sub && visited.Add(sub.Id)) {
          queue.Enqueue((sub, curPath));
        }
      }
    }

    throw new InvalidOperationException(
        $"Property '{propName}' not found on concrete struct '{rootStruct.Name}'.");
  }

  private void EmitGlobals() {
    if (_module.Globals.Count == 0) {
      return;
    }

    _sb.Append("/* Module globals */\n");
    for (int i = 0; i < _module.Globals.Count; i++) {
      IrGlobal g = _module.Globals[i];
      _sb.Append("static ").Append(CType(g.Type)).Append(' ').Append(GlobalCName(g.Id)).Append(";\n");
    }

    _sb.Append('\n');
  }

  private void EmitFunctionPrototypes() {
    _sb.Append("/* C99 restrict qualifier for exclusive @mut and read-only @borrowed const T* params (D-184) */\n");
    _sb.Append("#ifndef PINO_RESTRICT\n");
    _sb.Append("#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)\n");
    _sb.Append("#define PINO_RESTRICT __restrict__\n");
    _sb.Append("#else\n");
    _sb.Append("#define PINO_RESTRICT\n");
    _sb.Append("#endif\n");
    _sb.Append("#endif\n\n");

    _sb.Append("/* Function prototypes */\n");
    foreach (IrFunction fn in _module.Functions) {
      EmitFunctionSignature(fn);
      _sb.Append(";\n");
    }

    _sb.Append('\n');
  }

  private string CFunctionParamType(IrParam param) {
    IrType t = _types.GetType(param.Type);
    if (param.Ownership == IrParamOwnership.Mut && t.Kind == IrTypeKind.Ptr) {
      return $"{CType(param.Type)} PINO_RESTRICT";
    }

    if (param.Ownership == IrParamOwnership.Borrowed && t.PassByConstPtr) {
      return $"const {CType(param.Type)}* PINO_RESTRICT";
    }

    return CParamType(param.Type, param.Ownership);
  }

  private void EmitFunctionSignature(IrFunction fn) {
    string retCType = CType(fn.ReturnType);
    _sb.Append("static inline ").Append(retCType).Append(' ').Append(FuncCName(fn.Id)).Append('(');
    if (fn.Parameters.IsEmpty) {
      _sb.Append("void");
    } else {
      for (int p = 0; p < fn.Parameters.Length; p++) {
        if (p > 0) {
          _sb.Append(", ");
        }

        IrParam param = fn.Parameters[p];
        _sb.Append(CFunctionParamType(param)).Append(' ').Append(ParamCName(fn, p));
      }
    }

    _sb.Append(')');
  }

  private void EmitClosureThunks() {
    if (_orderedClosureThunks.Count == 0) {
      return;
    }

    _sb.Append("/* Closure uniform-ABI thunks */\n");
    foreach ((IrFuncId funcId, IrTypeId closTypeId, string thunkName) in _orderedClosureThunks) {
      IrFunction targetFn = _module.Functions[funcId.Index];
      var closType = (IrClosureType) _types.GetType(closTypeId);
      bool hasEnv = targetFn.Parameters.Length == closType.Parameters.Length + 1
          && _types.GetType(targetFn.Parameters[0].Type).Kind == IrTypeKind.Env;
      bool isVoid = closType.ReturnType == _types.Void || closType.ReturnType == _types.Never;

      _sb.Append("static ").Append(CType(closType.ReturnType)).Append(' ').Append(thunkName)
          .Append("(PinoEnvHdr* _env");
      for (int p = 0; p < closType.Parameters.Length; p++) {
        IrClosureParam cp = closType.Parameters[p];
        _sb.Append(", ").Append(CParamType(cp.Type, cp.Ownership)).Append(" a").Append(p);
      }
      _sb.Append(") {\n");
      if (!hasEnv) {
        _sb.Append("  (void)_env;\n");
      }

      _sb.Append("  ").Append(isVoid ? string.Empty : "return ").Append(FuncCName(funcId)).Append('(');
      bool needComma = false;
      if (hasEnv) {
        _sb.Append('(').Append(CType(targetFn.Parameters[0].Type)).Append(")_env");
        needComma = true;
      }

      for (int p = 0; p < closType.Parameters.Length; p++) {
        if (needComma) {
          _sb.Append(", ");
        }

        _sb.Append('a').Append(p);
        needComma = true;
      }

      _sb.Append(");\n");
      _sb.Append("}\n\n");
    }
  }

  // ---------------------------------------------------------------------------
  // Function bodies & 1-to-1 instruction/terminator emission
  // ---------------------------------------------------------------------------

  // A physical tail call still has a logical caller in a Pino panic trace. Keep
  // those records off the C stack. The common case needs no allocation, and
  // overflow pages never move addresses already linked into pino_frame_top.
  private void EmitTailFrameHelpers() {
    _sb.Append("""
        typedef struct PinoTailPage {
          struct PinoTailPage* prev;
          size_t used;
          PinoFrame frames[256];
        } PinoTailPage;
        static PinoTailPage pino_tail_base;
        static PinoTailPage* pino_tail_page = &pino_tail_base;

        static inline PinoFrame* pino_save_tail(PinoFrame frame) {
          PinoTailPage* page = pino_tail_page;
          if (PINO_UNLIKELY(page->used == sizeof page->frames / sizeof page->frames[0])) {
            page = (PinoTailPage*)PINO_ALLOC(&pino_sys_alloc, sizeof *page, "tail frames");
            page->prev = pino_tail_page;
            page->used = 0;
            pino_tail_page = page;
          }
          page->frames[page->used] = frame;
          return &page->frames[page->used++];
        }

        static inline void pino_pop_tails(void) {
          PinoTailPage* page = pino_tail_page;
          while (page->used && pino_frame_top == &page->frames[page->used - 1]) {
            pino_frame_top = pino_frame_top->prev;
            if (PINO_UNLIKELY(--page->used == 0 && page->prev)) {
              pino_tail_page = page->prev;
              pino_dealloc(&pino_sys_alloc, page, sizeof *page);
              page = pino_tail_page;
            }
          }
        }

        """);
  }

  private readonly Dictionary<IrFuncId, Dictionary<int, CallDirect>> _tailCalls = [];
  private readonly HashSet<IrFuncId> _tailTargets = [];

  private bool PushesFrame(IrFunction fn) =>
      _options.EmitFrames && !fn.Name.StartsWith("__", StringComparison.Ordinal);

  private void AnalyzeTailCalls(IrFunction fn) {
    foreach (IrBasicBlock block in fn.Blocks) {
      if (block.Instructions.Count == 0 || block.Instructions[^1] is not CallDirect call) {
        continue;
      }

      // A final if without an else branches to a shared, empty return block.
      IrTerminator? exit = block.Terminator;
      if (exit is Br br && fn.Blocks[br.Target.Index] is { Instructions.Count: 0 } next) {
        exit = next.Terminator;
      }

      IrFunction callee = _module.Functions[call.Callee.Index];
      if (callee.ReturnType != fn.ReturnType
          || (PushesFrame(fn) && !PushesFrame(callee))
          || !(exit is RetVoid && call.Dest is null && fn.ReturnType == _types.Void
              || exit is Ret ret && call.Dest is { } dest && ret.Value == dest)
          || !CanForwardArguments(fn, call, callee)) {
        continue;
      }

      if (!_tailCalls.TryGetValue(fn.Id, out Dictionary<int, CallDirect>? calls)) {
        _tailCalls.Add(fn.Id, calls = []);
      }
      calls.Add(block.Id.Index, call);
      if (PushesFrame(fn)) {
        _tailTargets.Add(call.Callee);
      }
    }
  }

  private bool CanForwardArguments(IrFunction fn, CallDirect call, IrFunction callee) {
    for (int i = 0; i < call.Arguments.Length; i++) {
      IrOperand arg = call.Arguments[i];
      IrParam param = callee.Parameters[i];
      // The ABI takes the address of a large value unless its caller also
      // received a const pointer. For mut, only forward incoming pointers.
      if (IsPassByConstPtr(param.Type, param.Ownership)) {
        if (!arg.IsParam || !IsPassByConstPtr(fn.Parameters[arg.Index].Type, fn.Parameters[arg.Index].Ownership)) {
          return false;
        }
      } else if (_types.GetType(param.Type) is IrPtrType && !arg.IsParam) {
        return false;
      }
    }
    return true;
  }

  private void EmitFunctionBodies() {
    foreach (IrFunction fn in _module.Functions) {
      AnalyzeTailCalls(fn);
    }
    if (_tailTargets.Count > 0) {
      EmitTailFrameHelpers();
    }

    _sb.Append("/* Function bodies */\n");
    foreach (IrFunction fn in _module.Functions) {
      EmitFunctionBody(fn);
    }

    foreach (IrTypeId id in _clearTypes) {
      EmitCollectionClear(_types.GetType(id));
    }
    foreach (IrTypeId id in _reserveTypes) {
      EmitCollectionReserve(_types.GetType(id));
    }
  }

  private enum MapOriginKind : byte {
    None,
    Slot,
    MutParam,
    Global,
    Value,
  }

  private readonly record struct MapOrigin(MapOriginKind Kind, int Index, IrOperand ValueOp = default);

  private enum KeyOriginKind : byte {
    Operand,
    Slot,
  }

  private readonly record struct KeyOrigin(KeyOriginKind Kind, IrOperand Operand, int SlotIndex = -1);

  private sealed record MapProbeInfo(int ProbeId, IrTypeId MapTypeId, IrTypeId KeyTypeId);

  private enum MapFastOpKind : byte {
    Get,
    ElemAddr,
    SetPresent,
    SetAbsent,
  }

  private sealed record MapFastOpInfo(int ProbeId, MapFastOpKind Kind, bool CheckPtr);

  private enum VecOriginKind : byte {
    None,
    Param,
    MutParam,
    Slot,
    Temp,
  }

  private readonly record struct VecOrigin(VecOriginKind Kind, int Index, IrTypeId VecTypeId);

  private sealed record HoistedVecInfo(
      int HoistId,
      VecOrigin Origin,
      IrTypeId VecTypeId,
      IrTypeId ElementTypeId,
      int LoopHeader,
      HashSet<int> LoopBody,
      bool NeedsMutableData);

  private enum MatchSwitchKind : byte {
    Scalar,
    String,
  }

  private readonly record struct ScalarMatchCase(long Value, IrBlockId Target);

  private readonly record struct StringMatchCase(int StringPoolId, int ByteLength, IrBlockId Target);

  private sealed class MatchSwitchPlan {
    public required MatchSwitchKind Kind { get; init; }
    public required IrOperand Scrutinee { get; init; }
    public required IrTypeId ScrutineeType { get; init; }
    public required IrBlockId DefaultTarget { get; init; }
    public required List<ScalarMatchCase> ScalarCases { get; init; }
    public required List<StringMatchCase> StringCases { get; init; }
  }

  private readonly Dictionary<IrTempId, string> _byteLiterals = [];
  private readonly Dictionary<int, long> _constIntTemps = [];
  private readonly Dictionary<int, string> _hoistedStrParamData = [];
  private readonly Dictionary<int, string> _hoistedStrTempData = [];
  private readonly Dictionary<int, string> _hoistedStrSlotData = [];
  private readonly Dictionary<int, int> _hoistedTempToSlot = [];
  private readonly List<HoistedVecInfo> _hoistedVecs = [];
  private readonly Dictionary<int, List<HoistedVecInfo>> _hoistedVecsByHeader = [];
  private readonly Dictionary<(int Block, int Instr), HoistedVecInfo> _hoistedVecOps = [];
  private readonly HashSet<int> _deadHoistedVecLoadTemps = [];
  private readonly Dictionary<IrTempId, string> _fusedVecElements = [];
  private int[]? _tempUseCounts;
  private readonly List<MapProbeInfo> _mapProbes = [];
  private readonly Dictionary<(int Block, int Instr), MapProbeInfo> _mapContainsProbes = [];
  private readonly Dictionary<(int Block, int Instr), MapFastOpInfo> _mapFastOps = [];
  private readonly Dictionary<int, MatchSwitchPlan> _matchChains = [];
  private readonly HashSet<int> _skippedMatchChainBlocks = [];
  private readonly HashSet<(int Block, int Instr)> _skippedMatchChainInstrs = [];

  private void EmitFunctionBody(IrFunction fn) {
    // Substitute literal bytes even in unoptimized TCC builds. Keep the two endpoints
    // typed as variables to avoid -Wtype-limits on comparisons such as b <= 255.
    _byteLiterals.Clear();
    if (fn.Temps.Any(t => t.Type == _types.Byte)) {
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instruction in block.Instructions) {
          if (instruction is ConstByte { Value: > 0 and < 255 } literal) {
            _byteLiterals[literal.Dest] = literal.Value.ToString(CultureInfo.InvariantCulture);
          }
        }
      }
    }

    _tempUseCounts = null;
    AnalyzeConstIntTemps(fn);
    AnalyzeHoistableLoopStringData(fn);
    AnalyzeHoistableLoopVecData(fn);
    AnalyzeVecFieldReads(fn);
    AnalyzeMapContainsFastPaths(fn);
    AnalyzeMatchSwitchChains(fn);

    SourceText? source = ResolveFunctionSource(fn);
    bool pushFrame = PushesFrame(fn);
    _tailCalls.TryGetValue(fn.Id, out Dictionary<int, CallDirect>? tails);

    EmitFunctionSignature(fn);
    _sb.Append(" {\n");

    // Suppress unused-parameter warnings for GCC -Wall.
    for (int p = 0; p < fn.Parameters.Length; p++) {
      _sb.Append("  (void)").Append(ParamCName(fn, p)).Append(";\n");
    }

    // Declare all local slots (zero-initialized).
    for (int s = 0; s < fn.Slots.Count; s++) {
      IrLocalSlot slot = fn.Slots[s];
      IrType st = _types.GetType(slot.Type);
      if (st.Kind is IrTypeKind.Void or IrTypeKind.Never) {
        continue;
      }

      string sName = SlotCName(fn, slot.Id);
      _sb.Append("  ").Append(CType(slot.Type)).Append(' ').Append(sName)
          .Append(" = ").Append(ZeroInitFor(slot.Type)).Append(";\n");
      _sb.Append("  (void)").Append(sName).Append(";\n");
    }

    // Declare all single-def temps (zero-initialized).
    for (int t = 0; t < fn.Temps.Count; t++) {
      IrTemp tmp = fn.Temps[t];
      IrType tt = _types.GetType(tmp.Type);
      if (tt.Kind is IrTypeKind.Void or IrTypeKind.Never || _byteLiterals.ContainsKey(tmp.Id) || _fusedVecElements.ContainsKey(tmp.Id)) {
        continue;
      }

      string tName = TempCName(tmp.Id);
      _sb.Append("  ").Append(CType(tmp.Type)).Append(' ').Append(tName)
          .Append(" = ").Append(ZeroInitFor(tmp.Type)).Append(";\n");
      _sb.Append("  (void)").Append(tName).Append(";\n");
    }

    // Declare hoisted loop-invariant `const uint8_t*` string data pointers.
    foreach ((int pIdx, string ptrVar) in _hoistedStrParamData) {
      IrParam param = fn.Parameters[pIdx];
      string argExpr = IsPassByConstPtr(param.Type, param.Ownership)
          ? ParamCName(fn, pIdx)
          : $"&{ParamCName(fn, pIdx)}";
      _sb.Append("  const uint8_t* ").Append(ptrVar).Append(" = (const uint8_t*)pino_str_data(")
          .Append(argExpr).Append(");\n");
      _sb.Append("  (void)").Append(ptrVar).Append(";\n");
    }

    foreach (string ptrVar in _hoistedStrTempData.Values) {
      _sb.Append("  const uint8_t* ").Append(ptrVar).Append(" = NULL;\n");
      _sb.Append("  (void)").Append(ptrVar).Append(";\n");
    }

    foreach (string ptrVar in _hoistedStrSlotData.Values) {
      _sb.Append("  const uint8_t* ").Append(ptrVar).Append(" = NULL;\n");
      _sb.Append("  (void)").Append(ptrVar).Append(";\n");
    }

    // Declare hoisted loop-invariant vector `(data, len)` pairs.
    foreach (HoistedVecInfo hv in _hoistedVecs) {
      int id = hv.HoistId;
      string dataType = HoistedVecDataDeclType(hv.ElementTypeId, hv.NeedsMutableData);
      _sb.Append("  ").Append(dataType).Append(" _vec_data_").Append(id).Append(" = NULL;\n");
      _sb.Append("  int64_t _vec_len_").Append(id).Append(" = 0;\n");
      _sb.Append("  (void)_vec_data_").Append(id).Append("; (void)_vec_len_").Append(id).Append(";\n");
    }

    // Declare cached single-lookup map probe state for fused `if k in m` fast paths.
    foreach (MapProbeInfo probe in _mapProbes) {
      int id = probe.ProbeId;
      _sb.Append("  ").Append(CType(probe.MapTypeId)).Append(" _mp_").Append(id).Append(" = NULL;\n");
      _sb.Append("  uint64_t _mh_").Append(id).Append(" = 0;\n");
      _sb.Append("  int64_t _ms_").Append(id).Append(" = -1;\n");
      _sb.Append("  int64_t _mb_").Append(id).Append(" = -1;\n");
      _sb.Append("  (void)_mp_").Append(id).Append("; (void)_mh_").Append(id)
          .Append("; (void)_ms_").Append(id).Append("; (void)_mb_").Append(id).Append(";\n");
    }

    // GCC needs the lifetime of the address-taken PinoFrame to end before
    // the sibling call. Keep argument temps outside this inner scope.
    if (pushFrame) {
      if (tails is not null) {
        _sb.Append("  {\n");
      }
      _sb.Append("  PINO_FRAME_PUSH(\"").Append(EscapeCString(fn.Name)).Append("\");\n");
    }

    int lastLine = -1;
    string? lastFile = null;

    var targets = new List<IrBlockId>();
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (_skippedMatchChainBlocks.Contains(b)) {
        continue;
      }

      if (_matchChains.TryGetValue(b, out MatchSwitchPlan? matchPlan)) {
        if (matchPlan.Kind == MatchSwitchKind.Scalar) {
          foreach (ScalarMatchCase c in matchPlan.ScalarCases) {
            targets.Add(c.Target);
          }
        } else {
          foreach (StringMatchCase c in matchPlan.StringCases) {
            targets.Add(c.Target);
          }
        }

        targets.Add(matchPlan.DefaultTarget);
      } else if (tails is null || !tails.ContainsKey(b)) {
        fn.Blocks[b].Terminator?.CollectTargets(targets);
      }
    }
    var labels = targets.ToHashSet();
    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (_skippedMatchChainBlocks.Contains(b)) {
        continue;
      }

      IrBasicBlock bb = fn.Blocks[b];
      if (labels.Contains(bb.Id)) {
        _sb.Append(BlockLabel(bb.Id)).Append(":;\n");
      }

      bool tail = tails is not null && tails.ContainsKey(b);
      int count = bb.Instructions.Count - (tail ? 1 : 0);
      for (int i = 0; i < count; i++) {
        if (_skippedMatchChainInstrs.Contains((b, i))) {
          continue;
        }

        IrInstruction instr = bb.Instructions[i];
        EmitLineDirectiveIfNeeded(source, instr.Span, ref lastLine, ref lastFile);
        EmitInstruction(fn, instr, source, b, i);
        EmitHoistedStrDataUpdateIfNeeded(fn, instr);
      }

      if (tail) {
        if (pushFrame) {
          // POP restores prev. Link it to the saved record until the last
          // callee returns, so a panic can still report the whole chain.
          _sb.Append("  pino_frame_self_.prev = pino_save_tail(pino_frame_self_);\n");
          _sb.Append("  PINO_FRAME_POP();\n");
        }
        _sb.Append($"  goto tail_{b};\n");
      } else if (bb.Terminator is { } term) {
        EmitLineDirectiveIfNeeded(source, term.Span, ref lastLine, ref lastFile);
        EmitTerminator(fn, b, term, source, pushFrame);
      } else {
        _sb.Append("  pino_panic_cstr_at(\"unreachable\", ").Append(FormatPinoLoc(source, default)).Append(");\n");
      }
    }

    if (tails is not null) {
      if (pushFrame) {
        _sb.Append("  }\n");
      }
      foreach ((int b, CallDirect call) in tails) {
        _sb.Append($"tail_{b}:;\n");
        EmitLineDirectiveIfNeeded(source, call.Span, ref lastLine, ref lastFile);
        EmitDirectCall(fn, call, tail: true);
      }
    }
    _sb.Append("}\n\n");
  }

  /// <summary>
  /// Detects immutable <c>PinoString</c> parameters, loop-invariant SSA string temps, and unmodified
  /// non-address-taken local string slots indexed by <see cref="StrByteAt"/> inside natural loops so
  /// <c>pino_str_data(&amp;s)</c> is hoisted outside the inner loop body.
  /// </summary>
  private void AnalyzeHoistableLoopStringData(IrFunction fn) {
    _hoistedStrParamData.Clear();
    _hoistedStrTempData.Clear();
    _hoistedStrSlotData.Clear();
    _hoistedTempToSlot.Clear();

    bool hasStrByteAt = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is StrByteAt) {
          hasStrByteAt = true;
          break;
        }
      }

      if (hasStrByteAt) {
        break;
      }
    }

    if (!hasStrByteAt || fn.Blocks.Count == 0) {
      return;
    }

    IrCfg cfg = IrCfg.Build(fn);
    List<IrNaturalLoop> loops = cfg.ComputeNaturalLoops();
    if (loops.Count == 0) {
      return;
    }

    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);

    // Map each SSA temp to its defining block and optional LoadSlot origin.
    var tempDefBlock = new int[fn.Temps.Count];
    Array.Fill(tempDefBlock, -1);
    var loadSlotOrigin = new Dictionary<int, int>();

    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        if (instr.DefinedTemp is { } d) {
          tempDefBlock[d.Index] = b;
        }

        if (instr is LoadSlot ls && fn.Slots[ls.Slot.Index].Type == _types.String) {
          loadSlotOrigin[ls.Dest.Index] = ls.Slot.Index;
        } else if (instr is Copy cp && cp.Source.IsTemp && loadSlotOrigin.TryGetValue(cp.Source.Index, out int cs)) {
          loadSlotOrigin[cp.Dest.Index] = cs;
        }
      }
    }

    // Collect every StrByteAt inside at least one natural loop.
    var candidateParams = new HashSet<int>();
    var candidateTemps = new Dictionary<int, List<IrNaturalLoop>>();
    var candidateSlots = new Dictionary<int, List<IrNaturalLoop>>();
    var slotLoadTemps = new Dictionary<int, List<int>>();

    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrNaturalLoop>? enclosingLoops = null;
      foreach (IrNaturalLoop loop in loops) {
        if (loop.Body.Contains(b)) {
          (enclosingLoops ??= []).Add(loop);
        }
      }

      if (enclosingLoops is null) {
        continue;
      }

      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        if (instr is not StrByteAt read) {
          continue;
        }

        if (read.Str.IsParam) {
          int pIdx = read.Str.Index;
          if (fn.Parameters[pIdx].Type == _types.String) {
            candidateParams.Add(pIdx);
          }
        } else if (read.Str.IsTemp) {
          int tIdx = read.Str.Index;
          int defB = tempDefBlock[tIdx];
          if (defB < 0) {
            continue;
          }

          bool defOutsideAllEnclosing = true;
          foreach (IrNaturalLoop loop in enclosingLoops) {
            if (loop.Body.Contains(defB)) {
              defOutsideAllEnclosing = false;
              break;
            }
          }

          if (defOutsideAllEnclosing) {
            if (!candidateTemps.TryGetValue(tIdx, out List<IrNaturalLoop>? tLoops)) {
              tLoops = [];
              candidateTemps[tIdx] = tLoops;
            }

            tLoops.AddRange(enclosingLoops);
          } else if (loadSlotOrigin.TryGetValue(tIdx, out int sIdx)
              && !aliases.AddressTakenSlots.Contains(sIdx)
              && fn.Slots[sIdx].InitFlagSlot is null) {
            if (!candidateSlots.TryGetValue(sIdx, out List<IrNaturalLoop>? sLoops)) {
              sLoops = [];
              candidateSlots[sIdx] = sLoops;
            }

            sLoops.AddRange(enclosingLoops);
            if (!slotLoadTemps.TryGetValue(sIdx, out List<int>? tempsForSlot)) {
              tempsForSlot = [];
              slotLoadTemps[sIdx] = tempsForSlot;
            }

            tempsForSlot.Add(tIdx);
          }
        }
      }
    }

    int nextHoistId = 0;

    foreach (int pIdx in candidateParams.OrderBy(static p => p)) {
      _hoistedStrParamData[pIdx] = $"_str_data_{nextHoistId++}";
    }

    foreach (int tIdx in candidateTemps.Keys.OrderBy(static t => t)) {
      _hoistedStrTempData[tIdx] = $"_str_data_{nextHoistId++}";
    }

    foreach (int sIdx in candidateSlots.Keys.OrderBy(static s => s)) {
      bool mutatedInLoop = false;
      foreach (IrNaturalLoop loop in candidateSlots[sIdx]) {
        foreach (int b in loop.Body) {
          List<IrInstruction> instrs = fn.Blocks[b].Instructions;
          for (int i = 0; i < instrs.Count; i++) {
            IrInstruction cur = instrs[i];
            if ((cur is StoreSlot ss && ss.Slot.Index == sIdx)
                || (cur is StrAppendSlot sas && sas.Slot.Index == sIdx)
                || (cur is AddrLocal al && al.Slot.Index == sIdx)) {
              mutatedInLoop = true;
              break;
            }

            if (cur is LoadSlot ls && ls.Slot.Index == sIdx
                && i + 1 < instrs.Count
                && ((instrs[i + 1] is RcDec rd && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index)
                    || (instrs[i + 1] is Move mv && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index))) {
              mutatedInLoop = true;
              break;
            }
          }

          if (mutatedInLoop) {
            break;
          }
        }

        if (mutatedInLoop) {
          break;
        }
      }

      if (!mutatedInLoop) {
        _hoistedStrSlotData[sIdx] = $"_str_data_{nextHoistId++}";
        foreach (int tIdx in slotLoadTemps[sIdx]) {
          _hoistedTempToSlot[tIdx] = sIdx;
        }
      }
    }
  }

  private void EmitHoistedStrDataUpdateIfNeeded(IrFunction fn, IrInstruction instr) {
    if (_hoistedStrTempData.Count > 0
        && instr.DefinedTemp is { } defId
        && _hoistedStrTempData.TryGetValue(defId.Index, out string? tmpPtrVar)) {
      _sb.Append("  ").Append(tmpPtrVar).Append(" = (const uint8_t*)pino_str_data(&")
          .Append(TempCName(defId)).Append(");\n");
    }

    if (_hoistedStrSlotData.Count > 0) {
      if (instr is StoreSlot ss && _hoistedStrSlotData.TryGetValue(ss.Slot.Index, out string? slotPtrVar)) {
        _sb.Append("  ").Append(slotPtrVar).Append(" = (const uint8_t*)pino_str_data(&")
            .Append(SlotCName(fn, ss.Slot)).Append(");\n");
      } else if (instr is StrAppendSlot sas && _hoistedStrSlotData.TryGetValue(sas.Slot.Index, out string? appPtrVar)) {
        _sb.Append("  ").Append(appPtrVar).Append(" = (const uint8_t*)pino_str_data(&")
            .Append(SlotCName(fn, sas.Slot)).Append(");\n");
      }
    }
  }

  private bool TryGetHoistedStrDataVar(IrOperand strOp, out string? ptrVar) {
    if (strOp.IsParam && _hoistedStrParamData.TryGetValue(strOp.Index, out ptrVar)) {
      return true;
    }

    if (strOp.IsTemp) {
      if (_hoistedStrTempData.TryGetValue(strOp.Index, out ptrVar)) {
        return true;
      }

      if (_hoistedTempToSlot.TryGetValue(strOp.Index, out int sIdx)
          && _hoistedStrSlotData.TryGetValue(sIdx, out ptrVar)) {
        return true;
      }
    }

    ptrVar = null;
    return false;
  }

  private void AnalyzeConstIntTemps(IrFunction fn) {
    _constIntTemps.Clear();
    bool hasDivMod = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is FloorDiv or FloorMod) {
          hasDivMod = true;
          break;
        }
      }

      if (hasDivMod) {
        break;
      }
    }

    if (!hasDivMod) {
      return;
    }

    bool changed = true;
    int pass = 0;
    while (changed && pass++ < 4) {
      changed = false;
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          switch (instr) {
            case ConstInt ci when !_constIntTemps.ContainsKey(ci.Dest.Index):
              _constIntTemps[ci.Dest.Index] = ci.Value;
              changed = true;
              break;

            case Neg neg when fn.Temps[neg.Dest.Index].Type == _types.Int
                && neg.Operand.IsTemp
                && !_constIntTemps.ContainsKey(neg.Dest.Index)
                && _constIntTemps.TryGetValue(neg.Operand.Index, out long nv):
              _constIntTemps[neg.Dest.Index] = unchecked(-nv);
              changed = true;
              break;

            case Copy cp when cp.Source.IsTemp
                && !_constIntTemps.ContainsKey(cp.Dest.Index)
                && _constIntTemps.TryGetValue(cp.Source.Index, out long cv):
              _constIntTemps[cp.Dest.Index] = cv;
              changed = true;
              break;

            case Move mv when mv.Source.IsTemp
                && !_constIntTemps.ContainsKey(mv.Dest.Index)
                && _constIntTemps.TryGetValue(mv.Source.Index, out long mvVal):
              _constIntTemps[mv.Dest.Index] = mvVal;
              changed = true;
              break;
          }
        }
      }
    }
  }

  private string HoistedVecDataDeclType(IrTypeId elementTypeId, bool needsMutableData) {
    string elemT = CType(elementTypeId);
    if (needsMutableData) {
      return $"{elemT}*";
    }

    return elemT.EndsWith('*') ? $"{elemT} const*" : $"const {elemT}*";
  }

  private string FormatHoistedVecSourceExpr(IrFunction fn, VecOrigin origin) => origin.Kind switch {
    VecOriginKind.Param => ParamCName(fn, origin.Index),
    VecOriginKind.MutParam => $"(*({ParamCName(fn, origin.Index)}))",
    VecOriginKind.Slot => SlotCName(fn, new IrSlotId(origin.Index)),
    VecOriginKind.Temp => TempCName(new IrTempId(origin.Index)),
    _ => throw new InvalidOperationException($"Unsupported VecOriginKind '{origin.Kind}'."),
  };

  /// <summary>
  /// Detects non-resizing <c>[]T</c> parameters, <c>@mut</c> vector parameters, local slots, and
  /// loop-invariant SSA vector temps indexed inside natural loops so <c>(data, len)</c> are loaded
  /// once on loop entry edges rather than reloaded on every iteration.
  /// </summary>
  private void AnalyzeHoistableLoopVecData(IrFunction fn) {
    _hoistedVecs.Clear();
    _hoistedVecsByHeader.Clear();
    _hoistedVecOps.Clear();
    _deadHoistedVecLoadTemps.Clear();

    bool hasVecAccess = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is VecGet or VecElemAddr or VecSwap) {
          hasVecAccess = true;
          break;
        }
      }

      if (hasVecAccess) {
        break;
      }
    }

    if (!hasVecAccess || fn.Blocks.Count == 0) {
      return;
    }

    IrCfg cfg = IrCfg.Build(fn);
    List<IrNaturalLoop> loops = cfg.ComputeNaturalLoops();
    if (loops.Count == 0) {
      return;
    }

    // Outermost loops first so an outer hoisted `(data, len)` covers inner loops too.
    loops.Sort(static (a, b) => b.Body.Count.CompareTo(a.Body.Count));

    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);

    var isDerivedSubobject = new bool[fn.Temps.Count];
    bool derivedChanged = true;
    while (derivedChanged) {
      derivedChanged = false;
      for (int b = 0; b < fn.Blocks.Count; b++) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
          switch (instr) {
            case FieldAddr fa when !isDerivedSubobject[fa.Dest.Index]:
              isDerivedSubobject[fa.Dest.Index] = true;
              derivedChanged = true;
              break;
            case VecElemAddr va when !isDerivedSubobject[va.Dest.Index]:
              isDerivedSubobject[va.Dest.Index] = true;
              derivedChanged = true;
              break;
            case MapElemAddr ma when !isDerivedSubobject[ma.Dest.Index]:
              isDerivedSubobject[ma.Dest.Index] = true;
              derivedChanged = true;
              break;
            case PoolElemAddr pa when !isDerivedSubobject[pa.Dest.Index]:
              isDerivedSubobject[pa.Dest.Index] = true;
              derivedChanged = true;
              break;
            case IfaceFieldAddr ia when !isDerivedSubobject[ia.Dest.Index]:
              isDerivedSubobject[ia.Dest.Index] = true;
              derivedChanged = true;
              break;
            case CellAddr ca when !isDerivedSubobject[ca.Dest.Index]:
              isDerivedSubobject[ca.Dest.Index] = true;
              derivedChanged = true;
              break;
            case Copy cp when cp.Source.IsTemp && isDerivedSubobject[cp.Source.Index] && !isDerivedSubobject[cp.Dest.Index]:
              isDerivedSubobject[cp.Dest.Index] = true;
              derivedChanged = true;
              break;
            case Move mv when mv.Source.IsTemp && isDerivedSubobject[mv.Source.Index] && !isDerivedSubobject[mv.Dest.Index]:
              isDerivedSubobject[mv.Dest.Index] = true;
              derivedChanged = true;
              break;
          }
        }
      }
    }

    var tempDefBlock = new int[fn.Temps.Count];
    var tempDefInstr = new int[fn.Temps.Count];
    Array.Fill(tempDefBlock, -1);
    Array.Fill(tempDefInstr, -1);

    var copySource = new Dictionary<int, IrOperand>();
    var tempLoadSlot = new Dictionary<int, int>();
    var tempLoadPtr = new Dictionary<int, IrOperand>();
    var rcIncTemps = new HashSet<int>();

    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      List<IrInstruction> instrs = fn.Blocks[b].Instructions;
      for (int i = 0; i < instrs.Count; i++) {
        IrInstruction instr = instrs[i];
        if (instr.DefinedTemp is { } d) {
          tempDefBlock[d.Index] = b;
          tempDefInstr[d.Index] = i;
        }

        switch (instr) {
          case Copy cp:
            copySource[cp.Dest.Index] = cp.Source;
            break;
          case Move mv:
            copySource[mv.Dest.Index] = mv.Source;
            break;
          case LoadSlot ls:
            tempLoadSlot[ls.Dest.Index] = ls.Slot.Index;
            break;
          case LoadPtr lp:
            tempLoadPtr[lp.Dest.Index] = lp.Ptr;
            break;
          case RcInc ri when ri.Value.IsTemp:
            rcIncTemps.Add(ri.Value.Index);
            break;
        }
      }
    }

    IrOperand Canonicalize(IrOperand op) {
      int guard = 0;
      while (op.IsTemp && copySource.TryGetValue(op.Index, out IrOperand next) && guard++ < 16) {
        op = next;
      }

      return op;
    }

    bool TryResolveVecPtrOrigin(IrOperand ptrOp, out VecOrigin origin) {
      IrOperand canon = Canonicalize(ptrOp);
      if (canon.IsParam && fn.Parameters[canon.Index].Ownership == IrParamOwnership.Mut) {
        if (_types.GetType(fn.Parameters[canon.Index].Type) is IrPtrType pt
            && _types.GetType(pt.TargetType) is IrVectorType) {
          origin = new VecOrigin(VecOriginKind.MutParam, canon.Index, pt.TargetType);
          return true;
        }
      } else if (canon.IsTemp) {
        if (aliases.PtrToDirectMutParam.TryGetValue(canon.Index, out int mpIdx)
            && _types.GetType(fn.Parameters[mpIdx].Type) is IrPtrType pt
            && _types.GetType(pt.TargetType) is IrVectorType) {
          origin = new VecOrigin(VecOriginKind.MutParam, mpIdx, pt.TargetType);
          return true;
        }

        if (aliases.PtrToDirectSlot.TryGetValue(canon.Index, out int sIdx)
            && _types.GetType(fn.Slots[sIdx].Type) is IrVectorType) {
          origin = new VecOrigin(VecOriginKind.Slot, sIdx, fn.Slots[sIdx].Type);
          return true;
        }
      }

      origin = default;
      return false;
    }

    bool TryResolveVecValueOrigin(IrOperand vecOp, out VecOrigin origin) {
      IrOperand canon = Canonicalize(vecOp);
      if (canon.IsParam) {
        IrParam p = fn.Parameters[canon.Index];
        if (p.Ownership != IrParamOwnership.Mut && _types.GetType(p.Type) is IrVectorType) {
          origin = new VecOrigin(VecOriginKind.Param, canon.Index, p.Type);
          return true;
        }

        origin = default;
        return false;
      }

      if (canon.IsTemp) {
        IrTypeId tType = fn.Temps[canon.Index].Type;
        if (_types.GetType(tType) is not IrVectorType) {
          origin = default;
          return false;
        }

        if (tempLoadSlot.TryGetValue(canon.Index, out int sIdx)
            && _types.GetType(fn.Slots[sIdx].Type) is IrVectorType) {
          origin = new VecOrigin(VecOriginKind.Slot, sIdx, fn.Slots[sIdx].Type);
          return true;
        }

        if (tempLoadPtr.TryGetValue(canon.Index, out IrOperand ptrOp)) {
          if (TryResolveVecPtrOrigin(ptrOp, out origin)) {
            return true;
          }

          // Pointer load from a global or subobject: only treat as loop-invariant Temp if defined outside the loop.
          origin = new VecOrigin(VecOriginKind.Temp, canon.Index, tType);
          return true;
        }

        origin = new VecOrigin(VecOriginKind.Temp, canon.Index, tType);
        return true;
      }

      origin = default;
      return false;
    }

    bool PtrMayAliasVecHeader(IrOperand ptrOp, VecOrigin origin) {
      if (origin.Kind == VecOriginKind.Param) {
        return false;
      }

      if (ptrOp.IsTemp && isDerivedSubobject[ptrOp.Index]) {
        return false;
      }

      IrOperand canon = Canonicalize(ptrOp);
      switch (origin.Kind) {
        case VecOriginKind.MutParam:
          if (canon.IsParam) {
            return canon.Index == origin.Index;
          }

          return canon.IsTemp
              && aliases.PtrToMutParams.TryGetValue(canon.Index, out HashSet<int>? mps)
              && mps.Contains(origin.Index);

        case VecOriginKind.Slot:
          return canon.IsTemp
              && aliases.PtrToSlots.TryGetValue(canon.Index, out HashSet<int>? slots)
              && slots.Contains(origin.Index);

        case VecOriginKind.Temp:
          return true;

        default:
          return true;
      }
    }

    bool IsSlotLiveAtLoopHeader(int sIdx, int header, HashSet<int> loopBody) {
      if (fn.Slots[sIdx].InitFlagSlot is not null) {
        return false;
      }

      var queue = new Queue<int>();
      var visited = new HashSet<int>();
      foreach (int p in cfg.Preds[header]) {
        if (cfg.Reachable[p] && !loopBody.Contains(p) && visited.Add(p)) {
          queue.Enqueue(p);
        }
      }

      if (queue.Count == 0) {
        return false;
      }

      while (queue.Count > 0) {
        int b = queue.Dequeue();
        List<IrInstruction> instrs = fn.Blocks[b].Instructions;
        bool stored = false;
        for (int i = instrs.Count - 1; i >= 0; i--) {
          IrInstruction cur = instrs[i];
          if (cur is StoreSlot ss && ss.Slot.Index == sIdx) {
            stored = true;
            break;
          }

          if (cur is LoadSlot ls && ls.Slot.Index == sIdx
              && i + 1 < instrs.Count
              && ((instrs[i + 1] is RcDec rd && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index)
                  || (instrs[i + 1] is Move mv && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index))) {
            return false;
          }
        }

        if (stored) {
          continue;
        }

        if (b == 0) {
          return false;
        }

        foreach (int p in cfg.Preds[b]) {
          if (cfg.Reachable[p] && visited.Add(p)) {
            queue.Enqueue(p);
          }
        }
      }

      return true;
    }

    bool IsOperandLiveAtLoopHeader(IrOperand op, int stopBlock, int header, HashSet<int> loopBody) {
      var queue = new Queue<int>();
      var visited = new HashSet<int>();
      foreach (int p in cfg.Preds[header]) {
        if (cfg.Reachable[p] && !loopBody.Contains(p) && visited.Add(p)) {
          queue.Enqueue(p);
        }
      }

      if (queue.Count == 0) {
        return false;
      }

      while (queue.Count > 0) {
        int b = queue.Dequeue();
        List<IrInstruction> instrs = fn.Blocks[b].Instructions;
        for (int i = instrs.Count - 1; i >= 0; i--) {
          IrInstruction cur = instrs[i];
          if (op.IsTemp && cur.DefinedTemp == op.TempId) {
            break;
          }

          if ((cur is RcDec rd && rd.Value == op) || (cur is Move mv && mv.Source == op)) {
            return false;
          }
        }

        if (b == stopBlock) {
          continue;
        }

        foreach (int p in cfg.Preds[b]) {
          if (cfg.Reachable[p] && visited.Add(p)) {
            queue.Enqueue(p);
          }
        }
      }

      return true;
    }

    int[] totalTempUses = _tempUseCounts ??= FunctionLiveness.CountTempUses(fn);
    var rewrittenTempUses = new int[fn.Temps.Count];

    foreach (IrNaturalLoop loop in loops) {
      int header = loop.Header;
      if (header == 0 || !cfg.Reachable[header]) {
        continue;
      }

      bool hasEntryPred = false;
      foreach (int p in cfg.Preds[header]) {
        if (cfg.Reachable[p] && !loop.Body.Contains(p)) {
          hasEntryPred = true;
          break;
        }
      }

      if (!hasEntryPred) {
        continue;
      }

      // Collect candidate vector origins accessed inside this loop that are not yet covered by an outer hoist.
      var candidates = new List<VecOrigin>();
      var seenCandidates = new HashSet<VecOrigin>();
      foreach (int b in loop.Body) {
        if (!cfg.Reachable[b]) {
          continue;
        }

        List<IrInstruction> instrs = fn.Blocks[b].Instructions;
        for (int i = 0; i < instrs.Count; i++) {
          if (_hoistedVecOps.ContainsKey((b, i))) {
            continue;
          }

          VecOrigin cand = default;
          bool found = instrs[i] switch {
            VecGet vg => TryResolveVecValueOrigin(vg.Vec, out cand),
            VecElemAddr vea => TryResolveVecPtrOrigin(vea.VecPtr, out cand),
            VecSwap vswap => TryResolveVecPtrOrigin(vswap.VecPtr, out cand),
            _ => false,
          };

          if (found && seenCandidates.Add(cand)) {
            candidates.Add(cand);
          }
        }
      }

      foreach (VecOrigin origin in candidates) {
        // 1. Verify entry liveness / non-NULL guarantee at loop header.
        bool liveAtEntry = origin.Kind switch {
          VecOriginKind.MutParam => true,
          VecOriginKind.Param => IsOperandLiveAtLoopHeader(IrOperand.FromParam(origin.Index), 0, header, loop.Body),
          VecOriginKind.Slot => IsSlotLiveAtLoopHeader(origin.Index, header, loop.Body),
          VecOriginKind.Temp => tempDefBlock[origin.Index] >= 0
              && !loop.Body.Contains(tempDefBlock[origin.Index])
              && cfg.Dominates(tempDefBlock[origin.Index], header)
              && IsOperandLiveAtLoopHeader(IrOperand.FromTemp(new IrTempId(origin.Index)), tempDefBlock[origin.Index], header, loop.Body),
          _ => false,
        };

        if (!liveAtEntry) {
          continue;
        }

        // 2. Verify no instruction in the loop body can resize, reassign, detach (other than handled VecSwap), or drop `origin`.
        bool hoistable = true;
        bool needsMutableData = false;
        bool hasSwapInLoop = false;

        foreach (int b in loop.Body) {
          if (!cfg.Reachable[b]) {
            continue;
          }

          List<IrInstruction> instrs = fn.Blocks[b].Instructions;
          for (int i = 0; i < instrs.Count; i++) {
            IrInstruction cur = instrs[i];
            if (origin.Kind == VecOriginKind.Temp) {
              IrOperand tempOp = IrOperand.FromTemp(new IrTempId(origin.Index));
              if (cur is VecPush or VecPop or CollectionMutation or EnsureUnique or VecSwap or StorePtr
                  or CallDirect or CallClosure or CallIface
                  || (cur is CallRuntime crt && !crt.Op.IsPureMath())
                  || (cur is RcDec rd && rd.Value == tempOp)
                  || (cur is Move mv && mv.Source == tempOp)) {
                hoistable = false;
                break;
              }

              continue;
            }

            if (origin.Kind == VecOriginKind.Param) {
              IrOperand paramOp = IrOperand.FromParam(origin.Index);
              if ((cur is RcDec rd && rd.Value == paramOp) || (cur is Move mv && mv.Source == paramOp)) {
                hoistable = false;
                break;
              }

              continue;
            }

            // MutParam or Slot
            switch (cur) {
              case VecElemAddr vea:
                if (TryResolveVecPtrOrigin(vea.VecPtr, out VecOrigin veaOrigin) && veaOrigin == origin) {
                  needsMutableData = true;
                }
                break;

              case VecSwap vswap:
                if (TryResolveVecPtrOrigin(vswap.VecPtr, out VecOrigin swapOrigin) && swapOrigin == origin) {
                  needsMutableData = true;
                  hasSwapInLoop = true;
                } else if (PtrMayAliasVecHeader(vswap.VecPtr, origin)) {
                  hoistable = false;
                }
                break;

              case EnsureUnique eu:
                if (PtrMayAliasVecHeader(eu.PlacePtr, origin)) {
                  hoistable = false;
                }
                break;

              case VecPush vp:
                if (PtrMayAliasVecHeader(vp.VecPtr, origin)) {
                  hoistable = false;
                }
                break;

              case VecPop vpop:
                if (PtrMayAliasVecHeader(vpop.VecPtr, origin)) {
                  hoistable = false;
                }
                break;

              case CollectionMutation cm:
                if (PtrMayAliasVecHeader(cm.PlacePtr, origin)) {
                  hoistable = false;
                }
                break;

              case StoreSlot ss:
                if (origin.Kind == VecOriginKind.Slot && ss.Slot.Index == origin.Index) {
                  hoistable = false;
                }
                break;

              case StorePtr sp:
                if (PtrMayAliasVecHeader(sp.Ptr, origin)) {
                  hoistable = false;
                }
                break;

              case LoadSlot ls when origin.Kind == VecOriginKind.Slot && ls.Slot.Index == origin.Index:
                if (i + 1 < instrs.Count
                    && ((instrs[i + 1] is RcDec rd && rd.Value.IsTemp && rd.Value.Index == ls.Dest.Index)
                        || (instrs[i + 1] is Move mv && mv.Source.IsTemp && mv.Source.Index == ls.Dest.Index))) {
                  hoistable = false;
                }
                break;

              case CallDirect cd:
                foreach (IrOperand arg in cd.Arguments) {
                  if (PtrMayAliasVecHeader(arg, origin)) {
                    hoistable = false;
                    break;
                  }
                }
                break;

              case CallClosure cc:
                foreach (IrOperand arg in cc.Arguments) {
                  if (PtrMayAliasVecHeader(arg, origin)) {
                    hoistable = false;
                    break;
                  }
                }
                break;

              case CallIface ci:
                if (PtrMayAliasVecHeader(ci.Receiver, origin)) {
                  hoistable = false;
                  break;
                }

                foreach (IrOperand arg in ci.Arguments) {
                  if (PtrMayAliasVecHeader(arg, origin)) {
                    hoistable = false;
                    break;
                  }
                }
                break;

              case CallRuntime crt:
                foreach (IrOperand arg in crt.Arguments) {
                  if (PtrMayAliasVecHeader(arg, origin)) {
                    hoistable = false;
                    break;
                  }
                }
                break;
            }

            if (!hoistable) {
              break;
            }
          }

          if (!hoistable) {
            break;
          }
        }

        if (!hoistable) {
          continue;
        }

        // 3. Collect all ops in `loop.Body` that can safely be rewritten to use the hoisted `(data, len)`.
        var matchedOps = new List<(int Block, int Instr, IrOperand? RewrittenVecTemp)>();
        bool hasIndexingOrSwapOp = false;

        foreach (int b in loop.Body) {
          if (!cfg.Reachable[b]) {
            continue;
          }

          List<IrInstruction> instrs = fn.Blocks[b].Instructions;
          for (int i = 0; i < instrs.Count; i++) {
            if (_hoistedVecOps.ContainsKey((b, i))) {
              continue;
            }

            switch (instrs[i]) {
              case VecGet vg when TryResolveVecValueOrigin(vg.Vec, out VecOrigin vo) && vo == origin: {
                  // When the loop can CoW-detach via VecSwap, ensure vg.Vec is a fresh same-block borrow
                  // (not an RcInc'd snapshot loaded before an intervening VecSwap).
                  if (hasSwapInLoop) {
                    if (!vg.Vec.IsTemp
                        || rcIncTemps.Contains(vg.Vec.Index)
                        || tempDefBlock[vg.Vec.Index] != b) {
                      continue;
                    }

                    bool swapBetween = false;
                    for (int k = tempDefInstr[vg.Vec.Index] + 1; k < i; k++) {
                      if (instrs[k] is VecSwap) {
                        swapBetween = true;
                        break;
                      }
                    }

                    if (swapBetween) {
                      continue;
                    }
                  }

                  hasIndexingOrSwapOp = true;
                  matchedOps.Add((b, i, vg.Vec));
                  break;
                }

              case VecElemAddr vea when TryResolveVecPtrOrigin(vea.VecPtr, out VecOrigin vo) && vo == origin:
                hasIndexingOrSwapOp = true;
                matchedOps.Add((b, i, null));
                break;

              case VecSwap vswap when TryResolveVecPtrOrigin(vswap.VecPtr, out VecOrigin vo) && vo == origin:
                hasIndexingOrSwapOp = true;
                matchedOps.Add((b, i, null));
                break;

              case VecLen vl when TryResolveVecValueOrigin(vl.Vec, out VecOrigin vo) && vo == origin:
                matchedOps.Add((b, i, vl.Vec));
                break;
            }
          }
        }

        if (!hasIndexingOrSwapOp) {
          continue;
        }

        var vt = (IrVectorType) _types.GetType(origin.VecTypeId);
        var info = new HoistedVecInfo(
            _hoistedVecs.Count,
            origin,
            origin.VecTypeId,
            vt.ElementType,
            header,
            loop.Body,
            needsMutableData);
        _hoistedVecs.Add(info);
        if (!_hoistedVecsByHeader.TryGetValue(header, out List<HoistedVecInfo>? headerList)) {
          headerList = [];
          _hoistedVecsByHeader[header] = headerList;
        }

        headerList.Add(info);
        foreach ((int b, int i, IrOperand? rewrittenVecTemp) in matchedOps) {
          _hoistedVecOps[(b, i)] = info;
          if (rewrittenVecTemp is { IsTemp: true } vtOp) {
            rewrittenTempUses[vtOp.Index]++;
          }
        }
      }
    }

    // Mark pure LoadSlot/LoadPtr vector loads whose ONLY uses were replaced by hoisted ops so we skip dead reloads.
    for (int t = 0; t < fn.Temps.Count; t++) {
      if (rewrittenTempUses[t] > 0
          && rewrittenTempUses[t] == totalTempUses[t]
          && (tempLoadSlot.ContainsKey(t) || tempLoadPtr.ContainsKey(t))) {
        _deadHoistedVecLoadTemps.Add(t);
      }
    }
  }

  // Only defer the element read if every use (including RC and terminator uses)
  // is a field projection in the same uninterrupted read-only region.
  private void AnalyzeVecFieldReads(IrFunction fn) {
    _fusedVecElements.Clear();
    if (!fn.Temps.Any(t => _types.GetType(t.Type) is IrStructType)) {
      return;
    }

    var pending = new Dictionary<IrTempId, int>();
    foreach (IrBasicBlock block in fn.Blocks) {
      pending.Clear();
      foreach (IrInstruction instr in block.Instructions) {
        switch (instr) {
          case VecGet get when _types.GetType(fn.Temps[get.Dest.Index].Type) is IrStructType:
            _tempUseCounts ??= FunctionLiveness.CountTempUses(fn);
            pending[get.Dest] = _tempUseCounts[get.Dest.Index];
            break;
          case FieldGet { Target.IsTemp: true } field when pending.ContainsKey(field.Target.TempId):
            if (--pending[field.Target.TempId] == 0) {
              // Fill in the expression at VecGet emission, after any bounds check.
              _fusedVecElements.Add(field.Target.TempId, string.Empty);
            }
            break;
          case ConstInt or ConstFloat or ConstByte or ConstBool or LoadSlot or LoadPtr
              or VecLen or VecGet or FieldGet or Add or Sub or Mul or Neg or Cmp:
            break;
          default:
            // Includes stores through aliases, calls, CoW detach, moves and drops.
            pending.Clear();
            break;
        }
      }
    }
  }

  private string OperandExpr(IrFunction fn, IrOperand op) {
    if (op.IsTemp) {
      return _byteLiterals.TryGetValue(op.TempId, out string? literal) ? literal : TempCName(op.TempId);
    }

    IrParam param = fn.Parameters[op.Index];
    string name = ParamCName(fn, op.Index);
    return IsPassByConstPtr(param.Type, param.Ownership) ? $"(*{name})" : name;
  }

  private string OperandArgForParam(IrFunction fn, IrOperand op, IrTypeId paramTypeId, IrParamOwnership ownership) {
    if (!IsPassByConstPtr(paramTypeId, ownership)) {
      return OperandExpr(fn, op);
    }

    if (op.IsParam) {
      IrParam p = fn.Parameters[op.Index];
      if (IsPassByConstPtr(p.Type, p.Ownership)) {
        return ParamCName(fn, op.Index);
      }

      return $"&{ParamCName(fn, op.Index)}";
    }

    return $"&{TempCName(op.TempId)}";
  }

  /// <summary>
  /// Detects <see cref="MapContains"/> checks that branch directly into single-predecessor
  /// present/absent blocks operating on the same <c>(map, key)</c> pair (such as
  /// <c>if k in m { m[k] += v } else { m[k] = init }</c> and <c>if k in m { ... m[k] ... }</c>),
  /// caching the single hash/probe result so the key is hashed and probed at most once.
  /// </summary>
  private void AnalyzeMapContainsFastPaths(IrFunction fn) {
    _mapProbes.Clear();
    _mapContainsProbes.Clear();
    _mapFastOps.Clear();

    bool hasMapContains = false;
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr is MapContains) {
          hasMapContains = true;
          break;
        }
      }

      if (hasMapContains) {
        break;
      }
    }

    if (!hasMapContains || fn.Blocks.Count == 0) {
      return;
    }

    IrCfg cfg = IrCfg.Build(fn);
    PointerAliasInfo aliases = PointerAliasInfo.Analyze(fn);

    var copySource = new Dictionary<int, IrOperand>();
    var tempLoadSlot = new Dictionary<int, int>();
    var tempLoadPtr = new Dictionary<int, IrOperand>();

    for (int b = 0; b < fn.Blocks.Count; b++) {
      if (!cfg.Reachable[b]) {
        continue;
      }

      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        switch (instr) {
          case Copy cp:
            copySource[cp.Dest.Index] = cp.Source;
            break;
          case Move mv:
            copySource[mv.Dest.Index] = mv.Source;
            break;
          case LoadSlot ls:
            tempLoadSlot[ls.Dest.Index] = ls.Slot.Index;
            break;
          case LoadPtr lp:
            tempLoadPtr[lp.Dest.Index] = lp.Ptr;
            break;
        }
      }
    }

    IrOperand Canonicalize(IrOperand op) {
      int guard = 0;
      while (op.IsTemp && copySource.TryGetValue(op.Index, out IrOperand next) && guard++ < 16) {
        op = next;
      }

      return op;
    }

    MapOrigin ResolveMapValue(IrOperand mapOp) {
      IrOperand canon = Canonicalize(mapOp);
      if (canon.IsTemp) {
        if (tempLoadSlot.TryGetValue(canon.Index, out int sIdx)) {
          return new MapOrigin(MapOriginKind.Slot, sIdx);
        }

        if (tempLoadPtr.TryGetValue(canon.Index, out IrOperand ptrOp)) {
          MapOrigin ptrOrigin = ResolveMapPtr(ptrOp);
          if (ptrOrigin.Kind != MapOriginKind.None) {
            return ptrOrigin;
          }
        }
      }

      return new MapOrigin(MapOriginKind.Value, 0, canon);
    }

    MapOrigin ResolveMapPtr(IrOperand ptrOp) {
      IrOperand canon = Canonicalize(ptrOp);
      if (canon.IsParam && fn.Parameters[canon.Index].Ownership == IrParamOwnership.Mut) {
        return new MapOrigin(MapOriginKind.MutParam, canon.Index);
      }

      if (canon.IsTemp) {
        if (aliases.PtrToDirectSlot.TryGetValue(canon.Index, out int sIdx)) {
          return new MapOrigin(MapOriginKind.Slot, sIdx);
        }

        if (aliases.PtrToDirectMutParam.TryGetValue(canon.Index, out int mpIdx)) {
          return new MapOrigin(MapOriginKind.MutParam, mpIdx);
        }

        if (aliases.PtrToDirectGlobal.TryGetValue(canon.Index, out IrGlobalId gid)) {
          return new MapOrigin(MapOriginKind.Global, gid.Index);
        }
      }

      return default;
    }

    KeyOrigin ResolveKey(IrOperand keyOp) {
      IrOperand canon = Canonicalize(keyOp);
      if (canon.IsTemp
          && tempLoadSlot.TryGetValue(canon.Index, out int kSlot)
          && !aliases.AddressTakenSlots.Contains(kSlot)) {
        return new KeyOrigin(KeyOriginKind.Slot, canon, kSlot);
      }

      return new KeyOrigin(KeyOriginKind.Operand, canon);
    }

    static bool KeysMatch(KeyOrigin a, KeyOrigin b) =>
        a.Kind == KeyOriginKind.Slot && b.Kind == KeyOriginKind.Slot
            ? a.SlotIndex == b.SlotIndex
            : a.Operand == b.Operand;

    bool PtrMayAliasMap(IrOperand ptrOp, MapOrigin origin) {
      if (origin.Kind is MapOriginKind.None or MapOriginKind.Value) {
        return false;
      }

      IrOperand canon = Canonicalize(ptrOp);
      switch (origin.Kind) {
        case MapOriginKind.Slot:
          return canon.IsTemp
              && aliases.PtrToSlots.TryGetValue(canon.Index, out HashSet<int>? slots)
              && slots.Contains(origin.Index);

        case MapOriginKind.MutParam:
          if (canon.IsParam) {
            return canon.Index == origin.Index;
          }

          return canon.IsTemp
              && aliases.PtrToMutParams.TryGetValue(canon.Index, out HashSet<int>? mps)
              && mps.Contains(origin.Index);

        case MapOriginKind.Global:
          if (canon.IsTemp && aliases.PtrToDirectGlobal.TryGetValue(canon.Index, out IrGlobalId gid)) {
            return gid.Index == origin.Index;
          }

          // Conservatively assume non-local pointers might derive from a global.
          return !(canon.IsTemp && aliases.PtrToSlots.ContainsKey(canon.Index) && !aliases.PtrToMutParams.ContainsKey(canon.Index));

        default:
          return true;
      }
    }

    bool CanMutate(IrInstruction instr, MapOrigin mapOrigin, KeyOrigin keyOrigin, out bool isEnsureUniqueOnMap) {
      isEnsureUniqueOnMap = false;
      if (keyOrigin.Kind == KeyOriginKind.Slot) {
        if ((instr is StoreSlot kss && kss.Slot.Index == keyOrigin.SlotIndex)
            || (instr is StrAppendSlot ksas && ksas.Slot.Index == keyOrigin.SlotIndex)) {
          return true;
        }
      }

      switch (instr) {
        case EnsureUnique eu:
          if (PtrMayAliasMap(eu.PlacePtr, mapOrigin)) {
            isEnsureUniqueOnMap = true;
          }
          return false;

        case ConstInt:
        case ConstFloat:
        case ConstBool:
        case ConstByte:
        case ConstRune:
        case ConstString:
        case ConstEnum:
        case Copy:
        case Move:
        case LoadSlot:
        case LoadPtr:
        case AddrLocal:
        case AddrGlobal:
        case FieldGet:
        case FieldAddr:
        case TupleField:
        case UnionTag:
        case UnionField:
        case StructNew:
        case TupleNew:
        case UnionNew:
        case Add:
        case Sub:
        case Mul:
        case DivF64:
        case FloorDiv:
        case FloorMod:
        case Neg:
        case Not:
        case Cmp:
        case CastI64ToF64:
        case CastF64ToI64:
        case CastI64ToRune:
        case CastToByte:
        case WidenByte:
        case CastRuneToI64:
        case StructEq:
        case PtrEq:
        case StrLen:
        case StrByteLen:
        case StrByteAt:
        case StrEq:
        case StrCmp:
        case StrConcat:
        case StrConcatN:
        case StrConcatRune:
        case RuneConcatStr:
        case VecNew:
        case VecWithCap:
        case VecLen:
        case VecCap:
        case VecGet:
        case VecContains:
        case MapNew:
        case MapLen:
        case MapGet:
        case MapContains:
        case MapKeys:
        case MapValues:
        case MapSlotLen:
        case MapSlotIsLive:
        case MapSlotKey:
        case MapSlotValue:
        case SetNew:
        case SetLen:
        case SetContains:
        case SetSlotLen:
        case SetSlotIsLive:
        case SetSlotElem:
        case PoolNew:
        case PoolLen:
        case PoolGet:
        case PoolGetOrPanic:
        case PoolContains:
        case PoolHandles:
        case CellNew:
        case CellGet:
        case EnvNew:
        case EnvFieldGet:
        case ClosureMake:
        case IfaceBox:
        case IfaceFieldGet:
        case RcInc:
        case RcDec:
        case Reset:
        case Reuse:
          return false;

        case StoreSlot ss:
          return mapOrigin.Kind == MapOriginKind.Slot && ss.Slot.Index == mapOrigin.Index;

        case StrAppendSlot sas:
          return mapOrigin.Kind == MapOriginKind.Slot && sas.Slot.Index == mapOrigin.Index;

        case StorePtr sp:
          return PtrMayAliasMap(sp.Ptr, mapOrigin);

        case StrAppendPtr sap:
          return PtrMayAliasMap(sap.Ptr, mapOrigin);

        case MapSet ms:
          return PtrMayAliasMap(ms.MapPtr, mapOrigin);

        case MapRemove mr:
          return PtrMayAliasMap(mr.MapPtr, mapOrigin);

        case MapElemAddr ma:
          return PtrMayAliasMap(ma.MapPtr, mapOrigin);

        case CollectionMutation mutation:
          return PtrMayAliasMap(mutation.PlacePtr, mapOrigin);

        case VecPush vp:
          return PtrMayAliasMap(vp.VecPtr, mapOrigin);

        case VecPop vp:
          return PtrMayAliasMap(vp.VecPtr, mapOrigin);

        case VecSwap vs:
          return PtrMayAliasMap(vs.VecPtr, mapOrigin);

        case VecElemAddr va:
          return PtrMayAliasMap(va.VecPtr, mapOrigin);

        case SetAdd sa:
          return PtrMayAliasMap(sa.SetPtr, mapOrigin);

        case SetRemove sr:
          return PtrMayAliasMap(sr.SetPtr, mapOrigin);

        case PoolAdd pa:
          return PtrMayAliasMap(pa.PoolPtr, mapOrigin);

        case PoolRemove pr:
          return PtrMayAliasMap(pr.PoolPtr, mapOrigin);

        case PoolClear pc:
          return PtrMayAliasMap(pc.PoolPtr, mapOrigin);

        case PoolElemAddr pa:
          return PtrMayAliasMap(pa.PoolPtr, mapOrigin);

        case CallRuntime crt:
          if (mapOrigin.Kind == MapOriginKind.Value) {
            return false;
          }

          foreach (IrOperand arg in crt.Arguments) {
            if (PtrMayAliasMap(arg, mapOrigin)) {
              return true;
            }
          }
          return false;

        case CallDirect cd:
          if (mapOrigin.Kind == MapOriginKind.Value) {
            return false;
          }

          if (mapOrigin.Kind == MapOriginKind.Global) {
            return true;
          }

          foreach (IrOperand arg in cd.Arguments) {
            if (PtrMayAliasMap(arg, mapOrigin)) {
              return true;
            }
          }
          return false;

        case CallClosure cc:
          if (mapOrigin.Kind == MapOriginKind.Value) {
            return false;
          }

          if (mapOrigin.Kind == MapOriginKind.Global) {
            return true;
          }

          foreach (IrOperand arg in cc.Arguments) {
            if (PtrMayAliasMap(arg, mapOrigin)) {
              return true;
            }
          }
          return false;

        case CallIface ci:
          if (mapOrigin.Kind == MapOriginKind.Value) {
            return false;
          }

          if (mapOrigin.Kind == MapOriginKind.Global) {
            return true;
          }

          if (PtrMayAliasMap(ci.Receiver, mapOrigin)) {
            return true;
          }

          foreach (IrOperand arg in ci.Arguments) {
            if (PtrMayAliasMap(arg, mapOrigin)) {
              return true;
            }
          }
          return false;

        default:
          return true;
      }
    }

    for (int bCond = 0; bCond < fn.Blocks.Count; bCond++) {
      if (!cfg.Reachable[bCond]) {
        continue;
      }

      IrBasicBlock condBlock = fn.Blocks[bCond];
      if (condBlock.Terminator is not BrIf brIf || !brIf.Condition.IsTemp) {
        continue;
      }

      // Resolve optional `Not` between MapContains and BrIf.
      IrTempId targetCondTemp = brIf.Condition.TempId;
      bool negated = false;
      int mcIdx = -1;
      for (int i = condBlock.Instructions.Count - 1; i >= 0; i--) {
        IrInstruction cur = condBlock.Instructions[i];
        if (!negated && cur is Not notInstr && notInstr.Dest == targetCondTemp && notInstr.Operand.IsTemp) {
          targetCondTemp = notInstr.Operand.TempId;
          negated = true;
        } else if (cur is MapContains mcCand && mcCand.Dest == targetCondTemp) {
          mcIdx = i;
          break;
        }
      }

      if (mcIdx < 0) {
        continue;
      }

      var mc = (MapContains) condBlock.Instructions[mcIdx];
      int presentBlock = negated ? brIf.FalseTarget.Index : brIf.TrueTarget.Index;
      int absentBlock = negated ? brIf.TrueTarget.Index : brIf.FalseTarget.Index;
      if (presentBlock == absentBlock
          || (uint) presentBlock >= (uint) fn.Blocks.Count
          || (uint) absentBlock >= (uint) fn.Blocks.Count) {
        continue;
      }

      MapOrigin mapOrigin = ResolveMapValue(mc.Map);
      KeyOrigin keyOrigin = ResolveKey(mc.Key);

      // Ensure nothing between MapContains and BrIf mutates or clones the map or key.
      bool condTailSafe = true;
      for (int i = mcIdx + 1; i < condBlock.Instructions.Count; i++) {
        if (CanMutate(condBlock.Instructions[i], mapOrigin, keyOrigin, out bool isEu) || isEu) {
          condTailSafe = false;
          break;
        }
      }

      if (!condTailSafe) {
        continue;
      }

      int probeId = _mapProbes.Count;
      var matchedOps = new List<((int Block, int Instr) Key, MapFastOpInfo Info)>();

      // Scan single-predecessor present branch (`key in map` is true).
      if (cfg.Preds[presentBlock].Count == 1 && cfg.Preds[presentBlock][0] == bCond) {
        bool seenEnsureUnique = false;
        List<IrInstruction> pInstrs = fn.Blocks[presentBlock].Instructions;
        for (int i = 0; i < pInstrs.Count; i++) {
          IrInstruction cur = pInstrs[i];
          if (cur is MapGet mg
              && ResolveMapValue(mg.Map) == mapOrigin
              && KeysMatch(ResolveKey(mg.Key), keyOrigin)) {
            matchedOps.Add(((presentBlock, i), new MapFastOpInfo(probeId, MapFastOpKind.Get, seenEnsureUnique)));
            continue;
          }

          if (cur is MapElemAddr mea
              && ResolveMapPtr(mea.MapPtr) == mapOrigin
              && KeysMatch(ResolveKey(mea.Key), keyOrigin)) {
            matchedOps.Add(((presentBlock, i), new MapFastOpInfo(probeId, MapFastOpKind.ElemAddr, seenEnsureUnique)));
            break;
          }

          if (cur is MapSet ms
              && ResolveMapPtr(ms.MapPtr) == mapOrigin
              && KeysMatch(ResolveKey(ms.Key), keyOrigin)) {
            matchedOps.Add(((presentBlock, i), new MapFastOpInfo(probeId, MapFastOpKind.SetPresent, CheckPtr: true)));
            break;
          }

          if (CanMutate(cur, mapOrigin, keyOrigin, out bool isEu)) {
            break;
          }

          if (isEu) {
            seenEnsureUnique = true;
          }
        }
      }

      // Scan single-predecessor absent branch (`key in map` is false).
      if (cfg.Preds[absentBlock].Count == 1 && cfg.Preds[absentBlock][0] == bCond) {
        List<IrInstruction> aInstrs = fn.Blocks[absentBlock].Instructions;
        for (int i = 0; i < aInstrs.Count; i++) {
          IrInstruction cur = aInstrs[i];
          if (cur is MapSet ms
              && ResolveMapPtr(ms.MapPtr) == mapOrigin
              && KeysMatch(ResolveKey(ms.Key), keyOrigin)) {
            matchedOps.Add(((absentBlock, i), new MapFastOpInfo(probeId, MapFastOpKind.SetAbsent, CheckPtr: true)));
            break;
          }

          if (CanMutate(cur, mapOrigin, keyOrigin, out _)) {
            break;
          }
        }
      }

      if (matchedOps.Count == 0) {
        continue;
      }

      IrTypeId mapTypeId = GetOperandType(fn, mc.Map);
      IrTypeId keyTypeId = ((IrMapType) _types.GetType(mapTypeId)).KeyType;
      var probeInfo = new MapProbeInfo(probeId, mapTypeId, keyTypeId);
      _mapProbes.Add(probeInfo);
      _mapContainsProbes[(bCond, mcIdx)] = probeInfo;
      foreach (((int Block, int Instr) key, MapFastOpInfo info) in matchedOps) {
        _mapFastOps[key] = info;
      }
    }
  }

  private IrTypeId GetOperandType(IrFunction fn, IrOperand op) =>
      op.IsTemp ? fn.Temps[op.Index].Type : fn.Parameters[op.Index].Type;

  // Lowering already checked zero and (for signed integers) INT64_MIN / -1.
  // C99 truncates toward zero, so correct only nonzero remainders of opposite sign.
  private void EmitGuardedFloor(IrFunction fn, IrTempId dest, IrOperand left, IrOperand right, bool modulo) {
    IrTypeId type = fn.Temps[dest.Index].Type;
    string a = OperandExpr(fn, left);
    string b = OperandExpr(fn, right);
    string result = TempCName(dest);
    if (type == _types.Byte) {
      _sb.Append($"  {result} = (uint8_t)({a} {(modulo ? "%" : "/")} {b});\n");
    } else if (type == _types.Float && !modulo) {
      _sb.Append($"  {result} = pino_floor_f64({a} / {b});\n");
    } else {
      string rem = type == _types.Float ? $"pino_fmod_f64({a}, {b})" : $"{a} % {b}";
      _sb.Append("  {\n");
      _sb.Append($"    {CType(type)} _r = {rem};\n");
      string value = modulo ? "_r" : $"{a} / {b}";
      string adjust = modulo ? $"{result} += {b}" : $"{result}--";
      _sb.Append($"    {result} = {value};\n");
      _sb.Append($"    if (_r != 0 && ((_r < 0) != ({b} < 0))) {adjust};\n");
      _sb.Append("  }\n");
    }
  }

  private void EmitInstruction(IrFunction fn, IrInstruction instr, SourceText? source, int blockIdx, int instrIdx) {
    switch (instr) {
      // -----------------------------------------------------------------------
      // Constants & moves
      // -----------------------------------------------------------------------
      case ConstInt ci:
        _sb.Append("  ").Append(TempCName(ci.Dest)).Append(" = ").Append(FormatCInt64Literal(ci.Value)).Append(";\n");
        break;

      case ConstFloat cf:
        _sb.Append("  ").Append(TempCName(cf.Dest)).Append(" = ").Append(FormatCDoubleLiteral(cf.Value)).Append(";\n");
        break;

      case ConstBool cb:
        _sb.Append("  ").Append(TempCName(cb.Dest)).Append(" = ").Append(cb.Value ? "1u" : "0u").Append(";\n");
        break;

      case ConstByte b when _byteLiterals.ContainsKey(b.Dest):
        break;

      case ConstByte b:
        _sb.Append("  ").Append(TempCName(b.Dest)).Append(" = (uint8_t)").Append(b.Value).Append(";\n");
        break;

      case ConstRune cr:
        _sb.Append("  ").Append(TempCName(cr.Dest)).Append(" = ").Append(cr.Value).Append(";\n");
        break;

      case ConstString cs:
        _sb.Append("  ").Append(TempCName(cs.Dest)).Append(" = ")
            .Append(FormatPinoStringPoolExpr(_module, cs.StringPoolId)).Append(";\n");
        break;

      case ConstEnum ce:
        _sb.Append("  ").Append(TempCName(ce.Dest)).Append(" = ").Append(ce.Ordinal).Append(";\n");
        break;

      case Copy cp:
        _sb.Append("  ").Append(TempCName(cp.Dest)).Append(" = ").Append(OperandExpr(fn, cp.Source)).Append(";\n");
        break;

      case Move mv:
        _sb.Append("  ").Append(TempCName(mv.Dest)).Append(" = ").Append(OperandExpr(fn, mv.Source)).Append(";\n");
        break;

      // -----------------------------------------------------------------------
      // Locals & places
      // -----------------------------------------------------------------------
      case LoadSlot ls:
        if (_deadHoistedVecLoadTemps.Contains(ls.Dest.Index)) {
          break;
        }
        _sb.Append("  ").Append(TempCName(ls.Dest)).Append(" = ").Append(SlotCName(fn, ls.Slot)).Append(";\n");
        break;

      case StoreSlot ss:
        _sb.Append("  ").Append(SlotCName(fn, ss.Slot)).Append(" = ").Append(OperandExpr(fn, ss.Value)).Append(";\n");
        break;

      case AddrLocal al:
        _sb.Append("  ").Append(TempCName(al.Dest)).Append(" = &").Append(SlotCName(fn, al.Slot)).Append(";\n");
        break;

      case AddrGlobal ag:
        _sb.Append("  ").Append(TempCName(ag.Dest)).Append(" = &").Append(GlobalCName(ag.Global)).Append(";\n");
        break;

      case FieldGet fg: {
          var st = (IrStructType) _types.GetType(GetOperandType(fn, fg.Target));
          string fName = FieldCName(fg.FieldIndex, st.Fields[fg.FieldIndex].Name);
          string target = fg.Target.IsTemp && _fusedVecElements.TryGetValue(fg.Target.TempId, out string? element)
              ? element : OperandExpr(fn, fg.Target);
          _sb.Append("  ").Append(TempCName(fg.Dest)).Append(" = ").Append(target)
              .Append('.').Append(fName).Append(";\n");
          break;
        }

      case FieldAddr fa: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, fa.TargetPtr));
          var st = (IrStructType) _types.GetType(ptrT.TargetType);
          string fName = FieldCName(fa.FieldIndex, st.Fields[fa.FieldIndex].Name);
          _sb.Append("  ").Append(TempCName(fa.Dest)).Append(" = &(").Append(OperandExpr(fn, fa.TargetPtr))
              .Append("->").Append(fName).Append(");\n");
          break;
        }

      case LoadPtr lp:
        if (_deadHoistedVecLoadTemps.Contains(lp.Dest.Index)) {
          break;
        }
        _sb.Append("  ").Append(TempCName(lp.Dest)).Append(" = *(").Append(OperandExpr(fn, lp.Ptr)).Append(");\n");
        break;

      case StorePtr sp:
        _sb.Append("  *(").Append(OperandExpr(fn, sp.Ptr)).Append(") = ").Append(OperandExpr(fn, sp.Value)).Append(";\n");
        break;

      case PtrEq pe:
        _sb.Append("  ").Append(TempCName(pe.Dest)).Append(" = (uint8_t)((const void*)(")
            .Append(OperandExpr(fn, pe.LeftPtr)).Append(") == (const void*)(")
            .Append(OperandExpr(fn, pe.RightPtr)).Append("));\n");
        break;

      // -----------------------------------------------------------------------
      // Arithmetic, casts & comparisons
      // -----------------------------------------------------------------------
      case Add add: {
          IrTypeId tId = fn.Temps[add.Dest.Index].Type;
          string l = OperandExpr(fn, add.Left);
          string r = OperandExpr(fn, add.Right);
          if (tId == _types.Int) {
            _sb.Append("  ").Append(TempCName(add.Dest)).Append(" = (int64_t)((uint64_t)").Append(l)
                .Append(" + (uint64_t)").Append(r).Append(");\n");
          } else if (tId == _types.Rune) {
            _sb.Append("  ").Append(TempCName(add.Dest)).Append(" = (int32_t)((uint32_t)").Append(l)
                .Append(" + (uint32_t)").Append(r).Append(");\n");
          } else if (tId == _types.Byte) {
            _sb.Append("  ").Append(TempCName(add.Dest)).Append(" = (uint8_t)(").Append(l).Append(" + ").Append(r).Append(");\n");
          } else {
            _sb.Append("  ").Append(TempCName(add.Dest)).Append(" = ").Append(l).Append(" + ").Append(r).Append(";\n");
          }
          break;
        }

      case Sub sub: {
          IrTypeId tId = fn.Temps[sub.Dest.Index].Type;
          string l = OperandExpr(fn, sub.Left);
          string r = OperandExpr(fn, sub.Right);
          if (tId == _types.Int) {
            _sb.Append("  ").Append(TempCName(sub.Dest)).Append(" = (int64_t)((uint64_t)").Append(l)
                .Append(" - (uint64_t)").Append(r).Append(");\n");
          } else if (tId == _types.Rune) {
            _sb.Append("  ").Append(TempCName(sub.Dest)).Append(" = (int32_t)((uint32_t)").Append(l)
                .Append(" - (uint32_t)").Append(r).Append(");\n");
          } else if (tId == _types.Byte) {
            _sb.Append("  ").Append(TempCName(sub.Dest)).Append(" = (uint8_t)(").Append(l).Append(" - ").Append(r).Append(");\n");
          } else {
            _sb.Append("  ").Append(TempCName(sub.Dest)).Append(" = ").Append(l).Append(" - ").Append(r).Append(";\n");
          }
          break;
        }

      case Mul mul: {
          IrTypeId tId = fn.Temps[mul.Dest.Index].Type;
          string l = OperandExpr(fn, mul.Left);
          string r = OperandExpr(fn, mul.Right);
          if (tId == _types.Int) {
            _sb.Append("  ").Append(TempCName(mul.Dest)).Append(" = (int64_t)((uint64_t)").Append(l)
                .Append(" * (uint64_t)").Append(r).Append(");\n");
          } else if (tId == _types.Byte) {
            _sb.Append("  ").Append(TempCName(mul.Dest)).Append(" = (uint8_t)(").Append(l).Append(" * ").Append(r).Append(");\n");
          } else {
            _sb.Append("  ").Append(TempCName(mul.Dest)).Append(" = ").Append(l).Append(" * ").Append(r).Append(";\n");
          }
          break;
        }

      case DivF64 { Unchecked: true } div:
        _sb.Append("  ").Append(TempCName(div.Dest)).Append(" = ").Append(OperandExpr(fn, div.Left))
            .Append(" / ").Append(OperandExpr(fn, div.Right)).Append(";\n");
        break;

      case DivF64 div:
        _sb.Append("  ").Append(TempCName(div.Dest)).Append(" = pino_div_f64(")
            .Append(OperandExpr(fn, div.Left)).Append(", ").Append(OperandExpr(fn, div.Right))
            .Append(", ").Append(FormatPinoLoc(source, div.Span)).Append(");\n");
        break;

      case FloorDiv fdiv: {
          IrTypeId tId = fn.Temps[fdiv.Dest.Index].Type;
          if (tId == _types.Int
              && fdiv.Right.IsTemp
              && _constIntTemps.TryGetValue(fdiv.Right.Index, out long divisor)
              && divisor != 0
              && divisor != -1) {
            string l = OperandExpr(fn, fdiv.Left);
            string dest = TempCName(fdiv.Dest);
            if (divisor == 1) {
              _sb.Append("  ").Append(dest).Append(" = ").Append(l).Append(";\n");
            } else if (divisor > 0 && (divisor & (divisor - 1)) == 0) {
              _needsFloorDivPow2 = true;
              int shift = BitOperations.TrailingZeroCount((ulong) divisor);
              _sb.Append("  ").Append(dest).Append(" = pino_floordiv_pow2(").Append(l)
                  .Append(", ").Append(shift).Append(");\n");
            } else {
              string cLit = FormatCInt64Literal(divisor);
              string adjustCond = divisor > 0 ? "_r < 0" : "_r > 0";
              _sb.Append("  {\n");
              _sb.Append("    int64_t _a = ").Append(l).Append(";\n");
              _sb.Append("    int64_t _q = _a / ").Append(cLit).Append(";\n");
              _sb.Append("    int64_t _r = _a % ").Append(cLit).Append(";\n");
              _sb.Append("    if (").Append(adjustCond).Append(") _q--;\n");
              _sb.Append("    ").Append(dest).Append(" = _q;\n");
              _sb.Append("  }\n");
            }
            break;
          }

          if (fdiv.Unchecked) {
            EmitGuardedFloor(fn, fdiv.Dest, fdiv.Left, fdiv.Right, modulo: false);
            break;
          }

          string helper = tId == _types.Float ? "pino_floordiv_f64" : "pino_floordiv_i64";
          _sb.Append("  ").Append(TempCName(fdiv.Dest)).Append(" = ").Append(helper).Append('(')
              .Append(OperandExpr(fn, fdiv.Left)).Append(", ").Append(OperandExpr(fn, fdiv.Right))
              .Append(", ").Append(FormatPinoLoc(source, fdiv.Span)).Append(");\n");
          break;
        }

      case FloorMod fmod: {
          IrTypeId tId = fn.Temps[fmod.Dest.Index].Type;
          if (tId == _types.Int
              && fmod.Right.IsTemp
              && _constIntTemps.TryGetValue(fmod.Right.Index, out long divisor)
              && divisor != 0
              && divisor != -1) {
            string l = OperandExpr(fn, fmod.Left);
            string dest = TempCName(fmod.Dest);
            if (divisor == 1) {
              _sb.Append("  ").Append(dest).Append(" = 0LL;\n");
            } else if (divisor > 0 && (divisor & (divisor - 1)) == 0) {
              ulong mask = (ulong) (divisor - 1);
              _sb.Append("  ").Append(dest).Append(" = (int64_t)((uint64_t)(").Append(l)
                  .Append(") & ").Append(mask.ToString(CultureInfo.InvariantCulture)).Append("ULL);\n");
            } else {
              string cLit = FormatCInt64Literal(divisor);
              string adjustCond = divisor > 0 ? "_r < 0" : "_r > 0";
              _sb.Append("  {\n");
              _sb.Append("    int64_t _r = (").Append(l).Append(") % ").Append(cLit).Append(";\n");
              _sb.Append("    if (").Append(adjustCond).Append(") _r += ").Append(cLit).Append(";\n");
              _sb.Append("    ").Append(dest).Append(" = _r;\n");
              _sb.Append("  }\n");
            }
            break;
          }

          if (fmod.Unchecked) {
            EmitGuardedFloor(fn, fmod.Dest, fmod.Left, fmod.Right, modulo: true);
            break;
          }

          string helper = tId == _types.Float ? "pino_floormod_f64" : "pino_floormod_i64";
          _sb.Append("  ").Append(TempCName(fmod.Dest)).Append(" = ").Append(helper).Append('(')
              .Append(OperandExpr(fn, fmod.Left)).Append(", ").Append(OperandExpr(fn, fmod.Right))
              .Append(", ").Append(FormatPinoLoc(source, fmod.Span)).Append(");\n");
          break;
        }

      case Neg neg: {
          IrTypeId tId = fn.Temps[neg.Dest.Index].Type;
          string v = OperandExpr(fn, neg.Operand);
          if (tId == _types.Int) {
            _sb.Append("  ").Append(TempCName(neg.Dest)).Append(" = (int64_t)(0ull - (uint64_t)").Append(v).Append(");\n");
          } else {
            _sb.Append("  ").Append(TempCName(neg.Dest)).Append(" = -(").Append(v).Append(");\n");
          }
          break;
        }

      case Not not:
        _sb.Append("  ").Append(TempCName(not.Dest)).Append(" = (uint8_t)(!(").Append(OperandExpr(fn, not.Operand)).Append("));\n");
        break;

      case Cmp cmp: {
          IrType leftT = _types.GetType(GetOperandType(fn, cmp.Left));
          string l = OperandExpr(fn, cmp.Left);
          string r = OperandExpr(fn, cmp.Right);
          if (leftT.Kind == IrTypeKind.Handle) {
            if (cmp.Op == IrCmpOp.Eq) {
              _sb.Append("  ").Append(TempCName(cmp.Dest)).Append(" = (uint8_t)(")
                  .Append(l).Append(".index == ").Append(r).Append(".index && ")
                  .Append(l).Append(".gen == ").Append(r).Append(".gen);\n");
            } else {
              _sb.Append("  ").Append(TempCName(cmp.Dest)).Append(" = (uint8_t)(")
                  .Append(l).Append(".index != ").Append(r).Append(".index || ")
                  .Append(l).Append(".gen != ").Append(r).Append(".gen);\n");
            }
          } else {
            string op = cmp.Op switch {
              IrCmpOp.Eq => "==",
              IrCmpOp.Ne => "!=",
              IrCmpOp.Lt => "<",
              IrCmpOp.Le => "<=",
              IrCmpOp.Gt => ">",
              IrCmpOp.Ge => ">=",
              _ => "==",
            };
            _sb.Append("  ").Append(TempCName(cmp.Dest)).Append(" = (uint8_t)(")
                .Append(l).Append(' ').Append(op).Append(' ').Append(r).Append(");\n");
          }
          break;
        }

      case CastI64ToF64 c:
        _sb.Append("  ").Append(TempCName(c.Dest)).Append(" = (double)(").Append(OperandExpr(fn, c.Source)).Append(");\n");
        break;

      case CastF64ToI64 c:
        _sb.Append("  ").Append(TempCName(c.Dest)).Append(" = (int64_t)(").Append(OperandExpr(fn, c.Source)).Append(");\n");
        break;

      case CastI64ToRune c:
        _sb.Append("  ").Append(TempCName(c.Dest)).Append(" = (int32_t)(").Append(OperandExpr(fn, c.Source)).Append(");\n");
        break;

      case CastToByte c:
        _sb.Append("  ").Append(TempCName(c.Dest)).Append(" = (uint8_t)").Append(OperandExpr(fn, c.Source)).Append(";\n");
        break;

      case WidenByte c:
        _sb.Append("  ").Append(TempCName(c.Dest)).Append(" = ").Append(OperandExpr(fn, c.Source)).Append(";\n");
        break;

      case CastRuneToI64 c:
        _sb.Append("  ").Append(TempCName(c.Dest)).Append(" = (int64_t)(").Append(OperandExpr(fn, c.Source)).Append(");\n");
        break;

      case StructEq seq: {
          IrTypeId tId = GetOperandType(fn, seq.Left);
          _sb.Append("  ").Append(TempCName(seq.Dest)).Append(" = (uint8_t)").Append(EqFnName(tId)).Append('(')
              .Append(OperandExpr(fn, seq.Left)).Append(", ").Append(OperandExpr(fn, seq.Right)).Append(");\n");
          break;
        }

      // -----------------------------------------------------------------------
      // Aggregates
      // -----------------------------------------------------------------------
      case StructNew sn: {
          IrTypeId stId = fn.Temps[sn.Dest.Index].Type;
          var st = (IrStructType) _types.GetType(stId);
          string cType = CType(stId);
          if (st.Fields.IsEmpty) {
            _sb.Append("  ").Append(TempCName(sn.Dest)).Append(" = (").Append(cType).Append("){0};\n");
          } else {
            _sb.Append("  ").Append(TempCName(sn.Dest)).Append(" = (").Append(cType).Append("){");
            for (int f = 0; f < sn.Fields.Length; f++) {
              if (f > 0) _sb.Append(", ");
              _sb.Append('.').Append(FieldCName(f, st.Fields[f].Name)).Append(" = ").Append(OperandExpr(fn, sn.Fields[f]));
            }
            _sb.Append("};\n");
          }
          break;
        }

      case TupleNew tn: {
          IrTypeId ttId = fn.Temps[tn.Dest.Index].Type;
          var tt = (IrTupleType) _types.GetType(ttId);
          string cType = CType(ttId);
          if (tt.Fields.IsEmpty) {
            _sb.Append("  ").Append(TempCName(tn.Dest)).Append(" = (").Append(cType).Append("){0};\n");
          } else {
            _sb.Append("  ").Append(TempCName(tn.Dest)).Append(" = (").Append(cType).Append("){");
            for (int f = 0; f < tn.Fields.Length; f++) {
              if (f > 0) _sb.Append(", ");
              _sb.Append('.').Append(FieldCName(f, tt.Fields[f].Label)).Append(" = ").Append(OperandExpr(fn, tn.Fields[f]));
            }
            _sb.Append("};\n");
          }
          break;
        }

      case TupleField tf: {
          var tt = (IrTupleType) _types.GetType(GetOperandType(fn, tf.Tuple));
          string fName = FieldCName(tf.FieldIndex, tt.Fields[tf.FieldIndex].Label);
          _sb.Append("  ").Append(TempCName(tf.Dest)).Append(" = ").Append(OperandExpr(fn, tf.Tuple))
              .Append('.').Append(fName).Append(";\n");
          break;
        }

      case UnionNew un: {
          IrTypeId utId = fn.Temps[un.Dest.Index].Type;
          var ut = (IrUnionType) _types.GetType(utId);
          IrUnionVariant variant = ut.Variants[un.VariantIndex];
          if (ut.IsRecursiveUnion) {
            if (!HasRuntimeFields(variant)) {
              _sb.Append("  ").Append(TempCName(un.Dest)).Append(" = &")
                  .Append(RecursiveUnionSingletonCName(utId, variant.TagOrdinal)).Append(";\n");
            } else {
              string uStruct = UnionCName(utId);
              string flags = ut.IsCycleCapable ? "PINO_FLAG_CYCLE_CANDIDATE" : "0";
              _sb.Append("  {\n");
              _sb.Append("    ").Append(uStruct).Append("* _u = (").Append(uStruct)
                  .Append("*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(").Append(uStruct).Append("), ")
                  .Append(utId.Index).Append(", ").Append(flags).Append(", \"")
                  .Append(EscapeCString(IrTypeTable.FormatLeakTypeName(_types, utId))).Append("\");\n");
              _sb.Append("    _u->tag = ").Append(variant.TagOrdinal).Append(";\n");
              for (int f = 0; f < un.Fields.Length; f++) {
                if (IsVoidOrNever(variant.Fields[f].Type)) {
                  continue;
                }
                _sb.Append("    _u->u.v").Append(variant.TagOrdinal).Append(".f").Append(f)
                    .Append(" = ").Append(OperandExpr(fn, un.Fields[f])).Append(";\n");
              }
              _sb.Append("    ").Append(TempCName(un.Dest)).Append(" = _u;\n");
              _sb.Append("  }\n");
            }
          } else {
            string uStruct = UnionCName(utId);
            _sb.Append("  {\n");
            _sb.Append("    ").Append(uStruct).Append(" _u = {0};\n");
            _sb.Append("    _u.tag = ").Append(variant.TagOrdinal).Append(";\n");
            for (int f = 0; f < un.Fields.Length; f++) {
              if (IsVoidOrNever(variant.Fields[f].Type)) {
                continue;
              }
              _sb.Append("    _u.u.v").Append(variant.TagOrdinal).Append(".f").Append(f)
                  .Append(" = ").Append(OperandExpr(fn, un.Fields[f])).Append(";\n");
            }
            _sb.Append("    ").Append(TempCName(un.Dest)).Append(" = _u;\n");
            _sb.Append("  }\n");
          }
          break;
        }

      case UnionTag utag: {
          var ut = (IrUnionType) _types.GetType(GetOperandType(fn, utag.Union));
          string acc = ut.IsRecursiveUnion ? "->" : ".";
          _sb.Append("  ").Append(TempCName(utag.Dest)).Append(" = (int64_t)(")
              .Append(OperandExpr(fn, utag.Union)).Append(acc).Append("tag);\n");
          break;
        }

      case UnionField uf: {
          if (IsVoidOrNever(fn.Temps[uf.Dest.Index].Type)) {
            break;
          }
          var ut = (IrUnionType) _types.GetType(GetOperandType(fn, uf.Union));
          string acc = ut.IsRecursiveUnion ? "->" : ".";
          int tagOrdinal = ut.Variants[uf.VariantIndex].TagOrdinal;
          _sb.Append("  ").Append(TempCName(uf.Dest)).Append(" = ")
              .Append(OperandExpr(fn, uf.Union)).Append(acc)
              .Append("u.v").Append(tagOrdinal).Append(".f").Append(uf.FieldIndex).Append(";\n");
          break;
        }

      case IfaceBox ib: {
          IrTypeId ifaceId = fn.Temps[ib.Dest.Index].Type;
          IrVTable vt = _module.VTables[ib.VTable.Index];
          string boxName = IfaceBoxCName(vt.ConcreteStructType);
          string flags = _types.GetType(vt.ConcreteStructType).IsCycleCapable ? "PINO_FLAG_CYCLE_CANDIDATE" : "0";
          _sb.Append("  {\n");
          _sb.Append("    ").Append(boxName).Append("* _b = (").Append(boxName)
              .Append("*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(").Append(boxName).Append("), ")
              .Append(vt.ConcreteStructType.Index).Append(", ").Append(flags).Append(", \"")
              .Append(EscapeCString(IrTypeTable.FormatLeakTypeName(_types, vt.InterfaceType))).Append("\");\n");
          _sb.Append("    _b->value = ").Append(OperandExpr(fn, ib.Value)).Append(";\n");
          _sb.Append("    ").Append(TempCName(ib.Dest)).Append(" = (").Append(CType(ifaceId))
              .Append("){&_b->base, &").Append(VTableGlobalCName(ib.VTable)).Append("};\n");
          _sb.Append("  }\n");
          break;
        }

      case IfaceFieldGet ifg: {
          IrTypeId propTypeId = fn.Temps[ifg.Dest.Index].Type;
          string ifaceExpr = OperandExpr(fn, ifg.Iface);
          _sb.Append("  ").Append(TempCName(ifg.Dest)).Append(" = *(").Append(CType(propTypeId))
              .Append("*)((").Append(ifaceExpr).Append(").vtable->prop_addr_").Append(ifg.PropertyIndex)
              .Append("((").Append(ifaceExpr).Append(").data));\n");
          break;
        }

      case IfaceFieldAddr ifa: {
          string ptrCType = CType(fn.Temps[ifa.Dest.Index].Type);
          string ifacePtrExpr = OperandExpr(fn, ifa.IfacePtr);
          _sb.Append("  ").Append(TempCName(ifa.Dest)).Append(" = (").Append(ptrCType)
              .Append(")((").Append(ifacePtrExpr).Append(")->vtable->prop_addr_").Append(ifa.PropertyIndex)
              .Append("((").Append(ifacePtrExpr).Append(")->data));\n");
          break;
        }

      // -----------------------------------------------------------------------
      // Closures & cells
      // -----------------------------------------------------------------------
      case CellNew cn: {
          IrTypeId cellId = fn.Temps[cn.Dest.Index].Type;
          var ct = (IrCellType) _types.GetType(cellId);
          string cellStruct = CellStructCName(cellId);
          string flags = ct.IsCycleCapable ? "PINO_FLAG_CYCLE_CANDIDATE" : "0";
          _sb.Append("  {\n");
          _sb.Append("    ").Append(cellStruct).Append("* _c = (").Append(cellStruct)
              .Append("*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(").Append(cellStruct).Append("), ")
              .Append(cellId.Index).Append(", ").Append(flags).Append(", \"")
              .Append(EscapeCString(IrTypeTable.FormatLeakTypeName(_types, cellId))).Append("\");\n");
          _sb.Append("    _c->value = ").Append(OperandExpr(fn, cn.InitialValue)).Append(";\n");
          _sb.Append("    ").Append(TempCName(cn.Dest)).Append(" = _c;\n");
          _sb.Append("  }\n");
          break;
        }

      case CellGet cg:
        _sb.Append("  ").Append(TempCName(cg.Dest)).Append(" = (").Append(OperandExpr(fn, cg.Cell)).Append(")->value;\n");
        break;

      case CellSet cs:
        _sb.Append("  (").Append(OperandExpr(fn, cs.Cell)).Append(")->value = ").Append(OperandExpr(fn, cs.Value)).Append(";\n");
        break;

      case CellAddr ca:
        _sb.Append("  ").Append(TempCName(ca.Dest)).Append(" = &((").Append(OperandExpr(fn, ca.Cell)).Append(")->value);\n");
        break;

      case EnvNew en: {
          IrTypeId envId = fn.Temps[en.Dest.Index].Type;
          var et = (IrEnvType) _types.GetType(envId);
          string envStruct = EnvStructCName(envId);
          string flags = et.IsCycleCapable ? "PINO_FLAG_CYCLE_CANDIDATE" : "0";
          _sb.Append("  {\n");
          _sb.Append("    ").Append(envStruct).Append("* _e = (").Append(envStruct)
              .Append("*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(").Append(envStruct).Append("), ")
              .Append(envId.Index).Append(", ").Append(flags).Append(", \"")
              .Append(EscapeCString(IrTypeTable.FormatLeakTypeName(_types, envId))).Append("\");\n");
          _sb.Append("    _e->hdr.drop = ").Append(EnvDropCallbackCName(envId)).Append(";\n");
          for (int f = 0; f < en.Captures.Length; f++) {
            _sb.Append("    _e->").Append(FieldCName(f, et.Fields[f].Name))
                .Append(" = ").Append(OperandExpr(fn, en.Captures[f])).Append(";\n");
          }
          _sb.Append("    ").Append(TempCName(en.Dest)).Append(" = _e;\n");
          _sb.Append("  }\n");
          break;
        }

      case EnvFieldGet efg: {
          var et = (IrEnvType) _types.GetType(GetOperandType(fn, efg.Env));
          _sb.Append("  ").Append(TempCName(efg.Dest)).Append(" = (").Append(OperandExpr(fn, efg.Env))
              .Append(")->").Append(FieldCName(efg.FieldIndex, et.Fields[efg.FieldIndex].Name)).Append(";\n");
          break;
        }

      case ClosureMake cm: {
          IrTypeId closId = fn.Temps[cm.Dest.Index].Type;
          string thunkName = _closureThunks[(cm.Function, closId)];
          string envExpr = cm.Env is { } envOp ? $"&(({OperandExpr(fn, envOp)})->hdr)" : "NULL";
          _sb.Append("  ").Append(TempCName(cm.Dest)).Append(" = (PinoClosure){(void (*)(void))").Append(thunkName)
              .Append(", ").Append(envExpr).Append("};\n");
          break;
        }

      // -----------------------------------------------------------------------
      // Vectors
      // -----------------------------------------------------------------------
      case VecNew vn: {
          IrTypeId vId = fn.Temps[vn.Dest.Index].Type;
          if (vn.Elements.IsEmpty) {
            _sb.Append("  ").Append(TempCName(vn.Dest)).Append(" = &").Append(EmptySingletonCName(vId)).Append(";\n");
          } else {
            int cap = Math.Max(4, vn.Elements.Length);
            _sb.Append("  {\n");
            _sb.Append("    ").Append(CType(vId)).Append(" _v = ").Append(VecNewFnName(vId)).Append('(').Append(cap).Append(");\n");
            for (int e = 0; e < vn.Elements.Length; e++) {
              _sb.Append("    _v->data[").Append(e).Append("] = ").Append(OperandExpr(fn, vn.Elements[e])).Append(";\n");
            }
            _sb.Append("    _v->len = ").Append(vn.Elements.Length).Append(";\n");
            _sb.Append("    ").Append(TempCName(vn.Dest)).Append(" = _v;\n");
            _sb.Append("  }\n");
          }
          break;
        }

      case VecWithCap vwc: {
          IrTypeId vId = fn.Temps[vwc.Dest.Index].Type;
          _sb.Append("  ").Append(TempCName(vwc.Dest)).Append(" = ").Append(VecNewFnName(vId))
              .Append('(').Append(OperandExpr(fn, vwc.Capacity)).Append(");\n");
          break;
        }

      case VecLen vl:
        if (_hoistedVecOps.TryGetValue((blockIdx, instrIdx), out HoistedVecInfo? hoistedLen)) {
          _sb.Append("  ").Append(TempCName(vl.Dest)).Append(" = _vec_len_").Append(hoistedLen.HoistId).Append(";\n");
        } else {
          _sb.Append("  ").Append(TempCName(vl.Dest)).Append(" = (").Append(OperandExpr(fn, vl.Vec)).Append(")->len;\n");
        }
        break;

      case VecCap vc:
        _sb.Append("  ").Append(TempCName(vc.Dest)).Append(" = (").Append(OperandExpr(fn, vc.Vec)).Append(")->cap;\n");
        break;

      case VecGet vg: {
          bool fused = _fusedVecElements.ContainsKey(vg.Dest);
          if (_hoistedVecOps.TryGetValue((blockIdx, instrIdx), out HoistedVecInfo? hoistedGet) || fused) {
            string idx = OperandExpr(fn, vg.Index);
            string vec = OperandExpr(fn, vg.Vec);
            string data = hoistedGet is null ? $"({vec})->data" : $"_vec_data_{hoistedGet.HoistId}";
            if (!vg.Unchecked) {
              _needsVecOobPanic = true;
              string len = hoistedGet is null ? $"({vec})->len" : $"_vec_len_{hoistedGet.HoistId}";
              string loc = FormatPinoLoc(source, vg.Span);
              _sb.Append($"  if (PINO_UNLIKELY((uint64_t){idx} >= (uint64_t){len})) pino_vec_oob_panic({idx}, {len}, {loc});\n");
            }

            if (fused) {
              _fusedVecElements[vg.Dest] = $"{data}[{idx}]";
            } else {
              _sb.Append($"  {TempCName(vg.Dest)} = {data}[{idx}];\n");
            }
            break;
          }

          IrTypeId vId = GetOperandType(fn, vg.Vec);
          if (vg.Unchecked) {
            _sb.Append("  ").Append(TempCName(vg.Dest)).Append(" = (").Append(OperandExpr(fn, vg.Vec))
                .Append(")->data[").Append(OperandExpr(fn, vg.Index)).Append("];\n");
          } else {
            _sb.Append("  ").Append(TempCName(vg.Dest)).Append(" = ").Append(VecGetFnName(vId)).Append('(')
                .Append(OperandExpr(fn, vg.Vec)).Append(", ").Append(OperandExpr(fn, vg.Index))
                .Append(", ").Append(FormatPinoLoc(source, vg.Span)).Append(");\n");
          }
          break;
        }

      case VecElemAddr vea: {
          if (_hoistedVecOps.TryGetValue((blockIdx, instrIdx), out HoistedVecInfo? hoistedAddr)) {
            int hid = hoistedAddr.HoistId;
            string idx = OperandExpr(fn, vea.Index);
            if (!vea.Unchecked) {
              _needsVecOobPanic = true;
              _sb.Append("  if (PINO_UNLIKELY((uint64_t)").Append(idx)
                  .Append(" >= (uint64_t)_vec_len_").Append(hid).Append(")) pino_vec_oob_panic(")
                  .Append(idx).Append(", _vec_len_").Append(hid).Append(", ")
                  .Append(FormatPinoLoc(source, vea.Span)).Append(");\n");
            }

            _sb.Append("  ").Append(TempCName(vea.Dest)).Append(" = &_vec_data_").Append(hid)
                .Append('[').Append(idx).Append("];\n");
            break;
          }

          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, vea.VecPtr));
          if (vea.Unchecked) {
            _sb.Append("  ").Append(TempCName(vea.Dest)).Append(" = &((*(")
                .Append(OperandExpr(fn, vea.VecPtr)).Append("))->data[")
                .Append(OperandExpr(fn, vea.Index)).Append("]);\n");
          } else {
            _sb.Append("  ").Append(TempCName(vea.Dest)).Append(" = ").Append(VecElemAddrFnName(ptrT.TargetType)).Append('(')
                .Append(OperandExpr(fn, vea.VecPtr)).Append(", ").Append(OperandExpr(fn, vea.Index))
                .Append(", ").Append(FormatPinoLoc(source, vea.Span)).Append(");\n");
          }
          break;
        }

      case CollectionMutation mutation: {
          var ptr = (IrPtrType) _types.GetType(GetOperandType(fn, mutation.PlacePtr));
          string place = OperandExpr(fn, mutation.PlacePtr);
          if (mutation is CollectionReserve reserve) {
            _reserveTypes.Add(ptr.TargetType);
            _sb.Append("  ").Append(CollectionReserveFnName(ptr.TargetType)).Append('(').Append(place)
                .Append(", ").Append(OperandExpr(fn, reserve.Capacity)).Append(", ").Append(FormatPinoLoc(source, reserve.Span)).Append(");\n");
          } else {
            _clearTypes.Add(ptr.TargetType);
            _sb.Append("  ").Append(CollectionClearFnName(ptr.TargetType)).Append('(').Append(place).Append(");\n");
          }
          break;
        }

      case VecPush vp: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, vp.VecPtr));
          _sb.Append("  ").Append(VecPushFnName(ptrT.TargetType)).Append('(')
              .Append(OperandExpr(fn, vp.VecPtr)).Append(", ").Append(OperandExpr(fn, vp.Value)).Append(");\n");
          break;
        }

      case VecPop vpop: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, vpop.VecPtr));
          var vt = (IrVectorType) _types.GetType(ptrT.TargetType);
          EmitOptionOutCall(
              fn,
              vpop.Dest,
              vt.ElementType,
              $"{VecPopFnName(vt.Id)}({OperandExpr(fn, vpop.VecPtr)}, &_opt_val)");
          break;
        }

      case VecSwap vswap: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, vswap.VecPtr));
          if (_hoistedVecOps.TryGetValue((blockIdx, instrIdx), out HoistedVecInfo? hoistedSwap) || vswap.KnownUnique) {
            string vpExpr = OperandExpr(fn, vswap.VecPtr);
            string idxA = OperandExpr(fn, vswap.IndexA);
            string idxB = OperandExpr(fn, vswap.IndexB);
            string elemT = CType(((IrVectorType) _types.GetType(ptrT.TargetType)).ElementType);
            string data = hoistedSwap is null ? $"(*({vpExpr}))->data" : $"_vec_data_{hoistedSwap.HoistId}";
            string len = hoistedSwap is null ? $"(*({vpExpr}))->len" : $"_vec_len_{hoistedSwap.HoistId}";
            _sb.Append("  {\n");
            if (!vswap.KnownUnique) {
              _sb.Append("    ").Append(CType(ptrT.TargetType)).Append(" _v = *(").Append(vpExpr).Append(");\n");
              _sb.Append("    if (PINO_UNLIKELY(_v->hdr.rc != 1)) {\n");
              _sb.Append("      ").Append(VecEnsureUniqueFnName(ptrT.TargetType)).Append('(').Append(vpExpr).Append(");\n");
              _sb.Append("      _v = *(").Append(vpExpr).Append(");\n");
              _sb.Append("      ").Append(data).Append(" = _v->data;\n");
              _sb.Append("    }\n");
            }
            if (!vswap.Unchecked) {
              _needsVecOobPanic = true;
              string loc = FormatPinoLoc(source, vswap.Span);
              _sb.Append($"    if (PINO_UNLIKELY((uint64_t){idxA} >= (uint64_t){len})) pino_vec_oob_panic({idxA}, {len}, {loc});\n");
              if (idxA != idxB) {
                _sb.Append($"    if (PINO_UNLIKELY((uint64_t){idxB} >= (uint64_t){len})) pino_vec_oob_panic({idxB}, {len}, {loc});\n");
              }
            }
            if (idxA != idxB) {
              _sb.Append($"    if ({idxA} != {idxB}) {{\n");
              _sb.Append($"      {elemT} _tmp = {data}[{idxA}];\n");
              _sb.Append($"      {data}[{idxA}] = {data}[{idxB}];\n");
              _sb.Append($"      {data}[{idxB}] = _tmp;\n");
              _sb.Append("    }\n");
            }
            _sb.Append("  }\n");
            break;
          }

          if (vswap.Unchecked) {
            _sb.Append("  ").Append(VecSwapUncheckedFnName(ptrT.TargetType)).Append('(')
                .Append(OperandExpr(fn, vswap.VecPtr)).Append(", ")
                .Append(OperandExpr(fn, vswap.IndexA)).Append(", ")
                .Append(OperandExpr(fn, vswap.IndexB)).Append(");\n");
          } else {
            _sb.Append("  ").Append(VecSwapFnName(ptrT.TargetType)).Append('(')
                .Append(OperandExpr(fn, vswap.VecPtr)).Append(", ")
                .Append(OperandExpr(fn, vswap.IndexA)).Append(", ")
                .Append(OperandExpr(fn, vswap.IndexB)).Append(", ")
                .Append(FormatPinoLoc(source, vswap.Span)).Append(");\n");
          }
          break;
        }

      case VecContains vcont: {
          IrTypeId vId = GetOperandType(fn, vcont.Vec);
          _sb.Append("  ").Append(TempCName(vcont.Dest)).Append(" = (uint8_t)").Append(VecContainsFnName(vId)).Append('(')
              .Append(OperandExpr(fn, vcont.Vec)).Append(", ").Append(OperandExpr(fn, vcont.Value)).Append(");\n");
          break;
        }

      // -----------------------------------------------------------------------
      // Maps
      // -----------------------------------------------------------------------
      case MapNew mn: {
          IrTypeId mId = fn.Temps[mn.Dest.Index].Type;
          if (mn.Entries.IsEmpty) {
            _sb.Append("  ").Append(TempCName(mn.Dest)).Append(" = &").Append(EmptySingletonCName(mId)).Append(";\n");
          } else {
            _sb.Append("  {\n");
            _sb.Append("    ").Append(CType(mId)).Append(" _m = &").Append(EmptySingletonCName(mId)).Append(";\n");
            foreach ((IrOperand k, IrOperand v) in mn.Entries) {
              _sb.Append("    ").Append(MapSetFnName(mId)).Append("(&_m, ")
                  .Append(OperandExpr(fn, k)).Append(", ").Append(OperandExpr(fn, v)).Append(");\n");
            }
            _sb.Append("    ").Append(TempCName(mn.Dest)).Append(" = _m;\n");
            _sb.Append("  }\n");
          }
          break;
        }

      case MapLen ml:
        _sb.Append("  ").Append(TempCName(ml.Dest)).Append(" = (").Append(OperandExpr(fn, ml.Map)).Append(")->count;\n");
        break;

      case MapGet mg: {
          IrTypeId mId = GetOperandType(fn, mg.Map);
          if (_mapFastOps.TryGetValue((blockIdx, instrIdx), out MapFastOpInfo? fastGet)
              && fastGet.Kind == MapFastOpKind.Get) {
            int pid = fastGet.ProbeId;
            if (!fastGet.CheckPtr) {
              _sb.Append("  ").Append(TempCName(mg.Dest)).Append(" = (_mp_").Append(pid)
                  .Append(")->entries[_ms_").Append(pid).Append("].value;\n");
            } else {
              string mapExpr = OperandExpr(fn, mg.Map);
              _sb.Append("  ").Append(TempCName(mg.Dest)).Append(" = ((").Append(mapExpr)
                  .Append(") == _mp_").Append(pid).Append(") ? (_mp_").Append(pid)
                  .Append(")->entries[_ms_").Append(pid).Append("].value : ")
                  .Append(MapGetHashedFnName(mId)).Append('(').Append(mapExpr).Append(", ")
                  .Append(OperandExpr(fn, mg.Key)).Append(", _mh_").Append(pid).Append(", ")
                  .Append(FormatPinoLoc(source, mg.Span)).Append(");\n");
            }
          } else {
            _sb.Append("  ").Append(TempCName(mg.Dest)).Append(" = ").Append(MapGetFnName(mId)).Append('(')
                .Append(OperandExpr(fn, mg.Map)).Append(", ").Append(OperandExpr(fn, mg.Key))
                .Append(", ").Append(FormatPinoLoc(source, mg.Span)).Append(");\n");
          }
          break;
        }

      case MapElemAddr mea: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, mea.MapPtr));
          if (_mapFastOps.TryGetValue((blockIdx, instrIdx), out MapFastOpInfo? fastAddr)
              && fastAddr.Kind == MapFastOpKind.ElemAddr) {
            int pid = fastAddr.ProbeId;
            string mapPtrExpr = OperandExpr(fn, mea.MapPtr);
            if (!fastAddr.CheckPtr) {
              _sb.Append("  ").Append(TempCName(mea.Dest)).Append(" = &(*(").Append(mapPtrExpr)
                  .Append("))->entries[_ms_").Append(pid).Append("].value;\n");
            } else {
              _sb.Append("  ").Append(TempCName(mea.Dest)).Append(" = ((*(").Append(mapPtrExpr)
                  .Append(")) == _mp_").Append(pid).Append(") ? &(*(").Append(mapPtrExpr)
                  .Append("))->entries[_ms_").Append(pid).Append("].value : ")
                  .Append(MapElemAddrHashedFnName(ptrT.TargetType)).Append('(').Append(mapPtrExpr).Append(", ")
                  .Append(OperandExpr(fn, mea.Key)).Append(", _mh_").Append(pid).Append(", ")
                  .Append(FormatPinoLoc(source, mea.Span)).Append(");\n");
            }
          } else {
            _sb.Append("  ").Append(TempCName(mea.Dest)).Append(" = ").Append(MapElemAddrFnName(ptrT.TargetType)).Append('(')
                .Append(OperandExpr(fn, mea.MapPtr)).Append(", ").Append(OperandExpr(fn, mea.Key))
                .Append(", ").Append(FormatPinoLoc(source, mea.Span)).Append(");\n");
          }
          break;
        }

      case MapSet ms: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, ms.MapPtr));
          if (_mapFastOps.TryGetValue((blockIdx, instrIdx), out MapFastOpInfo? fastSet)) {
            int pid = fastSet.ProbeId;
            if (fastSet.Kind == MapFastOpKind.SetPresent) {
              _sb.Append("  ").Append(MapSetAtSlotFnName(ptrT.TargetType)).Append('(')
                  .Append(OperandExpr(fn, ms.MapPtr)).Append(", _mp_").Append(pid)
                  .Append(", _ms_").Append(pid).Append(", _mh_").Append(pid).Append(", ")
                  .Append(OperandExpr(fn, ms.Key)).Append(", ")
                  .Append(OperandExpr(fn, ms.Value)).Append(");\n");
            } else {
              _sb.Append("  ").Append(MapInsertAbsentFnName(ptrT.TargetType)).Append('(')
                  .Append(OperandExpr(fn, ms.MapPtr)).Append(", _mp_").Append(pid)
                  .Append(", _mb_").Append(pid).Append(", _mh_").Append(pid).Append(", ")
                  .Append(OperandExpr(fn, ms.Key)).Append(", ")
                  .Append(OperandExpr(fn, ms.Value)).Append(");\n");
            }
          } else {
            _sb.Append("  ").Append(MapSetFnName(ptrT.TargetType)).Append('(')
                .Append(OperandExpr(fn, ms.MapPtr)).Append(", ")
                .Append(OperandExpr(fn, ms.Key)).Append(", ")
                .Append(OperandExpr(fn, ms.Value)).Append(");\n");
          }
          break;
        }

      case MapRemove mr: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, mr.MapPtr));
          var mt = (IrMapType) _types.GetType(ptrT.TargetType);
          EmitOptionOutCall(
              fn,
              mr.Dest,
              mt.ValueType,
              $"{MapRemoveFnName(mt.Id)}({OperandExpr(fn, mr.MapPtr)}, {OperandExpr(fn, mr.Key)}, &_opt_val)");
          break;
        }

      case MapContains mc: {
          IrTypeId mId = GetOperandType(fn, mc.Map);
          if (_mapContainsProbes.TryGetValue((blockIdx, instrIdx), out MapProbeInfo? probe)) {
            int pid = probe.ProbeId;
            string keyExpr = OperandExpr(fn, mc.Key);
            _sb.Append("  _mp_").Append(pid).Append(" = ").Append(OperandExpr(fn, mc.Map)).Append(";\n");
            _sb.Append("  _mh_").Append(pid).Append(" = ").Append(HashFnName(probe.KeyTypeId)).Append('(').Append(keyExpr).Append(");\n");
            _sb.Append("  _ms_").Append(pid).Append(" = ").Append(MapProbeFnName(mId)).Append("(_mp_").Append(pid)
                .Append(", ").Append(keyExpr).Append(", _mh_").Append(pid).Append(", &_mb_").Append(pid).Append(");\n");
            _sb.Append("  ").Append(TempCName(mc.Dest)).Append(" = (uint8_t)(_ms_").Append(pid).Append(" >= 0);\n");
          } else {
            _sb.Append("  ").Append(TempCName(mc.Dest)).Append(" = (uint8_t)").Append(MapContainsFnName(mId)).Append('(')
                .Append(OperandExpr(fn, mc.Map)).Append(", ").Append(OperandExpr(fn, mc.Key)).Append(");\n");
          }
          break;
        }

      case MapKeys mk: {
          IrTypeId mId = GetOperandType(fn, mk.Map);
          _sb.Append("  ").Append(TempCName(mk.Dest)).Append(" = ").Append(MapKeysFnName(mId))
              .Append('(').Append(OperandExpr(fn, mk.Map)).Append(");\n");
          break;
        }

      case MapValues mv: {
          IrTypeId mId = GetOperandType(fn, mv.Map);
          _sb.Append("  ").Append(TempCName(mv.Dest)).Append(" = ").Append(MapValuesFnName(mId))
              .Append('(').Append(OperandExpr(fn, mv.Map)).Append(");\n");
          break;
        }

      case MapSlotLen msl:
        _sb.Append("  ").Append(TempCName(msl.Dest)).Append(" = (").Append(OperandExpr(fn, msl.Map)).Append(")->entry_len;\n");
        break;

      case MapSlotIsLive msil:
        _sb.Append("  ").Append(TempCName(msil.Dest)).Append(" = (uint8_t)((")
            .Append(OperandExpr(fn, msil.Map)).Append(")->entries[").Append(OperandExpr(fn, msil.SlotIndex)).Append("].state == 1);\n");
        break;

      case MapSlotKey msk:
        _sb.Append("  ").Append(TempCName(msk.Dest)).Append(" = (")
            .Append(OperandExpr(fn, msk.Map)).Append(")->entries[").Append(OperandExpr(fn, msk.SlotIndex)).Append("].key;\n");
        break;

      case MapSlotValue msv:
        _sb.Append("  ").Append(TempCName(msv.Dest)).Append(" = (")
            .Append(OperandExpr(fn, msv.Map)).Append(")->entries[").Append(OperandExpr(fn, msv.SlotIndex)).Append("].value;\n");
        break;

      // -----------------------------------------------------------------------
      // Sets
      // -----------------------------------------------------------------------
      case SetNew sn: {
          IrTypeId sId = fn.Temps[sn.Dest.Index].Type;
          if (sn.Elements.IsEmpty) {
            _sb.Append("  ").Append(TempCName(sn.Dest)).Append(" = &").Append(EmptySingletonCName(sId)).Append(";\n");
          } else {
            _sb.Append("  {\n");
            _sb.Append("    ").Append(CType(sId)).Append(" _s = &").Append(EmptySingletonCName(sId)).Append(";\n");
            foreach (IrOperand el in sn.Elements) {
              _sb.Append("    ").Append(SetAddFnName(sId)).Append("(&_s, ").Append(OperandExpr(fn, el)).Append(");\n");
            }
            _sb.Append("    ").Append(TempCName(sn.Dest)).Append(" = _s;\n");
            _sb.Append("  }\n");
          }
          break;
        }

      case SetLen sl:
        _sb.Append("  ").Append(TempCName(sl.Dest)).Append(" = (").Append(OperandExpr(fn, sl.Set)).Append(")->count;\n");
        break;

      case SetAdd sa: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, sa.SetPtr));
          _sb.Append("  ").Append(SetAddFnName(ptrT.TargetType)).Append('(')
              .Append(OperandExpr(fn, sa.SetPtr)).Append(", ").Append(OperandExpr(fn, sa.Value)).Append(");\n");
          break;
        }

      case SetRemove sr: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, sr.SetPtr));
          _sb.Append("  ").Append(SetRemoveFnName(ptrT.TargetType)).Append('(')
              .Append(OperandExpr(fn, sr.SetPtr)).Append(", ").Append(OperandExpr(fn, sr.Value)).Append(");\n");
          break;
        }

      case SetContains sc: {
          IrTypeId sId = GetOperandType(fn, sc.Set);
          _sb.Append("  ").Append(TempCName(sc.Dest)).Append(" = (uint8_t)").Append(SetContainsFnName(sId)).Append('(')
              .Append(OperandExpr(fn, sc.Set)).Append(", ").Append(OperandExpr(fn, sc.Value)).Append(");\n");
          break;
        }

      case SetSlotLen ssl:
        _sb.Append("  ").Append(TempCName(ssl.Dest)).Append(" = (").Append(OperandExpr(fn, ssl.Set)).Append(")->entry_len;\n");
        break;

      case SetSlotIsLive ssil:
        _sb.Append("  ").Append(TempCName(ssil.Dest)).Append(" = (uint8_t)((")
            .Append(OperandExpr(fn, ssil.Set)).Append(")->entries[").Append(OperandExpr(fn, ssil.SlotIndex)).Append("].state == 1);\n");
        break;

      case SetSlotElem sse:
        _sb.Append("  ").Append(TempCName(sse.Dest)).Append(" = (")
            .Append(OperandExpr(fn, sse.Set)).Append(")->entries[").Append(OperandExpr(fn, sse.SlotIndex)).Append("].elem;\n");
        break;

      // -----------------------------------------------------------------------
      // Pools (D-185)
      // -----------------------------------------------------------------------
      case PoolNew pn: {
          IrTypeId pId = fn.Temps[pn.Dest.Index].Type;
          _sb.Append("  ").Append(TempCName(pn.Dest)).Append(" = &").Append(EmptySingletonCName(pId)).Append(";\n");
          break;
        }

      case PoolLen pl:
        _sb.Append("  ").Append(TempCName(pl.Dest)).Append(" = (").Append(OperandExpr(fn, pl.Pool)).Append(")->live_count;\n");
        break;

      case PoolAdd pa: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, pa.PoolPtr));
          _sb.Append("  ").Append(TempCName(pa.Dest)).Append(" = ").Append(PoolAddFnName(ptrT.TargetType)).Append('(')
              .Append(OperandExpr(fn, pa.PoolPtr)).Append(", ").Append(OperandExpr(fn, pa.Value)).Append(");\n");
          break;
        }

      case PoolRemove pr: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, pr.PoolPtr));
          var pt = (IrPoolType) _types.GetType(ptrT.TargetType);
          EmitOptionOutCall(
              fn,
              pr.Dest,
              pt.ElementType,
              $"{PoolRemoveFnName(pt.Id)}({OperandExpr(fn, pr.PoolPtr)}, {OperandExpr(fn, pr.Handle)}, &_opt_val)");
          break;
        }

      case PoolGet pg: {
          var pt = (IrPoolType) _types.GetType(GetOperandType(fn, pg.Pool));
          EmitOptionOutCall(
              fn,
              pg.Dest,
              pt.ElementType,
              $"{PoolGetFnName(pt.Id)}({OperandExpr(fn, pg.Pool)}, {OperandExpr(fn, pg.Handle)}, &_opt_val)");
          break;
        }

      case PoolGetOrPanic pgop: {
          IrTypeId pId = GetOperandType(fn, pgop.Pool);
          _sb.Append("  ").Append(TempCName(pgop.Dest)).Append(" = ").Append(PoolGetOrPanicFnName(pId)).Append('(')
              .Append(OperandExpr(fn, pgop.Pool)).Append(", ").Append(OperandExpr(fn, pgop.Handle))
              .Append(", \"").Append(EscapeCString(pgop.PoolName)).Append("\", ")
              .Append(FormatPinoLoc(source, pgop.Span)).Append(");\n");
          break;
        }

      case PoolElemAddr pea: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, pea.PoolPtr));
          _sb.Append("  ").Append(TempCName(pea.Dest)).Append(" = ").Append(PoolElemAddrFnName(ptrT.TargetType)).Append('(')
              .Append(OperandExpr(fn, pea.PoolPtr)).Append(", ").Append(OperandExpr(fn, pea.Handle))
              .Append(", \"").Append(EscapeCString(pea.PoolName)).Append("\", ")
              .Append(FormatPinoLoc(source, pea.Span)).Append(");\n");
          break;
        }

      case PoolHandles ph: {
          IrTypeId pId = GetOperandType(fn, ph.Pool);
          _sb.Append("  ").Append(TempCName(ph.Dest)).Append(" = ").Append(PoolHandlesFnName(pId))
              .Append('(').Append(OperandExpr(fn, ph.Pool)).Append(");\n");
          break;
        }

      case PoolClear pc: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, pc.PoolPtr));
          _sb.Append("  ").Append(PoolClearFnName(ptrT.TargetType))
              .Append('(').Append(OperandExpr(fn, pc.PoolPtr)).Append(");\n");
          break;
        }

      case PoolContains pcont: {
          IrTypeId pId = GetOperandType(fn, pcont.Pool);
          _sb.Append("  ").Append(TempCName(pcont.Dest)).Append(" = (uint8_t)").Append(PoolContainsFnName(pId)).Append('(')
              .Append(OperandExpr(fn, pcont.Pool)).Append(", ").Append(OperandExpr(fn, pcont.Handle)).Append(");\n");
          break;
        }

      case PoolSlotLen psl:
        _sb.Append("  ").Append(TempCName(psl.Dest)).Append(" = (").Append(OperandExpr(fn, psl.Pool)).Append(")->slot_len;\n");
        break;

      case PoolSlotIsLive psil:
        _sb.Append("  ").Append(TempCName(psil.Dest)).Append(" = (uint8_t)((")
            .Append(OperandExpr(fn, psil.Pool)).Append(")->slots[").Append(OperandExpr(fn, psil.SlotIndex)).Append("].state == 1);\n");
        break;

      case PoolSlotHandle psh: {
          string pExpr = OperandExpr(fn, psh.Pool);
          string iExpr = OperandExpr(fn, psh.SlotIndex);
          _sb.Append("  ").Append(TempCName(psh.Dest)).Append(" = (PinoHandle){(uint32_t)(").Append(iExpr)
              .Append("), (").Append(pExpr).Append(")->slots[").Append(iExpr).Append("].gen};\n");
          break;
        }

      case PoolSlotValue psv:
        _sb.Append("  ").Append(TempCName(psv.Dest)).Append(" = (")
            .Append(OperandExpr(fn, psv.Pool)).Append(")->slots[").Append(OperandExpr(fn, psv.SlotIndex)).Append("].value;\n");
        break;

      // -----------------------------------------------------------------------
      // Strings
      // -----------------------------------------------------------------------
      case StrLen sl:
        _sb.Append("  ").Append(TempCName(sl.Dest)).Append(" = pino_str_rune_len(").Append(OperandExpr(fn, sl.Str)).Append(");\n");
        break;

      case StrGetRune sgr:
        _sb.Append("  ").Append(TempCName(sgr.Dest)).Append(" = pino_str_get_rune(")
            .Append(OperandExpr(fn, sgr.Str)).Append(", ").Append(OperandExpr(fn, sgr.Index))
            .Append(", ").Append(FormatPinoLoc(source, sgr.Span)).Append(");\n");
        break;

      case StrByteAt read: {
          string str = OperandExpr(fn, read.Str);
          string index = OperandExpr(fn, read.ByteIndex);
          if (!read.Unchecked) {
            _needsStrByteOobPanic = true;
            _sb.Append("  {\n    int64_t _blen = pino_str_len(&").Append(str).Append(");\n")
                .Append("    if (PINO_UNLIKELY((uint64_t)").Append(index).Append(" >= (uint64_t)_blen)) pino_str_byte_oob_panic(")
                .Append(index).Append(", _blen, ").Append(FormatPinoLoc(source, read.Span)).Append(");\n  }\n");
          }
          if (TryGetHoistedStrDataVar(read.Str, out string? hoistedDataPtr)) {
            _sb.Append("  ").Append(TempCName(read.Dest)).Append(" = ").Append(hoistedDataPtr)
                .Append('[').Append(index).Append("];\n");
          } else {
            _sb.Append("  ").Append(TempCName(read.Dest)).Append(" = ((uint8_t)pino_str_data(&").Append(str)
                .Append(")[").Append(index).Append("]);\n");
          }
          break;
        }

      case StrBytes bytes: {
          string str = OperandExpr(fn, bytes.Str);
          string dest = TempCName(bytes.Dest);
          IrTypeId vId = fn.Temps[bytes.Dest.Index].Type;
          _sb.Append("  {\n    int64_t n = pino_str_len(&").Append(str).Append(");\n")
              .Append("    ").Append(dest).Append(" = ").Append(VecNewFnName(vId)).Append("(n);\n")
              .Append("    if (n) memcpy(").Append(dest).Append("->data, pino_str_data(&").Append(str).Append("), (size_t)n);\n")
              .Append("    ").Append(dest).Append("->len = n;\n  }\n");
          break;
        }

      case StrByteLen sbl:
        _sb.Append("  ").Append(TempCName(sbl.Dest)).Append(" = pino_str_len_val(").Append(OperandExpr(fn, sbl.Str)).Append(");\n");
        break;

      case StrDecodeRune sdr:
        _needsDecode = true;
        _sb.Append("  ").Append(TempCName(sdr.Dest)).Append(" = pino_str_decode_at(")
            .Append(OperandExpr(fn, sdr.Str)).Append(", ").Append(OperandExpr(fn, sdr.BytePos)).Append(");\n");
        break;

      case StrNextBytePos snbp:
        _needsNextPos = true;
        _sb.Append("  ").Append(TempCName(snbp.Dest)).Append(" = pino_str_next_pos(")
            .Append(OperandExpr(fn, snbp.Str)).Append(", ").Append(OperandExpr(fn, snbp.BytePos)).Append(");\n");
        break;

      case StrEq seq:
        _sb.Append("  ").Append(TempCName(seq.Dest)).Append(" = (uint8_t)pino_str_eq(")
            .Append(OperandExpr(fn, seq.Left)).Append(", ").Append(OperandExpr(fn, seq.Right)).Append(");\n");
        break;

      case StrCmp scmp:
        _sb.Append("  ").Append(TempCName(scmp.Dest)).Append(" = (int64_t)pino_str_cmp(")
            .Append(OperandExpr(fn, scmp.Left)).Append(", ").Append(OperandExpr(fn, scmp.Right)).Append(");\n");
        break;

      case StrConcat sc:
        _sb.Append("  ").Append(TempCName(sc.Dest)).Append(" = pino_str_concat(")
            .Append(OperandExpr(fn, sc.Left)).Append(", ").Append(OperandExpr(fn, sc.Right)).Append(");\n");
        break;

      case StrAppendSlot sas: {
          string slotExpr = SlotCName(fn, sas.Slot);
          _sb.Append("  ").Append(slotExpr).Append(" = pino_str_append_owned(")
              .Append(slotExpr).Append(", ").Append(OperandExpr(fn, sas.Right)).Append(");\n");
          break;
        }

      case StrAppendPtr sap: {
          string ptrExpr = OperandExpr(fn, sap.Ptr);
          _sb.Append("  *(").Append(ptrExpr).Append(") = pino_str_append_owned(*(")
              .Append(ptrExpr).Append("), ").Append(OperandExpr(fn, sap.Right)).Append(");\n");
          break;
        }

      case StrConcatN scn:
        if (scn.Parts.IsEmpty) {
          _sb.Append("  ").Append(TempCName(scn.Dest)).Append(" = PINO_STR_EMPTY;\n");
        } else {
          _sb.Append("  {\n");
          _sb.Append("    PinoString _parts[").Append(scn.Parts.Length).Append("] = {");
          for (int p = 0; p < scn.Parts.Length; p++) {
            if (p > 0) _sb.Append(", ");
            _sb.Append(OperandExpr(fn, scn.Parts[p]));
          }
          _sb.Append("};\n");
          _sb.Append("    ").Append(TempCName(scn.Dest)).Append(" = pino_str_concat_n(_parts, ")
              .Append(scn.Parts.Length).Append("LL);\n");
          _sb.Append("  }\n");
        }
        break;

      case StrConcatRune scr:
        _sb.Append("  ").Append(TempCName(scr.Dest)).Append(" = pino_str_concat_rune(")
            .Append(OperandExpr(fn, scr.Str)).Append(", ").Append(OperandExpr(fn, scr.RuneValue)).Append(");\n");
        break;

      case RuneConcatStr rcs:
        _sb.Append("  ").Append(TempCName(rcs.Dest)).Append(" = pino_rune_concat_str(")
            .Append(OperandExpr(fn, rcs.RuneValue)).Append(", ").Append(OperandExpr(fn, rcs.Str)).Append(");\n");
        break;

      // -----------------------------------------------------------------------
      // Calls
      // -----------------------------------------------------------------------
      case CallDirect cd:
        EmitDirectCall(fn, cd, tail: false);
        break;

      case CallClosure cc: {
          var closType = (IrClosureType) _types.GetType(GetOperandType(fn, cc.Closure));
          bool hasDest = cc.Dest is { } d && fn.Temps[d.Index].Type != _types.Void && fn.Temps[d.Index].Type != _types.Never;
          string closExpr = OperandExpr(fn, cc.Closure);
          _sb.Append("  {\n");
          _sb.Append("    PinoClosure _cl = ").Append(closExpr).Append(";\n");
          // RC ABI (062 changelog): CallClosure borrows Closure; callee takes @owned %env, so inc before calling!
          _sb.Append("    if (_cl.env != NULL) pino_rc_inc(&_cl.env->hdr);\n");
          _sb.Append("    typedef ").Append(CType(closType.ReturnType)).Append(" (*_cl_fn_t)(PinoEnvHdr*");
          for (int a = 0; a < closType.Parameters.Length; a++) {
            IrClosureParam cp = closType.Parameters[a];
            _sb.Append(", ").Append(CParamType(cp.Type, cp.Ownership));
          }
          _sb.Append(");\n");
          _sb.Append("    ");
          if (hasDest) {
            _sb.Append(TempCName(cc.Dest!.Value)).Append(" = ");
          }
          _sb.Append("((_cl_fn_t)_cl.fn_ptr)(_cl.env");
          for (int a = 0; a < cc.Arguments.Length; a++) {
            IrClosureParam cp = closType.Parameters[a];
            _sb.Append(", ").Append(OperandArgForParam(fn, cc.Arguments[a], cp.Type, cp.Ownership));
          }
          _sb.Append(");\n");
          _sb.Append("  }\n");
          break;
        }

      case CallIface ci: {
          IrType recvIr = _types.GetType(GetOperandType(fn, ci.Receiver));
          IrInterfaceType ifaceType = ci.IsMutating
              ? (IrInterfaceType) _types.GetType(((IrPtrType) recvIr).TargetType)
              : (IrInterfaceType) recvIr;
          IrInterfaceMethod method = ifaceType.Methods[ci.MethodIndex];
          bool hasDest = ci.Dest is { } d && fn.Temps[d.Index].Type != _types.Void && fn.Temps[d.Index].Type != _types.Never;
          string recvExpr = OperandExpr(fn, ci.Receiver);
          string acc = ci.IsMutating ? "->" : ".";
          _sb.Append("  ");
          if (hasDest) {
            _sb.Append(TempCName(ci.Dest!.Value)).Append(" = ");
          }
          _sb.Append('(').Append(recvExpr).Append(')').Append(acc).Append("vtable->m").Append(ci.MethodIndex)
              .Append("((").Append(recvExpr).Append(')').Append(acc).Append("data");
          for (int a = 0; a < ci.Arguments.Length; a++) {
            IrClosureParam cp = method.Parameters[a];
            _sb.Append(", ").Append(OperandArgForParam(fn, ci.Arguments[a], cp.Type, cp.Ownership));
          }
          _sb.Append(");\n");
          break;
        }

      case CallRuntime crt:
        EmitCallRuntime(fn, crt, source);
        break;

      // -----------------------------------------------------------------------
      // Ownership & arenas
      // -----------------------------------------------------------------------
      case RcInc rci: {
          IrTypeId tId = GetOperandType(fn, rci.Value);
          if (_types.GetType(tId).IsRcManaged) {
            _sb.Append("  ").Append(IncFnName(tId)).Append('(').Append(OperandExpr(fn, rci.Value)).Append(");\n");
          }
          break;
        }

      case RcDec rcd: {
          IrTypeId tId = GetOperandType(fn, rcd.Value);
          if (_types.GetType(tId).IsRcManaged) {
            _sb.Append("  ").Append(DropFnName(tId)).Append('(').Append(OperandExpr(fn, rcd.Value)).Append(");\n");
          }
          break;
        }

      case EnsureUnique eu: {
          var ptrT = (IrPtrType) _types.GetType(GetOperandType(fn, eu.PlacePtr));
          IrType container = _types.GetType(ptrT.TargetType);
          string ptrExpr = OperandExpr(fn, eu.PlacePtr);
          switch (container) {
            case IrVectorType vt:
              _sb.Append("  ").Append(VecEnsureUniqueFnName(vt.Id)).Append('(').Append(ptrExpr).Append(");\n");
              break;
            case IrMapType mt:
              _sb.Append("  ").Append(MapEnsureUniqueFnName(mt.Id)).Append('(').Append(ptrExpr).Append(");\n");
              break;
            case IrSetType setT:
              _sb.Append("  ").Append(SetEnsureUniqueFnName(setT.Id)).Append('(').Append(ptrExpr).Append(");\n");
              break;
            case IrPoolType pt:
              _sb.Append("  ").Append(PoolEnsureUniqueFnName(pt.Id)).Append('(').Append(ptrExpr).Append(");\n");
              break;
            case IrInterfaceType it:
              _sb.Append("  ").Append(IfaceEnsureUniqueFnName(it.Id)).Append('(').Append(ptrExpr).Append(");\n");
              break;
          }
          break;
        }

      case Reset rst: {
          IrTypeId uTypeId = GetOperandType(fn, rst.Value);
          var ut = (IrUnionType) _types.GetType(uTypeId);
          string uStruct = UnionCName(uTypeId);
          _sb.Append("  {\n");
          _sb.Append("    ").Append(uStruct).Append("* _rst = ").Append(OperandExpr(fn, rst.Value)).Append(";\n");
          _sb.Append("    if (_rst != NULL && _rst->hdr.rc == 1) {\n");
          _sb.Append("      switch (_rst->tag) {\n");
          foreach (IrUnionVariant variant in ut.Variants) {
            bool hasRc = false;
            foreach (IrUnionVariantField vf in variant.Fields) {
              if (_types.GetType(vf.Type).IsRcManaged) {
                hasRc = true;
                break;
              }
            }

            if (!hasRc) {
              continue;
            }

            _sb.Append("        case ").Append(variant.TagOrdinal).Append(":\n");
            for (int f = 0; f < variant.Fields.Length; f++) {
              if (_types.GetType(variant.Fields[f].Type).IsRcManaged) {
                _sb.Append("          ").Append(DropFnName(variant.Fields[f].Type))
                    .Append("(_rst->u.v").Append(variant.TagOrdinal).Append(".f").Append(f).Append(");\n");
              }
            }

            _sb.Append("          break;\n");
          }
          _sb.Append("        default: break;\n");
          _sb.Append("      }\n");
          _sb.Append("      ").Append(TempCName(rst.Dest)).Append(" = (").Append(uStruct).Append("**)(void*)_rst;\n");
          _sb.Append("    } else {\n");
          _sb.Append("      ").Append(DropFnName(uTypeId)).Append("(_rst);\n");
          _sb.Append("      ").Append(TempCName(rst.Dest)).Append(" = NULL;\n");
          _sb.Append("    }\n");
          _sb.Append("  }\n");
          break;
        }

      case Reuse ru: {
          IrTypeId utId = fn.Temps[ru.Dest.Index].Type;
          var ut = (IrUnionType) _types.GetType(utId);
          IrUnionVariant variant = ut.Variants[ru.VariantIndex];
          string uStruct = UnionCName(utId);
          if (!HasRuntimeFields(variant)) {
            _sb.Append("  {\n");
            _sb.Append("    ").Append(uStruct).Append("* _tok = (").Append(uStruct)
                .Append("*)(void*)(").Append(OperandExpr(fn, ru.Token)).Append(");\n");
            _sb.Append("    if (_tok != NULL) pino_dealloc(pino_cur_alloc, _tok, sizeof(").Append(uStruct).Append("));\n");
            _sb.Append("    ").Append(TempCName(ru.Dest)).Append(" = &")
                .Append(RecursiveUnionSingletonCName(utId, variant.TagOrdinal)).Append(";\n");
            _sb.Append("  }\n");
          } else {
            string flags = ut.IsCycleCapable ? "PINO_FLAG_CYCLE_CANDIDATE" : "0";
            _sb.Append("  {\n");
            _sb.Append("    ").Append(uStruct).Append("* _u = (").Append(uStruct)
                .Append("*)(void*)(").Append(OperandExpr(fn, ru.Token)).Append(");\n");
            _sb.Append("    if (_u == NULL) {\n");
            _sb.Append("      _u = (").Append(uStruct)
                .Append("*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(").Append(uStruct).Append("), ")
                .Append(utId.Index).Append(", ").Append(flags).Append(", \"")
                .Append(EscapeCString(IrTypeTable.FormatLeakTypeName(_types, utId))).Append("\");\n");
            _sb.Append("    }\n");
            _sb.Append("    _u->tag = ").Append(variant.TagOrdinal).Append(";\n");
            for (int f = 0; f < ru.Fields.Length; f++) {
              if (IsVoidOrNever(variant.Fields[f].Type)) {
                continue;
              }

              _sb.Append("    _u->u.v").Append(variant.TagOrdinal).Append(".f").Append(f)
                  .Append(" = ").Append(OperandExpr(fn, ru.Fields[f])).Append(";\n");
            }
            _sb.Append("    ").Append(TempCName(ru.Dest)).Append(" = _u;\n");
            _sb.Append("  }\n");
          }
          break;
        }

      case ArenaEnter:
      case ArenaExit:
        // Step 3 instructions; safe no-ops in Step 1/2.
        break;

      default:
        throw new InvalidOperationException($"Unsupported IR instruction '{instr.GetType().Name}'.");
    }
  }

  private void EmitOptionOutCall(IrFunction fn, IrTempId dest, IrTypeId elemTypeId, string callExpr) {
    IrTypeId optTypeId = fn.Temps[dest.Index].Type;
    string optCType = CType(optTypeId);
    string elemCType = CType(elemTypeId);
    _sb.Append("  {\n");
    _sb.Append("    ").Append(elemCType).Append(" _opt_val = ").Append(ZeroInitFor(elemTypeId)).Append(";\n");
    _sb.Append("    ").Append(optCType).Append(" _opt_res = {0};\n");
    _sb.Append("    if (").Append(callExpr).Append(") {\n");
    _sb.Append("      _opt_res.tag = 0;\n");
    _sb.Append("      _opt_res.u.v0.f0 = _opt_val;\n");
    _sb.Append("    } else {\n");
    _sb.Append("      _opt_res.tag = 1;\n");
    _sb.Append("    }\n");
    _sb.Append("    ").Append(TempCName(dest)).Append(" = _opt_res;\n");
    _sb.Append("  }\n");
  }

  private bool _emittedRegexHeader;

  private void EmitCallRuntime(IrFunction fn, CallRuntime crt, SourceText? source) {
    string loc = FormatPinoLoc(source, crt.Span);
    switch (crt.Op) {
      case IrRuntimeOp.Eprintln:
      case IrRuntimeOp.PrintlnN:
        string print = crt.Op == IrRuntimeOp.Eprintln ? "pino_eprintln" : "pino_println_n";
        if (crt.Arguments.IsEmpty) {
          _sb.Append("  ").Append(print).Append("(NULL, 0);\n");
        } else {
          _sb.Append("  {\n");
          _sb.Append("    PinoString _pargs[").Append(crt.Arguments.Length).Append("] = {");
          for (int i = 0; i < crt.Arguments.Length; i++) {
            if (i > 0) _sb.Append(", ");
            _sb.Append(OperandExpr(fn, crt.Arguments[i]));
          }
          _sb.Append("};\n");
          _sb.Append("    ").Append(print).Append("(_pargs, ").Append(crt.Arguments.Length).Append("LL);\n");
          _sb.Append("  }\n");
        }
        break;

      case IrRuntimeOp.TempDir:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_temp_dir();\n");
        break;

      case var op when op.IsHttp():
        EmitHttpCall(fn, crt);
        break;

      case var op when op.IsTcp():
        EmitTcpCall(fn, crt);
        break;

      case IrRuntimeOp.ExecProcess:
        EmitFileResultCall(fn, crt.Dest!.Value,
            $"pino_exec_process({OperandExpr(fn, crt.Arguments[0])}, {OperandExpr(fn, crt.Arguments[1])}, &_process)", process: true);
        break;

      case IrRuntimeOp.Exit:
        _sb.Append("  pino_exit(").Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case IrRuntimeOp.Readline: {
          IrTempId dest = crt.Dest!.Value;
          string resCType = CType(fn.Temps[dest.Index].Type);
          _sb.Append("  {\n");
          _sb.Append("    PinoString _rl_out = PINO_STR_EMPTY;\n");
          _sb.Append("    ").Append(resCType).Append(" _res = {0};\n");
          _sb.Append("    if (pino_readline(").Append(OperandExpr(fn, crt.Arguments[0])).Append(", &_rl_out)) {\n");
          _sb.Append("      _res.tag = 0; _res.u.v0.f0 = _rl_out;\n");
          _sb.Append("    } else {\n");
          _sb.Append("      _res.tag = 1; _res.u.v1.f0 = _rl_out;\n");
          _sb.Append("    }\n");
          _sb.Append("    ").Append(TempCName(dest)).Append(" = _res;\n");
          _sb.Append("  }\n");
          break;
        }

      case IrRuntimeOp.ParseInt: {
          IrTempId dest = crt.Dest!.Value;
          string resCType = CType(fn.Temps[dest.Index].Type);
          _sb.Append("  {\n");
          _sb.Append("    PinoString _pi_in = ").Append(OperandExpr(fn, crt.Arguments[0])).Append(";\n");
          _sb.Append("    int64_t _pi_out = 0;\n");
          _sb.Append("    ").Append(resCType).Append(" _res = {0};\n");
          _sb.Append("    if (pino_parse_int(_pi_in, &_pi_out)) {\n");
          _sb.Append("      _res.tag = 0; _res.u.v0.f0 = _pi_out;\n");
          _sb.Append("    } else {\n");
          _sb.Append("      _res.tag = 1; _res.u.v1.f0 = pino_parse_int_error(_pi_in);\n");
          _sb.Append("    }\n");
          _sb.Append("    ").Append(TempCName(dest)).Append(" = _res;\n");
          _sb.Append("  }\n");
          break;
        }

      case IrRuntimeOp.ParseFloat: {
          IrTempId dest = crt.Dest!.Value;
          string resCType = CType(fn.Temps[dest.Index].Type);
          _sb.Append("  {\n");
          _sb.Append("    PinoString _pf_in = ").Append(OperandExpr(fn, crt.Arguments[0])).Append(";\n");
          _sb.Append("    double _pf_out = 0.0;\n");
          _sb.Append("    ").Append(resCType).Append(" _res = {0};\n");
          _sb.Append("    if (pino_parse_float(_pf_in, &_pf_out)) {\n");
          _sb.Append("      _res.tag = 0; _res.u.v0.f0 = _pf_out;\n");
          _sb.Append("    } else {\n");
          _sb.Append("      _res.tag = 1; _res.u.v1.f0 = pino_parse_float_error(_pf_in);\n");
          _sb.Append("    }\n");
          _sb.Append("    ").Append(TempCName(dest)).Append(" = _res;\n");
          _sb.Append("  }\n");
          break;
        }

      case IrRuntimeOp.StrFirstRune:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_str_first_rune(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case IrRuntimeOp.ToStr: {
          IrTypeId argTypeId = GetOperandType(fn, crt.Arguments[0]);
          _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = ").Append(StrFnName(argTypeId))
              .Append('(').Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
          break;
        }

      case IrRuntimeOp.IfaceTypeName: {
          string ifaceExpr = OperandExpr(fn, crt.Arguments[0]);
          _sb.Append("  {\n");
          _sb.Append("    const char* _tn = (").Append(ifaceExpr).Append(").vtable->type_name;\n");
          _sb.Append("    ").Append(TempCName(crt.Dest!.Value)).Append(" = PINO_STR_STATIC(_tn, (int64_t)strlen(_tn));\n");
          _sb.Append("  }\n");
          break;
        }

      case IrRuntimeOp.RandSeed:
        _sb.Append("  pino_rand_seed((uint64_t)").Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case IrRuntimeOp.RandFloat:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_rand_float();\n");
        break;

      case IrRuntimeOp.RandInt:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_rand_int(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case var op when op.IsPureMath(): {
          // PIR operands are already evaluated in source order.
          string x = OperandExpr(fn, crt.Arguments[0]);
          string y = crt.Arguments.Length == 2 ? OperandExpr(fn, crt.Arguments[1]) : string.Empty;
          string expr = op switch {
            IrRuntimeOp.AbsInt => $"(int64_t)({x} < 0 ? -(uint64_t){x} : (uint64_t){x})",
            IrRuntimeOp.AbsFloat => $"fabs({x})",
            IrRuntimeOp.MinInt or IrRuntimeOp.MinFloat => $"({x} < {y} ? {x} : {y})",
            IrRuntimeOp.MaxInt or IrRuntimeOp.MaxFloat => $"({x} > {y} ? {x} : {y})",
            IrRuntimeOp.Sqrt => $"sqrt({x})",
            IrRuntimeOp.Floor => $"floor({x})",
            IrRuntimeOp.Ceil => $"ceil({x})",
            IrRuntimeOp.Round => $"round({x})",
            IrRuntimeOp.Pow => $"pow({x}, {y})",
            IrRuntimeOp.Sin => $"sin({x})",
            IrRuntimeOp.Cos => $"cos({x})",
            IrRuntimeOp.Log => $"log({x})",
            _ => throw new InvalidOperationException(),
          };
          _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = ").Append(expr).Append(";\n");
          break;
        }

      case IrRuntimeOp.Time:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_time();\n");
        break;

      case IrRuntimeOp.Sleep:
        _sb.Append("  pino_sleep(").Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case IrRuntimeOp.Clear:
        _sb.Append("  pino_clear();\n");
        break;

      case IrRuntimeOp.JsonParse:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_json_parse(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case IrRuntimeOp.JsonStringify:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_json_stringify(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ").Append(loc).Append(");\n");
        break;

      case IrRuntimeOp.RegexCompile:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_regex_compile(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ").Append(loc).Append(");\n");
        break;

      case IrRuntimeOp.Args:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_args();\n");
        break;

      case IrRuntimeOp.Env:
        EmitOptionOutCall(fn, crt.Dest!.Value, _types.String, $"pino_env({OperandExpr(fn, crt.Arguments[0])}, &_opt_val)");
        break;

      case IrRuntimeOp.Cwd:
        EmitFileResultCall(fn, crt.Dest!.Value, "pino_cwd()");
        break;

      case IrRuntimeOp.ListDir:
        EmitFileResultCall(fn, crt.Dest!.Value, $"pino_list_dir({OperandExpr(fn, crt.Arguments[0])}, &_entries)", listDir: true);
        break;

      case IrRuntimeOp.MakeDir:
        EmitFileResultCall(fn, crt.Dest!.Value, $"pino_make_dir({OperandExpr(fn, crt.Arguments[0])})");
        break;

      case IrRuntimeOp.RemoveFile:
        EmitFileResultCall(fn, crt.Dest!.Value, $"pino_remove_file({OperandExpr(fn, crt.Arguments[0])})");
        break;

      case IrRuntimeOp.IsDir:
        EmitUnaryRtCall(fn, crt, "pino_is_dir");
        break;

      case IrRuntimeOp.AppendFile:
        EmitFileResultCall(fn, crt.Dest!.Value,
            $"pino_append_file({OperandExpr(fn, crt.Arguments[0])}, {OperandExpr(fn, crt.Arguments[1])})");
        break;

      case IrRuntimeOp.ReadFile:
        EmitFileResultCall(fn, crt.Dest!.Value, $"pino_read_file({OperandExpr(fn, crt.Arguments[0])})");
        break;

      case IrRuntimeOp.WriteFile:
        EmitFileResultCall(
            fn,
            crt.Dest!.Value,
            $"pino_write_file({OperandExpr(fn, crt.Arguments[0])}, {OperandExpr(fn, crt.Arguments[1])})");
        break;

      case IrRuntimeOp.FileExists:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = (uint8_t)pino_file_exists(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
        break;

      case IrRuntimeOp.StrLower:
        EmitUnaryRtCall(fn, crt, "pino_str_lower");
        break;

      case IrRuntimeOp.StrUpper:
        EmitUnaryRtCall(fn, crt, "pino_str_upper");
        break;

      case IrRuntimeOp.StrTrim:
        EmitUnaryRtCall(fn, crt, "pino_str_trim");
        break;

      case IrRuntimeOp.StrTrimStart:
        EmitUnaryRtCall(fn, crt, "pino_str_trim_start");
        break;

      case IrRuntimeOp.StrTrimEnd:
        EmitUnaryRtCall(fn, crt, "pino_str_trim_end");
        break;

      case IrRuntimeOp.StrClone:
        EmitUnaryRtCall(fn, crt, "pino_str_clone");
        break;

      case IrRuntimeOp.StrToCString:
        EmitUnaryRtCall(fn, crt, "pino_str_to_cstring");
        break;

      case IrRuntimeOp.StrContains:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = (uint8_t)pino_str_contains(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ").Append(OperandExpr(fn, crt.Arguments[1])).Append(");\n");
        break;

      case IrRuntimeOp.StrStartsWith:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = (uint8_t)pino_str_starts_with(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ").Append(OperandExpr(fn, crt.Arguments[1])).Append(");\n");
        break;

      case IrRuntimeOp.StrEndsWith:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = (uint8_t)pino_str_ends_with(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ").Append(OperandExpr(fn, crt.Arguments[1])).Append(");\n");
        break;

      case IrRuntimeOp.StrIndexOf:
        EmitBinaryRtCall(fn, crt, "pino_str_index_of");
        break;

      case IrRuntimeOp.StrLastIndexOf:
        EmitBinaryRtCall(fn, crt, "pino_str_last_index_of");
        break;

      case IrRuntimeOp.StrSplit:
        EmitBinaryRtCall(fn, crt, "pino_str_split");
        break;

      case IrRuntimeOp.StrReplace:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_str_replace(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ")
            .Append(OperandExpr(fn, crt.Arguments[1])).Append(", ")
            .Append(OperandExpr(fn, crt.Arguments[2])).Append(");\n");
        break;

      case IrRuntimeOp.StrSubstring:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_str_substring(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ")
            .Append(OperandExpr(fn, crt.Arguments[1])).Append(", ")
            .Append(OperandExpr(fn, crt.Arguments[2])).Append(", ")
            .Append(loc).Append(");\n");
        break;

      case IrRuntimeOp.RegexPattern:
        EmitUnaryRtCall(fn, crt, "pino_regex_pattern");
        break;

      case IrRuntimeOp.RegexHasMatch:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = (uint8_t)pino_regex_has_match(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ").Append(OperandExpr(fn, crt.Arguments[1])).Append(");\n");
        break;

      case IrRuntimeOp.RegexMatchPrefix:
        EmitBinaryRtCall(fn, crt, "pino_regex_match_prefix");
        break;

      case IrRuntimeOp.RegexFind:
        EmitBinaryRtCall(fn, crt, "pino_regex_find");
        break;

      case IrRuntimeOp.RegexFindAll:
        EmitBinaryRtCall(fn, crt, "pino_regex_find_all");
        break;

      case IrRuntimeOp.RegexCount:
        // The count prototype lives in pino_regex.h. Prepend it once to the
        // function section, which EmitProgram collects before the file header.
        if (!_emittedRegexHeader) {
          _sb.Insert(0, "#include \"pino_regex.h\"\n");
          _emittedRegexHeader = true;
        }
        EmitBinaryRtCall(fn, crt, "pino_regex_count");
        break;

      case IrRuntimeOp.RegexReplace:
        _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = pino_regex_replace(")
            .Append(OperandExpr(fn, crt.Arguments[0])).Append(", ")
            .Append(OperandExpr(fn, crt.Arguments[1])).Append(", ")
            .Append(OperandExpr(fn, crt.Arguments[2])).Append(");\n");
        break;

      default:
        throw new InvalidOperationException($"Unsupported IrRuntimeOp '{crt.Op}'.");
    }
  }

  private void EmitUnaryRtCall(IrFunction fn, CallRuntime crt, string cFn) {
    _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = ").Append(cFn)
        .Append('(').Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
  }

  private void EmitBinaryRtCall(IrFunction fn, CallRuntime crt, string cFn) {
    _sb.Append("  ").Append(TempCName(crt.Dest!.Value)).Append(" = ").Append(cFn)
        .Append('(').Append(OperandExpr(fn, crt.Arguments[0])).Append(", ")
        .Append(OperandExpr(fn, crt.Arguments[1])).Append(");\n");
  }

  private void EmitFileResultCall(IrFunction fn, IrTempId dest, string callExpr, bool listDir = false, bool process = false) {
    IrTypeId resTypeId = fn.Temps[dest.Index].Type;
    var resUnion = (IrUnionType) _types.GetType(resTypeId);
    IrTypeId errTypeId = resUnion.Variants[1].Fields[0].Type;
    string resCType = CType(resTypeId);
    string errCType = CType(errTypeId);

    _sb.Append("  {\n");
    if (listDir) {
      _sb.Append("    PinoVec_string* _entries = NULL;\n");
    } else if (process) {
      _sb.Append("    PinoProcessResult _process;\n");
    }

    _sb.Append("    PinoFileResult _fr = ").Append(callExpr).Append(";\n");
    _sb.Append("    ").Append(resCType).Append(" _res = {0};\n");
    _sb.Append("    if (_fr.ok) {\n");
    _sb.Append("      _res.tag = 0;\n");
    if (process) {
      _sb.Append("      _res.u.v0.f0.pfld_0_exit_code = _process.exit_code;\n");
      _sb.Append("      _res.u.v0.f0.pfld_1_stdout = _process.out_text;\n");
      _sb.Append("      _res.u.v0.f0.pfld_2_stderr = _process.err_text;\n");
    } else {
      _sb.Append("      _res.u.v0.f0 = ").Append(listDir ? "_entries" : "_fr.value").Append(";\n");
    }
    _sb.Append("    } else {\n");
    _sb.Append("      ").Append(errCType).Append(" _ioe = {0};\n");
    _sb.Append("      _ioe.tag = _fr.err_tag;\n");
    _sb.Append("      switch (_fr.err_tag) {\n");
    _sb.Append("        case 0: _ioe.u.v0.f0 = _fr.value; break;\n");
    _sb.Append("        case 1: _ioe.u.v1.f0 = _fr.value; break;\n");
    _sb.Append("        case 2: _ioe.u.v2.f0 = _fr.value; break;\n");
    _sb.Append("        default: _ioe.u.v3.f0 = _fr.value; break;\n");
    _sb.Append("      }\n");
    _sb.Append("      _res.tag = 1;\n");
    _sb.Append("      _res.u.v1.f0 = _ioe;\n");
    _sb.Append("    }\n");
    _sb.Append("    ").Append(TempCName(dest)).Append(" = _res;\n");
    _sb.Append("  }\n");
  }

  private bool EdgeHasHoistedVecInits(int fromBlock, int targetBlock) {
    if (!_hoistedVecsByHeader.TryGetValue(targetBlock, out List<HoistedVecInfo>? list)) {
      return false;
    }

    foreach (HoistedVecInfo hv in list) {
      if (!hv.LoopBody.Contains(fromBlock)) {
        return true;
      }
    }

    return false;
  }

  private void EmitHoistedVecEdgeInits(IrFunction fn, int fromBlock, int targetBlock, string indent) {
    if (!_hoistedVecsByHeader.TryGetValue(targetBlock, out List<HoistedVecInfo>? list)) {
      return;
    }

    foreach (HoistedVecInfo hv in list) {
      if (hv.LoopBody.Contains(fromBlock)) {
        continue;
      }

      string srcExpr = FormatHoistedVecSourceExpr(fn, hv.Origin);
      _sb.Append(indent).Append("{\n");
      _sb.Append(indent).Append("  ").Append(CType(hv.VecTypeId)).Append(" _hv = ").Append(srcExpr).Append(";\n");
      _sb.Append(indent).Append("  _vec_data_").Append(hv.HoistId).Append(" = _hv->data;\n");
      _sb.Append(indent).Append("  _vec_len_").Append(hv.HoistId).Append(" = _hv->len;\n");
      _sb.Append(indent).Append("}\n");
    }
  }

  private void EmitDirectCall(IrFunction fn, CallDirect call, bool tail) {
    IrFunction callee = _module.Functions[call.Callee.Index];
    _sb.Append("  ");
    if (tail && call.Dest is not null) {
      _sb.Append("return ");
    } else if (call.Dest is { } d && !IsVoidOrNever(fn.Temps[d.Index].Type)) {
      _sb.Append(TempCName(d)).Append(" = ");
    }
    _sb.Append(FuncCName(call.Callee)).Append('(');
    for (int a = 0; a < call.Arguments.Length; a++) {
      if (a > 0) _sb.Append(", ");
      IrParam p = callee.Parameters[a];
      _sb.Append(OperandArgForParam(fn, call.Arguments[a], p.Type, p.Ownership));
    }
    _sb.Append(");\n");
    if (tail && call.Dest is null) {
      _sb.Append("  return;\n");
    }
  }

  private void EmitTerminator(IrFunction fn, int blockIdx, IrTerminator term, SourceText? source, bool pushFrame) {
    switch (term) {
      case Br br:
        EmitHoistedVecEdgeInits(fn, blockIdx, br.Target.Index, "  ");
        _sb.Append("  goto ").Append(BlockLabel(br.Target)).Append(";\n");
        break;

      case BrIf brIf: {
          if (_matchChains.TryGetValue(blockIdx, out MatchSwitchPlan? matchPlan)) {
            EmitMatchSwitch(fn, blockIdx, matchPlan);
            break;
          }

          bool trueInits = EdgeHasHoistedVecInits(blockIdx, brIf.TrueTarget.Index);
          bool falseInits = EdgeHasHoistedVecInits(blockIdx, brIf.FalseTarget.Index);
          if (!trueInits && !falseInits) {
            _sb.Append("  if (").Append(OperandExpr(fn, brIf.Condition)).Append(") goto ")
                .Append(BlockLabel(brIf.TrueTarget)).Append("; else goto ")
                .Append(BlockLabel(brIf.FalseTarget)).Append(";\n");
          } else {
            _sb.Append("  if (").Append(OperandExpr(fn, brIf.Condition)).Append(") {\n");
            if (trueInits) {
              EmitHoistedVecEdgeInits(fn, blockIdx, brIf.TrueTarget.Index, "    ");
            }
            _sb.Append("    goto ").Append(BlockLabel(brIf.TrueTarget)).Append(";\n");
            _sb.Append("  } else {\n");
            if (falseInits) {
              EmitHoistedVecEdgeInits(fn, blockIdx, brIf.FalseTarget.Index, "    ");
            }
            _sb.Append("    goto ").Append(BlockLabel(brIf.FalseTarget)).Append(";\n");
            _sb.Append("  }\n");
          }
          break;
        }

      case Switch sw:
        _sb.Append("  switch (").Append(OperandExpr(fn, sw.Scrutinee)).Append(") {\n");
        foreach ((int caseVal, IrBlockId target) in sw.Cases) {
          if (EdgeHasHoistedVecInits(blockIdx, target.Index)) {
            _sb.Append("    case ").Append(caseVal).Append(": {\n");
            EmitHoistedVecEdgeInits(fn, blockIdx, target.Index, "      ");
            _sb.Append("      goto ").Append(BlockLabel(target)).Append(";\n");
            _sb.Append("    }\n");
          } else {
            _sb.Append("    case ").Append(caseVal).Append(": goto ").Append(BlockLabel(target)).Append(";\n");
          }
        }
        if (sw.DefaultTarget is { } defTarget) {
          if (EdgeHasHoistedVecInits(blockIdx, defTarget.Index)) {
            _sb.Append("    default: {\n");
            EmitHoistedVecEdgeInits(fn, blockIdx, defTarget.Index, "      ");
            _sb.Append("      goto ").Append(BlockLabel(defTarget)).Append(";\n");
            _sb.Append("    }\n");
          } else {
            _sb.Append("    default: goto ").Append(BlockLabel(defTarget)).Append(";\n");
          }
        } else {
          _sb.Append("    default: pino_panic_cstr_at(\"unreachable switch arm\", ")
              .Append(FormatPinoLoc(source, sw.Span)).Append(");\n");
        }
        _sb.Append("  }\n");
        break;

      case Ret or RetVoid:
        if (pushFrame) {
          _sb.Append("  PINO_FRAME_POP();\n");
          if (_tailTargets.Contains(fn.Id)) {
            _sb.Append("  pino_pop_tails();\n");
          }
        }
        if (term is Ret ret) {
          _sb.Append("  return ").Append(OperandExpr(fn, ret.Value)).Append(";\n");
        } else {
          _sb.Append("  return;\n");
        }
        break;

      case Panic panic:
        _sb.Append(panic.IsAssert ? "  pino_assert_fail_at(" : "  pino_panic_at(")
            .Append(OperandExpr(fn, panic.Message)).Append(", ")
            .Append(FormatPinoLoc(source, panic.Span)).Append(");\n");
        break;

      case Unreachable unreach:
        _sb.Append("  pino_panic_cstr_at(\"unreachable\", ").Append(FormatPinoLoc(source, unreach.Span)).Append(");\n");
        break;

      default:
        throw new InvalidOperationException($"Unsupported IR terminator '{term.GetType().Name}'.");
    }
  }

  /// <summary>
  /// Detects sequential <c>match</c> (or equivalent <c>if / else if</c>) chains over a single
  /// scalar/enum scrutinee (<c>int</c>, <c>byte</c>, <c>rune</c>, <c>enum</c>) or <c>string</c>
  /// scrutinee and records a C99 <c>switch</c> lowering plan preserving exact first-match order,
  /// duplicate-pattern semantics, and <c>else</c> fallthrough.
  /// </summary>
  private void AnalyzeMatchSwitchChains(IrFunction fn) {
    _matchChains.Clear();
    _skippedMatchChainBlocks.Clear();
    _skippedMatchChainInstrs.Clear();

    if (fn.Blocks.Count < 3) {
      return;
    }

    int blockCount = fn.Blocks.Count;
    var predCounts = new int[blockCount];
    var targets = new List<IrBlockId>();
    for (int b = 0; b < blockCount; b++) {
      targets.Clear();
      fn.Blocks[b].Terminator?.CollectTargets(targets);
      foreach (IrBlockId t in targets) {
        if ((uint) t.Index < (uint) blockCount) {
          predCounts[t.Index]++;
        }
      }
    }

    // Collect single-def scalar constants and string-literal temps across the function.
    var constInts = new Dictionary<int, (long Value, IrTypeId Type)>();
    var constStrings = new Dictionary<int, int>();
    var tempDefCount = new int[fn.Temps.Count];
    int[] tempUseCount = _tempUseCounts ??= FunctionLiveness.CountTempUses(fn);
    foreach (IrBasicBlock block in fn.Blocks) {
      foreach (IrInstruction instr in block.Instructions) {
        if (instr.DefinedTemp is { } d) {
          tempDefCount[d.Index]++;
        }
      }
    }

    for (int b = 0; b < blockCount; b++) {
      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        switch (instr) {
          case ConstInt ci when tempDefCount[ci.Dest.Index] == 1:
            constInts[ci.Dest.Index] = (ci.Value, _types.Int);
            break;
          case ConstByte cb when tempDefCount[cb.Dest.Index] == 1:
            constInts[cb.Dest.Index] = (cb.Value, _types.Byte);
            break;
          case ConstRune cr when tempDefCount[cr.Dest.Index] == 1:
            constInts[cr.Dest.Index] = (cr.Value, _types.Rune);
            break;
          case ConstEnum ce when tempDefCount[ce.Dest.Index] == 1:
            constInts[ce.Dest.Index] = (ce.Ordinal, ce.EnumType);
            break;
          case ConstString cs when tempDefCount[cs.Dest.Index] == 1:
            constStrings[cs.Dest.Index] = cs.StringPoolId;
            break;
        }
      }
    }

    // Resolve `Neg` of constant `int` temps (used for negative literal patterns such as `when -1`).
    bool changed = true;
    int pass = 0;
    while (changed && pass++ < 4) {
      changed = false;
      for (int b = 0; b < blockCount; b++) {
        foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
          if (instr is Neg neg
              && tempDefCount[neg.Dest.Index] == 1
              && fn.Temps[neg.Dest.Index].Type == _types.Int
              && neg.Operand.IsTemp
              && !constInts.ContainsKey(neg.Dest.Index)
              && constInts.TryGetValue(neg.Operand.Index, out (long Value, IrTypeId Type) src)
              && src.Type == _types.Int) {
            constInts[neg.Dest.Index] = (unchecked(-src.Value), _types.Int);
            changed = true;
          }
        }
      }
    }

    for (int headIdx = 0; headIdx < blockCount; headIdx++) {
      if (_skippedMatchChainBlocks.Contains(headIdx)) {
        continue;
      }

      if (!TryMatchCheckBlock(
              fn,
              headIdx,
              isContinuation: false,
              constInts,
              constStrings,
              tempDefCount,
              out MatchCheckStep headStep)) {
        continue;
      }

      // If the head's condition temp is read anywhere other than the head BrIf, we cannot skip it.
      if (tempUseCount[headStep.CondTempIndex] != 1) {
        continue;
      }

      var chainSteps = new List<MatchCheckStep> { headStep };
      var chainBlockSet = new HashSet<int> { headIdx };
      int prevIdx = headIdx;
      IrBlockId nextId = headStep.FalseTarget;

      while (true) {
        int candIdx = nextId.Index;
        if (candIdx == 0
            || (uint) candIdx >= (uint) blockCount
            || predCounts[candIdx] != 1
            || chainBlockSet.Contains(candIdx)
            || _skippedMatchChainBlocks.Contains(candIdx)
            || _matchChains.ContainsKey(candIdx)
            || EdgeHasHoistedVecInits(prevIdx, candIdx)) {
          break;
        }

        if (!TryMatchCheckBlock(
                fn,
                candIdx,
                isContinuation: true,
                constInts,
                constStrings,
                tempDefCount,
                out MatchCheckStep step)) {
          break;
        }

        if (step.Kind != headStep.Kind
            || step.Scrutinee != headStep.Scrutinee
            || step.ScrutineeType != headStep.ScrutineeType
            || EdgeHasHoistedVecInits(candIdx, step.TrueTarget.Index)) {
          break;
        }

        // Reject continuation blocks whose defined temps escape outside this block.
        if (!AreContinuationTempsLocal(fn.Blocks[candIdx], tempUseCount)) {
          break;
        }

        chainSteps.Add(step);
        chainBlockSet.Add(candIdx);
        prevIdx = candIdx;
        nextId = step.FalseTarget;
      }

      if (chainSteps.Count < 3) {
        continue;
      }

      IrBlockId defaultTarget = chainSteps[^1].FalseTarget;
      if (EdgeHasHoistedVecInits(prevIdx, defaultTarget.Index)) {
        continue;
      }

      // Build deduplicated case list preserving exact first-match order.
      var scalarCases = new List<ScalarMatchCase>();
      var stringCases = new List<StringMatchCase>();
      if (headStep.Kind == MatchSwitchKind.Scalar) {
        var seenScalars = new HashSet<long>();
        foreach (MatchCheckStep step in chainSteps) {
          if (seenScalars.Add(step.ScalarValue)) {
            scalarCases.Add(new ScalarMatchCase(step.ScalarValue, step.TrueTarget));
          }
        }
      } else {
        var seenStrings = new HashSet<string>(StringComparer.Ordinal);
        foreach (MatchCheckStep step in chainSteps) {
          string text = _module.StringPool[step.StringPoolId];
          if (seenStrings.Add(text)) {
            int byteLen = s_utf8NoBom.GetByteCount(text);
            stringCases.Add(new StringMatchCase(step.StringPoolId, byteLen, step.TrueTarget));
          }
        }
      }

      _matchChains[headIdx] = new MatchSwitchPlan {
        Kind = headStep.Kind,
        Scrutinee = headStep.Scrutinee,
        ScrutineeType = headStep.ScrutineeType,
        DefaultTarget = defaultTarget,
        ScalarCases = scalarCases,
        StringCases = stringCases,
      };

      for (int s = 1; s < chainSteps.Count; s++) {
        _skippedMatchChainBlocks.Add(chainSteps[s].BlockIndex);
      }

      foreach (int skipInstrIdx in headStep.SkipInstrIndices) {
        _skippedMatchChainInstrs.Add((headIdx, skipInstrIdx));
      }

      // Also skip pure constant defs in the head block if only read inside the absorbed chain.
      SkipUnusedHeadConstantDefs(fn, headIdx, headStep, chainBlockSet, tempUseCount);
    }
  }

  private readonly record struct MatchCheckStep(
      int BlockIndex,
      MatchSwitchKind Kind,
      IrOperand Scrutinee,
      IrTypeId ScrutineeType,
      long ScalarValue,
      int StringPoolId,
      IrBlockId TrueTarget,
      IrBlockId FalseTarget,
      int CondTempIndex,
      int[] SkipInstrIndices);

  private bool TryMatchCheckBlock(
      IrFunction fn,
      int blockIdx,
      bool isContinuation,
      Dictionary<int, (long Value, IrTypeId Type)> constInts,
      Dictionary<int, int> constStrings,
      int[] tempDefCount,
      out MatchCheckStep step) {
    step = default;
    IrBasicBlock block = fn.Blocks[blockIdx];
    if (block.Terminator is not BrIf brIf
        || !brIf.Condition.IsTemp
        || brIf.TrueTarget == brIf.FalseTarget
        || block.Instructions.Count == 0) {
      return false;
    }

    int condTempIdx = brIf.Condition.Index;
    int lastIdx = block.Instructions.Count - 1;

    // String match check: StrEq followed optionally by RcDec of the constant string temp.
    int strEqIdx = -1;
    int rcDecIdx = -1;
    if (block.Instructions[lastIdx] is StrEq lastStrEq && lastStrEq.Dest.Index == condTempIdx) {
      strEqIdx = lastIdx;
    } else if (lastIdx >= 1
        && block.Instructions[lastIdx] is RcDec rd
        && rd.Value.IsTemp
        && constStrings.ContainsKey(rd.Value.Index)
        && block.Instructions[lastIdx - 1] is StrEq prevStrEq
        && prevStrEq.Dest.Index == condTempIdx) {
      strEqIdx = lastIdx - 1;
      rcDecIdx = lastIdx;
    }

    if (strEqIdx >= 0) {
      var seq = (StrEq) block.Instructions[strEqIdx];
      IrOperand scrutinee;
      int poolId;
      if (seq.Right.IsTemp && constStrings.TryGetValue(seq.Right.Index, out int rPool)) {
        scrutinee = seq.Left;
        poolId = rPool;
      } else if (seq.Left.IsTemp && constStrings.TryGetValue(seq.Left.Index, out int lPool)) {
        scrutinee = seq.Right;
        poolId = lPool;
      } else {
        return false;
      }

      if (GetOperandType(fn, scrutinee) != _types.String) {
        return false;
      }

      if (isContinuation) {
        for (int i = 0; i < strEqIdx; i++) {
          if (block.Instructions[i] is not ConstString cs || tempDefCount[cs.Dest.Index] != 1) {
            return false;
          }
        }
      }

      int[] skips = rcDecIdx >= 0 ? [strEqIdx, rcDecIdx] : [strEqIdx];
      step = new MatchCheckStep(
          blockIdx,
          MatchSwitchKind.String,
          scrutinee,
          _types.String,
          0,
          poolId,
          brIf.TrueTarget,
          brIf.FalseTarget,
          condTempIdx,
          skips);
      return true;
    }

    // Scalar/enum match check: Cmp(Eq, scrutinee, constVal).
    if (block.Instructions[lastIdx] is Cmp cmp
        && cmp.Op == IrCmpOp.Eq
        && cmp.Dest.Index == condTempIdx) {
      IrOperand scrutinee;
      long value;
      IrTypeId constType;
      if (cmp.Right.IsTemp && constInts.TryGetValue(cmp.Right.Index, out (long Value, IrTypeId Type) rc)) {
        scrutinee = cmp.Left;
        value = rc.Value;
        constType = rc.Type;
      } else if (cmp.Left.IsTemp && constInts.TryGetValue(cmp.Left.Index, out (long Value, IrTypeId Type) lc)) {
        scrutinee = cmp.Right;
        value = lc.Value;
        constType = lc.Type;
      } else {
        return false;
      }

      IrTypeId scrutType = GetOperandType(fn, scrutinee);
      if (scrutType != constType) {
        return false;
      }

      IrTypeKind kind = _types.GetType(scrutType).Kind;
      if (kind is not (IrTypeKind.Int or IrTypeKind.Byte or IrTypeKind.Rune or IrTypeKind.Enum)) {
        return false;
      }

      if ((kind == IrTypeKind.Byte && (value < 0 || value > 255))
          || (kind is IrTypeKind.Rune or IrTypeKind.Enum && (value < int.MinValue || value > int.MaxValue))) {
        return false;
      }

      if (isContinuation) {
        for (int i = 0; i < lastIdx; i++) {
          IrInstruction glue = block.Instructions[i];
          bool allowed = glue is ConstInt or ConstByte or ConstRune or ConstEnum
              || (glue is Neg neg
                  && fn.Temps[neg.Dest.Index].Type == _types.Int
                  && neg.Operand.IsTemp
                  && constInts.TryGetValue(neg.Operand.Index, out (long Value, IrTypeId Type) src)
                  && src.Type == _types.Int);
          if (!allowed || glue.DefinedTemp is not { } d || tempDefCount[d.Index] != 1) {
            return false;
          }
        }
      }

      step = new MatchCheckStep(
          blockIdx,
          MatchSwitchKind.Scalar,
          scrutinee,
          scrutType,
          value,
          -1,
          brIf.TrueTarget,
          brIf.FalseTarget,
          condTempIdx,
          [lastIdx]);
      return true;
    }

    return false;
  }

  private static bool AreContinuationTempsLocal(IrBasicBlock block, int[] totalTempUses) {
    var localUses = new Dictionary<int, int>();
    var readOps = new List<IrOperand>();

    foreach (IrInstruction instr in block.Instructions) {
      readOps.Clear();
      instr.CollectReadOperands(readOps);
      foreach (IrOperand op in readOps) {
        if (op.IsTemp) {
          localUses[op.Index] = localUses.GetValueOrDefault(op.Index) + 1;
        }
      }
    }

    if (block.Terminator is { } term) {
      readOps.Clear();
      term.CollectReadOperands(readOps);
      foreach (IrOperand op in readOps) {
        if (op.IsTemp) {
          localUses[op.Index] = localUses.GetValueOrDefault(op.Index) + 1;
        }
      }
    }

    foreach (IrInstruction instr in block.Instructions) {
      if (instr.DefinedTemp is { } d) {
        if (totalTempUses[d.Index] != localUses.GetValueOrDefault(d.Index)) {
          return false;
        }
      }
    }

    return true;
  }

  private void SkipUnusedHeadConstantDefs(
      IrFunction fn,
      int headIdx,
      MatchCheckStep headStep,
      HashSet<int> chainBlockSet,
      int[] totalTempUses) {
    List<IrInstruction> instrs = fn.Blocks[headIdx].Instructions;
    var skipSet = headStep.SkipInstrIndices.ToHashSet();
    var readOps = new List<IrOperand>();

    // Walk backwards so a skipped `Neg` frees its source `ConstInt` as well.
    bool changed = true;
    while (changed) {
      changed = false;
      for (int i = instrs.Count - 1; i >= 0; i--) {
        if (skipSet.Contains(i)) {
          continue;
        }

        IrInstruction instr = instrs[i];
        if (instr is not (ConstInt or ConstByte or ConstRune or ConstEnum or ConstString or Neg)) {
          continue;
        }

        if (instr.DefinedTemp is not { } d) {
          continue;
        }

        int usesInSkipped = 0;
        foreach (int si in skipSet) {
          readOps.Clear();
          instrs[si].CollectReadOperands(readOps);
          foreach (IrOperand op in readOps) {
            if (op.IsTemp && op.Index == d.Index) {
              usesInSkipped++;
            }
          }
        }

        foreach (int cb in chainBlockSet) {
          if (cb == headIdx) {
            continue;
          }

          foreach (IrInstruction ci in fn.Blocks[cb].Instructions) {
            readOps.Clear();
            ci.CollectReadOperands(readOps);
            foreach (IrOperand op in readOps) {
              if (op.IsTemp && op.Index == d.Index) {
                usesInSkipped++;
              }
            }
          }
        }

        if (totalTempUses[d.Index] == usesInSkipped) {
          skipSet.Add(i);
          _skippedMatchChainInstrs.Add((headIdx, i));
          changed = true;
        }
      }
    }
  }

  private void EmitMatchSwitch(IrFunction fn, int blockIdx, MatchSwitchPlan plan) {
    if (plan.Kind == MatchSwitchKind.Scalar) {
      IrTypeKind kind = _types.GetType(plan.ScrutineeType).Kind;
      _sb.Append("  switch (").Append(OperandExpr(fn, plan.Scrutinee)).Append(") {\n");
      foreach (ScalarMatchCase c in plan.ScalarCases) {
        _sb.Append("    case ");
        if (kind == IrTypeKind.Int) {
          _sb.Append(FormatCInt64Literal(c.Value));
        } else {
          _sb.Append(c.Value);
        }

        EmitMatchSwitchGoto(fn, blockIdx, c.Target, ": ");
      }

      _sb.Append("    default");
      EmitMatchSwitchGoto(fn, blockIdx, plan.DefaultTarget, ": ");
      _sb.Append("  }\n");
      return;
    }

    // String literal match: switch on UTF-8 byte length, then inline memcmp within each bucket.
    string ptrVar = $"_sw_p_{blockIdx}";
    string dataVar = $"_sw_d_{blockIdx}";
    string scrutPtrExpr = FormatStringSwitchPtrExpr(fn, plan.Scrutinee);

    _sb.Append("  {\n");
    _sb.Append("    const PinoString* ").Append(ptrVar).Append(" = ").Append(scrutPtrExpr).Append(";\n");
    _sb.Append("    const char* ").Append(dataVar).Append(" = pino_str_data(").Append(ptrVar).Append(");\n");
    _sb.Append("    switch (pino_str_len(").Append(ptrVar).Append(")) {\n");

    foreach (IGrouping<int, StringMatchCase> group in plan.StringCases
        .GroupBy(static c => c.ByteLength)
        .OrderBy(static g => g.Key)) {
      int byteLen = group.Key;
      _sb.Append("      case ").Append(FormatCInt64Literal(byteLen)).Append(':');
      if (byteLen == 0) {
        StringMatchCase emptyCase = group.First();
        if (EdgeHasHoistedVecInits(blockIdx, emptyCase.Target.Index)) {
          _sb.Append(" {\n");
          EmitHoistedVecEdgeInits(fn, blockIdx, emptyCase.Target.Index, "        ");
          _sb.Append("        goto ").Append(BlockLabel(emptyCase.Target)).Append(";\n");
          _sb.Append("      }\n");
        } else {
          _sb.Append(" goto ").Append(BlockLabel(emptyCase.Target)).Append(";\n");
        }

        continue;
      }

      _sb.Append('\n');
      foreach (StringMatchCase c in group) {
        _sb.Append("        if (memcmp(").Append(dataVar).Append(", pstr_").Append(c.StringPoolId)
            .Append(", ").Append(byteLen).Append("u) == 0)");
        if (EdgeHasHoistedVecInits(blockIdx, c.Target.Index)) {
          _sb.Append(" {\n");
          EmitHoistedVecEdgeInits(fn, blockIdx, c.Target.Index, "          ");
          _sb.Append("          goto ").Append(BlockLabel(c.Target)).Append(";\n");
          _sb.Append("        }\n");
        } else {
          _sb.Append(" goto ").Append(BlockLabel(c.Target)).Append(";\n");
        }
      }

      if (EdgeHasHoistedVecInits(blockIdx, plan.DefaultTarget.Index)) {
        _sb.Append("        {\n");
        EmitHoistedVecEdgeInits(fn, blockIdx, plan.DefaultTarget.Index, "          ");
        _sb.Append("          goto ").Append(BlockLabel(plan.DefaultTarget)).Append(";\n");
        _sb.Append("        }\n");
      } else {
        _sb.Append("        goto ").Append(BlockLabel(plan.DefaultTarget)).Append(";\n");
      }
    }

    if (EdgeHasHoistedVecInits(blockIdx, plan.DefaultTarget.Index)) {
      _sb.Append("      default: {\n");
      EmitHoistedVecEdgeInits(fn, blockIdx, plan.DefaultTarget.Index, "        ");
      _sb.Append("        goto ").Append(BlockLabel(plan.DefaultTarget)).Append(";\n");
      _sb.Append("      }\n");
    } else {
      _sb.Append("      default: goto ").Append(BlockLabel(plan.DefaultTarget)).Append(";\n");
    }

    _sb.Append("    }\n");
    _sb.Append("  }\n");
  }

  private void EmitMatchSwitchGoto(IrFunction fn, int blockIdx, IrBlockId target, string sep) {
    if (EdgeHasHoistedVecInits(blockIdx, target.Index)) {
      _sb.Append(sep).Append("{\n");
      EmitHoistedVecEdgeInits(fn, blockIdx, target.Index, "      ");
      _sb.Append("      goto ").Append(BlockLabel(target)).Append(";\n");
      _sb.Append("    }\n");
    } else {
      _sb.Append(sep).Append("goto ").Append(BlockLabel(target)).Append(";\n");
    }
  }

  private string FormatStringSwitchPtrExpr(IrFunction fn, IrOperand scrutinee) {
    if (scrutinee.IsParam) {
      IrParam param = fn.Parameters[scrutinee.Index];
      return IsPassByConstPtr(param.Type, param.Ownership)
          ? ParamCName(fn, scrutinee.Index)
          : $"&{ParamCName(fn, scrutinee.Index)}";
    }

    return $"&{TempCName(scrutinee.TempId)}";
  }

  private void EmitMainEntrypoint() {
    string entryName = string.IsNullOrWhiteSpace(_options.EntryPointName)
        ? "main"
        : _options.EntryPointName;
    bool isCustomEntry = !string.Equals(entryName, "main", StringComparison.Ordinal);

    if (_options.EmitTestRunner && !isCustomEntry) {
      EmitTestRunnerMainEntrypoint();
      return;
    }

    if (isCustomEntry) {
      _sb.Append("int ").Append(entryName).Append("(void);\n");
      _sb.Append("int ").Append(entryName).Append("(void) {\n");
    } else {
      _sb.Append("int main(int argc, char** argv) {\n");
      _sb.Append("  pino_set_args(argc, argv);\n");
    }

    if (_module.EntryFuncId is { } entryId) {
      _sb.Append("  ").Append(FuncCName(entryId)).Append("();\n");
    } else {
      foreach (IrFuncId initId in _module.InitFuncIds) {
        _sb.Append("  ").Append(FuncCName(initId)).Append("();\n");
      }
      if (_module.ShutdownFuncId is { } shutId) {
        _sb.Append("  ").Append(FuncCName(shutId)).Append("();\n");
      }
    }

    _sb.Append("  return 0;\n");
    _sb.Append("}\n");
  }

  private void EmitTestRunnerMainEntrypoint() {
    _sb.Append("int main(int argc, char** argv) {\n");
    _sb.Append("  pino_test_mode = true;\n");
    _sb.Append("  if (argc < 2) {\n");
    _sb.Append("    return 2;\n");
    _sb.Append("  }\n");
    _sb.Append("  int idx = -1;\n");
    _sb.Append("  if (argc >= 3 && strcmp(argv[1], \"index\") == 0) {\n");
    _sb.Append("    idx = atoi(argv[2]);\n");
    _sb.Append("  } else {\n");
    for (int i = 0; i < _module.Tests.Count; i++) {
      string keyword = i == 0 ? "if" : "else if";
      _sb.Append("    ").Append(keyword).Append(" (strcmp(argv[1], \"")
          .Append(EscapeCString(_module.Tests[i].Name)).Append("\") == 0) idx = ").Append(i).Append(";\n");
    }

    _sb.Append("  }\n");
    _sb.Append("  switch (idx) {\n");
    for (int i = 0; i < _module.Tests.Count; i++) {
      _sb.Append("    case ").Append(i).Append(":\n");
      if (_module.TestSetupFuncId is { } setupId) {
        _sb.Append("      ").Append(FuncCName(setupId)).Append("();\n");
      } else {
        foreach (IrFuncId initId in _module.InitFuncIds) {
          _sb.Append("      ").Append(FuncCName(initId)).Append("();\n");
        }
      }

      _sb.Append("      ").Append(FuncCName(_module.Tests[i].FuncId)).Append("();\n");
      if (_module.ShutdownFuncId is { } shutId) {
        _sb.Append("      ").Append(FuncCName(shutId)).Append("();\n");
      }

      _sb.Append("      break;\n");
    }

    _sb.Append("    default:\n");
    _sb.Append("      return 2;\n");
    _sb.Append("  }\n");
    _sb.Append("#ifdef PINO_DEBUG_RC\n");
    _sb.Append("  pino_debug_test_leak_report();\n");
    _sb.Append("#endif\n");
    _sb.Append("  return 0;\n");
    _sb.Append("}\n");
  }
}
