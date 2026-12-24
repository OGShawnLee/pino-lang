using System.Collections.Immutable;
using System.Text;

using Pino.Compiler.Checking;
using Pino.Compiler.Lexing;
using Pino.Compiler.Syntax;
using Pino.Compiler.Text;

namespace Pino.Cli.Lsp;

internal sealed record LspCompletionItem(
    string Label,
    int Kind,
    string? Detail,
    string? Documentation,
    string SortText);

internal sealed record LspParameterInfo(string Label);

internal sealed record LspSignatureInfo(
    string Label,
    ImmutableArray<LspParameterInfo> Parameters,
    string? Documentation);

internal sealed record LspSignatureHelp(
    ImmutableArray<LspSignatureInfo> Signatures,
    int ActiveSignature,
    int ActiveParameter);

internal sealed record LspInlayHint(
    LspPosition Position,
    string Label,
    int Kind,
    bool PaddingLeft,
    bool PaddingRight);

/// <summary>
/// LSP 3.17 IntelliSense features: context-aware completions, signature help, and type inlay hints.
/// </summary>
internal static class LspIntelliSense {
  // LSP 3.17 CompletionItemKind values.
  private const int CompletionKindMethod = 2;
  private const int CompletionKindFunction = 3;
  private const int CompletionKindConstructor = 4;
  private const int CompletionKindField = 5;
  private const int CompletionKindVariable = 6;
  private const int CompletionKindInterface = 8;
  private const int CompletionKindModule = 9;
  private const int CompletionKindProperty = 10;
  private const int CompletionKindEnum = 13;
  private const int CompletionKindKeyword = 14;
  private const int CompletionKindEnumMember = 20;
  private const int CompletionKindConstant = 21;
  private const int CompletionKindStruct = 22;
  private const int CompletionKindTypeParameter = 25;

  // LSP 3.17 InlayHintKind values.
  private const int InlayHintKindType = 1;

  private static readonly string[] s_primitiveTypeKeywords = [
    "int", "float", "bool", "string", "byte", "rune", "regex",
    "void", "never", "any", "map", "set", "Pool", "Handle", "Option", "Result",
  ];

  private static readonly string[] s_languageKeywords = [
    "val", "var", "mut", "fn", "struct", "enum", "union", "interface",
    "if", "then", "else", "match", "when", "for", "in",
    "return", "break", "continue", "yield", "pub", "static",
    "module", "import", "from", "test", "true", "false",
    "and", "or", "not", "is", "assert",
  ];

  // ---------------------------------------------------------------------------
  // 1. Completions (textDocument/completion)
  // ---------------------------------------------------------------------------

  public static ImmutableArray<LspCompletionItem> GetCompletions(
      LspWorkspace workspace,
      string uri,
      int line,
      int character) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return [];
    }

    int offset = LspTextPositions.PositionToOffset(snapshot.Source, new LspPosition(line, character));
    if (IsInsideCommentOrPlainString(snapshot.ParseResult.Lex, offset)) {
      return [];
    }

    ImmutableArray<Token> tokens = snapshot.ParseResult.Lex.Tokens;
    (string prefix, int beforeIndex) = ExtractPrefixAndPrecedingToken(tokens, snapshot.Source, offset);

    var items = new List<LspCompletionItem>();
    if (beforeIndex >= 0) {
      Token beforeTok = tokens[beforeIndex];
      bool sameLine = snapshot.Source.GetLineColumn(beforeTok.Span.End).Line
          == snapshot.Source.GetLineColumn(offset).Line;

      if (sameLine && beforeTok.Kind == TokenKind.ColonColon) {
        CollectPathCompletions(snapshot, tokens, beforeIndex, items);
        return FilterAndSort(items, prefix);
      }

      if (sameLine && beforeTok.Kind == TokenKind.Colon
          && !IsNonMemberAccessColon(snapshot.ParseResult.Root, beforeTok.Span)) {
        CollectMemberCompletions(snapshot, tokens, beforeIndex, items);
        return FilterAndSort(items, prefix);
      }
    }

    CollectLexicalCompletions(snapshot, offset, items);
    return FilterAndSort(items, prefix);
  }

  private static void CollectMemberCompletions(
      LspDocumentSnapshot snapshot,
      ImmutableArray<Token> tokens,
      int colonIndex,
      List<LspCompletionItem> items) {
    TypeSymbol? receiverType = ResolveMemberReceiverType(snapshot, tokens, colonIndex);
    if (receiverType is null || receiverType.IsError) {
      return;
    }

    switch (receiverType) {
      case StructType st:
        AddStructMemberCompletions(snapshot, st, items);
        break;

      case InterfaceType iface:
        AddInterfaceMemberCompletions(iface, items);
        break;

      case TypeParameterType { Symbol.Constraint: { } constraint }:
        AddInterfaceMemberCompletions(constraint, items);
        break;

      case TupleType tuple:
        foreach (TupleField field in tuple.Fields) {
          items.Add(new LspCompletionItem(
              field.Label,
              CompletionKindField,
              field.Type.DisplayName,
              null,
              "0_" + field.Label));
        }
        break;

      default:
        AddStdlibMemberCompletions(receiverType, items);
        break;
    }
  }

  private static void AddStructMemberCompletions(
      LspDocumentSnapshot snapshot,
      StructType structType,
      List<LspCompletionItem> items) {
    StructSymbol def = structType.Definition;
    bool sameModule = IsInSameModule(snapshot, def);
    bool isTestFile = FileSystemModuleSource.Instance.IsTestFile(snapshot.FilePath);
    var seen = new HashSet<string>(StringComparer.Ordinal);

    foreach (FieldSymbol field in def.AllFields) {
      if (!IsVisible(field.Visibility, sameModule, isTestFile) || !seen.Add(field.Name)) {
        continue;
      }

      string typeName = FormatSubstitutedType(field.Type, def.TypeParameters, structType.TypeArguments);
      string detail = field.IsMutable ? $"mut {typeName}" : typeName;
      items.Add(new LspCompletionItem(
          field.Name,
          CompletionKindField,
          detail,
          null,
          "0_" + field.Name));
    }

    foreach (MethodSymbol method in def.Methods) {
      if (method.IsStatic || !IsVisible(method.Visibility, sameModule, isTestFile) || !seen.Add(method.Name)) {
        continue;
      }

      string detail = FormatMethodDetail(method, def.TypeParameters, structType.TypeArguments);
      items.Add(new LspCompletionItem(
          method.Name,
          CompletionKindMethod,
          detail,
          null,
          "1_" + method.Name));
    }
  }

  private static void AddInterfaceMemberCompletions(
      InterfaceType ifaceType,
      List<LspCompletionItem> items) {
    InterfaceSymbol def = ifaceType.Definition;
    var seen = new HashSet<string>(StringComparer.Ordinal);

    foreach (InterfaceProperty prop in def.Properties) {
      if (!seen.Add(prop.Name)) {
        continue;
      }

      string typeName = FormatSubstitutedType(prop.Type, def.TypeParameters, ifaceType.TypeArguments);
      string detail = prop.IsMutable ? $"mut {typeName}" : typeName;
      items.Add(new LspCompletionItem(
          prop.Name,
          CompletionKindProperty,
          detail,
          null,
          "0_" + prop.Name));
    }

    foreach (MethodSymbol method in def.Methods) {
      if (!seen.Add(method.Name)) {
        continue;
      }

      string detail = FormatMethodDetail(method, def.TypeParameters, ifaceType.TypeArguments);
      items.Add(new LspCompletionItem(
          method.Name,
          CompletionKindMethod,
          detail,
          null,
          "1_" + method.Name));
    }
  }

  private static void AddStdlibMemberCompletions(TypeSymbol receiverType, List<LspCompletionItem> items) {
    var table = receiverType switch {
      PrimitiveType { Kind: PrimitiveKind.String } => StdlibCatalog.StringMembers,
      PrimitiveType { Kind: PrimitiveKind.Regex } => StdlibCatalog.RegexMembers,
      VectorType => StdlibCatalog.VectorMembers,
      MapType => StdlibCatalog.MapMembers,
      SetType => StdlibCatalog.SetMembers,
      PoolType => StdlibCatalog.PoolMembers,
      _ => null,
    };

    if (table is null) {
      return;
    }

    foreach (IntrinsicDescriptor desc in table.Values) {
      string[] receiverArgs = LspFeatures.GetReceiverTypeArgNames(receiverType, desc.Receiver);
      int kind = desc.IsProperty ? CompletionKindProperty : CompletionKindMethod;
      string detail = desc.IsProperty
          ? desc.Signatures[0].ReturnType.Format(receiverArgs, [])
          : FormatIntrinsicSummary(desc, receiverArgs);
      string bucket = desc.IsProperty ? "0_" : "1_";
      items.Add(new LspCompletionItem(
          desc.Name,
          kind,
          detail,
          desc.Documentation,
          bucket + desc.Name));
    }
  }

  private static void CollectPathCompletions(
      LspDocumentSnapshot snapshot,
      ImmutableArray<Token> tokens,
      int colonColonIndex,
      List<LspCompletionItem> items) {
    Symbol? qualifier = ResolvePathQualifierSymbol(snapshot, tokens, colonColonIndex);
    if (qualifier is null || qualifier is ErrorSymbol) {
      return;
    }

    switch (qualifier) {
      case ModuleSymbol mod: {
          bool sameModule = ReferenceEquals(mod, snapshot.SemanticModel.Module);
          bool isTestFile = FileSystemModuleSource.Instance.IsTestFile(snapshot.FilePath);
          var seen = new HashSet<string>(StringComparer.Ordinal);

          foreach (Symbol export in mod.Exports.Values) {
            if (seen.Add(export.Name)) {
              items.Add(CreateSymbolCompletionItem(export, "0_"));
            }
          }

          foreach (Symbol decl in mod.Declarations) {
            if (!seen.Contains(decl.Name) && IsVisible(decl.Visibility, sameModule, isTestFile)) {
              seen.Add(decl.Name);
              items.Add(CreateSymbolCompletionItem(decl, "0_"));
            }
          }
          break;
        }

      case EnumSymbol en:
        foreach (EnumMemberSymbol member in en.Members) {
          items.Add(new LspCompletionItem(
              member.Name,
              CompletionKindEnumMember,
              $"{en.Name}::{member.Name}",
              null,
              "0_" + member.Name));
        }
        break;

      case UnionSymbol union:
        foreach (UnionVariantSymbol variant in union.Variants) {
          int kind = variant.Fields.IsEmpty ? CompletionKindEnumMember : CompletionKindConstructor;
          string payload = variant.Fields.IsEmpty ? string.Empty : LspFeatures.FormatUnionVariantFields(variant.Fields);
          items.Add(new LspCompletionItem(
              variant.Name,
              kind,
              $"{union.Name}::{variant.Name}{payload}",
              null,
              "0_" + variant.Name));
        }
        break;

      case StructSymbol st: {
          bool sameModule = IsInSameModule(snapshot, st);
          bool isTestFile = FileSystemModuleSource.Instance.IsTestFile(snapshot.FilePath);
          foreach (MethodSymbol method in st.Methods) {
            if (method.IsStatic && IsVisible(method.Visibility, sameModule, isTestFile)) {
              items.Add(new LspCompletionItem(
                  method.Name,
                  CompletionKindMethod,
                  FormatMethodDetail(method, [], []),
                  null,
                  "0_" + method.Name));
            }
          }
          break;
        }
    }
  }

  private static void CollectLexicalCompletions(
      LspDocumentSnapshot snapshot,
      int offset,
      List<LspCompletionItem> items) {
    Scope? enclosing = FindEnclosingScope(snapshot, offset);
    var seen = new HashSet<string>(StringComparer.Ordinal);

    for (Scope? scope = enclosing; scope is not null; scope = scope.Parent) {
      foreach (Symbol sym in scope.DeclaredSymbols.Values) {
        if (sym is ErrorSymbol) {
          continue;
        }

        // Skip non-hoisted local variables declared strictly after the cursor in the same file.
        if (sym is LocalSymbol { Kind: LocalKind.Variable }
            && scope.Kind is ScopeKind.Block or ScopeKind.Function or ScopeKind.Method or ScopeKind.Lambda or ScopeKind.Loop or ScopeKind.MatchArm
            && IsSameFile(sym.FilePath, snapshot.FilePath)
            && sym.NameSpan.Start > offset) {
          continue;
        }

        if (!seen.Add(sym.Name)) {
          continue;
        }

        string bucket = sym switch {
          LocalSymbol or ParameterSymbol => "0_",
          FunctionSymbol { IsPrelude: true } => "3_",
          FunctionSymbol or MethodSymbol or FieldSymbol => "1_",
          _ => "2_",
        };
        items.Add(CreateSymbolCompletionItem(sym, bucket));
      }
    }

    // Ensure imported module names (including case-mismatched module aliases) are offered.
    foreach (SyntaxNode item in snapshot.ParseResult.Root.Items) {
      if (item is ImportStatementSyntax imp && !LspFeatures.IsMissing(imp.ModuleToken)) {
        string modName = LspFeatures.TokenText(imp.ModuleToken, snapshot.Source);
        if (seen.Add(modName)) {
          items.Add(new LspCompletionItem(
              modName,
              CompletionKindModule,
              $"module {modName}",
              null,
              "2_" + modName));
        }
      }
    }

    // Ensure all prelude builtins from StdlibCatalog are present.
    foreach (IntrinsicDescriptor global in StdlibCatalog.Globals.Values) {
      if (seen.Add(global.Name)) {
        items.Add(new LspCompletionItem(
            global.Name,
            CompletionKindFunction,
            FormatIntrinsicSummary(global, []),
            global.Documentation,
            "3_" + global.Name));
      }
    }

    foreach (string typeKw in s_primitiveTypeKeywords) {
      if (seen.Add(typeKw)) {
        items.Add(new LspCompletionItem(
            typeKw,
            CompletionKindKeyword,
            "type",
            null,
            "4_" + typeKw));
      }
    }

    foreach (string kw in s_languageKeywords) {
      if (seen.Add(kw)) {
        items.Add(new LspCompletionItem(
            kw,
            CompletionKindKeyword,
            "keyword",
            null,
            "4_" + kw));
      }
    }
  }

  private static LspCompletionItem CreateSymbolCompletionItem(Symbol symbol, string sortPrefix) {
    switch (symbol) {
      case LocalSymbol local: {
          int kind = local.IsReassignable || local.IsMutable ? CompletionKindVariable : CompletionKindConstant;
          string prefix = local.IsReassignable ? "var" : (local.IsMutable ? "val mut" : "val");
          return new LspCompletionItem(
              local.Name,
              kind,
              $"{prefix} {local.Type.DisplayName}",
              null,
              sortPrefix + local.Name);
        }

      case ParameterSymbol param: {
          string detail = param.IsMutable ? $"mut {param.Type.DisplayName}" : param.Type.DisplayName;
          return new LspCompletionItem(
              param.Name,
              CompletionKindVariable,
              detail,
              null,
              sortPrefix + param.Name);
        }

      case FunctionSymbol fn: {
          if (fn.IsPrelude && StdlibCatalog.TryGetGlobal(fn.Name, out IntrinsicDescriptor? desc)) {
            return new LspCompletionItem(
                fn.Name,
                CompletionKindFunction,
                FormatIntrinsicSummary(desc, []),
                desc.Documentation,
                sortPrefix + fn.Name);
          }

          var sb = new StringBuilder();
          sb.Append("fn ");
          sb.Append(fn.Name);
          LspFeatures.AppendParameters(sb, fn.Parameters);
          sb.Append(' ');
          sb.Append(fn.ReturnType.DisplayName);
          return new LspCompletionItem(
              fn.Name,
              CompletionKindFunction,
              sb.ToString(),
              null,
              sortPrefix + fn.Name);
        }

      case MethodSymbol method:
        return new LspCompletionItem(
            method.Name,
            CompletionKindMethod,
            FormatMethodDetail(method, [], []),
            null,
            sortPrefix + method.Name);

      case FieldSymbol field: {
          string detail = field.IsMutable ? $"mut {field.Type.DisplayName}" : field.Type.DisplayName;
          return new LspCompletionItem(
              field.Name,
              CompletionKindField,
              detail,
              null,
              sortPrefix + field.Name);
        }

      case StructSymbol s:
        return new LspCompletionItem(s.Name, CompletionKindStruct, $"struct {s.Name}", null, sortPrefix + s.Name);

      case EnumSymbol e:
        return new LspCompletionItem(e.Name, CompletionKindEnum, $"enum {e.Name}", null, sortPrefix + e.Name);

      case UnionSymbol u:
        return new LspCompletionItem(u.Name, CompletionKindEnum, $"union {u.Name}", null, sortPrefix + u.Name);

      case InterfaceSymbol i:
        return new LspCompletionItem(i.Name, CompletionKindInterface, $"interface {i.Name}", null, sortPrefix + i.Name);

      case ModuleSymbol m:
        return new LspCompletionItem(m.Name, CompletionKindModule, $"module {m.Name}", null, sortPrefix + m.Name);

      case TypeParameterSymbol tp:
        return new LspCompletionItem(tp.Name, CompletionKindTypeParameter, "type parameter", null, sortPrefix + tp.Name);

      default:
        return new LspCompletionItem(symbol.Name, CompletionKindVariable, null, null, sortPrefix + symbol.Name);
    }
  }

  private static ImmutableArray<LspCompletionItem> FilterAndSort(List<LspCompletionItem> items, string prefix) {
    IEnumerable<LspCompletionItem> filtered = string.IsNullOrEmpty(prefix)
        ? items
        : items.Where(i => i.Label.StartsWith(prefix, StringComparison.OrdinalIgnoreCase));

    return filtered
        .OrderBy(static i => i.SortText, StringComparer.Ordinal)
        .ThenBy(static i => i.Label, StringComparer.Ordinal)
        .ToImmutableArray();
  }

  // ---------------------------------------------------------------------------
  // 2. Signature Help (textDocument/signatureHelp)
  // ---------------------------------------------------------------------------

  public static LspSignatureHelp? GetSignatureHelp(
      LspWorkspace workspace,
      string uri,
      int line,
      int character) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return null;
    }

    int offset = LspTextPositions.PositionToOffset(snapshot.Source, new LspPosition(line, character));
    ImmutableArray<Token> tokens = snapshot.ParseResult.Lex.Tokens;

    if (!TryFindEnclosingCallParen(snapshot.ParseResult.Root, tokens, offset, out int openParenIndex, out int commaCount)) {
      return null;
    }

    return ResolveCallSignatureHelp(snapshot, tokens, openParenIndex, commaCount);
  }

  private static bool TryFindEnclosingCallParen(
      CompilationUnitSyntax root,
      ImmutableArray<Token> tokens,
      int offset,
      out int openParenIndex,
      out int commaCount) {
    openParenIndex = -1;
    commaCount = 0;

    // Find the last token whose start is strictly before `offset`.
    int startIndex = -1;
    for (int i = 0; i < tokens.Length; i++) {
      Token tok = tokens[i];
      if (tok.Kind == TokenKind.EOF) {
        break;
      }

      if (tok.Span.Start < offset) {
        startIndex = i;
      } else {
        break;
      }
    }

    if (startIndex < 0) {
      return false;
    }

    int parenDepth = 0;
    int bracketDepth = 0;
    int braceDepth = 0;
    int commasAtCurrentLevel = 0;

    for (int i = startIndex; i >= 0; i--) {
      Token tok = tokens[i];
      switch (tok.Kind) {
        case TokenKind.CloseParen:
          parenDepth++;
          break;

        case TokenKind.OpenParen:
          if (parenDepth > 0) {
            parenDepth--;
          } else if (bracketDepth == 0 && braceDepth == 0) {
            if (IsCallOpenParen(root, tokens, i)) {
              openParenIndex = i;
              commaCount = commasAtCurrentLevel;
              return true;
            }

            // Grouping paren or tuple literal `@(...)` — ignore its inner commas and keep scanning outward.
            commasAtCurrentLevel = 0;
          }
          break;

        case TokenKind.CloseBracket:
          bracketDepth++;
          break;

        case TokenKind.OpenBracket:
          if (bracketDepth > 0) {
            bracketDepth--;
          } else {
            return false;
          }
          break;

        case TokenKind.CloseBrace:
          braceDepth++;
          break;

        case TokenKind.OpenBrace:
          if (braceDepth > 0) {
            braceDepth--;
          } else {
            return false;
          }
          break;

        case TokenKind.Comma:
          if (parenDepth == 0 && bracketDepth == 0 && braceDepth == 0) {
            commasAtCurrentLevel++;
          }
          break;

        // Statement-starting keywords cannot appear directly inside a call argument list (outside `{ ... }`).
        case TokenKind.ValKeyword
            or TokenKind.VarKeyword
            or TokenKind.StructKeyword
            or TokenKind.EnumKeyword
            or TokenKind.UnionKeyword
            or TokenKind.InterfaceKeyword
            or TokenKind.ForKeyword
            or TokenKind.ReturnKeyword
            or TokenKind.BreakKeyword
            or TokenKind.ContinueKeyword
            or TokenKind.YieldKeyword
            or TokenKind.ModuleKeyword
            or TokenKind.ImportKeyword
            or TokenKind.FromKeyword
            or TokenKind.TestKeyword
            or TokenKind.AssertKeyword:
          if (parenDepth == 0 && bracketDepth == 0 && braceDepth == 0) {
            return false;
          }
          break;
      }
    }

    return false;
  }

  private static bool IsCallOpenParen(CompilationUnitSyntax root, ImmutableArray<Token> tokens, int openParenIndex) {
    if (openParenIndex <= 0) {
      return false;
    }

    Token prev = tokens[openParenIndex - 1];
    if (prev.Kind is not (TokenKind.Identifier or TokenKind.CloseBracket or TokenKind.CloseParen)) {
      return false;
    }

    // Reject declaration parameter lists (`fn foo(`, `mut fn bar(`, `Variant(`, etc.).
    SourceSpan openSpan = tokens[openParenIndex].Span;
    SyntaxNode? owner = FindDeepestNodeContainingSpan(root, openSpan);
    if (owner is FunctionDeclarationSyntax or MethodDeclarationSyntax or InterfaceMethodSyntax
        or UnionVariantSyntax or LambdaExpressionSyntax or FunctionTypeSyntax
        or ParenthesizedExpressionSyntax or TupleLiteralExpressionSyntax
        or TupleTypeSyntax or TupleDestructuringStatementSyntax or AssertStatementSyntax) {
      return false;
    }

    // Also guard against unparsed declaration headers (`fn name(`) when parser fell back to error nodes.
    if (openParenIndex >= 2 && tokens[openParenIndex - 2].Kind == TokenKind.FnKeyword) {
      return false;
    }

    return true;
  }

  private static LspSignatureHelp? ResolveCallSignatureHelp(
      LspDocumentSnapshot snapshot,
      ImmutableArray<Token> tokens,
      int openParenIndex,
      int commaCount) {
    SemanticModel model = snapshot.SemanticModel;
    SourceSpan openSpan = tokens[openParenIndex].Span;

    // 1. Try AST CallExpressionSyntax directly when parsed.
    CallExpressionSyntax? callNode = FindCallByOpenParen(snapshot.ParseResult.Root, openSpan);
    if (callNode is not null) {
      CallResolution? resolution = model.GetCallResolution(callNode);
      if (resolution is not null) {
        LspSignatureHelp? fromResolution = BuildSignatureHelpFromResolution(callNode, resolution, model, commaCount);
        if (fromResolution is not null) {
          return fromResolution;
        }
      }

      // Even if CallResolution is absent (e.g. wrong/incomplete args), inspect the callee syntax.
      LspSignatureHelp? fromCallee = BuildSignatureHelpFromCallee(snapshot, callNode.Callee, commaCount);
      if (fromCallee is not null) {
        return fromCallee;
      }
    }

    // 2. Token-based fallback for unclosed / error-recovered calls.
    int calleeEndIndex = openParenIndex - 1;
    if (calleeEndIndex >= 0 && tokens[calleeEndIndex].Kind == TokenKind.CloseBracket) {
      int matchingOpen = FindMatchingOpenBracket(tokens, calleeEndIndex);
      if (matchingOpen > 0) {
        calleeEndIndex = matchingOpen - 1;
      }
    }

    if (calleeEndIndex < 0 || tokens[calleeEndIndex].Kind != TokenKind.Identifier) {
      return null;
    }

    string calleeName = LspFeatures.TokenText(tokens[calleeEndIndex], snapshot.Source);

    // `receiver:method(`
    if (calleeEndIndex >= 2 && tokens[calleeEndIndex - 1].Kind == TokenKind.Colon) {
      TypeSymbol? receiverType = ResolveMemberReceiverType(snapshot, tokens, calleeEndIndex - 1);
      if (receiverType is not null && !receiverType.IsError) {
        return BuildMemberCallSignatureHelp(receiverType, calleeName, resolvedIntrinsic: null, commaCount);
      }

      return null;
    }

    // `Qualifier::member(`
    if (calleeEndIndex >= 2 && tokens[calleeEndIndex - 1].Kind == TokenKind.ColonColon) {
      Symbol? qualifier = ResolvePathQualifierSymbol(snapshot, tokens, calleeEndIndex - 1);
      if (qualifier is not null) {
        return BuildStaticCallSignatureHelp(qualifier, calleeName, commaCount);
      }

      return null;
    }

    // Bare identifier `foo(`
    Scope? scope = FindEnclosingScope(snapshot, tokens[calleeEndIndex].Span.Start);
    if (scope is not null && scope.TryLookup(calleeName, out Symbol? sym)) {
      return BuildSymbolSignatureHelp(sym, ownerTypeParams: [], ownerTypeArgs: [], resolvedIntrinsic: null, commaCount);
    }

    if (StdlibCatalog.TryGetGlobal(calleeName, out IntrinsicDescriptor? globalDesc)) {
      return BuildIntrinsicSignatureHelp(globalDesc, receiverType: null, resolvedId: null, commaCount);
    }

    return null;
  }

  private static LspSignatureHelp? BuildSignatureHelpFromResolution(
      CallExpressionSyntax callNode,
      CallResolution resolution,
      SemanticModel model,
      int commaCount) {
    if (resolution.TargetSymbol is not null) {
      (ImmutableArray<TypeParameterSymbol> ownerParams, ImmutableArray<TypeSymbol> ownerArgs) =
          GetCallOwnerTypeArgs(callNode, model);
      return BuildSymbolSignatureHelp(
          resolution.TargetSymbol,
          ownerParams,
          ownerArgs,
          resolution.Intrinsic,
          commaCount);
    }

    if (resolution.Kind == CallKind.Intrinsic
        && resolution.Intrinsic is { } intrId
        && StdlibCatalog.TryGetById(intrId, out IntrinsicDescriptor? desc, out _)) {
      TypeSymbol? receiverType = callNode.Callee is MemberAccessExpressionSyntax mem
          ? model.GetType(mem.Target)
          : null;
      return BuildIntrinsicSignatureHelp(desc, receiverType, intrId, commaCount);
    }

    if (model.GetType(callNode.Callee) is FunctionType fnType) {
      return BuildFunctionTypeSignatureHelp(fnType, commaCount);
    }

    return null;
  }

  private static LspSignatureHelp? BuildSignatureHelpFromCallee(
      LspDocumentSnapshot snapshot,
      ExpressionSyntax callee,
      int commaCount) {
    SemanticModel model = snapshot.SemanticModel;

    switch (callee) {
      case IdentifierExpressionSyntax id: {
          Symbol? sym = model.GetReferencedSymbol(id);
          if (sym is not null && sym is not ErrorSymbol) {
            return BuildSymbolSignatureHelp(sym, [], [], null, commaCount);
          }

          if (!LspFeatures.IsMissing(id.IdentifierToken)) {
            string name = LspFeatures.TokenText(id.IdentifierToken, snapshot.Source);
            if (StdlibCatalog.TryGetGlobal(name, out IntrinsicDescriptor? desc)) {
              return BuildIntrinsicSignatureHelp(desc, receiverType: null, resolvedId: null, commaCount);
            }
          }

          return null;
        }

      case MemberAccessExpressionSyntax mem when !LspFeatures.IsMissing(mem.MemberToken): {
          TypeSymbol? receiverType = model.GetType(mem.Target);
          Symbol? sym = model.GetReferencedSymbol(mem);
          if (sym is not null && sym is not ErrorSymbol) {
            (ImmutableArray<TypeParameterSymbol> ownerParams, ImmutableArray<TypeSymbol> ownerArgs) =
                ExtractOwnerTypeArgs(receiverType);
            return BuildSymbolSignatureHelp(sym, ownerParams, ownerArgs, null, commaCount);
          }

          if (receiverType is not null && !receiverType.IsError) {
            string memberName = LspFeatures.TokenText(mem.MemberToken, snapshot.Source);
            return BuildMemberCallSignatureHelp(receiverType, memberName, resolvedIntrinsic: null, commaCount);
          }

          return null;
        }

      case StaticAccessExpressionSyntax stat when !LspFeatures.IsMissing(stat.MemberToken): {
          Symbol? sym = model.GetReferencedSymbol(stat);
          if (sym is not null && sym is not ErrorSymbol) {
            return BuildSymbolSignatureHelp(sym, [], [], null, commaCount);
          }

          Symbol? targetSym = model.GetReferencedSymbol(stat.Target);
          if (targetSym is not null && targetSym is not ErrorSymbol) {
            string memberName = LspFeatures.TokenText(stat.MemberToken, snapshot.Source);
            return BuildStaticCallSignatureHelp(targetSym, memberName, commaCount);
          }

          return null;
        }

      default:
        return model.GetType(callee) is FunctionType fnType
            ? BuildFunctionTypeSignatureHelp(fnType, commaCount)
            : null;
    }
  }

  private static LspSignatureHelp? BuildMemberCallSignatureHelp(
      TypeSymbol receiverType,
      string memberName,
      IntrinsicId? resolvedIntrinsic,
      int commaCount) {
    switch (receiverType) {
      case StructType st:
        foreach (MethodSymbol m in st.Definition.Methods) {
          if (!m.IsStatic && string.Equals(m.Name, memberName, StringComparison.Ordinal)) {
            return BuildSymbolSignatureHelp(m, st.Definition.TypeParameters, st.TypeArguments, resolvedIntrinsic, commaCount);
          }
        }

        foreach (FieldSymbol f in st.Definition.AllFields) {
          if (string.Equals(f.Name, memberName, StringComparison.Ordinal) && f.Type is FunctionType fnType) {
            return BuildFunctionTypeSignatureHelp(fnType, commaCount);
          }
        }
        return null;

      case InterfaceType iface:
        foreach (MethodSymbol m in iface.Definition.Methods) {
          if (string.Equals(m.Name, memberName, StringComparison.Ordinal)) {
            return BuildSymbolSignatureHelp(m, iface.Definition.TypeParameters, iface.TypeArguments, resolvedIntrinsic, commaCount);
          }
        }
        return null;

      case TypeParameterType { Symbol.Constraint: { } constraint }:
        return BuildMemberCallSignatureHelp(constraint, memberName, resolvedIntrinsic, commaCount);

      default:
        if (StdlibCatalog.TryGetMember(receiverType, memberName, out IntrinsicDescriptor? desc) && !desc.IsProperty) {
          return BuildIntrinsicSignatureHelp(desc, receiverType, resolvedIntrinsic, commaCount);
        }
        return null;
    }
  }

  private static LspSignatureHelp? BuildStaticCallSignatureHelp(
      Symbol qualifier,
      string memberName,
      int commaCount) {
    switch (qualifier) {
      case ModuleSymbol mod: {
          Symbol? target = mod.TryGetExport(memberName, out Symbol? exp)
              ? exp
              : mod.Declarations.FirstOrDefault(d => string.Equals(d.Name, memberName, StringComparison.Ordinal));
          return target is not null
              ? BuildSymbolSignatureHelp(target, [], [], null, commaCount)
              : null;
        }

      case StructSymbol st:
        foreach (MethodSymbol m in st.Methods) {
          if (m.IsStatic && string.Equals(m.Name, memberName, StringComparison.Ordinal)) {
            return BuildSymbolSignatureHelp(m, [], [], null, commaCount);
          }
        }
        return null;

      case UnionSymbol union:
        foreach (UnionVariantSymbol v in union.Variants) {
          if (string.Equals(v.Name, memberName, StringComparison.Ordinal)) {
            return BuildSymbolSignatureHelp(v, [], [], null, commaCount);
          }
        }
        return null;

      default:
        return null;
    }
  }

  private static LspSignatureHelp? BuildSymbolSignatureHelp(
      Symbol symbol,
      ImmutableArray<TypeParameterSymbol> ownerTypeParams,
      ImmutableArray<TypeSymbol> ownerTypeArgs,
      IntrinsicId? resolvedIntrinsic,
      int commaCount) {
    switch (symbol) {
      case FunctionSymbol fn when fn.IsPrelude && StdlibCatalog.TryGetGlobal(fn.Name, out IntrinsicDescriptor? desc):
        return BuildIntrinsicSignatureHelp(desc, receiverType: null, resolvedIntrinsic ?? fn.Intrinsic, commaCount);

      case FunctionSymbol fn: {
          (string label, ImmutableArray<LspParameterInfo> paramInfos) =
              FormatCallableForSignatureHelp("fn " + fn.Name, fn.Parameters, fn.ReturnType, [], []);
          int activeParam = ClampActiveParameter(commaCount, paramInfos.Length, isVariadic: false);
          return new LspSignatureHelp([new LspSignatureInfo(label, paramInfos, null)], 0, activeParam);
        }

      case MethodSymbol method: {
          string prefix = (method.IsStatic ? "static " : string.Empty)
              + (method.IsMutating ? "mut " : string.Empty)
              + "fn " + method.Name;
          (string label, ImmutableArray<LspParameterInfo> paramInfos) =
              FormatCallableForSignatureHelp(prefix, method.Parameters, method.ReturnType, ownerTypeParams, ownerTypeArgs);
          int activeParam = ClampActiveParameter(commaCount, paramInfos.Length, isVariadic: false);
          return new LspSignatureHelp([new LspSignatureInfo(label, paramInfos, null)], 0, activeParam);
        }

      case UnionVariantSymbol variant: {
          var paramInfos = ImmutableArray.CreateBuilder<LspParameterInfo>(variant.Fields.Length);
          var sb = new StringBuilder();
          sb.Append(variant.ContainingUnion.Name).Append("::").Append(variant.Name).Append('(');
          for (int i = 0; i < variant.Fields.Length; i++) {
            if (i > 0) {
              sb.Append(", ");
            }

            UnionVariantField f = variant.Fields[i];
            string pLabel = string.IsNullOrEmpty(f.Name)
                ? f.Type.DisplayName
                : $"{f.Name} {f.Type.DisplayName}";
            sb.Append(pLabel);
            paramInfos.Add(new LspParameterInfo(pLabel));
          }

          sb.Append(')');
          int activeParam = ClampActiveParameter(commaCount, paramInfos.Count, isVariadic: false);
          return new LspSignatureHelp([new LspSignatureInfo(sb.ToString(), paramInfos.ToImmutable(), null)], 0, activeParam);
        }

      case LocalSymbol { Type: FunctionType localFn }:
        return BuildFunctionTypeSignatureHelp(localFn, commaCount);

      case ParameterSymbol { Type: FunctionType paramFn }:
        return BuildFunctionTypeSignatureHelp(paramFn, commaCount);

      case FieldSymbol { Type: FunctionType fieldFn }:
        return BuildFunctionTypeSignatureHelp(fieldFn, commaCount);

      default:
        return null;
    }
  }

  private static LspSignatureHelp BuildIntrinsicSignatureHelp(
      IntrinsicDescriptor desc,
      TypeSymbol? receiverType,
      IntrinsicId? resolvedId,
      int commaCount) {
    string[] receiverArgs = LspFeatures.GetReceiverTypeArgNames(receiverType, desc.Receiver);
    var sigs = ImmutableArray.CreateBuilder<LspSignatureInfo>(desc.Signatures.Length);
    int activeSig = 0;
    bool matchedResolved = false;

    for (int sIdx = 0; sIdx < desc.Signatures.Length; sIdx++) {
      IntrinsicSignature sig = desc.Signatures[sIdx];
      string label = LspFeatures.FormatIntrinsicSignature(desc, sig, receiverArgs);
      var paramInfos = ImmutableArray.CreateBuilder<LspParameterInfo>(sig.Parameters.Length);
      foreach (IntrinsicParameter p in sig.Parameters) {
        string prefix = p.IsVariadic ? "..." : string.Empty;
        string pType = p.TypeSpec.Format(receiverArgs, sig.MethodTypeParameterNames);
        paramInfos.Add(new LspParameterInfo($"{prefix}{p.Name} {pType}"));
      }

      sigs.Add(new LspSignatureInfo(label, paramInfos.ToImmutable(), desc.Documentation));

      if (resolvedId is { } rid && sig.Id == rid) {
        activeSig = sIdx;
        matchedResolved = true;
      } else if (!matchedResolved) {
        bool acceptsCommaCount = sig.Parameters.Any(static p => p.IsVariadic)
            || (commaCount < sig.Parameters.Length);
        if (acceptsCommaCount && sIdx > 0 && desc.Signatures[activeSig].Parameters.Length <= commaCount) {
          activeSig = sIdx;
        }
      }
    }

    IntrinsicSignature chosen = desc.Signatures[activeSig];
    bool isVariadic = chosen.Parameters.Length > 0 && chosen.Parameters[^1].IsVariadic;
    int activeParam = ClampActiveParameter(commaCount, chosen.Parameters.Length, isVariadic);
    return new LspSignatureHelp(sigs.ToImmutable(), activeSig, activeParam);
  }

  private static LspSignatureHelp BuildFunctionTypeSignatureHelp(FunctionType fnType, int commaCount) {
    var paramInfos = ImmutableArray.CreateBuilder<LspParameterInfo>(fnType.Parameters.Length);
    var sb = new StringBuilder("fn (");
    for (int i = 0; i < fnType.Parameters.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      FunctionParameter p = fnType.Parameters[i];
      string pLabel = p.IsMutable ? $"mut {p.Type.DisplayName}" : p.Type.DisplayName;
      sb.Append(pLabel);
      paramInfos.Add(new LspParameterInfo(pLabel));
    }

    sb.Append(") -> ").Append(fnType.ReturnType.DisplayName);
    int activeParam = ClampActiveParameter(commaCount, paramInfos.Count, isVariadic: false);
    return new LspSignatureHelp([new LspSignatureInfo(sb.ToString(), paramInfos.ToImmutable(), null)], 0, activeParam);
  }

  private static (string Label, ImmutableArray<LspParameterInfo> Parameters) FormatCallableForSignatureHelp(
      string headerPrefix,
      ImmutableArray<ParameterSymbol> parameters,
      TypeSymbol returnType,
      ImmutableArray<TypeParameterSymbol> ownerTypeParams,
      ImmutableArray<TypeSymbol> ownerTypeArgs) {
    var paramInfos = ImmutableArray.CreateBuilder<LspParameterInfo>(parameters.Length);
    var sb = new StringBuilder(headerPrefix);
    sb.Append('(');
    for (int i = 0; i < parameters.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      ParameterSymbol p = parameters[i];
      string pType = FormatSubstitutedType(p.Type, ownerTypeParams, ownerTypeArgs);
      string pLabel = p.IsMutable ? $"mut {p.Name} {pType}" : $"{p.Name} {pType}";
      sb.Append(pLabel);
      paramInfos.Add(new LspParameterInfo(pLabel));
    }

    sb.Append(") ");
    sb.Append(FormatSubstitutedType(returnType, ownerTypeParams, ownerTypeArgs));
    return (sb.ToString(), paramInfos.ToImmutable());
  }

  private static int ClampActiveParameter(int commaCount, int paramCount, bool isVariadic) {
    if (paramCount <= 0) {
      return 0;
    }

    if (isVariadic) {
      return Math.Min(Math.Max(0, commaCount), paramCount - 1);
    }

    return Math.Clamp(commaCount, 0, paramCount - 1);
  }

  // ---------------------------------------------------------------------------
  // 3. Type Inlay Hints (textDocument/inlayHint)
  // ---------------------------------------------------------------------------

  public static ImmutableArray<LspInlayHint> GetInlayHints(
      LspWorkspace workspace,
      string uri,
      LspRange requestedRange) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return [];
    }

    SourceText source = snapshot.Source;
    SemanticModel model = snapshot.SemanticModel;
    int rangeStart = LspTextPositions.PositionToOffset(source, requestedRange.Start);
    int rangeEnd = LspTextPositions.PositionToOffset(source, requestedRange.End);
    if (rangeEnd < rangeStart) {
      return [];
    }

    var hints = ImmutableArray.CreateBuilder<LspInlayHint>();
    CollectInlayHintsRecursive(snapshot.ParseResult.Root, source, model, requestedRange, rangeStart, rangeEnd, hints);
    return hints.ToImmutable();
  }

  private static void CollectInlayHintsRecursive(
      SyntaxNode node,
      SourceText source,
      SemanticModel model,
      LspRange requestedRange,
      int rangeStart,
      int rangeEnd,
      ImmutableArray<LspInlayHint>.Builder hints) {
    if (node.Span.End < rangeStart || node.Span.Start > rangeEnd) {
      return;
    }

    switch (node) {
      case VariableDeclarationSyntax varDecl
          when varDecl.Type is null && !LspFeatures.IsMissing(varDecl.NameToken): {
          TypeSymbol? inferredType = (model.GetDeclaredSymbol(varDecl) as LocalSymbol)?.Type
              ?? model.GetType(varDecl);
          if (IsHintableType(inferredType)) {
            LspPosition pos = LspTextPositions.SpanToRange(source, varDecl.NameToken.Span).End;
            if (IsPositionInRange(pos, requestedRange)) {
              hints.Add(new LspInlayHint(
                  pos,
                  $": {inferredType!.DisplayName}",
                  InlayHintKindType,
                  PaddingLeft: false,
                  PaddingRight: false));
            }
          }
          break;
        }

      case ForStatementSyntax { Header: ForInHeaderSyntax forIn } forStmt: {
          LoopInfo? loopInfo = model.GetLoopInfo(forStmt);
          if (loopInfo is not null) {
            TryAddLoopBindingHint(forIn.FirstBindingToken, loopInfo.FirstBinding, source, requestedRange, hints);
            if (forIn.SecondBindingToken is { } secondTok) {
              TryAddLoopBindingHint(secondTok, loopInfo.SecondBinding, source, requestedRange, hints);
            }
          }
          break;
        }
    }

    foreach (SyntaxElement child in node.GetChildren()) {
      if (child.IsNode) {
        CollectInlayHintsRecursive(child.AsNode(), source, model, requestedRange, rangeStart, rangeEnd, hints);
      }
    }
  }

  private static void TryAddLoopBindingHint(
      Token bindingToken,
      LocalSymbol? bindingSymbol,
      SourceText source,
      LspRange requestedRange,
      ImmutableArray<LspInlayHint>.Builder hints) {
    if (LspFeatures.IsMissing(bindingToken) || bindingSymbol is null || !IsHintableType(bindingSymbol.Type)) {
      return;
    }

    LspPosition pos = LspTextPositions.SpanToRange(source, bindingToken.Span).End;
    if (IsPositionInRange(pos, requestedRange)) {
      hints.Add(new LspInlayHint(
          pos,
          $": {bindingSymbol.Type.DisplayName}",
          InlayHintKindType,
          PaddingLeft: false,
          PaddingRight: false));
    }
  }

  private static bool IsHintableType(TypeSymbol? type) =>
      type is not null && !type.IsError && !type.IsVoid && !type.IsNever && !type.ContainsError;

  private static bool IsPositionInRange(LspPosition pos, LspRange range) =>
      LspTextPositions.Compare(pos, range.Start) >= 0
      && LspTextPositions.Compare(pos, range.End) <= 0;

  // ---------------------------------------------------------------------------
  // Shared Context Resolution Helpers
  // ---------------------------------------------------------------------------

  private static bool IsInsideCommentOrPlainString(LexResult lex, int offset) {
    // 1. Check comment trivia: inside `# ...` (after `#`, up to end of comment).
    ImmutableArray<Trivia> trivia = lex.Trivia;
    int lo = 0;
    int hi = trivia.Length - 1;
    while (lo <= hi) {
      int mid = lo + ((hi - lo) / 2);
      Trivia t = trivia[mid];
      if (offset <= t.Span.Start) {
        hi = mid - 1;
      } else if (offset > t.Span.End) {
        lo = mid + 1;
      } else {
        if (t.Kind == TriviaKind.Comment) {
          return true;
        }

        break;
      }
    }

    // 2. Check plain string literal tokens (still allowing interpolation expressions `$x` / `${expr}`).
    ImmutableArray<Token> tokens = lex.Tokens;
    for (int i = 0; i < tokens.Length; i++) {
      Token tok = tokens[i];
      if (tok.Kind == TokenKind.EOF) {
        break;
      }

      if (tok.Span.Start > offset) {
        break;
      }

      if (tok.Kind == TokenKind.StringPart && tok.Span.Start <= offset && offset <= tok.Span.End) {
        return true;
      }

      // Empty string `""` with cursor right between the quotes.
      if (tok.Kind == TokenKind.StringStart
          && offset == tok.Span.End
          && i + 1 < tokens.Length
          && tokens[i + 1].Kind == TokenKind.StringEnd) {
        return true;
      }

      if (tok.Kind == TokenKind.RuneLiteral && tok.Span.Start < offset && offset < tok.Span.End) {
        return true;
      }
    }

    return false;
  }

  private static (string Prefix, int BeforeIndex) ExtractPrefixAndPrecedingToken(
      ImmutableArray<Token> tokens,
      SourceText source,
      int offset) {
    int prevIndex = -1;
    for (int i = 0; i < tokens.Length; i++) {
      Token tok = tokens[i];
      if (tok.Kind == TokenKind.EOF) {
        break;
      }

      if (tok.Span.Start < offset) {
        prevIndex = i;
      } else {
        break;
      }
    }

    if (prevIndex < 0) {
      return (string.Empty, -1);
    }

    Token prev = tokens[prevIndex];
    if (prev.Span.Start < offset && offset <= prev.Span.End && IsWordToken(prev, source)) {
      string prefix = source.Text.Substring(prev.Span.Start, offset - prev.Span.Start);
      return (prefix, prevIndex - 1);
    }

    return (string.Empty, prevIndex);
  }

  private static bool IsWordToken(Token token, SourceText source) {
    if (token.Span.Length == 0 || token.Span.Start >= source.Length) {
      return false;
    }

    char first = source.Text[token.Span.Start];
    return char.IsLetter(first) || first == '_';
  }

  private static bool IsNonMemberAccessColon(CompilationUnitSyntax root, SourceSpan colonSpan) {
    SyntaxNode? node = FindDeepestNodeContainingSpan(root, colonSpan);
    return node is StructFieldInitSyntax or TupleFieldSyntax or VectorPropertySyntax or LabelBindingPatternSyntax;
  }

  private static TypeSymbol? ResolveMemberReceiverType(
      LspDocumentSnapshot snapshot,
      ImmutableArray<Token> tokens,
      int colonIndex) {
    if (colonIndex <= 0) {
      return null;
    }

    SemanticModel model = snapshot.SemanticModel;
    SourceSpan colonSpan = tokens[colonIndex].Span;
    Token receiverEndToken = tokens[colonIndex - 1];

    // 1. Direct AST lookup: MemberAccessExpressionSyntax whose ColonToken matches.
    MemberAccessExpressionSyntax? memberAccess = FindMemberAccessByColon(snapshot.ParseResult.Root, colonSpan);
    if (memberAccess is not null) {
      TypeSymbol? t = model.GetType(memberAccess.Target);
      if (t is not null && !t.IsError) {
        return t;
      }

      if (model.GetReferencedSymbol(memberAccess.Target) is { } targetSym) {
        TypeSymbol? fromSym = GetSymbolValueType(targetSym);
        if (fromSym is not null && !fromSym.IsError) {
          return fromSym;
        }
      }
    }

    // 2. Find expression ending right before `:` (excluding any node covering `:`).
    ExpressionSyntax? exprBefore = FindLargestExpressionEndingAt(snapshot.ParseResult.Root, receiverEndToken.Span.End, colonSpan.Start);
    if (exprBefore is not null) {
      TypeSymbol? t = model.GetType(exprBefore);
      if (t is not null && !t.IsError) {
        return t;
      }

      if (model.GetReferencedSymbol(exprBefore) is { } refSym) {
        TypeSymbol? fromSym = GetSymbolValueType(refSym);
        if (fromSym is not null && !fromSym.IsError) {
          return fromSym;
        }
      }
    }

    // 3. Scope lookup fallback for error-recovered incomplete `ident:`.
    if (receiverEndToken.Kind == TokenKind.Identifier) {
      string name = LspFeatures.TokenText(receiverEndToken, snapshot.Source);
      Scope? scope = FindEnclosingScope(snapshot, receiverEndToken.Span.Start);
      if (scope is not null && scope.TryLookup(name, out Symbol? sym)) {
        return GetSymbolValueType(sym);
      }
    }

    if (receiverEndToken.Kind == TokenKind.StringEnd) {
      return PrimitiveType.String;
    }

    return null;
  }

  private static Symbol? ResolvePathQualifierSymbol(
      LspDocumentSnapshot snapshot,
      ImmutableArray<Token> tokens,
      int colonColonIndex) {
    if (colonColonIndex <= 0) {
      return null;
    }

    SemanticModel model = snapshot.SemanticModel;
    SourceSpan colonColonSpan = tokens[colonColonIndex].Span;

    // 1. AST lookup on StaticAccessExpressionSyntax.
    StaticAccessExpressionSyntax? staticAccess = FindStaticAccessByColonColon(snapshot.ParseResult.Root, colonColonSpan);
    if (staticAccess is not null) {
      Symbol? sym = model.GetReferencedSymbol(staticAccess.Target);
      if (sym is not null && sym is not ErrorSymbol) {
        return sym;
      }
    }

    // 2. Token-based lookup (handles `Type::`, `Type[int]::`, `Mod::` even when incomplete).
    int qualIndex = colonColonIndex - 1;
    if (tokens[qualIndex].Kind == TokenKind.CloseBracket) {
      int openBracket = FindMatchingOpenBracket(tokens, qualIndex);
      if (openBracket > 0) {
        qualIndex = openBracket - 1;
      }
    }

    if (qualIndex < 0 || tokens[qualIndex].Kind != TokenKind.Identifier) {
      return null;
    }

    string qualName = LspFeatures.TokenText(tokens[qualIndex], snapshot.Source);

    // Check explicit `import <qualName>` first so module aliases work even if `module` casing differs.
    foreach (SyntaxNode item in snapshot.ParseResult.Root.Items) {
      if (item is ImportStatementSyntax imp
          && !LspFeatures.IsMissing(imp.ModuleToken)
          && string.Equals(LspFeatures.TokenText(imp.ModuleToken, snapshot.Source), qualName, StringComparison.Ordinal)
          && model.GetReferencedSymbol(imp) is ModuleSymbol importedMod) {
        return importedMod;
      }
    }

    Scope? scope = FindEnclosingScope(snapshot, tokens[qualIndex].Span.Start);
    if (scope is not null && scope.TryLookup(qualName, out Symbol? found)) {
      return found;
    }

    foreach (ModuleSymbol mod in snapshot.Compilation.Modules.Values) {
      if (string.Equals(mod.Name, qualName, StringComparison.Ordinal)) {
        return mod;
      }
    }

    return null;
  }

  private static Scope? FindEnclosingScope(LspDocumentSnapshot snapshot, int offset) {
    SemanticModel model = snapshot.SemanticModel;
    List<SyntaxNode> chain = FindNodeChainAtOffset(snapshot.ParseResult.Root, offset);
    for (int i = chain.Count - 1; i >= 0; i--) {
      if (model.GetScope(chain[i]) is { } scope) {
        return scope;
      }
    }

    return model.GetScope(snapshot.ParseResult.Root);
  }

  private static List<SyntaxNode> FindNodeChainAtOffset(SyntaxNode root, int offset) {
    var chain = new List<SyntaxNode>(8);
    SyntaxNode? current = root;

    while (current is not null) {
      chain.Add(current);
      SyntaxNode? next = null;
      foreach (SyntaxElement elem in current.GetChildren()) {
        if (!elem.IsNode) {
          continue;
        }

        SyntaxNode child = elem.AsNode();
        if (child.IsMissing || child.Span.Length == 0) {
          continue;
        }

        if (child.Span.Start <= offset && offset <= child.Span.End) {
          next = child;
          break;
        }
      }

      current = next;
    }

    return chain;
  }

  private static SyntaxNode? FindDeepestNodeContainingSpan(SyntaxNode root, SourceSpan span) {
    SyntaxNode? current = root;
    while (current is not null) {
      SyntaxNode? next = null;
      foreach (SyntaxElement elem in current.GetChildren()) {
        if (!elem.IsNode) {
          continue;
        }

        SyntaxNode child = elem.AsNode();
        if (child.IsMissing || child.Span.Length == 0) {
          continue;
        }

        if (child.Span.Start <= span.Start && span.End <= child.Span.End) {
          next = child;
          break;
        }
      }

      if (next is null) {
        return current;
      }

      current = next;
    }

    return null;
  }

  private static MemberAccessExpressionSyntax? FindMemberAccessByColon(SyntaxNode root, SourceSpan colonSpan) {
    var stack = new Stack<SyntaxNode>();
    stack.Push(root);
    while (stack.Count > 0) {
      SyntaxNode current = stack.Pop();
      if (current.Span.End < colonSpan.Start || current.Span.Start > colonSpan.End) {
        continue;
      }

      if (current is MemberAccessExpressionSyntax mem && mem.ColonToken.Span == colonSpan) {
        return mem;
      }

      foreach (SyntaxElement child in current.GetChildren()) {
        if (child.IsNode) {
          stack.Push(child.AsNode());
        }
      }
    }

    return null;
  }

  private static StaticAccessExpressionSyntax? FindStaticAccessByColonColon(SyntaxNode root, SourceSpan colonColonSpan) {
    var stack = new Stack<SyntaxNode>();
    stack.Push(root);
    while (stack.Count > 0) {
      SyntaxNode current = stack.Pop();
      if (current.Span.End < colonColonSpan.Start || current.Span.Start > colonColonSpan.End) {
        continue;
      }

      if (current is StaticAccessExpressionSyntax stat && stat.ColonColonToken.Span == colonColonSpan) {
        return stat;
      }

      foreach (SyntaxElement child in current.GetChildren()) {
        if (child.IsNode) {
          stack.Push(child.AsNode());
        }
      }
    }

    return null;
  }

  private static CallExpressionSyntax? FindCallByOpenParen(SyntaxNode root, SourceSpan openParenSpan) {
    var stack = new Stack<SyntaxNode>();
    stack.Push(root);
    while (stack.Count > 0) {
      SyntaxNode current = stack.Pop();
      if (current.Span.End < openParenSpan.Start || current.Span.Start > openParenSpan.End) {
        continue;
      }

      if (current is CallExpressionSyntax call && call.OpenParenToken.Span == openParenSpan) {
        return call;
      }

      foreach (SyntaxElement child in current.GetChildren()) {
        if (child.IsNode) {
          stack.Push(child.AsNode());
        }
      }
    }

    return null;
  }

  private static ExpressionSyntax? FindLargestExpressionEndingAt(SyntaxNode root, int endOffset, int maxExclusive) {
    ExpressionSyntax? best = null;
    var stack = new Stack<SyntaxNode>();
    stack.Push(root);
    while (stack.Count > 0) {
      SyntaxNode current = stack.Pop();
      if (current.Span.End < endOffset || current.Span.Start >= endOffset) {
        continue;
      }

      if (current is ExpressionSyntax expr && expr.Span.End == endOffset && expr.Span.End <= maxExclusive) {
        if (best is null || expr.Span.Length > best.Span.Length) {
          best = expr;
        }
      }

      foreach (SyntaxElement child in current.GetChildren()) {
        if (child.IsNode) {
          stack.Push(child.AsNode());
        }
      }
    }

    return best;
  }

  private static int FindMatchingOpenBracket(ImmutableArray<Token> tokens, int closeBracketIndex) {
    int depth = 0;
    for (int i = closeBracketIndex; i >= 0; i--) {
      if (tokens[i].Kind == TokenKind.CloseBracket) {
        depth++;
      } else if (tokens[i].Kind == TokenKind.OpenBracket) {
        depth--;
        if (depth == 0) {
          return i;
        }
      }
    }

    return -1;
  }

  private static TypeSymbol? GetSymbolValueType(Symbol symbol) => symbol switch {
    LocalSymbol local => local.Type,
    ParameterSymbol param => param.Type,
    FieldSymbol field => field.Type,
    _ => null,
  };

  private static (ImmutableArray<TypeParameterSymbol> Params, ImmutableArray<TypeSymbol> Args) GetCallOwnerTypeArgs(
      CallExpressionSyntax callNode,
      SemanticModel model) {
    if (callNode.Callee is MemberAccessExpressionSyntax mem) {
      return ExtractOwnerTypeArgs(model.GetType(mem.Target));
    }

    return ([], []);
  }

  private static (ImmutableArray<TypeParameterSymbol> Params, ImmutableArray<TypeSymbol> Args) ExtractOwnerTypeArgs(
      TypeSymbol? receiverType) => receiverType switch {
        StructType st => (st.Definition.TypeParameters, st.TypeArguments),
        InterfaceType iface => (iface.Definition.TypeParameters, iface.TypeArguments),
        TypeParameterType { Symbol.Constraint: { } constraint } => (constraint.Definition.TypeParameters, constraint.TypeArguments),
        _ => ([], []),
      };

  private static bool IsInSameModule(LspDocumentSnapshot snapshot, Symbol symbol) =>
      ReferenceEquals(symbol.ContainingSymbol, snapshot.SemanticModel.Module)
      || IsSameFile(symbol.FilePath, snapshot.FilePath);

  private static bool IsSameFile(string? a, string? b) {
    if (string.IsNullOrEmpty(a) || string.IsNullOrEmpty(b)) {
      return false;
    }

    StringComparison cmp = OperatingSystem.IsWindows()
        ? StringComparison.OrdinalIgnoreCase
        : StringComparison.Ordinal;
    return string.Equals(LspWorkspace.NormalizePathKey(a), LspWorkspace.NormalizePathKey(b), cmp);
  }

  private static bool IsVisible(SymbolVisibility visibility, bool sameModule, bool isTestFile) =>
      sameModule
      || visibility == SymbolVisibility.Public
      || (visibility == SymbolVisibility.Testable && isTestFile);

  private static string FormatIntrinsicSummary(IntrinsicDescriptor desc, string[] receiverArgs) =>
      LspFeatures.FormatIntrinsicSignature(desc, desc.Signatures[0], receiverArgs);

  private static string FormatMethodDetail(
      MethodSymbol method,
      ImmutableArray<TypeParameterSymbol> ownerTypeParams,
      ImmutableArray<TypeSymbol> ownerTypeArgs) {
    var sb = new StringBuilder();
    if (method.IsStatic) {
      sb.Append("static ");
    }

    if (method.IsMutating) {
      sb.Append("mut ");
    }

    sb.Append("fn ");
    sb.Append(method.Name);
    sb.Append('(');
    for (int i = 0; i < method.Parameters.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      ParameterSymbol p = method.Parameters[i];
      if (p.IsMutable) {
        sb.Append("mut ");
      }

      sb.Append(p.Name).Append(' ').Append(FormatSubstitutedType(p.Type, ownerTypeParams, ownerTypeArgs));
    }

    sb.Append(") ");
    sb.Append(FormatSubstitutedType(method.ReturnType, ownerTypeParams, ownerTypeArgs));
    return sb.ToString();
  }

  private static string FormatSubstitutedType(
      TypeSymbol type,
      ImmutableArray<TypeParameterSymbol> typeParams,
      ImmutableArray<TypeSymbol> typeArgs) {
    if (typeParams.IsDefaultOrEmpty || typeArgs.IsDefaultOrEmpty || typeParams.Length != typeArgs.Length) {
      return type.DisplayName;
    }

    switch (type) {
      case TypeParameterType tp:
        for (int i = 0; i < typeParams.Length; i++) {
          if (ReferenceEquals(typeParams[i], tp.Symbol)) {
            return typeArgs[i].DisplayName;
          }
        }
        return tp.DisplayName;

      case VectorType v:
        return $"[]{FormatSubstitutedType(v.ElementType, typeParams, typeArgs)}";

      case MapType m:
        return $"map[{FormatSubstitutedType(m.KeyType, typeParams, typeArgs)}, {FormatSubstitutedType(m.ValueType, typeParams, typeArgs)}]";

      case SetType s:
        return $"set[{FormatSubstitutedType(s.ElementType, typeParams, typeArgs)}]";

      case PoolType p:
        return $"Pool[{FormatSubstitutedType(p.ElementType, typeParams, typeArgs)}]";

      case HandleType h:
        return $"Handle[{FormatSubstitutedType(h.ElementType, typeParams, typeArgs)}]";

      case StructType st when !st.TypeArguments.IsEmpty:
        return $"{st.Definition.Name}[{string.Join(", ", st.TypeArguments.Select(a => FormatSubstitutedType(a, typeParams, typeArgs)))}]";

      case UnionType ut when !ut.TypeArguments.IsEmpty:
        return $"{ut.Definition.Name}[{string.Join(", ", ut.TypeArguments.Select(a => FormatSubstitutedType(a, typeParams, typeArgs)))}]";

      case InterfaceType it when !it.TypeArguments.IsEmpty:
        return $"{it.Definition.Name}[{string.Join(", ", it.TypeArguments.Select(a => FormatSubstitutedType(a, typeParams, typeArgs)))}]";

      case FunctionType fn:
        return $"fn ({string.Join(", ", fn.Parameters.Select(p => p.IsMutable ? "mut " + FormatSubstitutedType(p.Type, typeParams, typeArgs) : FormatSubstitutedType(p.Type, typeParams, typeArgs)))}) -> {FormatSubstitutedType(fn.ReturnType, typeParams, typeArgs)}";

      default:
        return type.DisplayName;
    }
  }
}
