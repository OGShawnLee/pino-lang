using System.Globalization;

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

  private void EmitFunctionBodies() {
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

  private readonly Dictionary<IrTempId, string> _byteLiterals = [];
  private readonly Dictionary<int, string> _hoistedStrParamData = [];
  private readonly Dictionary<int, string> _hoistedStrTempData = [];
  private readonly Dictionary<int, string> _hoistedStrSlotData = [];
  private readonly Dictionary<int, int> _hoistedTempToSlot = [];
  private readonly List<MapProbeInfo> _mapProbes = [];
  private readonly Dictionary<(int Block, int Instr), MapProbeInfo> _mapContainsProbes = [];
  private readonly Dictionary<(int Block, int Instr), MapFastOpInfo> _mapFastOps = [];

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

    AnalyzeHoistableLoopStringData(fn);
    AnalyzeMapContainsFastPaths(fn);

    SourceText? source = ResolveFunctionSource(fn);
    bool pushFrame = _options.EmitFrames
        && !fn.Name.StartsWith("__", StringComparison.Ordinal);

    EmitFunctionSignature(fn);
    _sb.Append(" {\n");

    // Suppress unused-parameter warnings for GCC -Wall.
    for (int p = 0; p < fn.Parameters.Length; p++) {
      _sb.Append("  (void)").Append(ParamCName(fn, p)).Append(";\n");
    }

    if (pushFrame) {
      _sb.Append("  PINO_FRAME_PUSH(\"").Append(EscapeCString(fn.Name)).Append("\");\n");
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
      if (tt.Kind is IrTypeKind.Void or IrTypeKind.Never || _byteLiterals.ContainsKey(tmp.Id)) {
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

    int lastLine = -1;
    string? lastFile = null;

    var targets = new List<IrBlockId>();
    foreach (IrBasicBlock block in fn.Blocks) {
      block.Terminator?.CollectTargets(targets);
    }
    var labels = targets.ToHashSet();
    for (int b = 0; b < fn.Blocks.Count; b++) {
      IrBasicBlock bb = fn.Blocks[b];
      if (labels.Contains(bb.Id)) {
        _sb.Append(BlockLabel(bb.Id)).Append(":;\n");
      }

      for (int i = 0; i < bb.Instructions.Count; i++) {
        IrInstruction instr = bb.Instructions[i];
        EmitLineDirectiveIfNeeded(source, instr.Span, ref lastLine, ref lastFile);
        EmitInstruction(fn, instr, source, b, i);
        EmitHoistedStrDataUpdateIfNeeded(fn, instr);
      }

      if (bb.Terminator is { } term) {
        EmitLineDirectiveIfNeeded(source, term.Span, ref lastLine, ref lastFile);
        EmitTerminator(fn, term, source, pushFrame);
      } else {
        _sb.Append("  pino_panic_cstr_at(\"unreachable\", ").Append(FormatPinoLoc(source, default)).Append(");\n");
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
          _sb.Append("  ").Append(TempCName(fg.Dest)).Append(" = ").Append(OperandExpr(fn, fg.Target))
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

      case DivF64 div:
        _sb.Append("  ").Append(TempCName(div.Dest)).Append(" = pino_div_f64(")
            .Append(OperandExpr(fn, div.Left)).Append(", ").Append(OperandExpr(fn, div.Right))
            .Append(", ").Append(FormatPinoLoc(source, div.Span)).Append(");\n");
        break;

      case FloorDiv fdiv: {
          IrTypeId tId = fn.Temps[fdiv.Dest.Index].Type;
          string helper = tId == _types.Float ? "pino_floordiv_f64" : "pino_floordiv_i64";
          _sb.Append("  ").Append(TempCName(fdiv.Dest)).Append(" = ").Append(helper).Append('(')
              .Append(OperandExpr(fn, fdiv.Left)).Append(", ").Append(OperandExpr(fn, fdiv.Right))
              .Append(", ").Append(FormatPinoLoc(source, fdiv.Span)).Append(");\n");
          break;
        }

      case FloorMod fmod: {
          IrTypeId tId = fn.Temps[fmod.Dest.Index].Type;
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
        _sb.Append("  ").Append(TempCName(vl.Dest)).Append(" = (").Append(OperandExpr(fn, vl.Vec)).Append(")->len;\n");
        break;

      case VecCap vc:
        _sb.Append("  ").Append(TempCName(vc.Dest)).Append(" = (").Append(OperandExpr(fn, vc.Vec)).Append(")->cap;\n");
        break;

      case VecGet vg: {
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
            _sb.Append("  if ((uint64_t)").Append(index).Append(" >= (uint64_t)pino_str_len(&").Append(str).Append(")) {\n")
                .Append("    char msg[128];\n")
                .Append("    snprintf(msg, sizeof msg, \"Byte index %lld is out of range for a string of byte length %lld.\", (long long)")
                .Append(index).Append(", (long long)pino_str_len(&").Append(str).Append("));\n")
                .Append("    pino_panic_cstr_at(msg, ").Append(FormatPinoLoc(source, read.Span)).Append(");\n  }\n");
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
      case CallDirect cd: {
          IrFunction callee = _module.Functions[cd.Callee.Index];
          bool hasDest = cd.Dest is { } d && fn.Temps[d.Index].Type != _types.Void && fn.Temps[d.Index].Type != _types.Never;
          _sb.Append("  ");
          if (hasDest) {
            _sb.Append(TempCName(cd.Dest!.Value)).Append(" = ");
          }
          _sb.Append(FuncCName(cd.Callee)).Append('(');
          for (int a = 0; a < cd.Arguments.Length; a++) {
            if (a > 0) _sb.Append(", ");
            IrParam p = callee.Parameters[a];
            _sb.Append(OperandArgForParam(fn, cd.Arguments[a], p.Type, p.Ownership));
          }
          _sb.Append(");\n");
          break;
        }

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

  private void EmitCallRuntime(IrFunction fn, CallRuntime crt, SourceText? source) {
    string loc = FormatPinoLoc(source, crt.Span);
    switch (crt.Op) {
      case IrRuntimeOp.PrintlnN:
        if (crt.Arguments.IsEmpty) {
          _sb.Append("  pino_println_n(NULL, 0);\n");
        } else {
          _sb.Append("  {\n");
          _sb.Append("    PinoString _pargs[").Append(crt.Arguments.Length).Append("] = {");
          for (int i = 0; i < crt.Arguments.Length; i++) {
            if (i > 0) _sb.Append(", ");
            _sb.Append(OperandExpr(fn, crt.Arguments[i]));
          }
          _sb.Append("};\n");
          _sb.Append("    pino_println_n(_pargs, ").Append(crt.Arguments.Length).Append("LL);\n");
          _sb.Append("  }\n");
        }
        break;

      case IrRuntimeOp.Eprintln:
        _needsEprintln = true;
        _sb.Append("  pino_eprintln(").Append(OperandExpr(fn, crt.Arguments[0])).Append(");\n");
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

  private void EmitFileResultCall(IrFunction fn, IrTempId dest, string callExpr, bool listDir = false) {
    IrTypeId resTypeId = fn.Temps[dest.Index].Type;
    var resUnion = (IrUnionType) _types.GetType(resTypeId);
    IrTypeId errTypeId = resUnion.Variants[1].Fields[0].Type;
    string resCType = CType(resTypeId);
    string errCType = CType(errTypeId);

    _sb.Append("  {\n");
    if (listDir) {
      _sb.Append("    PinoVec_string* _entries = NULL;\n");
    }

    _sb.Append("    PinoFileResult _fr = ").Append(callExpr).Append(";\n");
    _sb.Append("    ").Append(resCType).Append(" _res = {0};\n");
    _sb.Append("    if (_fr.ok) {\n");
    _sb.Append("      _res.tag = 0;\n");
    _sb.Append("      _res.u.v0.f0 = ").Append(listDir ? "_entries" : "_fr.value").Append(";\n");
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

  private void EmitTerminator(IrFunction fn, IrTerminator term, SourceText? source, bool pushFrame) {
    switch (term) {
      case Br br:
        _sb.Append("  goto ").Append(BlockLabel(br.Target)).Append(";\n");
        break;

      case BrIf brIf:
        _sb.Append("  if (").Append(OperandExpr(fn, brIf.Condition)).Append(") goto ")
            .Append(BlockLabel(brIf.TrueTarget)).Append("; else goto ")
            .Append(BlockLabel(brIf.FalseTarget)).Append(";\n");
        break;

      case Switch sw:
        _sb.Append("  switch (").Append(OperandExpr(fn, sw.Scrutinee)).Append(") {\n");
        foreach ((int caseVal, IrBlockId target) in sw.Cases) {
          _sb.Append("    case ").Append(caseVal).Append(": goto ").Append(BlockLabel(target)).Append(";\n");
        }
        if (sw.DefaultTarget is { } defTarget) {
          _sb.Append("    default: goto ").Append(BlockLabel(defTarget)).Append(";\n");
        } else {
          _sb.Append("    default: pino_panic_cstr_at(\"unreachable switch arm\", ")
              .Append(FormatPinoLoc(source, sw.Span)).Append(");\n");
        }
        _sb.Append("  }\n");
        break;

      case Ret ret:
        if (pushFrame) {
          _sb.Append("  PINO_FRAME_POP();\n");
        }
        _sb.Append("  return ").Append(OperandExpr(fn, ret.Value)).Append(";\n");
        break;

      case RetVoid:
        if (pushFrame) {
          _sb.Append("  PINO_FRAME_POP();\n");
        }
        _sb.Append("  return;\n");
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
