using System.Collections.Frozen;
using System.Collections.Immutable;

using Pino.Compiler.Lexing;
using Pino.Compiler.Syntax;

namespace Pino.Compiler.Checking;

/// <summary>
/// Deeply immutable well-known prelude symbols parsed from <see cref="PreludeSource"/>
/// together with global intrinsic <see cref="FunctionSymbol"/>s in the prelude scope.
/// </summary>
public sealed class PreludeSymbols {
  private static readonly Lazy<PreludeSymbols> s_instance = new(Build);

  public static PreludeSymbols Instance => s_instance.Value;

  private PreludeSymbols(
      Scope scope,
      TypeInterner declaredTypes,
      UnionSymbol optionUnion,
      UnionVariantSymbol optionSomeVariant,
      UnionVariantSymbol optionNoneVariant,
      UnionSymbol resultUnion,
      UnionVariantSymbol resultSuccessVariant,
      UnionVariantSymbol resultFailureVariant,
      UnionSymbol jsonUnion,
      UnionSymbol ioErrorUnion,
      UnionVariantSymbol ioErrorNotFoundVariant,
      UnionVariantSymbol ioErrorPermissionDeniedVariant,
      UnionVariantSymbol ioErrorAlreadyExistsVariant,
      UnionVariantSymbol ioErrorGremlinVariant,
      FrozenDictionary<string, FunctionSymbol> globalFunctions) {
    Scope = scope;
    DeclaredTypes = declaredTypes;
    OptionUnion = optionUnion;
    OptionSomeVariant = optionSomeVariant;
    OptionNoneVariant = optionNoneVariant;
    ResultUnion = resultUnion;
    ResultSuccessVariant = resultSuccessVariant;
    ResultFailureVariant = resultFailureVariant;
    JSONUnion = jsonUnion;
    IOErrorUnion = ioErrorUnion;
    IOErrorNotFoundVariant = ioErrorNotFoundVariant;
    IOErrorPermissionDeniedVariant = ioErrorPermissionDeniedVariant;
    IOErrorAlreadyExistsVariant = ioErrorAlreadyExistsVariant;
    IOErrorGremlinVariant = ioErrorGremlinVariant;
    GlobalFunctions = globalFunctions;
  }

  public Scope Scope { get; }

  internal TypeInterner DeclaredTypes { get; }

  public UnionSymbol OptionUnion { get; }

  public UnionVariantSymbol OptionSomeVariant { get; }

  public UnionVariantSymbol OptionNoneVariant { get; }

  public UnionSymbol ResultUnion { get; }

  public UnionVariantSymbol ResultSuccessVariant { get; }

  public UnionVariantSymbol ResultFailureVariant { get; }

  public UnionSymbol JSONUnion { get; }

  public StructSymbol ProcessResultStruct => DeclaredTypes.ProcessResult.Definition;

  public StructSymbol HTTPHeaderStruct => DeclaredTypes.HTTPHeader.Definition;

  public StructSymbol HTTPRequestStruct => DeclaredTypes.HTTPRequest.Definition;

  public StructSymbol HTTPResponseStruct => DeclaredTypes.HTTPResponse.Definition;

  public UnionSymbol IOErrorUnion { get; }

  public UnionVariantSymbol IOErrorNotFoundVariant { get; }

  public UnionVariantSymbol IOErrorPermissionDeniedVariant { get; }

  public UnionVariantSymbol IOErrorAlreadyExistsVariant { get; }

  public UnionVariantSymbol IOErrorGremlinVariant { get; }

  public FrozenDictionary<string, FunctionSymbol> GlobalFunctions { get; }

  private static PreludeSymbols Build() {
    ParseResult parsed = PreludeSource.Parsed;
    if (!parsed.Diagnostics.IsEmpty) {
      throw new InvalidOperationException(
          $"Embedded prelude failed to parse cleanly: {parsed.Diagnostics[0].Message}");
    }

    var scope = new Scope(ScopeKind.Prelude);
    var types = new TypeInterner(seed: null);
    var unionsByName = new Dictionary<string, UnionSymbol>(StringComparer.Ordinal);

    // Declare all nominal types before resolving any payload or field.
    foreach (SyntaxNode item in parsed.Root.Items) {
      if (item is UnionDeclarationSyntax unionSyntax) {
        UnionSymbol union = DeclareUnion(parsed.Lex, unionSyntax);
        unionsByName.Add(union.Name, union);
        scope.TryDeclareHoisted(union, out _);
      } else if (item is StructDeclarationSyntax st) {
        string name = parsed.Lex.GetText(st.NameToken).ToString();
        scope.TryDeclareHoisted(new StructSymbol(name, SymbolVisibility.Public, [], st.Id,
            st.NameToken.Span, PreludeSource.VirtualPath), out _);
      }
    }

    foreach (SyntaxNode item in parsed.Root.Items) {
      if (item is UnionDeclarationSyntax syntax) {
        BindVariants(parsed.Lex, syntax, unionsByName[parsed.Lex.GetText(syntax.NameToken).ToString()], scope, types);
      } else if (item is StructDeclarationSyntax st
          && scope.TryLookup(parsed.Lex.GetText(st.NameToken).ToString(), out Symbol? symbol)
          && symbol is StructSymbol owner) {
        var fields = ImmutableArray.CreateBuilder<FieldSymbol>();
        var members = new Scope(ScopeKind.StructMember, scope, owner);
        foreach (var field in st.Members.OfType<FieldDeclarationSyntax>()) {
          var member = new FieldSymbol(parsed.Lex.GetText(field.NameToken).ToString(),
              ResolvePreludeTypeSyntax(parsed.Lex, field.Type, [], scope, types),
              field.Visibility?.IsPub == true ? SymbolVisibility.Public : SymbolVisibility.Private,
              fields.Count, owner, field.Id, field.NameToken.Span, PreludeSource.VirtualPath,
              isMutable: field.MutKeyword is not null);
          fields.Add(member);
          members.TryDeclareHoisted(member, out _);
        }
        members.Freeze();
        owner.MemberScope = members;
        owner.AllFields = owner.Fields = fields.ToImmutable();
      }
    }

    UnionSymbol optionUnion = unionsByName["Option"];
    UnionSymbol resultUnion = unionsByName["Result"];
    UnionSymbol jsonUnion = unionsByName["JSON"];
    UnionSymbol ioErrorUnion = unionsByName["IOError"];

    StructType LookupStruct(string name) =>
        scope.TryLookup(name, out Symbol? symbol) && symbol is StructSymbol st
            ? types.GetStruct(st) : throw new InvalidOperationException($"Missing {name} in the prelude.");

    types.ProcessResult = LookupStruct("ProcessResult");
    types.HTTPHeader = LookupStruct("HTTPHeader");
    types.HTTPRequest = LookupStruct("HTTPRequest");
    types.HTTPResponse = LookupStruct("HTTPResponse");

    VirtualStdlibStub stub = VirtualStdlibStub.Instance;
    var globalFunctions = new Dictionary<string, FunctionSymbol>(StringComparer.Ordinal);

    foreach (IntrinsicDescriptor descriptor in StdlibCatalog.Globals.Values) {
      IntrinsicSignature primary = descriptor.Signatures[0];
      var parameters = ImmutableArray.CreateBuilder<ParameterSymbol>(primary.Parameters.Length);
      for (int i = 0; i < primary.Parameters.Length; i++) {
        IntrinsicParameter p = primary.Parameters[i];
        TypeSymbol paramType = ResolveStubParamType(p, unionsByName, types);
        parameters.Add(new ParameterSymbol(
            p.Name,
            paramType,
            i,
            hasDefault: false,
            declaringNodeId: -1,
            nameSpan: default,
            filePath: VirtualStdlibStub.VirtualPath));
      }

      TypeSymbol returnType = ResolveStubReturnType(primary.ReturnType, unionsByName, types);
      Text.SourceSpan nameSpan = stub.TryGetEntry(StdlibReceiverKind.Global, descriptor.Name, out VirtualStdlibEntry? entry)
          ? entry.NameSpan
          : default;

      var fnSymbol = new FunctionSymbol(
          descriptor.Name,
          SymbolVisibility.Public,
          typeParameters: [],
          parameters.MoveToImmutable(),
          returnType,
          ReturnInferenceState.Explicit,
          declaringNodeId: -1,
          nameSpan: nameSpan,
          filePath: VirtualStdlibStub.VirtualPath,
          containingSymbol: null,
          isPrelude: true,
          intrinsic: primary.Id);

      globalFunctions.Add(descriptor.Name, fnSymbol);
      scope.TryDeclareHoisted(fnSymbol, out _);
    }

    scope.Freeze();

    return new PreludeSymbols(
        scope,
        types,
        optionUnion,
        FindVariant(optionUnion, "Some"),
        FindVariant(optionUnion, "None"),
        resultUnion,
        FindVariant(resultUnion, "Success"),
        FindVariant(resultUnion, "Failure"),
        jsonUnion,
        ioErrorUnion,
        FindVariant(ioErrorUnion, "NotFound"),
        FindVariant(ioErrorUnion, "PermissionDenied"),
        FindVariant(ioErrorUnion, "AlreadyExists"),
        FindVariant(ioErrorUnion, "Gremlin"),
        globalFunctions.ToFrozenDictionary(StringComparer.Ordinal));
  }

  private static UnionSymbol DeclareUnion(LexResult lex, UnionDeclarationSyntax syntax) {
    string unionName = lex.GetText(syntax.NameToken).ToString();
    var typeParams = ImmutableArray.CreateBuilder<TypeParameterSymbol>();

    if (syntax.GenericDecorator is { } generic) {
      for (int i = 0; i < generic.Parameters.Length; i++) {
        GenericParameterSyntax gp = generic.Parameters[i];
        string gpName = lex.GetText(gp.NameToken).ToString();
        var tp = new TypeParameterSymbol(gpName, i, gp.Id, gp.NameToken.Span, PreludeSource.VirtualPath);
        typeParams.Add(tp);
      }
    }

    var union = new UnionSymbol(
        unionName,
        SymbolVisibility.Public,
        typeParams.ToImmutable(),
        usesNamedFields: false,
        syntax.Id,
        syntax.NameToken.Span,
        PreludeSource.VirtualPath,
        containingSymbol: null,
        isPrelude: true);

    foreach (TypeParameterSymbol tp in union.TypeParameters) {
      tp.Owner = union;
    }

    return union;
  }

  private static void BindVariants(LexResult lex, UnionDeclarationSyntax syntax, UnionSymbol union, Scope scope, TypeInterner types) {
    var typeParamMap = union.TypeParameters.ToDictionary(p => p.Name, StringComparer.Ordinal);
    var variants = ImmutableArray.CreateBuilder<UnionVariantSymbol>();
    int tag = 0;
    foreach (SyntaxNode node in syntax.Variants) {
      if (node is not UnionVariantSyntax variantSyntax) {
        continue;
      }

      string variantName = lex.GetText(variantSyntax.NameToken).ToString();
      var variant = new UnionVariantSymbol(
          variantName,
          tag++,
          union,
          variantSyntax.Id,
          variantSyntax.NameToken.Span,
          PreludeSource.VirtualPath);

      var fields = ImmutableArray.CreateBuilder<UnionVariantField>(variantSyntax.Fields.Length);
      for (int f = 0; f < variantSyntax.Fields.Length; f++) {
        UnionVariantFieldSyntax fieldSyntax = variantSyntax.Fields[f];
        TypeSymbol fieldType = ResolvePreludeTypeSyntax(lex, fieldSyntax.Type, typeParamMap, scope, types);
        fields.Add(new UnionVariantField(
            Name: null,
            fieldType,
            f,
            fieldSyntax.Id,
            fieldSyntax.Span));
      }

      variant.Fields = fields.MoveToImmutable();
      variants.Add(variant);
    }

    union.Variants = variants.ToImmutable();
  }

  private static TypeSymbol ResolvePreludeTypeSyntax(
      LexResult lex,
      TypeSyntax typeSyntax,
      Dictionary<string, TypeParameterSymbol> typeParams, Scope scope, TypeInterner types) {
    TypeSymbol Resolve(TypeSyntax syntax) => ResolvePreludeTypeSyntax(lex, syntax, typeParams, scope, types);
    if (typeSyntax is VectorTypeSyntax vector) {
      return types.GetVector(Resolve(vector.ElementType));
    }
    if (typeSyntax is MapTypeSyntax map) {
      return types.GetMap(Resolve(map.KeyType), Resolve(map.ValueType));
    }
    if (typeSyntax is NamedTypeSyntax named) {
      string name = lex.GetText(named.NameToken).ToString();
      if (typeParams.TryGetValue(name, out TypeParameterSymbol? tp)) {
        return tp.Type;
      }

      if (scope.TryLookup(name, out Symbol? symbol)) {
        return symbol switch {
          UnionSymbol union => types.GetUnion(union),
          StructSymbol st => types.GetStruct(st),
          _ => ErrorType.Instance,
        };
      }
      return name switch {
        "bool" => PrimitiveType.Bool,
        "int" => PrimitiveType.Int,
        "float" => PrimitiveType.Float,
        "byte" => PrimitiveType.Byte,
        "rune" => PrimitiveType.Rune,
        "string" => PrimitiveType.String,
        "regex" => PrimitiveType.Regex,
        "void" => VoidType.Instance,
        _ => ErrorType.Instance,
      };
    }

    return ErrorType.Instance;
  }

  private static UnionVariantSymbol FindVariant(UnionSymbol union, string name) {
    foreach (UnionVariantSymbol variant in union.Variants) {
      if (string.Equals(variant.Name, name, StringComparison.Ordinal)) {
        return variant;
      }
    }

    throw new InvalidOperationException($"Prelude union '{union.Name}' is missing variant '{name}'.");
  }

  private static TypeSymbol ResolveStubParamType(
      IntrinsicParameter parameter,
      Dictionary<string, UnionSymbol> unionsByName, TypeInterner types) =>
      parameter.Kind == IntrinsicParamKind.Fixed
          ? ResolveStubReturnType(parameter.TypeSpec, unionsByName, types)
          : ErrorType.Instance;

  private static TypeSymbol ResolveStubReturnType(
      StdlibTypeSpec spec,
      Dictionary<string, UnionSymbol> unionsByName, TypeInterner types) =>
      spec switch {
        StdlibTypeSpec.Primitive p => PrimitiveType.FromKind(p.Kind),
        StdlibTypeSpec.Resource r => r.Type,
        StdlibTypeSpec.Void => VoidType.Instance,
        StdlibTypeSpec.Never => NeverType.Instance,
        StdlibTypeSpec.IOError => types.GetUnion(unionsByName["IOError"], []),
        StdlibTypeSpec.JSON => types.GetUnion(unionsByName["JSON"], []),
        StdlibTypeSpec.PreludeStruct st => st.GetTypeSymbol(types),
        StdlibTypeSpec.Function fn => types.GetFunction(
            [.. fn.ParameterTypes.Select(p => new FunctionParameter(ResolveStubReturnType(p, unionsByName, types), IsMutable: false))],
            ResolveStubReturnType(fn.ReturnType, unionsByName, types)),
        StdlibTypeSpec.Option opt => types.GetUnion(
            unionsByName["Option"],
            [ResolveStubReturnType(opt.Element, unionsByName, types)]),
        StdlibTypeSpec.Result res => types.GetUnion(
            unionsByName["Result"],
            [
              ResolveStubReturnType(res.Success, unionsByName, types),
              ResolveStubReturnType(res.Failure, unionsByName, types),
            ]),
        StdlibTypeSpec.Vector vec => types.GetVector(
            ResolveStubReturnType(vec.Element, unionsByName, types)),
        _ => ErrorType.Instance,
      };
}
