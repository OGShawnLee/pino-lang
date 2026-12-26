using System.Buffers;
using System.Globalization;
using System.Text;
using System.Text.Json;

using Pino.Cli;
using Pino.Cli.Lsp;

namespace Pino.Compiler.Tests.Cli;

public sealed class CliLspTests : IDisposable {
  private static readonly UTF8Encoding s_utf8 = new(encoderShouldEmitUTF8Identifier: false);
  private readonly string _root = Path.Combine(Path.GetTempPath(), "pino-lsp-" + Guid.NewGuid().ToString("N"));

  public CliLspTests() {
    Directory.CreateDirectory(_root);
  }

  public void Dispose() {
    try {
      Directory.Delete(_root, recursive: true);
    } catch (IOException) {
    } catch (UnauthorizedAccessException) {
    }
  }

  // ---------------------------------------------------------------------------
  // Test Harness Helpers
  // ---------------------------------------------------------------------------

  private string FileUri(string relativePath) {
    string full = Path.GetFullPath(Path.Combine(_root, relativePath));
    return LspUri.FilePathToUri(full);
  }

  private string WriteDiskFile(string relativePath, string content) {
    string full = Path.GetFullPath(Path.Combine(_root, relativePath));
    Directory.CreateDirectory(Path.GetDirectoryName(full)!);
    File.WriteAllText(full, content, s_utf8);
    return full;
  }

  private (int ExitCode, List<JsonElement> Messages, int Flushes, string Stderr) RunSession(params string[] jsonMessages) {
    byte[] inputBytes = FrameMessages(jsonMessages);
    using var input = new MemoryStream(inputBytes, writable: false);
    using var output = new FlushCountingMemoryStream();
    using var stderr = new StringWriter(CultureInfo.InvariantCulture);
    var env = new CliEnvironment(_ => null, IsOutputRedirected: true, SupportsAnsi: false, WorkingDirectory: _root);

    int exitCode = CliApp.RunLsp(input, output, stderr, env);
    List<JsonElement> parsed = ReadFramedMessages(output.ToArray());
    return (exitCode, parsed, output.FlushCount, stderr.ToString());
  }

  private static byte[] FrameMessages(IEnumerable<string> jsonMessages) {
    using var ms = new MemoryStream();
    foreach (string json in jsonMessages) {
      byte[] body = s_utf8.GetBytes(json);
      byte[] header = Encoding.ASCII.GetBytes($"Content-Length: {body.Length}\r\n\r\n");
      ms.Write(header);
      ms.Write(body);
    }

    return ms.ToArray();
  }

  private static List<JsonElement> ReadFramedMessages(byte[] data) {
    var result = new List<JsonElement>();
    int pos = 0;
    while (pos < data.Length) {
      int headerEnd = FindHeaderEnd(data, pos);
      Assert.True(headerEnd >= 0, $"Incomplete LSP header at offset {pos}.");

      string headerText = Encoding.ASCII.GetString(data, pos, headerEnd - pos);
      int contentLength = -1;
      foreach (string line in headerText.Split("\r\n", StringSplitOptions.RemoveEmptyEntries)) {
        int colon = line.IndexOf(':');
        if (colon > 0 && line[..colon].Trim().Equals("Content-Length", StringComparison.OrdinalIgnoreCase)) {
          contentLength = int.Parse(line[(colon + 1)..].Trim(), CultureInfo.InvariantCulture);
        }
      }

      Assert.True(contentLength >= 0, $"Missing Content-Length header in '{headerText}'.");
      int bodyStart = headerEnd + 4;
      Assert.True(bodyStart + contentLength <= data.Length, "Truncated LSP message body.");

      using JsonDocument doc = JsonDocument.Parse(data.AsMemory(bodyStart, contentLength));
      result.Add(doc.RootElement.Clone());
      pos = bodyStart + contentLength;
    }

    return result;
  }

  private static int FindHeaderEnd(byte[] data, int start) {
    for (int i = start; i + 3 < data.Length; i++) {
      if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
        return i;
      }
    }

    return -1;
  }

  private static string JsonMsg(Action<Utf8JsonWriter> write) {
    var buf = new ArrayBufferWriter<byte>(128);
    using (var w = new Utf8JsonWriter(buf)) {
      w.WriteStartObject();
      w.WriteString("jsonrpc", "2.0");
      write(w);
      w.WriteEndObject();
    }

    return s_utf8.GetString(buf.WrittenSpan);
  }

  private static string Req(int id, string method, Action<Utf8JsonWriter>? writeParams = null) =>
      JsonMsg(w => {
        w.WriteNumber("id", id);
        w.WriteString("method", method);
        if (writeParams is not null) {
          w.WriteStartObject("params");
          writeParams(w);
          w.WriteEndObject();
        }
      });

  private static string Notif(string method, Action<Utf8JsonWriter>? writeParams = null) =>
      JsonMsg(w => {
        w.WriteString("method", method);
        if (writeParams is not null) {
          w.WriteStartObject("params");
          writeParams(w);
          w.WriteEndObject();
        }
      });

  private static string DidOpen(string uri, string text, int version = 1) =>
      Notif("textDocument/didOpen", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteString("languageId", "pino");
        p.WriteNumber("version", version);
        p.WriteString("text", text);
        p.WriteEndObject();
      });

  private static string DidChangeFull(string uri, string text, int version) =>
      Notif("textDocument/didChange", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteNumber("version", version);
        p.WriteEndObject();
        p.WriteStartArray("contentChanges");
        p.WriteStartObject();
        p.WriteString("text", text);
        p.WriteEndObject();
        p.WriteEndArray();
      });

  private static string DidChangeIncremental(
      string uri,
      int version,
      int startLine,
      int startChar,
      int endLine,
      int endChar,
      string text) =>
      Notif("textDocument/didChange", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteNumber("version", version);
        p.WriteEndObject();
        p.WriteStartArray("contentChanges");
        p.WriteStartObject();
        p.WriteStartObject("range");
        p.WriteStartObject("start");
        p.WriteNumber("line", startLine);
        p.WriteNumber("character", startChar);
        p.WriteEndObject();
        p.WriteStartObject("end");
        p.WriteNumber("line", endLine);
        p.WriteNumber("character", endChar);
        p.WriteEndObject();
        p.WriteEndObject();
        p.WriteString("text", text);
        p.WriteEndObject();
        p.WriteEndArray();
      });

  private static string DidClose(string uri) =>
      Notif("textDocument/didClose", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
      });

  private static string HoverReq(int id, string uri, int line, int character) =>
      Req(id, "textDocument/hover", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
        p.WriteStartObject("position");
        p.WriteNumber("line", line);
        p.WriteNumber("character", character);
        p.WriteEndObject();
      });

  private static string DefinitionReq(int id, string uri, int line, int character) =>
      Req(id, "textDocument/definition", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
        p.WriteStartObject("position");
        p.WriteNumber("line", line);
        p.WriteNumber("character", character);
        p.WriteEndObject();
      });

  private static string DocumentSymbolReq(int id, string uri) =>
      Req(id, "textDocument/documentSymbol", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
      });

  private static JsonElement FindResponse(List<JsonElement> messages, int id) =>
      Assert.Single(messages, m => m.TryGetProperty("id", out JsonElement idEl)
          && idEl.ValueKind == JsonValueKind.Number
          && idEl.GetInt32() == id);

  private static List<JsonElement> FindDiagnosticsFor(List<JsonElement> messages, string uri) =>
      messages.Where(m =>
          m.TryGetProperty("method", out JsonElement method)
          && method.ValueEquals("textDocument/publishDiagnostics")
          && m.GetProperty("params").GetProperty("uri").ValueEquals(uri))
          .Select(m => m.GetProperty("params").GetProperty("diagnostics"))
          .ToList();

  private sealed class FlushCountingMemoryStream : MemoryStream {
    public int FlushCount { get; private set; }

    public override void Flush() {
      FlushCount++;
      base.Flush();
    }
  }

  // ---------------------------------------------------------------------------
  // 1. Protocol Lifecycle, Framing & Error Handling
  // ---------------------------------------------------------------------------

  [Fact]
  public void LifecycleInitializeShutdownAndExitSucceedsAndFlushesEveryMessage() {
    var (exitCode, messages, flushes, stderr) = RunSession(
        Req(1, "initialize", p => p.WriteString("rootUri", LspUri.FilePathToUri(_root))),
        Notif("initialized"),
        Notif("$/setTrace", p => p.WriteString("value", "verbose")),
        Notif("$/cancelRequest", p => p.WriteNumber("id", 99)),
        Req(2, "workspace/unknownMethod"),
        Req(3, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);
    Assert.Equal(3, messages.Count);
    Assert.Equal(messages.Count, flushes);

    JsonElement init = FindResponse(messages, 1).GetProperty("result");
    JsonElement caps = init.GetProperty("capabilities");
    Assert.Equal("utf-16", caps.GetProperty("positionEncoding").GetString());
    Assert.True(caps.GetProperty("textDocumentSync").GetProperty("openClose").GetBoolean());
    Assert.Equal(2, caps.GetProperty("textDocumentSync").GetProperty("change").GetInt32());
    Assert.False(caps.GetProperty("textDocumentSync").GetProperty("save").GetProperty("includeText").GetBoolean());
    Assert.True(caps.GetProperty("hoverProvider").GetBoolean());
    Assert.True(caps.GetProperty("definitionProvider").GetBoolean());
    Assert.True(caps.GetProperty("documentSymbolProvider").GetBoolean());

    JsonElement completion = caps.GetProperty("completionProvider");
    Assert.Equal([":"], completion.GetProperty("triggerCharacters").EnumerateArray().Select(e => e.GetString()));
    Assert.False(completion.GetProperty("resolveProvider").GetBoolean());

    JsonElement sigHelp = caps.GetProperty("signatureHelpProvider");
    Assert.Equal(["(", ","], sigHelp.GetProperty("triggerCharacters").EnumerateArray().Select(e => e.GetString()));

    Assert.True(caps.GetProperty("inlayHintProvider").GetBoolean());

    JsonElement serverInfo = init.GetProperty("serverInfo");
    Assert.Equal("pino-lsp", serverInfo.GetProperty("name").GetString());
    Assert.Equal(CliApp.GetVersion(), serverInfo.GetProperty("version").GetString());

    JsonElement unknown = FindResponse(messages, 2);
    Assert.Equal(-32601, unknown.GetProperty("error").GetProperty("code").GetInt32());

    JsonElement shutdown = FindResponse(messages, 3);
    Assert.Equal(JsonValueKind.Null, shutdown.GetProperty("result").ValueKind);
  }

  [Fact]
  public void ExitWithoutShutdownReturnsExitCodeOne() {
    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize"),
        Notif("exit"));

    Assert.Equal(1, exitCode);
    Assert.Empty(stderr);
    Assert.Single(messages);
  }

  [Fact]
  public void FramingParsesCaseInsensitiveHeadersExtraHeadersAndMultibyteUtf8() {
    string uri = FileUri("utf8.pino");
    string source = "fn main {\n  val greeting = \"héllo 🚀\"\n  println(greeting)\n}\n";
    string msg1 = Req(1, "initialize");
    string msg2 = DidOpen(uri, source);
    string msg3 = HoverReq(2, uri, line: 2, character: 10);
    string msg4 = Req(3, "shutdown");
    string msg5 = Notif("exit");

    using var ms = new MemoryStream();
    foreach (string json in new[] { msg1, msg2, msg3, msg4, msg5 }) {
      byte[] body = s_utf8.GetBytes(json);
      // Mix header casing and add Content-Type header per LSP 3.17.
      byte[] header = Encoding.ASCII.GetBytes(
          $"content-type: application/vscode-jsonrpc; charset=utf-8\r\ncontent-length: {body.Length}\r\n\r\n");
      ms.Write(header);
      ms.Write(body);
    }

    using var input = new MemoryStream(ms.ToArray(), writable: false);
    using var output = new MemoryStream();
    using var stderr = new StringWriter(CultureInfo.InvariantCulture);
    var env = new CliEnvironment(_ => null, IsOutputRedirected: true, SupportsAnsi: false, WorkingDirectory: _root);

    int exitCode = CliApp.RunLsp(input, output, stderr, env);
    Assert.Equal(0, exitCode);
    Assert.Empty(stderr.ToString());

    List<JsonElement> replies = ReadFramedMessages(output.ToArray());
    JsonElement hover = FindResponse(replies, 2).GetProperty("result");
    Assert.Contains("val greeting string", hover.GetProperty("contents").GetProperty("value").GetString(), StringComparison.Ordinal);
  }

  // ---------------------------------------------------------------------------
  // 2. Diagnostics & Document Sync (didOpen, incremental & full didChange, didClose)
  // ---------------------------------------------------------------------------

  [Fact]
  public void DiagnosticsPublishForValidSyntaxErrorTypeErrorHintIncrementalEditAndClearOnClose() {
    string uri = FileUri("diag.pino");
    const string CleanSource = "fn main {\n  val x = 1\n}\n";

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize"),
        // 1. Clean document -> 0 diagnostics
        DidOpen(uri, CleanSource, version: 1),
        // 2. Incremental edit: change `1` (line 1, col 10..11) to `"oops"` with `int` annotation -> type error
        DidChangeIncremental(uri, version: 2, startLine: 1, startChar: 7, endLine: 1, endChar: 11, text: " int = \"oops\""),
        // 3. Full sync replacement -> syntax error + semicolon hint (PN1018)
        DidChangeFull(uri, "val a = 1;\nfn broken(\n", version: 3),
        // 4. Fix back to clean with incremental/full sync
        DidChangeFull(uri, CleanSource, version: 4),
        // 5. Close -> publishes empty diagnostics
        DidClose(uri),
        Req(2, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    List<JsonElement> diags = FindDiagnosticsFor(messages, uri);
    Assert.Equal(5, diags.Count);

    // 1. Clean
    Assert.Equal(0, diags[0].GetArrayLength());

    // 2. Type error (PN3102)
    JsonElement typeErr = Assert.Single(diags[1].EnumerateArray());
    Assert.Equal(1, typeErr.GetProperty("severity").GetInt32());
    Assert.Equal("PN3102", typeErr.GetProperty("code").GetString());
    Assert.Equal("pino", typeErr.GetProperty("source").GetString());
    Assert.Equal(1, typeErr.GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());

    // 3. Syntax error (PN2001) + semicolon hint (PN1018 with Hint text)
    JsonElement[] mixed = diags[2].EnumerateArray().ToArray();
    Assert.Contains(mixed, d => d.GetProperty("code").ValueEquals("PN1018")
        && d.GetProperty("severity").GetInt32() == 4
        && d.GetProperty("message").GetString()!.Contains("Hint:", StringComparison.Ordinal));
    Assert.Contains(mixed, d => d.GetProperty("code").ValueEquals("PN2001")
        && d.GetProperty("severity").GetInt32() == 1);

    // 4. Clean again
    Assert.Equal(0, diags[3].GetArrayLength());

    // 5. Closed -> empty diagnostics
    Assert.Equal(0, diags[4].GetArrayLength());
  }

  [Fact]
  public void IncrementalEditsHandleMultiLineAndCrlfWithoutCorruptingOffsets() {
    string uri = FileUri("crlf.pino");
    const string Initial = "fn main {\r\n  val x = 1\r\n  println(x)\r\n}\r\n";

    var (exitCode, messages, _, _) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, Initial, version: 1),
        // Replace `x = 1` with `y = 2` on line 1, and `x` with `y` on line 2
        DidChangeIncremental(uri, version: 2, startLine: 1, startChar: 6, endLine: 1, endChar: 11, text: "y = 2"),
        DidChangeIncremental(uri, version: 3, startLine: 2, startChar: 10, endLine: 2, endChar: 11, text: "y"),
        HoverReq(2, uri, line: 2, character: 10),
        Req(3, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    List<JsonElement> diags = FindDiagnosticsFor(messages, uri);
    Assert.Equal(0, diags[^1].GetArrayLength());
    string hoverMd = FindResponse(messages, 2).GetProperty("result").GetProperty("contents").GetProperty("value").GetString()!;
    Assert.Contains("val y int", hoverMd, StringComparison.Ordinal);
  }

  // ---------------------------------------------------------------------------
  // 3. Hover
  // ---------------------------------------------------------------------------

  [Fact]
  public void HoverCoversLocalsParamsFunctionsStructsFieldsMethodsEnumsUnionsBuiltinsAndWhitespace() {
    string uri = FileUri("hover_all.pino");
    string source = string.Join('\n',
        "enum Color {",                                          // 0
        "  Red",                                                 // 1
        "  Blue",                                                // 2
        "}",                                                     // 3
        "union Shape {",                                         // 4
        "  Circle(radius float)",                                // 5
        "  Empty",                                               // 6
        "}",                                                     // 7
        "struct Point {",                                        // 8
        "  pub mut x int",                                       // 9
        "  pub y int",                                           // 10
        "  pub static fn origin() Point {",                      // 11
        "    return Point { x: 0, y: 0 }",                       // 12
        "  }",                                                   // 13
        "  pub mut fn shift(dx int) {",                          // 14
        "    self:x += dx",                                      // 15
        "  }",                                                   // 16
        "}",                                                     // 17
        "fn bump(mut p Point, amount int) int {",                // 18
        "  p:shift(amount)",                                     // 19
        "  return p:x",                                          // 20
        "}",                                                     // 21
        "fn main {",                                             // 22
        "  # a comment",                                         // 23
        "  val mut pt = Point::origin()",                        // 24
        "  var total = bump(mut pt, 5)",                         // 25
        "  val c = Color::Red",                                  // 26
        "  val s = Shape::Circle(2.5)",                          // 27
        "  println(total, c, s)",                                // 28
        "  val n = 42",                                          // 29
        "}");                                                    // 30

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        HoverReq(10, uri, line: 24, character: 10), // `pt` -> val mut pt Point
        HoverReq(11, uri, line: 25, character: 6),  // `total` -> var total int
        HoverReq(12, uri, line: 19, character: 2),  // `p` -> mut p Point (parameter)
        HoverReq(13, uri, line: 25, character: 15), // `bump` -> fn bump(mut p Point, amount int) int
        HoverReq(14, uri, line: 24, character: 17), // `Point` -> struct Point { ... }
        HoverReq(15, uri, line: 24, character: 24), // `origin` -> pub static fn origin() Point
        HoverReq(16, uri, line: 19, character: 5),  // `shift` -> pub mut fn shift(dx int) void
        HoverReq(17, uri, line: 20, character: 11), // `x` -> pub mut x int (Field of struct `Point`)
        HoverReq(18, uri, line: 26, character: 11), // `Color` -> enum Color
        HoverReq(19, uri, line: 26, character: 18), // `Red` -> Color::Red
        HoverReq(20, uri, line: 27, character: 11), // `Shape` -> union Shape
        HoverReq(21, uri, line: 27, character: 18), // `Circle` -> Shape::Circle(radius float)
        HoverReq(22, uri, line: 28, character: 3),  // `println` -> prelude builtin
        HoverReq(23, uri, line: 29, character: 10), // `42` -> int literal fallback
        HoverReq(24, uri, line: 23, character: 5),  // comment -> null
        HoverReq(25, uri, line: 24, character: 0),  // leading whitespace -> null
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);
    Assert.Equal(0, FindDiagnosticsFor(messages, uri)[0].GetArrayLength());

    string HoverValue(int id) {
      JsonElement res = FindResponse(messages, id).GetProperty("result");
      Assert.Equal("markdown", res.GetProperty("contents").GetProperty("kind").GetString());
      Assert.True(res.TryGetProperty("range", out _));
      return res.GetProperty("contents").GetProperty("value").GetString()!;
    }

    Assert.Contains("```pino\nval mut pt Point\n```", HoverValue(10), StringComparison.Ordinal);
    Assert.Contains("```pino\nvar total int\n```", HoverValue(11), StringComparison.Ordinal);
    Assert.Contains("mut p Point", HoverValue(12), StringComparison.Ordinal);
    Assert.Contains("fn bump(mut p Point, amount int) int", HoverValue(13), StringComparison.Ordinal);
    Assert.Contains("struct Point", HoverValue(14), StringComparison.Ordinal);
    Assert.Contains("pub mut x int", HoverValue(14), StringComparison.Ordinal);
    Assert.Contains("pub static fn origin() Point", HoverValue(15), StringComparison.Ordinal);
    Assert.Contains("pub mut fn shift(dx int) void", HoverValue(16), StringComparison.Ordinal);
    Assert.Contains("pub mut x int", HoverValue(17), StringComparison.Ordinal);
    Assert.Contains("Field of struct `Point`", HoverValue(17), StringComparison.Ordinal);
    Assert.Contains("enum Color", HoverValue(18), StringComparison.Ordinal);
    Assert.Contains("Color::Red", HoverValue(19), StringComparison.Ordinal);
    Assert.Contains("union Shape", HoverValue(20), StringComparison.Ordinal);
    Assert.Contains("Circle(radius float)", HoverValue(20), StringComparison.Ordinal);
    Assert.Contains("Shape::Circle(radius float)", HoverValue(21), StringComparison.Ordinal);
    Assert.Contains("fn println(...args any) void", HoverValue(22), StringComparison.Ordinal);
    Assert.Contains("```pino\nint\n```", HoverValue(23), StringComparison.Ordinal);

    Assert.Equal(JsonValueKind.Null, FindResponse(messages, 24).GetProperty("result").ValueKind);
    Assert.Equal(JsonValueKind.Null, FindResponse(messages, 25).GetProperty("result").ValueKind);
  }

  // ---------------------------------------------------------------------------
  // 4. Go-to-Definition (Same-file & Cross-file Overlay with Unsaved Edits)
  // ---------------------------------------------------------------------------

  [Fact]
  public void DefinitionResolvesSameFileSymbolsAndReturnsNullForPreludeBuiltins() {
    string uri = FileUri("defs.pino");
    string source = string.Join('\n',
        "struct Counter {",                   // 0: Counter at col 7..14
        "  pub mut value int",                // 1: value at col 10..15
        "  pub mut fn inc(step int) {",       // 2: inc at col 13..16, step at col 17..21
        "    self:value += step",             // 3: value at col 9, step at col 18
        "  }",                                // 4
        "}",                                  // 5
        "fn helper(n int) int {",             // 6: helper at col 3..9
        "  return n + 1",                     // 7
        "}",                                  // 8
        "fn main {",                          // 9
        "  val mut c = Counter { value: 0 }", // 10: Counter at col 14, value at col 24
        "  c:inc(helper(1))",                 // 11: c at col 2, inc at col 4, helper at col 8
        "  println(c:value)",                 // 12: println at col 2, value at col 12
        "}");                                 // 13

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        DefinitionReq(10, uri, line: 10, character: 15), // Counter -> line 0, col 7..14
        DefinitionReq(11, uri, line: 10, character: 25), // value in struct lit -> line 1, col 10..15
        DefinitionReq(12, uri, line: 11, character: 2),  // c -> line 10, col 10..11
        DefinitionReq(13, uri, line: 11, character: 5),  // inc -> line 2, col 13..16
        DefinitionReq(14, uri, line: 11, character: 10), // helper -> line 6, col 3..9
        DefinitionReq(15, uri, line: 3, character: 19),  // step -> line 2, col 17..21
        DefinitionReq(16, uri, line: 12, character: 4),  // println (prelude) -> null
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    void AssertDef(int id, int expectedLine, int expectedStartChar, int expectedEndChar) {
      JsonElement loc = FindResponse(messages, id).GetProperty("result");
      Assert.Equal(uri, loc.GetProperty("uri").GetString());
      JsonElement range = loc.GetProperty("range");
      Assert.Equal(expectedLine, range.GetProperty("start").GetProperty("line").GetInt32());
      Assert.Equal(expectedStartChar, range.GetProperty("start").GetProperty("character").GetInt32());
      Assert.Equal(expectedLine, range.GetProperty("end").GetProperty("line").GetInt32());
      Assert.Equal(expectedEndChar, range.GetProperty("end").GetProperty("character").GetInt32());
    }

    AssertDef(10, 0, 7, 14);
    AssertDef(11, 1, 10, 15);
    AssertDef(12, 10, 10, 11);
    AssertDef(13, 2, 13, 16);
    AssertDef(14, 6, 3, 9);
    AssertDef(15, 2, 17, 21);
    Assert.Equal(JsonValueKind.Null, FindResponse(messages, 16).GetProperty("result").ValueKind);
  }

  [Fact]
  public void CrossFileDefinitionAndOverlayDiagnosticsReflectUnsavedModuleEdits() {
    // Write initial module on disk with ONLY `add` (no `triple` yet).
    string diskMathPath = WriteDiskFile(
        Path.Combine("modules", "Math.pino"),
        "module Math\n\npub fn add(a int, b int) int {\n  return a + b\n}\n");
    string mathUri = LspUri.FilePathToUri(diskMathPath);
    string mainUri = FileUri("main.pino");

    string mainSource = string.Join('\n',
        "from Math import add, triple", // 0
        "fn main {",                    // 1
        "  val a = add(1, 2)",          // 2
        "  val b = triple(3)",          // 3
        "  println(a + b)",             // 4
        "}");                           // 5

    // Unsaved in-memory buffer for Math.pino adds `triple` on line 6!
    string unsavedMathSource = string.Join('\n',
        "module Math",                  // 0
        "",                             // 1
        "pub fn add(a int, b int) int {", // 2
        "  return a + b",               // 3
        "}",                            // 4
        "",                             // 5
        "pub fn triple(n int) int {",   // 6: `triple` at col 7..13
        "  return n * 3",               // 7
        "}");                           // 8

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize", p => p.WriteString("rootUri", LspUri.FilePathToUri(_root))),
        // 1. Open main.pino while Math.pino on disk does NOT have `triple` -> error diagnostic!
        DidOpen(mainUri, mainSource, version: 1),
        // 2. Open Math.pino in editor with unsaved `triple` -> main.pino diagnostics clear immediately!
        DidOpen(mathUri, unsavedMathSource, version: 1),
        // 3. Go-to-definition on `triple` call in main.pino (line 3, col 12) -> jumps to Math.pino line 6, col 7..13!
        DefinitionReq(10, mainUri, line: 3, character: 12),
        // 4. Hover on `triple` in main.pino -> shows signature from unsaved overlay!
        HoverReq(11, mainUri, line: 3, character: 12),
        // 5. Go-to-definition on `add` in `from Math import add, triple` (line 0, col 18) -> Math.pino line 2!
        DefinitionReq(12, mainUri, line: 0, character: 18),
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    List<JsonElement> mainDiags = FindDiagnosticsFor(messages, mainUri);
    Assert.True(mainDiags.Count >= 2);
    Assert.True(mainDiags[0].GetArrayLength() > 0, "Expected missing export error before unsaved Math.pino edit.");
    Assert.Equal(0, mainDiags[^1].GetArrayLength());

    JsonElement tripleDef = FindResponse(messages, 10).GetProperty("result");
    Assert.Equal(mathUri, tripleDef.GetProperty("uri").GetString());
    Assert.Equal(6, tripleDef.GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(7, tripleDef.GetProperty("range").GetProperty("start").GetProperty("character").GetInt32());
    Assert.Equal(13, tripleDef.GetProperty("range").GetProperty("end").GetProperty("character").GetInt32());

    string tripleHover = FindResponse(messages, 11).GetProperty("result").GetProperty("contents").GetProperty("value").GetString()!;
    Assert.Contains("pub fn triple(n int) int", tripleHover, StringComparison.Ordinal);

    JsonElement addDef = FindResponse(messages, 12).GetProperty("result");
    Assert.Equal(mathUri, addDef.GetProperty("uri").GetString());
    Assert.Equal(2, addDef.GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(7, addDef.GetProperty("range").GetProperty("start").GetProperty("character").GetInt32());
  }

  // ---------------------------------------------------------------------------
  // 5. Hierarchical Document Symbols
  // ---------------------------------------------------------------------------

  [Fact]
  public void DocumentSymbolsReturnsHierarchyWithSelectionRangeInsideRange() {
    string uri = FileUri("outline.pino");
    string source = string.Join('\n',
        "val Version = 1",
        "struct Vec2 {",
        "  pub x float",
        "  pub y float",
        "  pub fn length() float {",
        "    return sqrt(self:x * self:x + self:y * self:y)",
        "  }",
        "}",
        "enum Axis {",
        "  X",
        "  Y",
        "}",
        "union Resultish {",
        "  Ok(int)",
        "  Err(string)",
        "}",
        "interface Drawable {",
        "  fn draw()",
        "}",
        "fn helper(n int) int {",
        "  return n",
        "}",
        "test \"vec2 basics\" {",
        "  assert(true)",
        "}");

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        DocumentSymbolReq(2, uri),
        Req(3, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    JsonElement[] top = FindResponse(messages, 2).GetProperty("result").EnumerateArray().ToArray();
    Assert.Equal(
        ["Version", "Vec2", "Axis", "Resultish", "Drawable", "helper", "test \"vec2 basics\""],
        top.Select(s => s.GetProperty("name").GetString()));

    // Verify hierarchy children
    JsonElement vec2 = top[1];
    Assert.Equal(23, vec2.GetProperty("kind").GetInt32()); // Struct
    Assert.Equal(
        ["x", "y", "length"],
        vec2.GetProperty("children").EnumerateArray().Select(c => c.GetProperty("name").GetString()));

    JsonElement axis = top[2];
    Assert.Equal(10, axis.GetProperty("kind").GetInt32()); // Enum
    Assert.Equal(
        ["X", "Y"],
        axis.GetProperty("children").EnumerateArray().Select(c => c.GetProperty("name").GetString()));

    JsonElement resultish = top[3];
    Assert.Equal(
        ["Ok", "Err"],
        resultish.GetProperty("children").EnumerateArray().Select(c => c.GetProperty("name").GetString()));

    JsonElement drawable = top[4];
    Assert.Equal(11, drawable.GetProperty("kind").GetInt32()); // Interface
    Assert.Equal(
        ["draw"],
        drawable.GetProperty("children").EnumerateArray().Select(c => c.GetProperty("name").GetString()));

    // Assert LSP invariant: selectionRange strictly inside range for EVERY symbol recursively.
    static void AssertContainedRecursive(JsonElement sym) {
      Assert.False(string.IsNullOrWhiteSpace(sym.GetProperty("name").GetString()));
      JsonElement range = sym.GetProperty("range");
      JsonElement sel = sym.GetProperty("selectionRange");
      var rStart = (range.GetProperty("start").GetProperty("line").GetInt32(), range.GetProperty("start").GetProperty("character").GetInt32());
      var rEnd = (range.GetProperty("end").GetProperty("line").GetInt32(), range.GetProperty("end").GetProperty("character").GetInt32());
      var sStart = (sel.GetProperty("start").GetProperty("line").GetInt32(), sel.GetProperty("start").GetProperty("character").GetInt32());
      var sEnd = (sel.GetProperty("end").GetProperty("line").GetInt32(), sel.GetProperty("end").GetProperty("character").GetInt32());
      Assert.True(rStart.CompareTo(sStart) <= 0, $"selectionRange.start {sStart} before range.start {rStart}");
      Assert.True(sStart.CompareTo(sEnd) <= 0, $"selectionRange.end {sEnd} before selectionRange.start {sStart}");
      Assert.True(sEnd.CompareTo(rEnd) <= 0, $"selectionRange.end {sEnd} after range.end {rEnd}");

      if (sym.TryGetProperty("children", out JsonElement children)) {
        foreach (JsonElement child in children.EnumerateArray()) {
          AssertContainedRecursive(child);
        }
      }
    }

    foreach (JsonElement sym in top) {
      AssertContainedRecursive(sym);
    }
  }

  // ---------------------------------------------------------------------------
  // 6. URI <-> Path Conversion (Windows & POSIX, percent-encoded spaces/drive)
  // ---------------------------------------------------------------------------

  [Fact]
  public void UriPathConversionHandlesWindowsPosixAndPercentEncodedSpaces() {
    string posixPath = LspUri.UriToFilePath("file:///home/user/my%20project/main.pino");
    Assert.Equal("/home/user/my project/main.pino", posixPath);
    Assert.Equal("file:///home/user/my%20project/main.pino", LspUri.FilePathToUri(posixPath));

    string winFromLowerColon = LspUri.UriToFilePath("file:///c%3A/dev/Systems%20Programming/Pino/main.pino");
    if (OperatingSystem.IsWindows()) {
      Assert.Equal(@"C:\dev\Systems Programming\Pino\main.pino", winFromLowerColon);
    } else {
      Assert.Equal("C:/dev/Systems Programming/Pino/main.pino", winFromLowerColon);
    }

    Assert.Equal(
        "file:///C:/dev/Systems%20Programming/Pino/main.pino",
        LspUri.FilePathToUri(winFromLowerColon));
  }

  [Fact]
  public void HoverAndDefinitionCoverInterfacesStdlibMembersLoopsMatchPatternsAndGenerics() {
    string uri = FileUri("rich.pino");
    string source = string.Join('\n',
        "interface Named {",                         // 0
        "  label string",                            // 1: label at col 2..7
        "  fn describe() string",                    // 2: describe at col 5..13
        "}",                                         // 3
        "union Msg {",                               // 4
        "  Text(string)",                            // 5
        "  Quit",                                    // 6
        "}",                                         // 7
        "@@Generic[T]",                              // 8
        "fn identity(x T) T {",                      // 9
        "  return x",                                // 10
        "}",                                         // 11
        "fn inspect(n Named, m Msg) string {",       // 12
        "  val mut nums = [1, 2]",                   // 13
        "  nums:push(identity(3))",                  // 14: push at col 7, identity at col 12
        "  val count = nums:len",                    // 15: len at col 19
        "  for idx, elem in nums {",                 // 16: idx at col 6, elem at col 11
        "    println(idx, elem, count)",             // 17: idx at col 12, elem at col 17
        "  }",                                       // 18
        "  match m {",                               // 19
        "    when Msg::Text(body) { return body }",  // 20: Msg at col 9, Text at col 14, body use at col 35
        "    when Msg::Quit { return n:label }",     // 21: label at col 31
        "  }",                                       // 22
        "}");                                        // 23

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        HoverReq(10, uri, line: 14, character: 8),   // `push` stdlib method on []int
        HoverReq(11, uri, line: 15, character: 20),  // `len` stdlib property on []int
        HoverReq(12, uri, line: 14, character: 14),  // `identity` generic fn
        HoverReq(13, uri, line: 17, character: 18),  // `elem` loop var -> val elem int
        HoverReq(14, uri, line: 21, character: 32),  // `n:label` interface property
        DefinitionReq(15, uri, line: 21, character: 32), // `n:label` -> line 1, col 2..7
        DefinitionReq(16, uri, line: 20, character: 36), // `body` -> line 20 pattern binding
        DefinitionReq(17, uri, line: 20, character: 10), // `Msg` in pattern -> line 4
        DefinitionReq(18, uri, line: 20, character: 15), // `Text` in pattern -> line 5
        DefinitionReq(19, uri, line: 17, character: 13), // `idx` -> line 16
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);
    JsonElement richDiags = FindDiagnosticsFor(messages, uri)[0];
    Assert.True(richDiags.GetArrayLength() == 0, richDiags.GetRawText());

    string HoverText(int id) =>
        FindResponse(messages, id).GetProperty("result").GetProperty("contents").GetProperty("value").GetString()!;

    Assert.Contains("mut fn push(item int) void", HoverText(10), StringComparison.Ordinal);
    Assert.Contains("len int", HoverText(11), StringComparison.Ordinal);
    Assert.Contains("@@Generic[T]", HoverText(12), StringComparison.Ordinal);
    Assert.Contains("fn identity(x T) T", HoverText(12), StringComparison.Ordinal);
    Assert.Contains("val elem int", HoverText(13), StringComparison.Ordinal);
    Assert.Contains("label string", HoverText(14), StringComparison.Ordinal);
    Assert.Contains("Property of interface `Named`", HoverText(14), StringComparison.Ordinal);

    Assert.Equal(1, FindResponse(messages, 15).GetProperty("result").GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(20, FindResponse(messages, 16).GetProperty("result").GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(4, FindResponse(messages, 17).GetProperty("result").GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(5, FindResponse(messages, 18).GetProperty("result").GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(16, FindResponse(messages, 19).GetProperty("result").GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
  }

  [Fact]
  public void DiskOnlyCrossFileDefinitionWorksAndClosingOverlayRevertsToDisk() {
    string diskPath = WriteDiskFile(
        Path.Combine("modules", "Util.pino"),
        "module Util\n\npub fn one() int {\n  return 1\n}\n");
    string utilUri = LspUri.FilePathToUri(diskPath);
    string mainUri = FileUri("app.pino");
    string mainSource = "import Util\nfn main {\n  println(Util::one())\n}\n";

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize", p => p.WriteString("rootUri", LspUri.FilePathToUri(_root))),
        DidOpen(mainUri, mainSource),
        // Util.pino is NOT open in editor — definition still resolves to disk file!
        DefinitionReq(10, mainUri, line: 2, character: 17), // `one` -> Util.pino line 2, col 7..10
        DefinitionReq(11, mainUri, line: 2, character: 11), // `Util` -> Util.pino line 0 (`module Util`)
                                                            // Open Util.pino with unsaved breaking edit (removes `one`) -> main.pino gets error
        DidOpen(utilUri, "module Util\n\npub fn two() int { return 2 }\n"),
        // Close Util.pino -> overlay removed, reverts to disk -> main.pino error clears!
        DidClose(utilUri),
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    JsonElement oneDef = FindResponse(messages, 10).GetProperty("result");
    Assert.Equal(utilUri, oneDef.GetProperty("uri").GetString());
    Assert.Equal(2, oneDef.GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(7, oneDef.GetProperty("range").GetProperty("start").GetProperty("character").GetInt32());

    JsonElement modDef = FindResponse(messages, 11).GetProperty("result");
    Assert.Equal(utilUri, modDef.GetProperty("uri").GetString());
    Assert.Equal(0, modDef.GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());

    List<JsonElement> mainDiags = FindDiagnosticsFor(messages, mainUri);
    Assert.Equal(3, mainDiags.Count);
    Assert.Equal(0, mainDiags[0].GetArrayLength()); // initial disk clean
    Assert.True(mainDiags[1].GetArrayLength() > 0); // broken unsaved overlay
    Assert.Equal(0, mainDiags[2].GetArrayLength()); // reverted to disk on didClose
  }

  [Fact]
  public void MalformedJsonStringIdsAndPostShutdownRequestsAreHandledCleanly() {
    string stringIdInit = """{"jsonrpc":"2.0","id":"init-1","method":"initialize","params":{}}""";
    string badJson = "{not valid json";
    string shutdown = Req(2, "shutdown");
    string afterShutdown = Req(3, "textDocument/documentSymbol", p => {
      p.WriteStartObject("textDocument");
      p.WriteString("uri", FileUri("x.pino"));
      p.WriteEndObject();
    });

    var (exitCode, messages, _, stderr) = RunSession(
        stringIdInit,
        badJson,
        shutdown,
        afterShutdown,
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);
    Assert.Equal(4, messages.Count);
    Assert.Equal("init-1", messages[0].GetProperty("id").GetString());
    Assert.Equal(-32700, messages[1].GetProperty("error").GetProperty("code").GetInt32());
    Assert.Equal(JsonValueKind.Null, messages[2].GetProperty("result").ValueKind);
    Assert.Equal(-32600, messages[3].GetProperty("error").GetProperty("code").GetInt32());
  }

  [Fact]
  public void DocumentFormattingAdvertisesCapabilityAndFormatsMessyCleanAndBrokenFiles() {
    string messyUri = FileUri("messy.pino");
    string cleanUri = FileUri("clean.pino");
    string brokenUri = FileUri("broken.pino");

    const string MessySource = "fn   main{\nval   x=1+2\nprintln(x)\n}";
    const string CleanSource = "fn main {\n  val x = 1 + 2\n  println(x)\n}\n";
    const string BrokenSource = "fn   broken(a int{\nval x=1\n";

    static string FormatReq(int id, string uri) =>
        Req(id, "textDocument/formatting", p => {
          p.WriteStartObject("textDocument");
          p.WriteString("uri", uri);
          p.WriteEndObject();
          p.WriteStartObject("options");
          p.WriteNumber("tabSize", 2);
          p.WriteBoolean("insertSpaces", true);
          p.WriteEndObject();
        });

    var (exitCode, messages, _, stderr) = RunSession(
        Req(1, "initialize", p => p.WriteString("rootUri", LspUri.FilePathToUri(_root))),
        Notif("initialized", _ => { }),
        DidOpen(messyUri, MessySource),
        DidOpen(cleanUri, CleanSource),
        DidOpen(brokenUri, BrokenSource),
        FormatReq(10, messyUri),
        FormatReq(11, cleanUri),
        FormatReq(12, brokenUri),
        Req(13, "textDocument/formatting", _ => { }),
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    // Verify documentFormattingProvider is advertised.
    JsonElement caps = FindResponse(messages, 1).GetProperty("result").GetProperty("capabilities");
    Assert.True(caps.GetProperty("documentFormattingProvider").GetBoolean());

    // Messy file returns 1 full-document TextEdit.
    JsonElement messyEdits = FindResponse(messages, 10).GetProperty("result");
    Assert.Equal(JsonValueKind.Array, messyEdits.ValueKind);
    Assert.Equal(1, messyEdits.GetArrayLength());
    JsonElement edit = messyEdits[0];
    Assert.Equal(0, edit.GetProperty("range").GetProperty("start").GetProperty("line").GetInt32());
    Assert.Equal(0, edit.GetProperty("range").GetProperty("start").GetProperty("character").GetInt32());
    Assert.Equal(3, edit.GetProperty("range").GetProperty("end").GetProperty("line").GetInt32());
    Assert.Equal(1, edit.GetProperty("range").GetProperty("end").GetProperty("character").GetInt32());
    Assert.Equal(CleanSource, edit.GetProperty("newText").GetString());

    // Already formatted file returns [].
    JsonElement cleanEdits = FindResponse(messages, 11).GetProperty("result");
    Assert.Equal(JsonValueKind.Array, cleanEdits.ValueKind);
    Assert.Equal(0, cleanEdits.GetArrayLength());

    // Syntax error file returns [] (never mangled).
    JsonElement brokenEdits = FindResponse(messages, 12).GetProperty("result");
    Assert.Equal(JsonValueKind.Array, brokenEdits.ValueKind);
    Assert.Equal(0, brokenEdits.GetArrayLength());

    // Invalid params returns -32602.
    Assert.Equal(-32602, FindResponse(messages, 13).GetProperty("error").GetProperty("code").GetInt32());
  }
}
