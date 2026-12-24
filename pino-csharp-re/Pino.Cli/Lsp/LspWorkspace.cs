using System.Text;

using Pino.Compiler.Checking;
using Pino.Compiler.Parsing;
using Pino.Compiler.Syntax;
using Pino.Compiler.Text;

namespace Pino.Cli.Lsp;

internal readonly record struct LspPosition(int Line, int Character);

internal readonly record struct LspRange(LspPosition Start, LspPosition End);

internal readonly record struct LspTextEdit(LspRange? Range, string Text);

internal sealed record LspDocumentSnapshot(
    string Uri,
    string FilePath,
    int Version,
    SourceText Source,
    ParseResult ParseResult,
    Compilation Compilation,
    SemanticModel SemanticModel);

/// <summary>
/// Manages open editor documents, URI ↔ path conversion, incremental UTF-16 edits,
/// an in-memory overlay <see cref="IModuleSource"/>, and cached per-document compilations.
/// </summary>
internal sealed class LspWorkspace {
  private static readonly UTF8Encoding s_utf8NoBom = new(encoderShouldEmitUTF8Identifier: false);
  private static readonly StringComparer s_pathKeyComparer =
      OperatingSystem.IsWindows() ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal;

  private readonly Dictionary<string, OpenDocumentEntry> _openByPathKey = new(s_pathKeyComparer);
  private readonly Dictionary<string, OpenDocumentEntry> _openByUri = new(StringComparer.Ordinal);
  private readonly Dictionary<string, LspDocumentSnapshot> _snapshotsByPathKey = new(s_pathKeyComparer);
  private readonly OverlayModuleSource _moduleSource;

  private string _workspaceRoot;

  public LspWorkspace(string workspaceRoot) {
    _workspaceRoot = workspaceRoot;
    _moduleSource = new OverlayModuleSource(this);
  }

  public string WorkspaceRoot {
    get => _workspaceRoot;
    set {
      if (!string.IsNullOrWhiteSpace(value)) {
        _workspaceRoot = value;
        InvalidateAllCompilations();
      }
    }
  }

  public IEnumerable<string> OpenUris => _openByUri.Keys.ToArray();

  public void OpenDocument(string uri, int version, string text) {
    string filePath = LspUri.UriToFilePath(uri);
    string pathKey = NormalizePathKey(filePath);

    if (_openByPathKey.TryGetValue(pathKey, out OpenDocumentEntry? existing)
        && !string.Equals(existing.Uri, uri, StringComparison.Ordinal)) {
      _openByUri.Remove(existing.Uri);
    }

    var doc = new OpenDocumentEntry(uri, filePath, pathKey, version, text);
    _openByPathKey[pathKey] = doc;
    _openByUri[uri] = doc;
    InvalidateAllCompilations();
  }

  public bool UpdateDocument(string uri, int? version, IReadOnlyList<LspTextEdit> edits) {
    if (!TryGetOpenDocument(uri, out OpenDocumentEntry? doc)) {
      return false;
    }

    string text = doc.Text;
    foreach (LspTextEdit edit in edits) {
      text = ApplyContentChange(text, edit);
    }

    doc.Update(version ?? doc.Version, text);
    InvalidateAllCompilations();
    return true;
  }

  public bool SaveDocument(string uri, string? text) {
    if (!TryGetOpenDocument(uri, out OpenDocumentEntry? doc)) {
      return false;
    }

    if (text is not null) {
      doc.Update(doc.Version, text);
    }

    InvalidateAllCompilations();
    return true;
  }

  public bool CloseDocument(string uri) {
    if (!TryGetOpenDocument(uri, out OpenDocumentEntry? doc)) {
      return false;
    }

    _openByUri.Remove(doc.Uri);
    _openByPathKey.Remove(doc.PathKey);
    InvalidateAllCompilations();
    return true;
  }

  public LspDocumentSnapshot? GetSnapshot(string uri) {
    if (!TryGetOpenDocument(uri, out OpenDocumentEntry? doc)) {
      return null;
    }

    if (_snapshotsByPathKey.TryGetValue(doc.PathKey, out LspDocumentSnapshot? cached)) {
      return cached;
    }

    ParseResult parseResult = doc.GetOrParse();
    Compilation compilation = Compilation.Create(parseResult, _moduleSource);
    var snapshot = new LspDocumentSnapshot(
        doc.Uri,
        doc.FilePath,
        doc.Version,
        doc.Source,
        parseResult,
        compilation,
        compilation.RootModel);
    _snapshotsByPathKey[doc.PathKey] = snapshot;
    return snapshot;
  }

  public bool TryGetSourceText(string filePath, Compilation? compilation, out SourceText? source) {
    string pathKey = NormalizePathKey(filePath);
    if (_openByPathKey.TryGetValue(pathKey, out OpenDocumentEntry? openDoc)) {
      source = openDoc.Source;
      return true;
    }

    if (compilation is not null) {
      foreach (SemanticModel model in compilation.SemanticModels) {
        string? modelPath = model.Tree.Source.FilePath;
        if (!string.IsNullOrEmpty(modelPath)
            && s_pathKeyComparer.Equals(NormalizePathKey(modelPath), pathKey)) {
          source = model.Tree.Source;
          return true;
        }
      }
    }

    if (File.Exists(filePath)) {
      try {
        string content = File.ReadAllText(filePath, s_utf8NoBom);
        source = new SourceText(content, filePath);
        return true;
      } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      }
    }

    source = null;
    return false;
  }

  public string GetUriForPath(string filePath) {
    string pathKey = NormalizePathKey(filePath);
    if (_openByPathKey.TryGetValue(pathKey, out OpenDocumentEntry? openDoc)) {
      return openDoc.Uri;
    }

    return LspUri.FilePathToUri(filePath);
  }

  internal bool TryGetOpenDocumentByPath(string candidatePath, out OpenDocumentEntry? doc) {
    string pathKey = NormalizePathKey(candidatePath);
    return _openByPathKey.TryGetValue(pathKey, out doc);
  }

  private bool TryGetOpenDocument(string uri, out OpenDocumentEntry doc) {
    if (_openByUri.TryGetValue(uri, out OpenDocumentEntry? byUri)) {
      doc = byUri;
      return true;
    }

    string pathKey = NormalizePathKey(LspUri.UriToFilePath(uri));
    if (_openByPathKey.TryGetValue(pathKey, out OpenDocumentEntry? byPath)) {
      doc = byPath;
      return true;
    }

    doc = null!;
    return false;
  }

  private void InvalidateAllCompilations() {
    _snapshotsByPathKey.Clear();
  }

  internal static string ApplyContentChange(string currentText, LspTextEdit edit) {
    if (edit.Range is not { } range) {
      return edit.Text;
    }

    var source = new SourceText(currentText);
    int startOffset = LspTextPositions.PositionToOffset(source, range.Start);
    int endOffset = LspTextPositions.PositionToOffset(source, range.End);
    if (endOffset < startOffset) {
      endOffset = startOffset;
    }

    return string.Concat(
        currentText.AsSpan(0, startOffset),
        edit.Text.AsSpan(),
        currentText.AsSpan(endOffset));
  }

  internal static string NormalizePathKey(string path) {
    if (string.IsNullOrEmpty(path)) {
      return string.Empty;
    }

    string normalized = path.Replace('\\', '/');
    while (normalized.Contains("//", StringComparison.Ordinal) && !normalized.StartsWith("//", StringComparison.Ordinal)) {
      normalized = normalized.Replace("//", "/", StringComparison.Ordinal);
    }

    if (normalized.Length > 1 && normalized.EndsWith('/') && !(normalized.Length == 3 && normalized[1] == ':')) {
      normalized = normalized.TrimEnd('/');
    }

    if (normalized.Length >= 2 && normalized[1] == ':' && char.IsAsciiLetterLower(normalized[0])) {
      normalized = char.ToUpperInvariant(normalized[0]) + normalized[1..];
    }

    return normalized;
  }

  internal sealed class OpenDocumentEntry {
    private ParseResult? _parseResult;

    public OpenDocumentEntry(string uri, string filePath, string pathKey, int version, string text) {
      Uri = uri;
      FilePath = filePath;
      PathKey = pathKey;
      Version = version;
      Text = text;
      Source = new SourceText(text, filePath);
    }

    public string Uri { get; }

    public string FilePath { get; }

    public string PathKey { get; }

    public int Version { get; private set; }

    public string Text { get; private set; }

    public SourceText Source { get; private set; }

    public void Update(int version, string text) {
      Version = version;
      Text = text;
      Source = new SourceText(text, FilePath);
      _parseResult = null;
    }

    public ParseResult GetOrParse() => _parseResult ??= Parser.Parse(Source);
  }

  /// <summary>
  /// Resolves Pino modules using <see cref="FileSystemModuleSource"/> rules (<c>modules/&lt;Name&gt;.pino</c>,
  /// then <c>modules/&lt;lower&gt;.pino</c>, walking up parent directories), preferring open in-memory
  /// editor buffers over disk so unsaved edits update dependent open documents immediately.
  /// </summary>
  private sealed class OverlayModuleSource(LspWorkspace workspace) : IModuleSource {
    public bool TryResolveModule(
        string? importingFilePath,
        string moduleName,
        out ParseResult? parseResult,
        out string? expectedPath) {
      parseResult = null;
      expectedPath = null;

      if (string.IsNullOrWhiteSpace(moduleName)) {
        return false;
      }

      string? startDir = ResolveStartDirectory(importingFilePath, workspace.WorkspaceRoot);
      if (string.IsNullOrEmpty(startDir)) {
        return false;
      }

      string? current = startDir;
      while (!string.IsNullOrEmpty(current)) {
        string modulesDir = CombineNormalized(current, "modules");
        if (TryResolveInDirectory(modulesDir, moduleName, out parseResult, out expectedPath)) {
          return true;
        }

        if (IsModulesDirectoryName(current)
            && TryResolveInDirectory(current, moduleName, out parseResult, out expectedPath)) {
          return true;
        }

        string? parent = GetParentDirectory(current);
        if (parent is null || string.Equals(parent, current, StringComparison.Ordinal)) {
          break;
        }

        current = parent;
      }

      expectedPath = CombineNormalized(CombineNormalized(startDir, "modules"), $"{moduleName}.pino");
      return false;
    }

    public bool IsTestFile(string? filePath) => FileSystemModuleSource.Instance.IsTestFile(filePath);

    private bool TryResolveInDirectory(
        string directory,
        string moduleName,
        out ParseResult? parseResult,
        out string? resolvedPath) {
      string exactFile = $"{moduleName}.pino";
      string exactCandidate = CombineNormalized(directory, exactFile);
      if (TryLoadOpenOrDisk(directory, exactFile, exactCandidate, out parseResult, out resolvedPath)) {
        return true;
      }

      string lowerFile = $"{moduleName.ToLowerInvariant()}.pino";
      if (!string.Equals(lowerFile, exactFile, StringComparison.Ordinal)) {
        string lowerCandidate = CombineNormalized(directory, lowerFile);
        if (TryLoadOpenOrDisk(directory, lowerFile, lowerCandidate, out parseResult, out resolvedPath)) {
          return true;
        }
      }

      parseResult = null;
      resolvedPath = null;
      return false;
    }

    private bool TryLoadOpenOrDisk(
        string directory,
        string fileName,
        string candidatePath,
        out ParseResult? parseResult,
        out string? resolvedPath) {
      if (workspace.TryGetOpenDocumentByPath(candidatePath, out OpenDocumentEntry? openDoc) && openDoc is not null) {
        parseResult = openDoc.GetOrParse();
        resolvedPath = openDoc.FilePath;
        return true;
      }

      string nativeDir = ToNativePath(directory);
      string nativeCandidate = ToNativePath(candidatePath);
      if (Directory.Exists(nativeDir) && File.Exists(nativeCandidate)) {
        string canonical = GetCanonicalOnDiskPath(nativeDir, fileName, nativeCandidate);
        if (workspace.TryGetOpenDocumentByPath(canonical, out OpenDocumentEntry? canonicalOpen) && canonicalOpen is not null) {
          parseResult = canonicalOpen.GetOrParse();
          resolvedPath = canonicalOpen.FilePath;
          return true;
        }

        try {
          string content = File.ReadAllText(canonical, s_utf8NoBom);
          parseResult = Parser.Parse(new SourceText(content, canonical));
          resolvedPath = canonical;
          return true;
        } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
        }
      }

      parseResult = null;
      resolvedPath = null;
      return false;
    }

    private static string? ResolveStartDirectory(string? importingFilePath, string workspaceRoot) {
      if (!string.IsNullOrWhiteSpace(importingFilePath)) {
        string normalized = NormalizePathKey(importingFilePath);
        string? parent = GetParentDirectory(normalized);
        if (!string.IsNullOrEmpty(parent)) {
          return parent;
        }
      }

      return string.IsNullOrWhiteSpace(workspaceRoot) ? null : NormalizePathKey(workspaceRoot);
    }

    private static string CombineNormalized(string dir, string child) =>
        dir.EndsWith('/') ? dir + child : dir + "/" + child;

    private static string? GetParentDirectory(string normalizedPath) {
      if (string.IsNullOrEmpty(normalizedPath)) {
        return null;
      }

      string trimmed = normalizedPath.Length > 1 && normalizedPath.EndsWith('/')
          ? normalizedPath.TrimEnd('/')
          : normalizedPath;

      int lastSlash = trimmed.LastIndexOf('/');
      if (lastSlash < 0) {
        return null;
      }

      if (lastSlash == 0) {
        return trimmed == "/" ? null : "/";
      }

      // Preserve Windows drive root `C:/`
      if (lastSlash == 2 && trimmed[1] == ':') {
        return trimmed.Length == 3 ? null : trimmed[..3];
      }

      return trimmed[..lastSlash];
    }

    private static bool IsModulesDirectoryName(string normalizedDir) {
      string trimmed = normalizedDir.TrimEnd('/');
      int lastSlash = trimmed.LastIndexOf('/');
      string name = lastSlash >= 0 ? trimmed[(lastSlash + 1)..] : trimmed;
      return string.Equals(name, "modules", StringComparison.OrdinalIgnoreCase);
    }

    private static string ToNativePath(string normalizedPath) =>
        Path.DirectorySeparatorChar == '\\' ? normalizedPath.Replace('/', '\\') : normalizedPath;

    private static string GetCanonicalOnDiskPath(string directory, string fileName, string fallbackFullPath) {
      try {
        foreach (string match in Directory.EnumerateFiles(directory, fileName)) {
          return Path.GetFullPath(match);
        }
      } catch (IOException) {
      } catch (UnauthorizedAccessException) {
      }

      return Path.GetFullPath(fallbackFullPath);
    }
  }
}

internal static class LspUri {
  public static string UriToFilePath(string uri) {
    if (string.IsNullOrWhiteSpace(uri)) {
      return string.Empty;
    }

    if (!uri.StartsWith("file://", StringComparison.OrdinalIgnoreCase)) {
      return uri;
    }

    string remainder = uri["file://".Length..];
    string authority = string.Empty;
    string encodedPath;

    if (remainder.StartsWith('/')) {
      encodedPath = remainder;
    } else {
      int slash = remainder.IndexOf('/');
      if (slash < 0) {
        authority = remainder;
        encodedPath = "/";
      } else {
        authority = remainder[..slash];
        encodedPath = remainder[slash..];
      }
    }

    string decodedPath = Uri.UnescapeDataString(encodedPath);

    if (!string.IsNullOrEmpty(authority)
        && !string.Equals(authority, "localhost", StringComparison.OrdinalIgnoreCase)) {
      string unc = $"//{authority}{decodedPath}";
      return OperatingSystem.IsWindows() ? unc.Replace('/', '\\') : unc;
    }

    // Windows drive URI: `file:///C:/...` or `file:///c%3A/...`
    if (decodedPath.Length >= 3
        && decodedPath[0] == '/'
        && char.IsAsciiLetter(decodedPath[1])
        && decodedPath[2] == ':') {
      string winPath = char.ToUpperInvariant(decodedPath[1]) + decodedPath[2..];
      if (OperatingSystem.IsWindows()) {
        string native = winPath.Replace('/', '\\');
        try {
          return Path.GetFullPath(native);
        } catch (Exception ex) when (ex is ArgumentException or NotSupportedException or PathTooLongException) {
          return native;
        }
      }

      return winPath;
    }

    return decodedPath;
  }

  public static string FilePathToUri(string filePath) {
    if (string.IsNullOrWhiteSpace(filePath)) {
      return string.Empty;
    }

    if (filePath.StartsWith("file://", StringComparison.OrdinalIgnoreCase)) {
      return filePath;
    }

    string normalized = filePath.Replace('\\', '/');

    // Windows drive path: `C:/...`
    if (normalized.Length >= 2 && char.IsAsciiLetter(normalized[0]) && normalized[1] == ':') {
      char drive = char.ToUpperInvariant(normalized[0]);
      string rest = normalized.Length > 2 ? normalized[2..] : "/";
      if (!rest.StartsWith('/')) {
        rest = "/" + rest;
      }

      return "file:///" + drive + ":" + EscapePathSegments(rest);
    }

    // UNC path: `//server/share/...`
    if (normalized.StartsWith("//", StringComparison.Ordinal)) {
      return "file:" + EscapePathSegments(normalized);
    }

    // POSIX absolute path: `/home/...`
    if (normalized.StartsWith('/')) {
      return "file://" + EscapePathSegments(normalized);
    }

    return FilePathToUri(Path.GetFullPath(filePath));
  }

  private static string EscapePathSegments(string path) {
    var sb = new StringBuilder(path.Length + 16);
    int i = 0;
    while (i < path.Length) {
      int nextSlash = path.IndexOf('/', i);
      if (nextSlash < 0) {
        sb.Append(EscapeSegment(path.AsSpan(i)));
        break;
      }

      if (nextSlash > i) {
        sb.Append(EscapeSegment(path.AsSpan(i, nextSlash - i)));
      }

      sb.Append('/');
      i = nextSlash + 1;
    }

    return sb.ToString();
  }

  private static string EscapeSegment(ReadOnlySpan<char> segment) {
    string raw = segment.ToString();
    return Uri.EscapeDataString(raw);
  }
}

internal static class LspTextPositions {
  /// <summary>
  /// Converts a 0-based UTF-16 LSP <see cref="LspPosition"/> into a 0-based UTF-16 offset
  /// in <paramref name="source"/>, clamping cleanly to line content bounds (never splitting CRLF).
  /// </summary>
  public static int PositionToOffset(SourceText source, LspPosition position) {
    if (position.Line < 0) {
      return 0;
    }

    if (position.Line >= source.LineCount) {
      return source.Length;
    }

    int lineStart = source.GetOffset(new LinePosition(position.Line + 1, 1));
    int nextLineStart = position.Line + 1 < source.LineCount
        ? source.GetOffset(new LinePosition(position.Line + 2, 1))
        : source.Length;

    int lineContentEnd = nextLineStart;
    if (position.Line + 1 < source.LineCount) {
      if (lineContentEnd > lineStart && source.Text[lineContentEnd - 1] == '\n') {
        lineContentEnd--;
      }

      if (lineContentEnd > lineStart && source.Text[lineContentEnd - 1] == '\r') {
        lineContentEnd--;
      }
    }

    if (position.Character <= 0) {
      return lineStart;
    }

    int lineLength = lineContentEnd - lineStart;
    return lineStart + Math.Min(position.Character, lineLength);
  }

  /// <summary>
  /// Converts a 0-based UTF-16 <see cref="SourceSpan"/> into a 0-based UTF-16 LSP <see cref="LspRange"/>,
  /// clamping safely when the span sits at or beyond EOF.
  /// </summary>
  public static LspRange SpanToRange(SourceText source, SourceSpan span) {
    int startOffset = Math.Clamp(span.Start, 0, source.Length);
    int endOffset = Math.Clamp(span.End, startOffset, source.Length);
    LinePosition start = source.GetLineColumn(startOffset);
    LinePosition end = source.GetLineColumn(endOffset);
    return new LspRange(
        new LspPosition(start.Line - 1, start.Column - 1),
        new LspPosition(end.Line - 1, end.Column - 1));
  }

  public static int Compare(LspPosition a, LspPosition b) {
    int lineCmp = a.Line.CompareTo(b.Line);
    return lineCmp != 0 ? lineCmp : a.Character.CompareTo(b.Character);
  }

  public static LspRange EnsureContained(LspRange inner, LspRange outer) {
    LspPosition start = Compare(inner.Start, outer.Start) < 0 ? outer.Start : inner.Start;
    LspPosition end = Compare(inner.End, outer.End) > 0 ? outer.End : inner.End;
    if (Compare(end, start) < 0) {
      end = start;
    }

    return new LspRange(start, end);
  }
}
