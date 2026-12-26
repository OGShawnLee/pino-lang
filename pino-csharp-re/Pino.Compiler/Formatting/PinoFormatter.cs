using System.Collections.Immutable;
using System.Text;

using Pino.Compiler.Diagnostics;
using Pino.Compiler.Lexing;
using Pino.Compiler.Parsing;
using Pino.Compiler.Syntax;
using Pino.Compiler.Text;

namespace Pino.Compiler.Formatting;

/// <summary>
/// Canonical, zero-config source formatter for Pino (2-space indentation, LF line endings,
/// single trailing newline, max 1 consecutive blank line). Preserves all comments, strings,
/// interpolations, and intentional line breaks; returns the original text unchanged on any
/// syntax error.
/// </summary>
public static class PinoFormatter {
  private readonly record struct LineItem(bool IsComment, Token Token, Trivia Comment) {
    public static LineItem FromToken(Token token) => new(IsComment: false, token, default);

    public static LineItem FromComment(Trivia comment) => new(IsComment: true, default, comment);
  }

  private readonly record struct DelimFrame(int CloseIndent, int RestoreIndent, bool AddedIndent);

  private sealed class TokenAnnotations {
    public HashSet<int> ColonAsLabel { get; } = [];
    public HashSet<int> UnaryOps { get; } = [];
    public HashSet<int> VectorTypeBrackets { get; } = [];
    public HashSet<int> TypeArgOpenBrackets { get; } = [];
    public HashSet<int> IndexOpenBrackets { get; } = [];
    public HashSet<int> MatchElseKeywords { get; } = [];
    public HashSet<int> IfStmtElseKeywords { get; } = [];
  }

  public static string Format(string sourceText, string? filePath = null) =>
      Format(new SourceText(sourceText, filePath));

  public static string Format(SourceText source) {
    ArgumentNullException.ThrowIfNull(source);

    ParseResult parsed = Parser.Parse(source);
    foreach (Diagnostic diag in parsed.Diagnostics) {
      if (diag.Severity == DiagnosticSeverity.Error) {
        return source.Text;
      }
    }

    TokenAnnotations annotations = ClassifyTokens(parsed.Root);
    List<List<LineItem>> lines = SplitIntoLines(parsed.Lex);
    return EmitFormattedLines(source.Text, lines, annotations);
  }

  private static TokenAnnotations ClassifyTokens(CompilationUnitSyntax root) {
    var ann = new TokenAnnotations();
    var stack = new Stack<SyntaxNode>();
    stack.Push(root);

    while (stack.Count > 0) {
      SyntaxNode node = stack.Pop();
      switch (node) {
        case StructFieldInitSyntax sf when sf.ColonToken is { } c:
          ann.ColonAsLabel.Add(c.Span.Start);
          break;
        case TupleFieldSyntax tf when tf.ColonToken is { } c:
          ann.ColonAsLabel.Add(c.Span.Start);
          break;
        case VectorPropertySyntax vp:
          ann.ColonAsLabel.Add(vp.ColonToken.Span.Start);
          break;
        case DestructureFieldSyntax df when df.ColonToken is { } c:
          ann.ColonAsLabel.Add(c.Span.Start);
          break;
        case LabelBindingPatternSyntax lb when lb.ColonToken is { } c:
          ann.ColonAsLabel.Add(c.Span.Start);
          break;
        case UnaryExpressionSyntax un:
          ann.UnaryOps.Add(un.OperatorToken.Span.Start);
          break;
        case VectorTypeSyntax vt:
          ann.VectorTypeBrackets.Add(vt.OpenBracketToken.Span.Start);
          ann.VectorTypeBrackets.Add(vt.CloseBracketToken.Span.Start);
          break;
        case VectorInitializerExpressionSyntax vi:
          ann.VectorTypeBrackets.Add(vi.OpenBracketToken.Span.Start);
          ann.VectorTypeBrackets.Add(vi.CloseBracketToken.Span.Start);
          break;
        case TypeArgumentListSyntax ta:
          ann.TypeArgOpenBrackets.Add(ta.OpenBracketToken.Span.Start);
          break;
        case MapTypeSyntax mt:
          ann.TypeArgOpenBrackets.Add(mt.OpenBracketToken.Span.Start);
          break;
        case SetTypeSyntax st:
          ann.TypeArgOpenBrackets.Add(st.OpenBracketToken.Span.Start);
          break;
        case GenericDecoratorSyntax gd:
          ann.TypeArgOpenBrackets.Add(gd.OpenBracketToken.Span.Start);
          break;
        case IndexExpressionSyntax idx:
          ann.IndexOpenBrackets.Add(idx.OpenBracketToken.Span.Start);
          break;
        case ElseArmSyntax ea:
          ann.MatchElseKeywords.Add(ea.ElseKeyword.Span.Start);
          break;
        case IfStatementSyntax ifs when ifs.ElseKeyword is { } ek:
          ann.IfStmtElseKeywords.Add(ek.Span.Start);
          break;
      }

      foreach (SyntaxElement child in node.GetChildren()) {
        if (child.IsNode) {
          stack.Push(child.AsNode());
        }
      }
    }

    return ann;
  }

  private static List<List<LineItem>> SplitIntoLines(LexResult lex) {
    var lines = new List<List<LineItem>>();
    var current = new List<LineItem>();
    ImmutableArray<Trivia> trivia = lex.Trivia;
    ImmutableArray<Token> tokens = lex.Tokens;
    int triviaIdx = 0;

    for (int tIdx = 0; tIdx < tokens.Length; tIdx++) {
      Token tok = tokens[tIdx];
      while (triviaIdx < trivia.Length && trivia[triviaIdx].Span.End <= tok.Span.Start) {
        Trivia tr = trivia[triviaIdx++];
        if (tr.Kind == TriviaKind.Newline) {
          lines.Add(current);
          current = [];
        } else if (tr.Kind == TriviaKind.Comment) {
          current.Add(LineItem.FromComment(tr));
        }
      }

      if (tok.Kind == TokenKind.EOF) {
        break;
      }

      if ((tok.Flags & TokenFlags.Missing) == 0) {
        current.Add(LineItem.FromToken(tok));
      }
    }

    while (triviaIdx < trivia.Length) {
      Trivia tr = trivia[triviaIdx++];
      if (tr.Kind == TriviaKind.Newline) {
        lines.Add(current);
        current = [];
      } else if (tr.Kind == TriviaKind.Comment) {
        current.Add(LineItem.FromComment(tr));
      }
    }

    if (current.Count > 0) {
      lines.Add(current);
    }

    return lines;
  }

  private static string EmitFormattedLines(
      string text,
      List<List<LineItem>> lines,
      TokenAnnotations ann) {
    var sb = new StringBuilder(text.Length + 32);
    var delimStack = new Stack<DelimFrame>();
    var sameLineOpeners = new Stack<int>();
    int indentDepth = 0;
    bool emittedAnyLine = false;
    bool pendingBlankLine = false;
    bool prevEndedWithContinuation = false;

    foreach (List<LineItem> line in lines) {
      if (line.Count == 0) {
        if (emittedAnyLine) {
          pendingBlankLine = true;
        }

        continue;
      }

      if (pendingBlankLine) {
        sb.Append('\n');
        pendingBlankLine = false;
      }

      // 1. Pop any leading closing delimiters before computing this line's indentation.
      int leadingClosers = 0;
      int? closerLineIndent = null;
      while (leadingClosers < line.Count
          && !line[leadingClosers].IsComment
          && IsCloser(line[leadingClosers].Token)) {
        if (delimStack.Count > 0) {
          DelimFrame popped = delimStack.Pop();
          if (popped.AddedIndent) {
            closerLineIndent = popped.CloseIndent;
            indentDepth = popped.RestoreIndent;
          }
        }

        leadingClosers++;
      }

      // 2. Determine whether this line is a continuation line (+1 indent).
      bool hasCodeToken = false;
      Token firstCodeToken = default;
      Token lastCodeToken = default;
      foreach (LineItem item in line) {
        if (!item.IsComment) {
          if (!hasCodeToken) {
            firstCodeToken = item.Token;
            hasCodeToken = true;
          }

          lastCodeToken = item.Token;
        }
      }

      bool isContinuation = false;
      if (hasCodeToken && leadingClosers == 0) {
        if (IsLeadingContinuationToken(firstCodeToken, ann) || prevEndedWithContinuation) {
          isContinuation = true;
        }
      }

      int lineIndent = closerLineIndent ?? (indentDepth + (isContinuation ? 1 : 0));
      if (lineIndent < 0) {
        lineIndent = 0;
      }

      if (lineIndent > 0) {
        sb.Append(' ', lineIndent * 2);
      }

      // 3. Emit tokens and comments on this line with canonical spacing.
      bool hasPrevToken = false;
      Token prevToken = default;
      for (int i = 0; i < line.Count; i++) {
        LineItem item = line[i];
        if (item.IsComment) {
          if (i > 0) {
            sb.Append(' ');
          }

          ReadOnlySpan<char> commentSpan = text.AsSpan(item.Comment.Span.Start, item.Comment.Span.Length).TrimEnd(" \t");
          sb.Append(commentSpan);
          continue;
        }

        Token cur = item.Token;
        if (hasPrevToken && NeedsSpace(prevToken, cur, ann)) {
          sb.Append(' ');
        }

        AppendTokenText(sb, text, cur);
        prevToken = cur;
        hasPrevToken = true;
      }

      sb.Append('\n');
      emittedAnyLine = true;

      // 4. Update delimiter stack for remaining tokens on this line (matching same-line pairs first).
      sameLineOpeners.Clear();
      var matchedOnSameLine = new HashSet<int>();
      for (int i = leadingClosers; i < line.Count; i++) {
        if (line[i].IsComment) {
          continue;
        }

        Token tok = line[i].Token;
        if (IsOpener(tok)) {
          sameLineOpeners.Push(i);
        } else if (IsCloser(tok) && sameLineOpeners.Count > 0) {
          int openIdx = sameLineOpeners.Pop();
          matchedOnSameLine.Add(openIdx);
          matchedOnSameLine.Add(i);
        }
      }

      bool lineAddedIndent = false;
      for (int i = leadingClosers; i < line.Count; i++) {
        if (line[i].IsComment || matchedOnSameLine.Contains(i)) {
          continue;
        }

        Token tok = line[i].Token;
        if (IsCloser(tok)) {
          if (delimStack.Count > 0) {
            DelimFrame popped = delimStack.Pop();
            if (popped.AddedIndent) {
              indentDepth = popped.RestoreIndent;
            }
          }
        } else if (IsOpener(tok)) {
          if (!lineAddedIndent) {
            delimStack.Push(new DelimFrame(CloseIndent: lineIndent, RestoreIndent: indentDepth, AddedIndent: true));
            indentDepth = lineIndent + 1;
            lineAddedIndent = true;
          } else {
            delimStack.Push(new DelimFrame(CloseIndent: lineIndent, RestoreIndent: indentDepth, AddedIndent: false));
          }
        }
      }

      if (hasCodeToken) {
        prevEndedWithContinuation = IsTrailingContinuationToken(lastCodeToken, ann);
      }
    }

    return sb.ToString();
  }

  private static void AppendTokenText(StringBuilder sb, string text, Token token) {
    if (token.Span.Length == 0) {
      return;
    }

    ReadOnlySpan<char> slice = text.AsSpan(token.Span.Start, token.Span.Length);
    if (token.Kind == TokenKind.StringPart && slice.Contains('\r')) {
      for (int i = 0; i < slice.Length; i++) {
        char ch = slice[i];
        if (ch == '\r') {
          if (i + 1 < slice.Length && slice[i + 1] == '\n') {
            i++;
          }

          sb.Append('\n');
        } else {
          sb.Append(ch);
        }
      }

      return;
    }

    sb.Append(slice);
  }

  private static bool IsOpener(Token token) =>
      token.Kind is TokenKind.OpenBrace or TokenKind.OpenBracket or TokenKind.OpenParen
          || (token.Kind == TokenKind.InterpStart && token.Span.Length == 2);

  private static bool IsCloser(Token token) =>
      token.Kind is TokenKind.CloseBrace or TokenKind.CloseBracket or TokenKind.CloseParen
          || (token.Kind == TokenKind.InterpEnd && token.Span.Length == 1);

  private static bool IsLeadingContinuationToken(Token token, TokenAnnotations ann) => token.Kind switch {
    TokenKind.ElseKeyword => !ann.MatchElseKeywords.Contains(token.Span.Start)
        && !ann.IfStmtElseKeywords.Contains(token.Span.Start),
    TokenKind.ThenKeyword => true,
    TokenKind.Colon => !ann.ColonAsLabel.Contains(token.Span.Start),
    TokenKind.Minus => !ann.UnaryOps.Contains(token.Span.Start),
    TokenKind.Plus
        or TokenKind.Star
        or TokenKind.Slash
        or TokenKind.SlashSlash
        or TokenKind.Percent
        or TokenKind.And
        or TokenKind.Or
        or TokenKind.EqualEqual
        or TokenKind.BangEqual
        or TokenKind.Less
        or TokenKind.LessEqual
        or TokenKind.Greater
        or TokenKind.GreaterEqual
        or TokenKind.Arrow => true,
    _ => false,
  };

  private static bool IsTrailingContinuationToken(Token token, TokenAnnotations ann) => token.Kind switch {
    TokenKind.Assign
        or TokenKind.PlusAssign
        or TokenKind.MinusAssign
        or TokenKind.StarAssign
        or TokenKind.SlashAssign
        or TokenKind.SlashSlashAssign
        or TokenKind.PercentAssign
        or TokenKind.Plus
        or TokenKind.Minus
        or TokenKind.Star
        or TokenKind.Slash
        or TokenKind.SlashSlash
        or TokenKind.Percent
        or TokenKind.And
        or TokenKind.Or
        or TokenKind.EqualEqual
        or TokenKind.BangEqual
        or TokenKind.Less
        or TokenKind.LessEqual
        or TokenKind.Greater
        or TokenKind.GreaterEqual
        or TokenKind.Arrow
        or TokenKind.ThenKeyword => true,
    TokenKind.ElseKeyword => !ann.MatchElseKeywords.Contains(token.Span.Start)
        && !ann.IfStmtElseKeywords.Contains(token.Span.Start),
    _ => false,
  };

  private static bool NeedsSpace(Token prev, Token cur, TokenAnnotations ann) {
    // String & interpolation internals never get synthetic spaces.
    if (prev.Kind is TokenKind.StringStart or TokenKind.StringPart or TokenKind.InterpStart or TokenKind.InterpEnd) {
      return false;
    }

    if (cur.Kind is TokenKind.StringEnd or TokenKind.StringPart or TokenKind.InterpStart or TokenKind.InterpEnd) {
      return false;
    }

    // Inner side of `(` and `[` never has space.
    if (prev.Kind is TokenKind.OpenParen or TokenKind.OpenBracket) {
      return false;
    }

    if (cur.Kind is TokenKind.CloseParen or TokenKind.CloseBracket) {
      return false;
    }

    // Empty `{}` has no space inside; non-empty single-line `{ ... }` has 1 space on both sides.
    if (prev.Kind == TokenKind.OpenBrace) {
      return cur.Kind != TokenKind.CloseBrace;
    }

    if (cur.Kind == TokenKind.CloseBrace) {
      return prev.Kind != TokenKind.OpenBrace;
    }

    // Punctuation with no space before.
    if (cur.Kind is TokenKind.Comma or TokenKind.Question or TokenKind.Colon or TokenKind.ColonColon) {
      return false;
    }

    // `::` never has space after.
    if (prev.Kind == TokenKind.ColonColon) {
      return false;
    }

    // `:` has space after only in field/tuple/label/vector-property syntax, never in member access `obj:field`.
    if (prev.Kind == TokenKind.Colon) {
      return ann.ColonAsLabel.Contains(prev.Span.Start);
    }

    // `@` never has space after (`@@Testable`, `@@Generic[T]`, `@(x: 1)`, `@field`).
    if (prev.Kind == TokenKind.At) {
      return false;
    }

    // Unary `-` never has space after (`-x`, `-1`, `-(a + b)`).
    if (prev.Kind == TokenKind.Minus && ann.UnaryOps.Contains(prev.Span.Start)) {
      return false;
    }

    // Vector type `[]T` never has space after `]`.
    if (prev.Kind == TokenKind.CloseBracket && ann.VectorTypeBrackets.Contains(prev.Span.Start)) {
      return false;
    }

    // After `}`: no space before closing delimiters or postfix punctuation (`})`, `}]`, `},`, `}:len`).
    if (prev.Kind == TokenKind.CloseBrace) {
      return cur.Kind is not (TokenKind.CloseParen
          or TokenKind.CloseBracket
          or TokenKind.CloseBrace
          or TokenKind.Comma
          or TokenKind.Colon
          or TokenKind.ColonColon
          or TokenKind.Question);
    }

    // Before `(`: no space for calls, assertions, type-arg calls, chained calls, or `@(`.
    if (cur.Kind == TokenKind.OpenParen) {
      return prev.Kind is not (TokenKind.Identifier
          or TokenKind.AssertKeyword
          or TokenKind.CloseParen
          or TokenKind.CloseBracket
          or TokenKind.Question
          or TokenKind.At);
    }

    // Before `[`: no space for indexing `xs[i]` or type arguments `map[K, V]`, `Option[T]`, `@@Generic[T]`.
    if (cur.Kind == TokenKind.OpenBracket) {
      if (ann.TypeArgOpenBrackets.Contains(cur.Span.Start)
          || ann.IndexOpenBrackets.Contains(cur.Span.Start)) {
        return false;
      }

      return true;
    }

    // Everything else on the same line (keywords, identifiers, literals, binary/assign ops, `->`, `,`, `{`, etc.).
    return true;
  }
}
