using System.Globalization;
using System.Text;

using Pino.Compiler.Checking;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Text;

namespace Pino.Compiler.CodeGen.C;

/// <summary>
/// Options controlling C99 emission from PIR (<c>056-re-ir-design</c> §7).
/// </summary>
public sealed record CEmitOptions(
    bool EmitLineDirectives = true,
    bool EmitFrames = true,
    bool EmitTestRunner = false,
    string EntryPointName = "main");

/// <summary>
/// Emits TCC-safe, BOM-less, GC-free C99 targeting <c>runtime-re/pino_rt.h</c> from a
/// post-RC <see cref="IrModule"/> (<c>056-re-ir-design</c> §2, §4, §7).
/// </summary>
public sealed partial class CEmitter {
  private static readonly UTF8Encoding s_utf8NoBom = new(encoderShouldEmitUTF8Identifier: false);

  private readonly IrModule _module;
  private readonly IrTypeTable _types;
  private readonly Compilation? _compilation;
  private readonly CEmitOptions _options;
  private StringBuilder _sb = new(16384);
  private readonly Dictionary<string, SourceText> _sourcesByModuleName = new(StringComparer.Ordinal);
  private readonly SourceText? _rootSource;

  private bool _needsDecode, _needsNextPos, _needsVecOobPanic, _needsStrByteOobPanic, _needsFloorDivPow2;
  private CBuildFeatures _requiredFeatures;
  private readonly HashSet<IrTypeId> _emptySingletons = [];
  private readonly HashSet<(IrTypeId, bool)> _formatterSet = [];
  private readonly List<(IrTypeId, bool)> _formatters = [];

  // Collected closure thunks: (IrFuncId, IrClosureTypeId) -> C function name.
  private readonly Dictionary<(IrFuncId FuncId, IrTypeId ClosureTypeId), string> _closureThunks = [];
  private readonly List<(IrFuncId FuncId, IrTypeId ClosureTypeId, string ThunkName)> _orderedClosureThunks = [];

  // Map from collection type ID to companion vector type IDs when present in the type table.
  private readonly Dictionary<IrTypeId, IrTypeId> _vectorByElement = [];

  private CEmitter(IrModule module, Compilation? compilation, CEmitOptions options) {
    _module = module;
    _types = module.Types;
    _compilation = compilation;
    _options = options;

    if (compilation is not null) {
      _rootSource = compilation.RootModel.Tree.Source;
      foreach (SemanticModel model in compilation.SemanticModels) {
        if (!string.IsNullOrEmpty(model.Module.Name)) {
          _sourcesByModuleName[model.Module.Name] = model.Tree.Source;
        }
      }
    }

    for (int i = 0; i < _types.Count; i++) {
      if (_types.Types[i] is IrVectorType vt) {
        _vectorByElement[vt.ElementType] = vt.Id;
      }
    }
  }

  /// <summary>UTF-8 encoding without BOM (TCC 0.9.27 rejects a UTF-8 BOM).</summary>
  public static Encoding Utf8NoBom => s_utf8NoBom;

  /// <summary>
  /// Emits complete, self-contained C99 source for <paramref name="module"/>.
  /// Runs <see cref="RcInsertPass"/> automatically if the module is still in <see cref="IrPassStage.PreRc"/>.
  /// </summary>
  public static string Emit(IrModule module, Compilation? compilation = null, CEmitOptions? options = null) {
    ArgumentNullException.ThrowIfNull(module);
    if (module.Stage == IrPassStage.PreRc) {
      IrPassPipeline.Run(module);
    }

    var emitter = new CEmitter(module, compilation, options ?? new CEmitOptions());
    return emitter.EmitProgram();
  }

  private string EmitProgram() {
    CollectProgramDependencies();

    // Collect dependencies while emitting callers, then prepend their declarations.
    EmitVTableDefinitions();
    EmitGlobals();
    EmitFunctionPrototypes();
    EmitClosureThunks();
    EmitRcAndEqHashHelperBodies();
    EmitCollectionHelperBodies();
    if (_requiredFeatures.HasFlag(CBuildFeatures.Json)) {
      EmitJsonHelpers();
    }
    EmitVTableHelperBodies();
    EmitFunctionBodies();
    EmitMainEntrypoint();

    // Formatting a composite can enqueue more formatters, including recursive types.
    bool needsOwnedAppend = false;
    for (int i = 0; i < _formatters.Count; i++) {
      var (id, repr) = _formatters[i];
      IrType type = _types.GetType(id);
      if (repr) {
        EmitReprBody(type);
      } else {
        needsOwnedAppend |= type is IrVectorType or IrMapType or IrSetType or IrPoolType
            or IrStructType { Fields.IsEmpty: false } or IrTupleType { Fields.IsEmpty: false }
            || type is IrUnionType union && union.Variants.Any(HasRuntimeFields);
        EmitStrBody(type);
      }
    }

    StringBuilder bodies = _sb;
    _sb = new StringBuilder();
    EmitFileHeader();
    if (needsOwnedAppend || _formatterSet.Contains((_types.Regex, false)) || _formatterSet.Contains((_types.String, true))) {
      EmitFormatBuffer(needsOwnedAppend);
    }
    EmitStringPool();
    EmitForwardTypeDecls();
    EmitConcreteTypeDefs();
    EmitImmortalSingletons();
    EmitHelperPrototypes();
    // Helpers can also set _requiredFeatures during emission. Only prepend a line
    // once all dependencies are known, leaving ordinary programs byte-identical.
    if (_requiredFeatures != CBuildFeatures.None) {
      _sb.Insert(0, CCompilerDriver.FormatFeatureManifest(_requiredFeatures) + "\n");
    }
    return _sb.Append(bodies).ToString();
  }

  private void EmitFileHeader() {
    _sb.Append("/* Generated by pino C99 emitter (ticket 065). */\n");
    _sb.Append("#include \"pino_rt.h\"\n");
    if (_requiredFeatures.HasFlag(CBuildFeatures.Json)) {
      _sb.Append("#include \"pino_json.h\"\n");
    }
    if (_requiredFeatures.HasFlag(CBuildFeatures.Net)) {
      _sb.Append("#include \"pino_net.h\"\n");
    }
    if (_requiredFeatures.HasFlag(CBuildFeatures.Http)) {
      _sb.Append("#include \"pino_http.h\"\n");
    }
    _sb.Append("#include <math.h>\n");
    _sb.Append("#include <stdio.h>\n");
    _sb.Append("#include <stdlib.h>\n");
    _sb.Append("#include <string.h>\n\n");

    _sb.Append("#ifndef PINO_UNLIKELY\n");
    _sb.Append("#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)\n");
    _sb.Append("#define PINO_UNLIKELY(x) __builtin_expect(!!(x), 0)\n");
    _sb.Append("#else\n");
    _sb.Append("#define PINO_UNLIKELY(x) (x)\n");
    _sb.Append("#endif\n");
    _sb.Append("#endif\n\n");

    _sb.Append("#ifndef PINO_COLD\n");
    _sb.Append("#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)\n");
    _sb.Append("#define PINO_COLD __attribute__((noinline, cold))\n");
    _sb.Append("#else\n");
    _sb.Append("#define PINO_COLD\n");
    _sb.Append("#endif\n");
    _sb.Append("#endif\n\n");

    // Hash mixing helper used by map/set hash functions across all key types.
    _sb.Append("static inline uint64_t pino_hash_mix64(uint64_t x) {\n");
    _sb.Append("  x ^= x >> 30;\n");
    _sb.Append("  x *= 0xBF58476D1CE4E5B9ull;\n");
    _sb.Append("  x ^= x >> 27;\n");
    _sb.Append("  x *= 0x94D049BB133111EBull;\n");
    _sb.Append("  return x ^ (x >> 31);\n");
    _sb.Append("}\n\n");

    _sb.Append("static inline uint64_t pino_hash_combine(uint64_t seed, uint64_t v) {\n");
    _sb.Append("  return seed ^ (v + 0x9E3779B97F4A7C15ull + (seed << 6) + (seed >> 2));\n");
    _sb.Append("}\n\n");

    _sb.Append("static inline uint64_t pino_hash_f64(double d) {\n");
    _sb.Append("  if (d == 0.0) {\n");
    _sb.Append("    d = 0.0;\n");
    _sb.Append("  }\n");
    _sb.Append("  uint64_t bits = 0;\n");
    _sb.Append("  memcpy(&bits, &d, sizeof bits);\n");
    _sb.Append("  return pino_hash_mix64(bits);\n");
    _sb.Append("}\n\n");

    EmitRuntimeHelpers();
  }

  private void EmitFormatBuffer(bool needsOwnedAppend) {
    _sb.Append("typedef struct PinoFmtBuf {\n");
    _sb.Append("  PinoStrBuf* buf;\n");
    _sb.Append("  int64_t len;\n");
    _sb.Append("} PinoFmtBuf;\n\n");

    _sb.Append("static void pino_fb_init(PinoFmtBuf* fb, int64_t cap) {\n");
    _sb.Append("  if (cap < 16) cap = 16;\n");
    _sb.Append("  fb->buf = pino_strbuf_alloc(cap);\n");
    _sb.Append("  fb->len = 0;\n");
    _sb.Append("}\n\n");

    _sb.Append("static void pino_fb_append_bytes(PinoFmtBuf* fb, const char* data, int64_t n) {\n");
    _sb.Append("  if (n <= 0) return;\n");
    _sb.Append("  if (fb->len + n > fb->buf->cap) {\n");
    _sb.Append("    int64_t old_cap = fb->buf->cap;\n");
    _sb.Append("    int64_t new_cap = old_cap * 2;\n");
    _sb.Append("    if (new_cap < fb->len + n) new_cap = fb->len + n;\n");
    _sb.Append("    fb->buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, fb->buf,\n");
    _sb.Append("      sizeof(PinoStrBuf) + (size_t)old_cap + 1,\n");
    _sb.Append("      sizeof(PinoStrBuf) + (size_t)new_cap + 1, \"string buffer\");\n");
    _sb.Append("    fb->buf->cap = new_cap;\n");
    _sb.Append("  }\n");
    _sb.Append("  memcpy(fb->buf->data + fb->len, data, (size_t)n);\n");
    _sb.Append("  fb->len += n;\n");
    _sb.Append("}\n\n");

    _sb.Append("static void pino_fb_append_cstr(PinoFmtBuf* fb, const char* s) {\n");
    _sb.Append("  pino_fb_append_bytes(fb, s, (int64_t)strlen(s));\n");
    _sb.Append("}\n\n");

    if (needsOwnedAppend) {
      _sb.Append("static void pino_fb_append_str_owned(PinoFmtBuf* fb, PinoString s) {\n");
      _sb.Append("  pino_fb_append_bytes(fb, pino_str_data(&s), pino_str_len(&s));\n");
      _sb.Append("  pino_str_release(s);\n");
      _sb.Append("}\n\n");
    }

    _sb.Append("static PinoString pino_fb_finish(PinoFmtBuf* fb) {\n");
    _sb.Append("  if (fb->len == 0) {\n");
    _sb.Append("    pino_str_release(pino_strbuf_seal(fb->buf, 0));\n");
    _sb.Append("    return PINO_STR_EMPTY;\n");
    _sb.Append("  }\n");
    _sb.Append("  if ((uint64_t)fb->len <= PINO_STR_INLINE_MAX) {\n");
    _sb.Append("    PinoString inl = pino_str_make_inline(fb->buf->data, (size_t)fb->len);\n");
    _sb.Append("    pino_str_release(pino_strbuf_seal(fb->buf, 0));\n");
    _sb.Append("    return inl;\n");
    _sb.Append("  }\n");
    _sb.Append("  return pino_strbuf_seal(fb->buf, fb->len);\n");
    _sb.Append("}\n\n");
  }

  private void EmitRuntimeHelpers() {
    if (_needsDecode) {
      _sb.Append("static int32_t pino_str_decode_at(PinoString s, int64_t byte_pos) {\n");
      _sb.Append("  int64_t len = pino_str_len(&s);\n");
      _sb.Append("  if (byte_pos < 0 || byte_pos >= len) return 0;\n");
      _sb.Append("  const char* data = pino_str_data(&s);\n");
      _sb.Append("  int used = 0;\n");
      _sb.Append("  return pino_utf8_decode(data + byte_pos, data + len, &used);\n");
      _sb.Append("}\n\n");
    }

    if (_needsNextPos) {
      _sb.Append("static int64_t pino_str_next_pos(PinoString s, int64_t byte_pos) {\n");
      _sb.Append("  int64_t len = pino_str_len(&s);\n");
      _sb.Append("  if (byte_pos < 0 || byte_pos >= len) return len;\n");
      _sb.Append("  const char* data = pino_str_data(&s);\n");
      _sb.Append("  int used = 0;\n");
      _sb.Append("  (void)pino_utf8_decode(data + byte_pos, data + len, &used);\n");
      _sb.Append("  return byte_pos + (used > 0 ? used : 1);\n");
      _sb.Append("}\n\n");
    }

    if (_needsVecOobPanic) {
      _sb.Append("static PINO_COLD PINO_NORETURN void pino_vec_oob_panic(int64_t idx, int64_t len, PinoLoc loc) {\n");
      _sb.Append("  pino_panic_vec_index(idx, len, loc);\n");
      _sb.Append("}\n\n");
    }

    if (_needsStrByteOobPanic) {
      _sb.Append("static PINO_COLD PINO_NORETURN void pino_str_byte_oob_panic(int64_t idx, int64_t len, PinoLoc loc) {\n");
      _sb.Append("  char msg[128];\n");
      _sb.Append("  snprintf(msg, sizeof msg, \"Byte index %lld is out of range for a string of byte length %lld.\", (long long)idx, (long long)len);\n");
      _sb.Append("  pino_panic_cstr_at(msg, loc);\n");
      _sb.Append("}\n\n");
    }

    if (_needsFloorDivPow2) {
      _sb.Append("static inline int64_t pino_floordiv_pow2(int64_t a, int shift) {\n");
      _sb.Append("#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)\n");
      _sb.Append("  return a >> shift;\n");
      _sb.Append("#else\n");
      _sb.Append("  return a < 0 ? (-1LL - (int64_t)((~(uint64_t)a) >> shift)) : (int64_t)((uint64_t)a >> shift);\n");
      _sb.Append("#endif\n");
      _sb.Append("}\n\n");
    }
  }

  private void EmitStringPool() {
    if (_module.StringPool.Count == 0) {
      return;
    }

    _sb.Append("/* Interned string literals */\n");
    for (int i = 0; i < _module.StringPool.Count; i++) {
      string s = _module.StringPool[i];
      byte[] utf8 = s_utf8NoBom.GetBytes(s);
      _sb.Append("static const char pstr_").Append(i).Append("[] = ");
      AppendCBytesLiteral(utf8);
      _sb.Append(";\n");
    }

    _sb.Append('\n');
  }

  private CBuildFeatures DetectRequiredFeatures(IrFunction fn, IrInstruction instruction) {
    switch (instruction) {
      case CallRuntime http when http.Op.IsHttp():
        return CBuildFeatures.Http | CBuildFeatures.Net;
      case CallRuntime net when net.Op.IsTcp():
        return CBuildFeatures.Net;
      case CallRuntime { Op: IrRuntimeOp.JsonParse, Dest: { } result }:
        _jsonParseResult = fn.Temps[result.Index].Type;
        return CBuildFeatures.Json;
      case CallRuntime { Op: IrRuntimeOp.JsonStringify } stringify:
        _jsonStringifyInput = GetOperandType(fn, stringify.Arguments[0]);
        return CBuildFeatures.Json;
      default:
        return CBuildFeatures.None;
    }
  }

  private void CollectProgramDependencies() {
    if (_types.Types.Any(t => t is IrResourceType)) {
      _requiredFeatures |= CBuildFeatures.Net;
    }
    // Includes synthetic functions, module initializers and tests.
    foreach (IrFunction fn in _module.Functions) {
      foreach (IrBasicBlock bb in fn.Blocks) {
        foreach (IrInstruction instr in bb.Instructions) {
          _requiredFeatures |= DetectRequiredFeatures(fn, instr);
          if (instr is ClosureMake cm) {
            IrTypeId closTypeId = fn.Temps[cm.Dest.Index].Type;
            var key = (cm.Function, closTypeId);
            if (!_closureThunks.ContainsKey(key)) {
              string name = $"pclos_{cm.Function.Index}_c{closTypeId.Index}";
              _closureThunks[key] = name;
              _orderedClosureThunks.Add((cm.Function, closTypeId, name));
            }
          }
        }
      }
    }
  }

  // ---------------------------------------------------------------------------
  // Mangling & C type naming helpers (D-005, design §7.1)
  // ---------------------------------------------------------------------------

  private string CType(IrTypeId id) {
    IrType t = _types.GetType(id);
    return t.Kind switch {
      IrTypeKind.Void or IrTypeKind.Never => "void",
      IrTypeKind.Bool or IrTypeKind.Byte => "uint8_t",
      IrTypeKind.Int => "int64_t",
      IrTypeKind.Float => "double",
      IrTypeKind.Rune => "int32_t",
      IrTypeKind.Enum => "int32_t",
      IrTypeKind.Handle => "PinoHandle",
      IrTypeKind.String => "PinoString",
      IrTypeKind.Regex => "PinoRegex*",
      IrTypeKind.Resource => TcpIsListener((IrResourceType) t) ? "PinoTcpListener*" : "PinoTcpStream*",
      IrTypeKind.Struct => StructCName(id),
      IrTypeKind.Tuple => TupleCName(id),
      IrTypeKind.Union => t.IsRecursiveUnion ? $"{UnionCName(id)}*" : UnionCName(id),
      IrTypeKind.Vector => $"{VectorStructCName(id)}*",
      IrTypeKind.Map => $"{MapStructCName(id)}*",
      IrTypeKind.Set => $"{SetStructCName(id)}*",
      IrTypeKind.Pool => $"{PoolStructCName(id)}*",
      IrTypeKind.Closure => "PinoClosure",
      IrTypeKind.Interface => IfaceCName(id),
      IrTypeKind.Ptr => $"{CType(((IrPtrType) t).TargetType)}*",
      IrTypeKind.Cell => $"{CellStructCName(id)}*",
      IrTypeKind.Env => $"{EnvStructCName(id)}*",
      _ => throw new InvalidOperationException($"Unsupported IR type kind '{t.Kind}'."),
    };
  }

  private string CParamType(IrTypeId typeId, IrParamOwnership ownership) {
    if (ownership == IrParamOwnership.Mut) {
      return CType(typeId);
    }

    IrType t = _types.GetType(typeId);
    return t.PassByConstPtr ? $"const {CType(typeId)}*" : CType(typeId);
  }

  private bool IsPassByConstPtr(IrTypeId typeId, IrParamOwnership ownership) =>
      ownership != IrParamOwnership.Mut && _types.GetType(typeId).PassByConstPtr;

  private bool IsVoidOrNever(IrTypeId typeId) =>
      _types.GetType(typeId).Kind is IrTypeKind.Void or IrTypeKind.Never;

  private string StructCName(IrTypeId id) => $"pt_s_{id.Index}_{Sanitize(_types.GetType(id).Name)}";

  private string TupleCName(IrTypeId id) => $"pt_tup_{id.Index}";

  private string UnionCName(IrTypeId id) => $"pt_u_{id.Index}_{Sanitize(_types.GetType(id).Name)}";

  private bool IsStringVector(IrTypeId vecTypeId) =>
      _types.GetType(vecTypeId) is IrVectorType vt && vt.ElementType == _types.String;

  private string VectorStructCName(IrTypeId id) =>
      IsStringVector(id) ? "PinoVec_string" : $"pt_vec_{id.Index}";

  private string MapEntryCName(IrTypeId id) => $"pt_mape_{id.Index}";

  private string MapStructCName(IrTypeId id) => $"pt_map_{id.Index}";

  private string SetEntryCName(IrTypeId id) => $"pt_sete_{id.Index}";

  private string SetStructCName(IrTypeId id) => $"pt_set_{id.Index}";

  private string PoolSlotCName(IrTypeId id) => $"pt_pslot_{id.Index}";

  private string PoolStructCName(IrTypeId id) => $"pt_pool_{id.Index}";

  private string CellStructCName(IrTypeId id) => $"pt_cell_{id.Index}";

  private string EnvStructCName(IrTypeId id) => $"pt_env_{id.Index}";

  private string IfaceCName(IrTypeId id) => $"pt_iface_{id.Index}_{Sanitize(_types.GetType(id).Name)}";

  private string VTableStructCName(IrTypeId ifaceId) => $"pt_vt_{ifaceId.Index}";

  private string VTableGlobalCName(IrVTableId vtId) => $"pg_vt_{vtId.Index}";

  private string IfaceBoxCName(IrTypeId structId) => $"pt_ibox_{structId.Index}";

  private string FuncCName(IrFuncId id) {
    string name = _module.Functions[id.Index].Name;
    string prefix = name.Contains("::", StringComparison.Ordinal) ? "pm_" : "pf_";
    return $"{prefix}{id.Index}_{Sanitize(name)}";
  }

  private string GlobalCName(IrGlobalId id) =>
      $"pg_{id.Index}_{Sanitize(_module.Globals[id.Index].Name)}";

  private static string SlotCName(IrFunction fn, IrSlotId id) =>
      $"pl_{id.Index}_{Sanitize(fn.Slots[id.Index].Name)}";

  private static string ParamCName(IrFunction fn, int paramIndex) =>
      $"pl_p{paramIndex}_{Sanitize(fn.Parameters[paramIndex].Name)}";

  private static string TempCName(IrTempId id) => $"ptmp_{id.Index}";

  private static string BlockLabel(IrBlockId id) => $"bb_{id.Index}";

  private static string FieldCName(int idx, string name) => $"pfld_{idx}_{Sanitize(name)}";

  private static string IncFnName(IrTypeId id) => $"pino_inc_t{id.Index}";

  private static string DropFnName(IrTypeId id) => $"pino_drop_t{id.Index}";

  private static string EqFnName(IrTypeId id) => $"pino_eq_t{id.Index}";

  private static string HashFnName(IrTypeId id) => $"pino_hash_t{id.Index}";

  private string FormatterName(IrTypeId id, bool repr) {
    if (_formatterSet.Add((id, repr))) {
      _formatters.Add((id, repr));
    }
    return repr ? $"pino_repr_t{id.Index}" : $"pino_str_t{id.Index}";
  }

  private string StrFnName(IrTypeId id) => FormatterName(id, false);

  private string ReprFnName(IrTypeId id) => FormatterName(id, true);

  private static string Sanitize(string name) {
    if (string.IsNullOrEmpty(name)) {
      return "anon";
    }

    var sb = new StringBuilder(name.Length);
    foreach (char ch in name) {
      if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_') {
        sb.Append(ch);
      } else {
        sb.Append('_');
      }
    }

    if (sb.Length > 48) {
      sb.Length = 48;
    }

    return sb.ToString();
  }

  private string ZeroInitFor(IrTypeId id) {
    IrType t = _types.GetType(id);
    return t.Kind switch {
      IrTypeKind.Bool or IrTypeKind.Byte or IrTypeKind.Int or IrTypeKind.Rune or IrTypeKind.Enum => "0",
      IrTypeKind.Float => "0.0",
      IrTypeKind.Resource or IrTypeKind.Regex or IrTypeKind.Vector or IrTypeKind.Map or IrTypeKind.Set
          or IrTypeKind.Pool or IrTypeKind.Ptr or IrTypeKind.Cell or IrTypeKind.Env => "NULL",
      IrTypeKind.Union when t.IsRecursiveUnion => "NULL",
      _ => "{0}",
    };
  }

  private SourceText? ResolveFunctionSource(IrFunction fn) {
    if (fn.Source is not null) {
      return fn.Source;
    }

    if (fn.Name.StartsWith("__pino_init_", StringComparison.Ordinal)) {
      string mod = fn.Name["__pino_init_".Length..];
      if (_sourcesByModuleName.TryGetValue(mod, out SourceText? initSrc)) {
        return initSrc;
      }
    }

    int sep = fn.Name.IndexOf("::", StringComparison.Ordinal);
    if (sep > 0) {
      string prefix = fn.Name[..sep];
      if (_sourcesByModuleName.TryGetValue(prefix, out SourceText? modSrc)) {
        return modSrc;
      }
    }

    return _rootSource;
  }

  private static string FormatPinoLoc(SourceText? source, SourceSpan span) {
    if (source is not null && span.Start >= 0 && span.Length >= 0 && span.Start <= source.Length) {
      LinePosition lp = source.GetLineColumn(span.Start);
      string file = NormalizeDisplayPath(source.FilePath ?? "<input>");
      return string.Create(
          CultureInfo.InvariantCulture,
          $"PINO_LOC(\"{EscapeCString(file)}\", {lp.Line}, {lp.Column})");
    }

    return "PINO_LOC(\"<input>\", 0, 0)";
  }

  private void EmitLineDirectiveIfNeeded(SourceText? source, SourceSpan span, ref int lastLine, ref string? lastFile) {
    if (!_options.EmitLineDirectives || source is null || span == default) {
      return;
    }

    if (span.Start < 0 || span.Length < 0 || span.Start > source.Length) {
      return;
    }

    LinePosition lp = source.GetLineColumn(span.Start);
    string file = NormalizeDisplayPath(source.FilePath ?? "<input>");
    if (lp.Line == lastLine && string.Equals(file, lastFile, StringComparison.Ordinal)) {
      return;
    }

    lastLine = lp.Line;
    lastFile = file;
    _sb.Append("#line ").Append(lp.Line).Append(" \"").Append(EscapeCString(file)).Append("\"\n");
  }

  private static string NormalizeDisplayPath(string path) => path.Replace('\\', '/');

  private static string EscapeCString(string text) {
    byte[] bytes = s_utf8NoBom.GetBytes(text);
    var sb = new StringBuilder(bytes.Length + 8);
    AppendEscapedBytes(sb, bytes);
    return sb.ToString();
  }

  private void AppendCBytesLiteral(byte[] bytes) {
    _sb.Append('"');
    AppendEscapedBytes(_sb, bytes);
    _sb.Append('"');
  }

  private static void AppendEscapedBytes(StringBuilder sb, byte[] bytes) {
    for (int i = 0; i < bytes.Length; i++) {
      byte b = bytes[i];
      switch (b) {
        case (byte) '\\':
          sb.Append("\\\\");
          break;
        case (byte) '"':
          sb.Append("\\\"");
          break;
        case (byte) '\n':
          sb.Append("\\n");
          break;
        case (byte) '\r':
          sb.Append("\\r");
          break;
        case (byte) '\t':
          sb.Append("\\t");
          break;
        case (byte) '?' when i > 0 && bytes[i - 1] == (byte) '?':
          // Avoid C99 trigraphs (??=, ??/, etc.).
          sb.Append("\\?");
          break;
        default:
          if (b >= 0x20 && b < 0x7F) {
            sb.Append((char) b);
          } else {
            // Fixed 3-digit octal escape never consumes following hex digits.
            sb.Append('\\');
            sb.Append((char) ('0' + ((b >> 6) & 7)));
            sb.Append((char) ('0' + ((b >> 3) & 7)));
            sb.Append((char) ('0' + (b & 7)));
          }
          break;
      }
    }
  }

  private static string FormatCDoubleLiteral(double value) {
    if (double.IsNaN(value)) {
      return "(0.0 / 0.0)";
    }

    if (double.IsPositiveInfinity(value)) {
      return "(1.0 / 0.0)";
    }

    if (double.IsNegativeInfinity(value)) {
      return "(-1.0 / 0.0)";
    }

    if (value == 0.0) {
      return double.IsNegative(value) ? "(-0.0)" : "0.0";
    }

    string text = value.ToString("G17", CultureInfo.InvariantCulture);
    if (!text.Contains('.', StringComparison.Ordinal)
        && !text.Contains('e', StringComparison.Ordinal)
        && !text.Contains('E', StringComparison.Ordinal)) {
      text += ".0";
    }

    return text;
  }

  private static string FormatCInt64Literal(long value) =>
      value == long.MinValue
          ? "INT64_MIN"
          : string.Create(CultureInfo.InvariantCulture, $"{value}LL");

  private static string FormatPinoStringPoolExpr(IrModule module, int poolId) {
    int byteLen = s_utf8NoBom.GetByteCount(module.StringPool[poolId]);
    return string.Create(CultureInfo.InvariantCulture, $"PINO_STR_STATIC(pstr_{poolId}, {byteLen}LL)");
  }
}
