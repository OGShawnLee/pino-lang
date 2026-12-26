using System.Collections.Immutable;
using System.Text;

using Pino.Compiler.Checking;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.Formatting;
using Pino.Compiler.Lexing;
using Pino.Compiler.Syntax;
using Pino.Compiler.Text;

namespace Pino.Cli.Lsp;

internal readonly record struct LspLocation(string Uri, LspRange Range);

internal sealed record LspDiagnostic(
    LspRange Range,
    int Severity,
    string Code,
    string Source,
    string Message);

internal sealed record LspHover(string Markdown, LspRange? Range);

internal sealed record LspDocumentSymbol(
    string Name,
    string? Detail,
    int Kind,
    LspRange Range,
    LspRange SelectionRange,
    ImmutableArray<LspDocumentSymbol> Children);

/// <summary>
/// Core LSP 3.17 language features (diagnostics, hover, go-to-definition, document symbols)
/// plus shared cursor-to-syntax/symbol resolution reused by downstream features (Ticket 125).
/// </summary>
internal static class LspFeatures {
  // LSP 3.17 SymbolKind values.
  private const int SymbolKindModule = 2;
  private const int SymbolKindMethod = 6;
  private const int SymbolKindProperty = 7;
  private const int SymbolKindField = 8;
  private const int SymbolKindEnum = 10;
  private const int SymbolKindInterface = 11;
  private const int SymbolKindFunction = 12;
  private const int SymbolKindVariable = 13;
  private const int SymbolKindConstant = 14;
  private const int SymbolKindEnumMember = 22;
  private const int SymbolKindStruct = 23;

  // ---------------------------------------------------------------------------
  // 1. Live Diagnostics
  // ---------------------------------------------------------------------------

  public static LspTextEdit? GetFormattingEdit(LspWorkspace workspace, string uri) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return null;
    }

    string original = snapshot.Source.Text;
    string formatted = PinoFormatter.Format(snapshot.Source);
    if (string.Equals(original, formatted, StringComparison.Ordinal)) {
      return null;
    }

    LspRange fullRange = LspTextPositions.SpanToRange(snapshot.Source, new SourceSpan(0, original.Length));
    return new LspTextEdit(fullRange, formatted);
  }

  public static ImmutableArray<LspDiagnostic> GetDiagnostics(LspDocumentSnapshot snapshot) {
    // SemanticModel.Diagnostics already merges lexer, parser, and checker diagnostics
    // for the root document in deterministic source order.
    var seen = new HashSet<(string Code, SourceSpan Span, string Message)>();
    var builder = ImmutableArray.CreateBuilder<LspDiagnostic>(snapshot.SemanticModel.Diagnostics.Length);

    foreach (Diagnostic diag in snapshot.SemanticModel.Diagnostics) {
      if (!seen.Add((diag.Code, diag.Span, diag.Message))) {
        continue;
      }

      string message = string.IsNullOrWhiteSpace(diag.Help)
          ? diag.Message
          : $"{diag.Message}\nHint: {diag.Help}";

      int severity = diag.Severity switch {
        DiagnosticSeverity.Error => 1,
        DiagnosticSeverity.Warning => 2,
        DiagnosticSeverity.Info => 3,
        DiagnosticSeverity.Hint => 4,
        _ => 1,
      };

      builder.Add(new LspDiagnostic(
          LspTextPositions.SpanToRange(snapshot.Source, diag.Span),
          severity,
          diag.Code,
          "pino",
          message));
    }

    return builder.ToImmutable();
  }

  // ---------------------------------------------------------------------------
  // 2. Hover
  // ---------------------------------------------------------------------------

  public static LspHover? GetHover(LspWorkspace workspace, string uri, int line, int character) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return null;
    }

    CursorTarget? target = ResolveCursor(snapshot, new LspPosition(line, character));
    if (target is null) {
      return null;
    }

    string? markdown = FormatHoverMarkdown(target);
    if (string.IsNullOrEmpty(markdown)) {
      return null;
    }

    LspRange range = LspTextPositions.SpanToRange(snapshot.Source, target.HighlightSpan);
    return new LspHover(markdown, range);
  }

  // ---------------------------------------------------------------------------
  // 3. Go-to-Definition
  // ---------------------------------------------------------------------------

  public static LspLocation? GetDefinition(LspWorkspace workspace, string uri, int line, int character) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return null;
    }

    CursorTarget? target = ResolveCursor(snapshot, new LspPosition(line, character));
    if (target is null) {
      return null;
    }

    if (target.InterfaceProperty is { } ifaceProp) {
      string? ifaceFile = ifaceProp.Owner.FilePath;
      if (string.IsNullOrEmpty(ifaceFile)
          || !workspace.TryGetSourceText(ifaceFile, snapshot.Compilation, out SourceText? ifaceSource)
          || ifaceSource is null) {
        return null;
      }

      return new LspLocation(
          workspace.GetUriForPath(ifaceFile),
          LspTextPositions.SpanToRange(ifaceSource, ifaceProp.Property.NameSpan));
    }

    Symbol? symbol = target.Symbol;
    if (symbol is null || symbol is ErrorSymbol || string.IsNullOrEmpty(symbol.FilePath)) {
      return null;
    }

    if (!workspace.TryGetSourceText(symbol.FilePath, snapshot.Compilation, out SourceText? targetSource)
        || targetSource is null) {
      return null;
    }

    SourceSpan targetSpan = symbol is ModuleSymbol modSym
        ? FindModuleTargetSpan(modSym, snapshot.Compilation, targetSource)
        : symbol.NameSpan;

    string targetUri = workspace.GetUriForPath(symbol.FilePath);
    LspRange targetRange = LspTextPositions.SpanToRange(targetSource, targetSpan);
    return new LspLocation(targetUri, targetRange);
  }

  private static SourceSpan FindModuleTargetSpan(
      ModuleSymbol moduleSymbol,
      Compilation compilation,
      SourceText targetSource) {
    foreach (SemanticModel model in compilation.SemanticModels) {
      if (!ReferenceEquals(model.Module, moduleSymbol)) {
        continue;
      }

      foreach (SyntaxNode item in model.Tree.Root.Items) {
        if (item is ModuleDeclarationSyntax modDecl && !IsMissing(modDecl.NameToken)) {
          return modDecl.NameToken.Span;
        }
      }

      break;
    }

    _ = targetSource;
    return new SourceSpan(0, 0);
  }

  // ---------------------------------------------------------------------------
  // 4. Document Symbols
  // ---------------------------------------------------------------------------

  public static ImmutableArray<LspDocumentSymbol> GetDocumentSymbols(LspWorkspace workspace, string uri) {
    LspDocumentSnapshot? snapshot = workspace.GetSnapshot(uri);
    if (snapshot is null) {
      return [];
    }

    SourceText source = snapshot.Source;
    SemanticModel model = snapshot.SemanticModel;
    var symbols = ImmutableArray.CreateBuilder<LspDocumentSymbol>();

    foreach (SyntaxNode item in snapshot.ParseResult.Root.Items) {
      LspDocumentSymbol? sym = BuildDocumentSymbol(item, source, model);
      if (sym is not null) {
        symbols.Add(sym);
      }
    }

    return symbols.ToImmutable();
  }

  private static LspDocumentSymbol? BuildDocumentSymbol(SyntaxNode node, SourceText source, SemanticModel model) {
    switch (node) {
      case ModuleDeclarationSyntax modDecl: {
          if (IsMissing(modDecl.NameToken)) {
            return null;
          }

          string name = TokenText(modDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          LspRange range = LspTextPositions.SpanToRange(source, modDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, modDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, "module", SymbolKindModule, range, selection, []);
        }

      case FunctionDeclarationSyntax fnDecl: {
          if (IsMissing(fnDecl.NameToken)) {
            return null;
          }

          string name = TokenText(fnDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          string? detail = model.GetDeclaredSymbol(fnDecl) is FunctionSymbol fnSym
              ? FormatCallableSignatureDetail(fnSym.Parameters, fnSym.ReturnType)
              : null;
          LspRange range = LspTextPositions.SpanToRange(source, fnDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, fnDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, detail, SymbolKindFunction, range, selection, []);
        }

      case StructDeclarationSyntax structDecl: {
          if (IsMissing(structDecl.NameToken)) {
            return null;
          }

          string name = TokenText(structDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          var children = ImmutableArray.CreateBuilder<LspDocumentSymbol>();
          foreach (SyntaxNode member in structDecl.Members) {
            LspDocumentSymbol? child = BuildStructMemberSymbol(member, source, model);
            if (child is not null) {
              children.Add(child);
            }
          }

          LspRange range = LspTextPositions.SpanToRange(source, structDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, structDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, "struct", SymbolKindStruct, range, selection, children.ToImmutable());
        }

      case EnumDeclarationSyntax enumDecl: {
          if (IsMissing(enumDecl.NameToken)) {
            return null;
          }

          string name = TokenText(enumDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          var children = ImmutableArray.CreateBuilder<LspDocumentSymbol>();
          foreach (SyntaxNode member in enumDecl.Members) {
            if (member is EnumMemberSyntax enumMember && !IsMissing(enumMember.NameToken)) {
              string memberName = TokenText(enumMember.NameToken, source);
              if (!string.IsNullOrWhiteSpace(memberName)) {
                LspRange memberRange = LspTextPositions.SpanToRange(source, enumMember.Span);
                LspRange memberSel = LspTextPositions.EnsureContained(
                    LspTextPositions.SpanToRange(source, enumMember.NameToken.Span), memberRange);
                children.Add(new LspDocumentSymbol(memberName, null, SymbolKindEnumMember, memberRange, memberSel, []));
              }
            }
          }

          LspRange range = LspTextPositions.SpanToRange(source, enumDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, enumDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, "enum", SymbolKindEnum, range, selection, children.ToImmutable());
        }

      case UnionDeclarationSyntax unionDecl: {
          if (IsMissing(unionDecl.NameToken)) {
            return null;
          }

          string name = TokenText(unionDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          var children = ImmutableArray.CreateBuilder<LspDocumentSymbol>();
          foreach (SyntaxNode member in unionDecl.Variants) {
            if (member is UnionVariantSyntax variant && !IsMissing(variant.NameToken)) {
              string variantName = TokenText(variant.NameToken, source);
              if (!string.IsNullOrWhiteSpace(variantName)) {
                string? detail = model.GetDeclaredSymbol(variant) is UnionVariantSymbol uv && !uv.Fields.IsEmpty
                    ? FormatUnionVariantFields(uv.Fields)
                    : null;
                LspRange varRange = LspTextPositions.SpanToRange(source, variant.Span);
                LspRange varSel = LspTextPositions.EnsureContained(
                    LspTextPositions.SpanToRange(source, variant.NameToken.Span), varRange);
                children.Add(new LspDocumentSymbol(variantName, detail, SymbolKindEnumMember, varRange, varSel, []));
              }
            } else if (member is MethodDeclarationSyntax methodDecl) {
              LspDocumentSymbol? methodSym = BuildStructMemberSymbol(methodDecl, source, model);
              if (methodSym is not null) {
                children.Add(methodSym);
              }
            }
          }

          LspRange range = LspTextPositions.SpanToRange(source, unionDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, unionDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, "union", SymbolKindEnum, range, selection, children.ToImmutable());
        }

      case InterfaceDeclarationSyntax ifaceDecl: {
          if (IsMissing(ifaceDecl.NameToken)) {
            return null;
          }

          string name = TokenText(ifaceDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          var children = ImmutableArray.CreateBuilder<LspDocumentSymbol>();
          foreach (SyntaxNode member in ifaceDecl.Members) {
            if (member is InterfacePropertySyntax prop && !IsMissing(prop.NameToken)) {
              string propName = TokenText(prop.NameToken, source);
              if (!string.IsNullOrWhiteSpace(propName)) {
                TypeSymbol? propType = model.GetType(prop);
                string? detail = propType is not null && !propType.IsError ? propType.DisplayName : null;
                LspRange propRange = LspTextPositions.SpanToRange(source, prop.Span);
                LspRange propSel = LspTextPositions.EnsureContained(
                    LspTextPositions.SpanToRange(source, prop.NameToken.Span), propRange);
                children.Add(new LspDocumentSymbol(propName, detail, SymbolKindProperty, propRange, propSel, []));
              }
            } else if (member is InterfaceMethodSyntax method && !IsMissing(method.NameToken)) {
              string methodName = TokenText(method.NameToken, source);
              if (!string.IsNullOrWhiteSpace(methodName)) {
                string? detail = model.GetDeclaredSymbol(method) is MethodSymbol methodSym
                    ? FormatCallableSignatureDetail(methodSym.Parameters, methodSym.ReturnType)
                    : null;
                LspRange mRange = LspTextPositions.SpanToRange(source, method.Span);
                LspRange mSel = LspTextPositions.EnsureContained(
                    LspTextPositions.SpanToRange(source, method.NameToken.Span), mRange);
                children.Add(new LspDocumentSymbol(methodName, detail, SymbolKindMethod, mRange, mSel, []));
              }
            }
          }

          LspRange range = LspTextPositions.SpanToRange(source, ifaceDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, ifaceDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, "interface", SymbolKindInterface, range, selection, children.ToImmutable());
        }

      case VariableDeclarationSyntax varDecl: {
          if (IsMissing(varDecl.NameToken)) {
            return null;
          }

          string name = TokenText(varDecl.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          bool isImmutableVal = varDecl.KeywordToken.Kind == TokenKind.ValKeyword && varDecl.MutKeyword is null;
          int kind = isImmutableVal ? SymbolKindConstant : SymbolKindVariable;
          TypeSymbol? varType = model.GetDeclaredSymbol(varDecl) is LocalSymbol local
              ? local.Type
              : model.GetType(varDecl);
          string? detail = varType is not null && !varType.IsError ? varType.DisplayName : null;
          LspRange range = LspTextPositions.SpanToRange(source, varDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, varDecl.NameToken.Span), range);
          return new LspDocumentSymbol(name, detail, kind, range, selection, []);
        }

      case TestDeclarationSyntax testDecl: {
          string rawName = testDecl.Name.IsMissing || testDecl.Name.Span.Length == 0
              ? string.Empty
              : SpanText(testDecl.Name.Span, source).Trim();
          string name = string.IsNullOrWhiteSpace(rawName) ? "test" : $"test {rawName}";
          SourceSpan selSpan = !testDecl.Name.IsMissing && testDecl.Name.Span.Length > 0
              ? testDecl.Name.Span
              : testDecl.TestKeyword.Span;
          LspRange range = LspTextPositions.SpanToRange(source, testDecl.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, selSpan), range);
          return new LspDocumentSymbol(name, "test", SymbolKindFunction, range, selection, []);
        }

      default:
        return null;
    }
  }

  private static LspDocumentSymbol? BuildStructMemberSymbol(SyntaxNode member, SourceText source, SemanticModel model) {
    switch (member) {
      case FieldDeclarationSyntax field when !IsMissing(field.NameToken): {
          string name = TokenText(field.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          string? detail = model.GetDeclaredSymbol(field) is FieldSymbol fs && !fs.Type.IsError
              ? (fs.IsMutable ? $"mut {fs.Type.DisplayName}" : fs.Type.DisplayName)
              : null;
          LspRange range = LspTextPositions.SpanToRange(source, field.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, field.NameToken.Span), range);
          return new LspDocumentSymbol(name, detail, SymbolKindField, range, selection, []);
        }

      case EmbeddedStructSyntax embed when !IsMissing(embed.NameToken): {
          string name = TokenText(embed.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          LspRange range = LspTextPositions.SpanToRange(source, embed.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, embed.NameToken.Span), range);
          return new LspDocumentSymbol(name, "embedded", SymbolKindField, range, selection, []);
        }

      case MethodDeclarationSyntax method when !IsMissing(method.NameToken): {
          string name = TokenText(method.NameToken, source);
          if (string.IsNullOrWhiteSpace(name)) {
            return null;
          }

          string? detail = model.GetDeclaredSymbol(method) is MethodSymbol ms
              ? FormatCallableSignatureDetail(ms.Parameters, ms.ReturnType)
              : null;
          LspRange range = LspTextPositions.SpanToRange(source, method.Span);
          LspRange selection = LspTextPositions.EnsureContained(
              LspTextPositions.SpanToRange(source, method.NameToken.Span), range);
          return new LspDocumentSymbol(name, detail, SymbolKindMethod, range, selection, []);
        }

      default:
        return null;
    }
  }

  // ---------------------------------------------------------------------------
  // Cursor Resolution (shared syntax + semantic lookup)
  // ---------------------------------------------------------------------------

  internal sealed record InterfacePropertyTarget(InterfaceSymbol Owner, InterfaceProperty Property);

  internal sealed record IntrinsicTarget(
      IntrinsicDescriptor Descriptor,
      IntrinsicId? ResolvedId,
      TypeSymbol? ReceiverType);

  internal sealed record TupleFieldTarget(TupleType Owner, TupleField Field);

  internal sealed record CursorTarget(
      SourceSpan HighlightSpan,
      Symbol? Symbol = null,
      IntrinsicTarget? Intrinsic = null,
      InterfacePropertyTarget? InterfaceProperty = null,
      TupleFieldTarget? TupleField = null,
      TypeSymbol? ExpressionType = null);

  internal static CursorTarget? ResolveCursor(LspDocumentSnapshot snapshot, LspPosition position) {
    int offset = LspTextPositions.PositionToOffset(snapshot.Source, position);
    if (!TryFindTokenAtOffset(snapshot.ParseResult.Lex.Tokens, offset, out Token token)) {
      return null;
    }

    if (IsNonInteractiveToken(token.Kind)) {
      return null;
    }

    List<SyntaxNode> chain = FindNodeChain(snapshot.ParseResult.Root, token.Span);
    if (chain.Count == 0) {
      return null;
    }

    SyntaxNode innermost = chain[^1];
    SyntaxNode? parent = chain.Count >= 2 ? chain[^2] : null;
    SemanticModel model = snapshot.SemanticModel;
    SourceText source = snapshot.Source;

    // 1. Declaration sites (only when cursor is directly on the declared identifier).
    switch (innermost) {
      case VariableDeclarationSyntax varDecl when token.Span == varDecl.NameToken.Span:
        return WrapSymbol(varDecl.NameToken.Span, model.GetDeclaredSymbol(varDecl), model.GetType(varDecl));

      case FunctionDeclarationSyntax fnDecl when token.Span == fnDecl.NameToken.Span:
        return WrapSymbol(fnDecl.NameToken.Span, model.GetDeclaredSymbol(fnDecl));

      case StructDeclarationSyntax structDecl when token.Span == structDecl.NameToken.Span:
        return WrapSymbol(structDecl.NameToken.Span, model.GetDeclaredSymbol(structDecl));

      case FieldDeclarationSyntax fieldDecl when token.Span == fieldDecl.NameToken.Span:
        return WrapSymbol(fieldDecl.NameToken.Span, model.GetDeclaredSymbol(fieldDecl));

      case EmbeddedStructSyntax embedDecl when token.Span == embedDecl.NameToken.Span:
        return WrapSymbol(embedDecl.NameToken.Span, model.GetReferencedSymbol(embedDecl));

      case MethodDeclarationSyntax methodDecl when token.Span == methodDecl.NameToken.Span:
        return WrapSymbol(methodDecl.NameToken.Span, model.GetDeclaredSymbol(methodDecl));

      case EnumDeclarationSyntax enumDecl when token.Span == enumDecl.NameToken.Span:
        return WrapSymbol(enumDecl.NameToken.Span, model.GetDeclaredSymbol(enumDecl));

      case EnumMemberSyntax enumMember when token.Span == enumMember.NameToken.Span:
        return WrapSymbol(enumMember.NameToken.Span, model.GetDeclaredSymbol(enumMember));

      case UnionDeclarationSyntax unionDecl when token.Span == unionDecl.NameToken.Span:
        return WrapSymbol(unionDecl.NameToken.Span, model.GetDeclaredSymbol(unionDecl));

      case UnionVariantSyntax variantDecl when token.Span == variantDecl.NameToken.Span:
        return WrapSymbol(variantDecl.NameToken.Span, model.GetDeclaredSymbol(variantDecl));

      case UnionVariantFieldSyntax variantField
          when variantField.NameToken is { } fieldNameTok && token.Span == fieldNameTok.Span:
        return WrapType(fieldNameTok.Span, model.GetType(variantField));

      case InterfaceDeclarationSyntax ifaceDecl when token.Span == ifaceDecl.NameToken.Span:
        return WrapSymbol(ifaceDecl.NameToken.Span, model.GetDeclaredSymbol(ifaceDecl));

      case InterfaceMethodSyntax ifaceMethod when token.Span == ifaceMethod.NameToken.Span:
        return WrapSymbol(ifaceMethod.NameToken.Span, model.GetDeclaredSymbol(ifaceMethod));

      case InterfacePropertySyntax ifaceProp when token.Span == ifaceProp.NameToken.Span: {
          if (parent is InterfaceDeclarationSyntax ownerDecl
              && model.GetDeclaredSymbol(ownerDecl) is InterfaceSymbol ownerIface) {
            string propName = TokenText(ifaceProp.NameToken, source);
            foreach (InterfaceProperty prop in ownerIface.Properties) {
              if (prop.DeclaringNodeId == ifaceProp.Id || string.Equals(prop.Name, propName, StringComparison.Ordinal)) {
                return new CursorTarget(ifaceProp.NameToken.Span, InterfaceProperty: new InterfacePropertyTarget(ownerIface, prop));
              }
            }
          }

          return WrapType(ifaceProp.NameToken.Span, model.GetType(ifaceProp));
        }

      case ParameterSyntax paramDecl when token.Span == paramDecl.NameToken.Span:
        return WrapSymbol(paramDecl.NameToken.Span, model.GetDeclaredSymbol(paramDecl));

      case GenericParameterSyntax genParam when token.Span == genParam.NameToken.Span:
        return WrapSymbol(genParam.NameToken.Span, model.GetDeclaredSymbol(genParam));

      case ModuleDeclarationSyntax modDecl when token.Span == modDecl.NameToken.Span:
        return new CursorTarget(modDecl.NameToken.Span, Symbol: model.Module);

      case DestructureFieldSyntax destructField: {
          bool onBinding = destructField.VariableToken is { } varTok
              ? token.Span == varTok.Span
              : token.Span == destructField.LabelToken.Span;
          if (onBinding) {
            return WrapSymbol(token.Span, model.GetDeclaredSymbol(destructField));
          }

          return null;
        }

      case ForInHeaderSyntax forInHeader when parent is ForStatementSyntax forStmt: {
          LoopInfo? loopInfo = model.GetLoopInfo(forStmt);
          if (loopInfo is null) {
            return null;
          }

          if (token.Span == forInHeader.FirstBindingToken.Span) {
            return WrapSymbol(forInHeader.FirstBindingToken.Span, loopInfo.FirstBinding);
          }

          if (forInHeader.SecondBindingToken is { } secondTok && token.Span == secondTok.Span) {
            return WrapSymbol(secondTok.Span, loopInfo.SecondBinding);
          }

          return null;
        }

      case IdentifierPatternSyntax idPat when token.Span == idPat.IdentifierToken.Span:
        return WrapSymbol(idPat.IdentifierToken.Span, model.GetDeclaredSymbol(idPat));

      case LabelBindingPatternSyntax labelPat: {
          if (labelPat.NameToken is { } nameTok && token.Span == nameTok.Span) {
            return WrapSymbol(nameTok.Span, model.GetDeclaredSymbol(labelPat));
          }

          if (token.Span == labelPat.FieldToken.Span) {
            return WrapSymbol(labelPat.FieldToken.Span, model.GetDeclaredSymbol(labelPat));
          }

          return null;
        }
    }

    // 2. Reference & expression sites.
    switch (innermost) {
      case IdentifierExpressionSyntax idExpr when token.Span == idExpr.IdentifierToken.Span: {
          Symbol? sym = model.GetReferencedSymbol(idExpr);
          if (sym is FunctionSymbol { IsPrelude: true } preludeFn
              && StdlibCatalog.TryGetGlobal(preludeFn.Name, out IntrinsicDescriptor? globalDesc)) {
            IntrinsicId? resolvedId = parent is CallExpressionSyntax call && ReferenceEquals(call.Callee, idExpr)
                ? model.GetCallResolution(call)?.Intrinsic
                : preludeFn.Intrinsic;
            return new CursorTarget(
                idExpr.IdentifierToken.Span,
                Symbol: preludeFn,
                Intrinsic: new IntrinsicTarget(globalDesc, resolvedId, ReceiverType: null));
          }

          if (sym is not null && sym is not ErrorSymbol) {
            return new CursorTarget(idExpr.IdentifierToken.Span, Symbol: sym);
          }

          return WrapType(idExpr.IdentifierToken.Span, model.GetType(idExpr));
        }

      case MemberAccessExpressionSyntax member when token.Span == member.MemberToken.Span: {
          Symbol? sym = model.GetReferencedSymbol(member);
          if (sym is not null && sym is not ErrorSymbol) {
            return new CursorTarget(member.MemberToken.Span, Symbol: sym);
          }

          TypeSymbol? targetType = model.GetType(member.Target);
          string memberName = TokenText(member.MemberToken, source);

          if (targetType is InterfaceType ifaceType
              && FindInterfaceProperty(ifaceType.Definition, memberName) is { } ifaceProp) {
            return new CursorTarget(
                member.MemberToken.Span,
                InterfaceProperty: new InterfacePropertyTarget(ifaceType.Definition, ifaceProp));
          }

          if (targetType is TypeParameterType { Symbol.Constraint: { } constraint }
              && FindInterfaceProperty(constraint.Definition, memberName) is { } constrainedProp) {
            return new CursorTarget(
                member.MemberToken.Span,
                InterfaceProperty: new InterfacePropertyTarget(constraint.Definition, constrainedProp));
          }

          if (targetType is TupleType tupleType) {
            foreach (TupleField tf in tupleType.Fields) {
              if (string.Equals(tf.Label, memberName, StringComparison.Ordinal)) {
                return new CursorTarget(
                    member.MemberToken.Span,
                    TupleField: new TupleFieldTarget(tupleType, tf));
              }
            }
          }

          if (targetType is not null
              && !targetType.IsError
              && StdlibCatalog.TryGetMember(targetType, memberName, out IntrinsicDescriptor? desc)) {
            IntrinsicId? resolvedId = parent is CallExpressionSyntax call && ReferenceEquals(call.Callee, member)
                ? model.GetCallResolution(call)?.Intrinsic
                : null;
            return new CursorTarget(
                member.MemberToken.Span,
                Intrinsic: new IntrinsicTarget(desc, resolvedId, targetType));
          }

          return WrapType(member.MemberToken.Span, model.GetType(member));
        }

      case StaticAccessExpressionSyntax staticAccess when token.Span == staticAccess.MemberToken.Span: {
          Symbol? sym = model.GetReferencedSymbol(staticAccess);
          if (sym is not null && sym is not ErrorSymbol) {
            return new CursorTarget(staticAccess.MemberToken.Span, Symbol: sym);
          }

          return WrapType(staticAccess.MemberToken.Span, model.GetType(staticAccess));
        }

      case NamedTypeSyntax namedType when token.Span == namedType.NameToken.Span: {
          Symbol? sym = model.GetReferencedSymbol(namedType);
          if (sym is not null && sym is not ErrorSymbol) {
            return new CursorTarget(namedType.NameToken.Span, Symbol: sym);
          }

          return WrapType(namedType.NameToken.Span, model.GetType(namedType));
        }

      case QualifiedTypeSyntax qualType: {
          Symbol? memberSym = model.GetReferencedSymbol(qualType);
          if (token.Span == qualType.NameToken.Span) {
            return WrapSymbol(qualType.NameToken.Span, memberSym, model.GetType(qualType));
          }

          if (token.Span == qualType.ModuleToken.Span) {
            if (memberSym?.ContainingSymbol is ModuleSymbol ownerMod) {
              return new CursorTarget(qualType.ModuleToken.Span, Symbol: ownerMod);
            }

            string modName = TokenText(qualType.ModuleToken, source);
            ModuleSymbol? mod = FindModuleByName(snapshot.Compilation, modName);
            return WrapSymbol(qualType.ModuleToken.Span, mod);
          }

          return null;
        }

      case StructFieldInitSyntax fieldInit when token.Span == fieldInit.NameToken.Span: {
          Symbol? fieldSym = model.GetReferencedSymbol(fieldInit);
          if (fieldSym is not null && fieldSym is not ErrorSymbol) {
            return new CursorTarget(fieldInit.NameToken.Span, Symbol: fieldSym);
          }

          return WrapSymbol(fieldInit.NameToken.Span, model.GetShorthandValueSymbol(fieldInit), model.GetType(fieldInit));
        }

      case VariantPatternSyntax varPat: {
          Symbol? sym = model.GetReferencedSymbol(varPat);
          if (token.Span == varPat.VariantToken.Span) {
            return WrapSymbol(varPat.VariantToken.Span, sym);
          }

          if (token.Span == varPat.TypeToken.Span) {
            Symbol? typeSym = sym switch {
              UnionVariantSymbol uv => uv.ContainingUnion,
              EnumMemberSymbol em => em.ContainingEnum,
              _ => null,
            };
            return WrapSymbol(varPat.TypeToken.Span, typeSym);
          }

          return null;
        }

      case ImportStatementSyntax importStmt when token.Span == importStmt.ModuleToken.Span:
        return WrapSymbol(importStmt.ModuleToken.Span, model.GetReferencedSymbol(importStmt));

      case FromImportStatementSyntax fromImport: {
          ModuleSymbol? mod = model.GetReferencedSymbol(fromImport) as ModuleSymbol;
          if (token.Span == fromImport.ModuleToken.Span) {
            return WrapSymbol(fromImport.ModuleToken.Span, mod);
          }

          if (mod is not null) {
            foreach (Token importedNameTok in fromImport.Names) {
              if (token.Span == importedNameTok.Span) {
                string importedName = TokenText(importedNameTok, source);
                Symbol? found = FindModuleSymbol(mod, importedName);
                return WrapSymbol(importedNameTok.Span, found);
              }
            }
          }

          return null;
        }

      case LiteralExpressionSyntax litExpr:
        return WrapType(litExpr.Token.Span, model.GetType(litExpr));

      case StringTextPartSyntax when parent is InterpolatedStringExpressionSyntax interpStr:
        return WrapType(interpStr.Span, model.GetType(interpStr));

      case InterpolatedStringExpressionSyntax interpStr:
        return WrapType(interpStr.Span, model.GetType(interpStr));

      case MapTypeSyntax mapType when token.Span == mapType.MapKeywordToken.Span:
        return WrapType(mapType.Span, model.GetType(mapType));

      case SetTypeSyntax setType when token.Span == setType.SetKeywordToken.Span:
        return WrapType(setType.Span, model.GetType(setType));

      case PoolTypeSyntax poolType when token.Span == poolType.PoolKeywordToken.Span:
        return WrapType(poolType.Span, model.GetType(poolType));

      case HandleTypeSyntax handleType when token.Span == handleType.HandleKeywordToken.Span:
        return WrapType(handleType.Span, model.GetType(handleType));
    }

    return null;
  }

  private static CursorTarget? WrapSymbol(SourceSpan span, Symbol? symbol, TypeSymbol? fallbackType = null) {
    if (symbol is not null && symbol is not ErrorSymbol) {
      return new CursorTarget(span, Symbol: symbol);
    }

    return WrapType(span, fallbackType);
  }

  private static CursorTarget? WrapType(SourceSpan span, TypeSymbol? type) {
    if (type is null || type.IsError) {
      return null;
    }

    return new CursorTarget(span, ExpressionType: type);
  }

  private static bool TryFindTokenAtOffset(ImmutableArray<Token> tokens, int offset, out Token token) {
    int lo = 0;
    int hi = tokens.Length - 1;
    while (lo <= hi) {
      int mid = lo + ((hi - lo) / 2);
      Token candidate = tokens[mid];
      if (candidate.Kind == TokenKind.EOF || IsMissing(candidate) || candidate.Span.Length == 0) {
        // Scan around empty/missing tokens linearly from mid.
        if (candidate.Span.Start <= offset) {
          lo = mid + 1;
        } else {
          hi = mid - 1;
        }

        continue;
      }

      if (offset < candidate.Span.Start) {
        hi = mid - 1;
      } else if (offset >= candidate.Span.End) {
        lo = mid + 1;
      } else {
        token = candidate;
        return true;
      }
    }

    token = default;
    return false;
  }

  private static List<SyntaxNode> FindNodeChain(SyntaxNode root, SourceSpan tokenSpan) {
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

        if (ContainsSpan(child.Span, tokenSpan)) {
          next = child;
          break;
        }
      }

      current = next;
    }

    return chain;
  }

  private static bool ContainsSpan(SourceSpan outer, SourceSpan inner) =>
      outer.Start <= inner.Start && inner.End <= outer.End;

  private static bool IsNonInteractiveToken(TokenKind kind) => kind switch {
    TokenKind.Identifier => false,
    TokenKind.IntLiteral => false,
    TokenKind.FloatLiteral => false,
    TokenKind.RuneLiteral => false,
    TokenKind.TrueLiteral => false,
    TokenKind.FalseLiteral => false,
    TokenKind.StringStart => false,
    TokenKind.StringPart => false,
    TokenKind.StringEnd => false,
    _ => true,
  };

  private static InterfaceProperty? FindInterfaceProperty(InterfaceSymbol iface, string name) {
    foreach (InterfaceProperty prop in iface.Properties) {
      if (string.Equals(prop.Name, name, StringComparison.Ordinal)) {
        return prop;
      }
    }

    return null;
  }

  private static ModuleSymbol? FindModuleByName(Compilation compilation, string name) {
    foreach (ModuleSymbol mod in compilation.Modules.Values) {
      if (string.Equals(mod.Name, name, StringComparison.Ordinal)) {
        return mod;
      }
    }

    return null;
  }

  private static Symbol? FindModuleSymbol(ModuleSymbol module, string name) {
    if (module.TryGetExport(name, out Symbol? exported)) {
      return exported;
    }

    foreach (Symbol decl in module.Declarations) {
      if (string.Equals(decl.Name, name, StringComparison.Ordinal)) {
        return decl;
      }
    }

    return null;
  }

  // ---------------------------------------------------------------------------
  // Hover Markdown Formatting
  // ---------------------------------------------------------------------------

  private static string? FormatHoverMarkdown(CursorTarget target) {
    if (target.Intrinsic is { } intrinsic) {
      return FormatIntrinsicHover(intrinsic);
    }

    if (target.InterfaceProperty is { } ifaceProp) {
      string mut = ifaceProp.Property.IsMutable ? "mut " : string.Empty;
      return CodeBlock($"{mut}{ifaceProp.Property.Name} {ifaceProp.Property.Type.DisplayName}",
          $"Property of interface `{ifaceProp.Owner.Name}`");
    }

    if (target.TupleField is { } tupleField) {
      return CodeBlock($"{tupleField.Field.Label} {tupleField.Field.Type.DisplayName}",
          $"Field of tuple `{tupleField.Owner.DisplayName}`");
    }

    if (target.Symbol is { } symbol) {
      return FormatSymbolHover(symbol);
    }

    if (target.ExpressionType is { } exprType && !exprType.IsError) {
      return CodeBlock(exprType.DisplayName);
    }

    return null;
  }

  private static string FormatIntrinsicHover(IntrinsicTarget intrinsic) {
    IntrinsicDescriptor desc = intrinsic.Descriptor;
    string[] receiverArgNames = GetReceiverTypeArgNames(intrinsic.ReceiverType, desc.Receiver);

    if (desc.IsProperty) {
      string propType = desc.Signatures[0].ReturnType.Format(receiverArgNames, []);
      string ownerLabel = intrinsic.ReceiverType?.DisplayName ?? FormatReceiverKind(desc.Receiver);
      return CodeBlock($"{desc.Name} {propType}", $"{desc.Documentation}\n\nProperty of `{ownerLabel}`");
    }

    var lines = new List<string>(desc.Signatures.Length);
    if (intrinsic.ResolvedId is { } resolvedId) {
      foreach (IntrinsicSignature sig in desc.Signatures) {
        if (sig.Id == resolvedId) {
          lines.Add(FormatIntrinsicSignature(desc, sig, receiverArgNames));
          break;
        }
      }
    }

    if (lines.Count == 0) {
      foreach (IntrinsicSignature sig in desc.Signatures) {
        lines.Add(FormatIntrinsicSignature(desc, sig, receiverArgNames));
      }
    }

    string? footer = desc.Receiver == StdlibReceiverKind.Global
        ? desc.Documentation
        : $"{desc.Documentation}\n\nMethod of `{intrinsic.ReceiverType?.DisplayName ?? FormatReceiverKind(desc.Receiver)}`";

    return CodeBlock(string.Join('\n', lines), footer);
  }

  internal static string FormatIntrinsicSignature(
      IntrinsicDescriptor desc,
      IntrinsicSignature sig,
      string[] receiverArgNames) {
    var sb = new StringBuilder();
    if (!sig.MethodTypeParameterNames.IsEmpty) {
      sb.Append("@@Generic[");
      sb.Append(string.Join(", ", sig.MethodTypeParameterNames));
      sb.Append("] ");
    }

    if (desc.MutatesReceiver) {
      sb.Append("mut ");
    }

    sb.Append("fn ");
    sb.Append(desc.Name);
    sb.Append('(');
    for (int i = 0; i < sig.Parameters.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      IntrinsicParameter p = sig.Parameters[i];
      if (p.IsVariadic) {
        sb.Append("...");
      }

      sb.Append(p.Name);
      sb.Append(' ');
      sb.Append(p.TypeSpec.Format(receiverArgNames, sig.MethodTypeParameterNames));
    }

    sb.Append(") ");
    sb.Append(sig.ReturnType.Format(receiverArgNames, sig.MethodTypeParameterNames));
    return sb.ToString();
  }

  internal static string[] GetReceiverTypeArgNames(TypeSymbol? receiverType, StdlibReceiverKind receiverKind) =>
      receiverType switch {
        VectorType v => [v.ElementType.DisplayName],
        MapType m => [m.KeyType.DisplayName, m.ValueType.DisplayName],
        SetType s => [s.ElementType.DisplayName],
        PoolType p => [p.ElementType.DisplayName],
        _ => receiverKind switch {
          StdlibReceiverKind.Map => ["K", "V"],
          StdlibReceiverKind.Vector or StdlibReceiverKind.Set or StdlibReceiverKind.Pool => ["T"],
          _ => [],
        },
      };

  private static string FormatReceiverKind(StdlibReceiverKind kind) => kind switch {
    StdlibReceiverKind.String => "string",
    StdlibReceiverKind.Vector => "[]T",
    StdlibReceiverKind.Map => "map[K, V]",
    StdlibReceiverKind.Set => "set[T]",
    StdlibReceiverKind.Pool => "Pool[T]",
    StdlibReceiverKind.Regex => "regex",
    _ => "builtin",
  };

  private static string? FormatSymbolHover(Symbol symbol) {
    switch (symbol) {
      case LocalSymbol local: {
          string vis = FormatVisibilityPrefix(local.Visibility);
          string kind = local.IsReassignable
              ? "var"
              : (local.IsMutable ? "val mut" : "val");
          return CodeBlock($"{vis}{kind} {local.Name} {local.Type.DisplayName}");
        }

      case ParameterSymbol param: {
          string mut = param.IsMutable ? "mut " : string.Empty;
          string? footer = param.ContainingSymbol is { } owner
              ? $"Parameter of `{owner.Name}`"
              : "Parameter";
          return CodeBlock($"{mut}{param.Name} {param.Type.DisplayName}", footer);
        }

      case FunctionSymbol fn: {
          if (fn.IsPrelude && StdlibCatalog.TryGetGlobal(fn.Name, out IntrinsicDescriptor? globalDesc)) {
            return FormatIntrinsicHover(new IntrinsicTarget(globalDesc, fn.Intrinsic, ReceiverType: null));
          }

          var sb = new StringBuilder();
          AppendGenericDecorator(sb, fn.TypeParameters);
          sb.Append(FormatVisibilityPrefix(fn.Visibility));
          sb.Append("fn ");
          sb.Append(fn.Name);
          AppendParameters(sb, fn.Parameters);
          sb.Append(' ');
          sb.Append(fn.ReturnType.DisplayName);
          return CodeBlock(sb.ToString());
        }

      case MethodSymbol method: {
          var sb = new StringBuilder();
          AppendGenericDecorator(sb, method.TypeParameters);
          sb.Append(FormatVisibilityPrefix(method.Visibility));
          if (method.IsStatic) {
            sb.Append("static ");
          }

          if (method.IsMutating) {
            sb.Append("mut ");
          }

          sb.Append("fn ");
          sb.Append(method.Name);
          AppendParameters(sb, method.Parameters);
          sb.Append(' ');
          sb.Append(method.ReturnType.DisplayName);

          string qualifier = method.IsStatic ? "Static method" : "Method";
          return CodeBlock(sb.ToString(), $"{qualifier} of `{method.ContainingType.Name}`");
        }

      case StructSymbol s: {
          var sb = new StringBuilder();
          AppendGenericDecorator(sb, s.TypeParameters);
          sb.Append(FormatVisibilityPrefix(s.Visibility));
          sb.Append("struct ");
          sb.Append(s.Name);
          if (s.Fields.IsEmpty && s.EmbeddedStructs.IsEmpty) {
            sb.Append(" {}");
          } else {
            sb.Append(" {\n");
            foreach (StructSymbol emb in s.EmbeddedStructs) {
              sb.Append("  ").Append(emb.Name).Append('\n');
            }

            foreach (FieldSymbol field in s.Fields) {
              sb.Append("  ");
              sb.Append(FormatVisibilityPrefix(field.Visibility));
              if (field.IsMutable) {
                sb.Append("mut ");
              }

              sb.Append(field.Name).Append(' ').Append(field.Type.DisplayName).Append('\n');
            }

            sb.Append('}');
          }

          return CodeBlock(sb.ToString());
        }

      case FieldSymbol field: {
          string vis = FormatVisibilityPrefix(field.Visibility);
          string mut = field.IsMutable ? "mut " : string.Empty;
          return CodeBlock(
              $"{vis}{mut}{field.Name} {field.Type.DisplayName}",
              $"Field of struct `{field.ContainingStruct.Name}`");
        }

      case EnumSymbol e: {
          var sb = new StringBuilder();
          sb.Append(FormatVisibilityPrefix(e.Visibility));
          sb.Append("enum ");
          sb.Append(e.Name);
          if (e.Members.IsEmpty) {
            sb.Append(" {}");
          } else {
            sb.Append(" {\n");
            int limit = Math.Min(e.Members.Length, 20);
            for (int i = 0; i < limit; i++) {
              sb.Append("  ").Append(e.Members[i].Name).Append('\n');
            }

            if (e.Members.Length > limit) {
              sb.Append("  ...\n");
            }

            sb.Append('}');
          }

          return CodeBlock(sb.ToString());
        }

      case EnumMemberSymbol em:
        return CodeBlock(
            $"{em.ContainingEnum.Name}::{em.Name}",
            $"Enum member of `{em.ContainingEnum.Name}`");

      case UnionSymbol u: {
          var sb = new StringBuilder();
          AppendGenericDecorator(sb, u.TypeParameters);
          sb.Append(FormatVisibilityPrefix(u.Visibility));
          sb.Append("union ");
          sb.Append(u.Name);
          if (u.Variants.IsEmpty) {
            sb.Append(" {}");
          } else {
            sb.Append(" {\n");
            foreach (UnionVariantSymbol variant in u.Variants) {
              sb.Append("  ").Append(variant.Name);
              if (!variant.Fields.IsEmpty) {
                sb.Append(FormatUnionVariantFields(variant.Fields));
              }

              sb.Append('\n');
            }

            sb.Append('}');
          }

          return CodeBlock(sb.ToString());
        }

      case UnionVariantSymbol uv: {
          string payload = uv.Fields.IsEmpty ? string.Empty : FormatUnionVariantFields(uv.Fields);
          return CodeBlock(
              $"{uv.ContainingUnion.Name}::{uv.Name}{payload}",
              $"Variant of union `{uv.ContainingUnion.Name}`");
        }

      case InterfaceSymbol iface: {
          var sb = new StringBuilder();
          AppendGenericDecorator(sb, iface.TypeParameters);
          sb.Append(FormatVisibilityPrefix(iface.Visibility));
          sb.Append("interface ");
          sb.Append(iface.Name);
          if (iface.Properties.IsEmpty && iface.Methods.IsEmpty) {
            sb.Append(" {}");
          } else {
            sb.Append(" {\n");
            foreach (InterfaceProperty prop in iface.Properties) {
              sb.Append("  ");
              if (prop.IsMutable) {
                sb.Append("mut ");
              }

              sb.Append(prop.Name).Append(' ').Append(prop.Type.DisplayName).Append('\n');
            }

            foreach (MethodSymbol method in iface.Methods) {
              sb.Append("  ");
              if (method.IsMutating) {
                sb.Append("mut ");
              }

              sb.Append("fn ").Append(method.Name);
              AppendParameters(sb, method.Parameters);
              sb.Append(' ').Append(method.ReturnType.DisplayName).Append('\n');
            }

            sb.Append('}');
          }

          return CodeBlock(sb.ToString());
        }

      case ModuleSymbol mod:
        return CodeBlock($"module {mod.Name}");

      case TypeParameterSymbol tp: {
          string text = tp.Constraint is { } constraint
              ? $"{tp.Name} is {constraint.DisplayName}"
              : tp.Name;
          return CodeBlock(text, "Type parameter");
        }

      default:
        return null;
    }
  }

  private static string CodeBlock(string code, string? description = null) =>
      string.IsNullOrWhiteSpace(description)
          ? $"```pino\n{code}\n```"
          : $"```pino\n{code}\n```\n\n{description}";

  private static string FormatVisibilityPrefix(SymbolVisibility visibility) => visibility switch {
    SymbolVisibility.Public => "pub ",
    SymbolVisibility.Testable => "@@Testable ",
    _ => string.Empty,
  };

  private static void AppendGenericDecorator(StringBuilder sb, ImmutableArray<TypeParameterSymbol> typeParams) {
    if (typeParams.IsDefaultOrEmpty) {
      return;
    }

    sb.Append("@@Generic[");
    for (int i = 0; i < typeParams.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      TypeParameterSymbol tp = typeParams[i];
      sb.Append(tp.Name);
      if (tp.Constraint is { } constraint) {
        sb.Append(" is ").Append(constraint.DisplayName);
      }
    }

    sb.Append("]\n");
  }

  internal static void AppendParameters(StringBuilder sb, ImmutableArray<ParameterSymbol> parameters) {
    sb.Append('(');
    for (int i = 0; i < parameters.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      ParameterSymbol p = parameters[i];
      if (p.IsMutable) {
        sb.Append("mut ");
      }

      sb.Append(p.Name).Append(' ').Append(p.Type.DisplayName);
    }

    sb.Append(')');
  }

  internal static string FormatCallableSignatureDetail(
      ImmutableArray<ParameterSymbol> parameters,
      TypeSymbol returnType) {
    var sb = new StringBuilder();
    AppendParameters(sb, parameters);
    sb.Append(" -> ");
    sb.Append(returnType.DisplayName);
    return sb.ToString();
  }

  internal static string FormatUnionVariantFields(ImmutableArray<UnionVariantField> fields) {
    var sb = new StringBuilder();
    sb.Append('(');
    for (int i = 0; i < fields.Length; i++) {
      if (i > 0) {
        sb.Append(", ");
      }

      UnionVariantField f = fields[i];
      if (!string.IsNullOrEmpty(f.Name)) {
        sb.Append(f.Name).Append(' ');
      }

      sb.Append(f.Type.DisplayName);
    }

    sb.Append(')');
    return sb.ToString();
  }

  internal static bool IsMissing(Token token) => (token.Flags & TokenFlags.Missing) != 0;

  internal static string TokenText(Token token, SourceText source) => SpanText(token.Span, source);

  internal static string SpanText(SourceSpan span, SourceText source) {
    int start = Math.Clamp(span.Start, 0, source.Length);
    int end = Math.Clamp(span.End, start, source.Length);
    return source.Text.Substring(start, end - start);
  }
}
