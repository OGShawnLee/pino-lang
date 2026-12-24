using System.Buffers;
using System.Globalization;
using System.Text;
using System.Text.Json;

using Pino.Cli;
using Pino.Cli.Lsp;

namespace Pino.Compiler.Tests.Cli;

public sealed class CliLspIntelliSenseTests : IDisposable {
  private static readonly UTF8Encoding s_utf8 = new(encoderShouldEmitUTF8Identifier: false);
  private readonly string _root = Path.Combine(Path.GetTempPath(), "pino-lsp-is-" + Guid.NewGuid().ToString("N"));

  public CliLspIntelliSenseTests() {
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
  // Harness Helpers
  // ---------------------------------------------------------------------------

  private string FileUri(string relativePath) =>
      LspUri.FilePathToUri(Path.GetFullPath(Path.Combine(_root, relativePath)));

  private string WriteDiskFile(string relativePath, string content) {
    string full = Path.GetFullPath(Path.Combine(_root, relativePath));
    Directory.CreateDirectory(Path.GetDirectoryName(full)!);
    File.WriteAllText(full, content, s_utf8);
    return full;
  }

  private (int ExitCode, List<JsonElement> Messages, string Stderr) RunSession(params string[] jsonMessages) {
    using var ms = new MemoryStream();
    foreach (string json in jsonMessages) {
      byte[] body = s_utf8.GetBytes(json);
      byte[] header = Encoding.ASCII.GetBytes($"Content-Length: {body.Length}\r\n\r\n");
      ms.Write(header);
      ms.Write(body);
    }

    using var input = new MemoryStream(ms.ToArray(), writable: false);
    using var output = new MemoryStream();
    using var stderr = new StringWriter(CultureInfo.InvariantCulture);
    var env = new CliEnvironment(_ => null, IsOutputRedirected: true, SupportsAnsi: false, WorkingDirectory: _root);

    int exitCode = CliApp.RunLsp(input, output, stderr, env);
    List<JsonElement> parsed = ReadFramedMessages(output.ToArray());
    return (exitCode, parsed, stderr.ToString());
  }

  private static List<JsonElement> ReadFramedMessages(byte[] data) {
    var result = new List<JsonElement>();
    int pos = 0;
    while (pos < data.Length) {
      int headerEnd = -1;
      for (int i = pos; i + 3 < data.Length; i++) {
        if (data[i] == '\r' && data[i + 1] == '\n' && data[i + 2] == '\r' && data[i + 3] == '\n') {
          headerEnd = i;
          break;
        }
      }

      Assert.True(headerEnd >= 0);
      string headerText = Encoding.ASCII.GetString(data, pos, headerEnd - pos);
      int contentLength = -1;
      foreach (string line in headerText.Split("\r\n", StringSplitOptions.RemoveEmptyEntries)) {
        int colon = line.IndexOf(':');
        if (colon > 0 && line[..colon].Trim().Equals("Content-Length", StringComparison.OrdinalIgnoreCase)) {
          contentLength = int.Parse(line[(colon + 1)..].Trim(), CultureInfo.InvariantCulture);
        }
      }

      int bodyStart = headerEnd + 4;
      using JsonDocument doc = JsonDocument.Parse(data.AsMemory(bodyStart, contentLength));
      result.Add(doc.RootElement.Clone());
      pos = bodyStart + contentLength;
    }

    return result;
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

  private static string CompletionReq(int id, string uri, int line, int character) =>
      Req(id, "textDocument/completion", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
        p.WriteStartObject("position");
        p.WriteNumber("line", line);
        p.WriteNumber("character", character);
        p.WriteEndObject();
      });

  private static string SignatureHelpReq(int id, string uri, int line, int character) =>
      Req(id, "textDocument/signatureHelp", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
        p.WriteStartObject("position");
        p.WriteNumber("line", line);
        p.WriteNumber("character", character);
        p.WriteEndObject();
      });

  private static string InlayHintReq(int id, string uri, int startLine, int startChar, int endLine, int endChar) =>
      Req(id, "textDocument/inlayHint", p => {
        p.WriteStartObject("textDocument");
        p.WriteString("uri", uri);
        p.WriteEndObject();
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
      });

  private static JsonElement FindResponse(List<JsonElement> messages, int id) =>
      Assert.Single(messages, m => m.TryGetProperty("id", out JsonElement idEl)
          && idEl.ValueKind == JsonValueKind.Number
          && idEl.GetInt32() == id);

  private static Dictionary<string, JsonElement> ItemsByLabel(List<JsonElement> messages, int id) =>
      FindResponse(messages, id)
          .GetProperty("result")
          .EnumerateArray()
          .ToDictionary(i => i.GetProperty("label").GetString()!, StringComparer.Ordinal);

  // ---------------------------------------------------------------------------
  // 1. Member Completions (`:`) — Structs & Built-in Stdlib Types
  // ---------------------------------------------------------------------------

  [Fact]
  public void StructMemberCompletionWorksOnIncompleteTrailingColonAndShowsMutDetails() {
    string uri = FileUri("struct_comp.pino");
    string source = string.Join('\n',
        "struct Point {",
        "  pub mut x int",
        "  pub y int",
        "  pub static fn origin() Point {",
        "    return Point { x: 0, y: 0 }",
        "  }",
        "  pub mut fn shift(dx int) {",
        "    self:x += dx",
        "  }",
        "  pub fn sum() int {",
        "    return self:x + self:y",
        "  }",
        "}",
        "fn main {",
        "  val mut p = Point::origin()",
        "  p:",
        "}");

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        CompletionReq(2, uri, line: 15, character: 4), // right after `p:`
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    Dictionary<string, JsonElement> items = ItemsByLabel(messages, 2);
    Assert.True(items.ContainsKey("x"));
    Assert.True(items.ContainsKey("y"));
    Assert.True(items.ContainsKey("shift"));
    Assert.True(items.ContainsKey("sum"));
    Assert.False(items.ContainsKey("origin")); // static method excluded from `:` instance completions

    Assert.Equal(5, items["x"].GetProperty("kind").GetInt32()); // Field
    Assert.Equal("mut int", items["x"].GetProperty("detail").GetString());
    Assert.Equal("int", items["y"].GetProperty("detail").GetString());

    Assert.Equal(2, items["shift"].GetProperty("kind").GetInt32()); // Method
    Assert.Contains("mut fn shift(dx int) void", items["shift"].GetProperty("detail").GetString(), StringComparison.Ordinal);
    Assert.Contains("fn sum() int", items["sum"].GetProperty("detail").GetString(), StringComparison.Ordinal);
  }

  [Fact]
  public void BuiltinMemberCompletionsCoverStringVectorMapAndSetWithPrefixFiltering() {
    string uri = FileUri("stdlib_comp.pino");
    string source = string.Join('\n',
        "fn main {",
        "  val s = \"hello\"",
        "  val mut xs = [1, 2, 3]",
        "  val m = map[string, int] { \"a\" -> 1 }",
        "  val st = set[int] { 1, 2 }",
        "  s:",
        "  s:sub",
        "  xs:",
        "  m:",
        "  st:",
        "}");

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        CompletionReq(10, uri, line: 5, character: 4), // `s:`
        CompletionReq(11, uri, line: 6, character: 7), // `s:sub`
        CompletionReq(12, uri, line: 7, character: 5), // `xs:`
        CompletionReq(13, uri, line: 8, character: 4), // `m:`
        CompletionReq(14, uri, line: 9, character: 5), // `st:`
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    // string members
    Dictionary<string, JsonElement> strItems = ItemsByLabel(messages, 10);
    foreach (string name in new[] { "byte_len", "byte_at", "bytes", "substring", "len", "upper", "trim" }) {
      Assert.True(strItems.ContainsKey(name), $"Missing string member '{name}'.");
    }

    // prefix filter `s:sub`
    Dictionary<string, JsonElement> subItems = ItemsByLabel(messages, 11);
    Assert.Single(subItems);
    Assert.True(subItems.ContainsKey("substring"));

    // []int members with concrete element type `int`
    Dictionary<string, JsonElement> vecItems = ItemsByLabel(messages, 12);
    Assert.True(vecItems.ContainsKey("push"));
    Assert.True(vecItems.ContainsKey("len"));
    Assert.Contains("mut fn push(item int) void", vecItems["push"].GetProperty("detail").GetString(), StringComparison.Ordinal);

    // map[string, int] members
    Dictionary<string, JsonElement> mapItems = ItemsByLabel(messages, 13);
    Assert.True(mapItems.ContainsKey("keys"));
    Assert.True(mapItems.ContainsKey("values"));
    Assert.True(mapItems.ContainsKey("remove"));
    Assert.Contains("[]string", mapItems["keys"].GetProperty("detail").GetString(), StringComparison.Ordinal);
    Assert.Contains("[]int", mapItems["values"].GetProperty("detail").GetString(), StringComparison.Ordinal);

    // set[int] members
    Dictionary<string, JsonElement> setItems = ItemsByLabel(messages, 14);
    Assert.True(setItems.ContainsKey("add"));
    Assert.True(setItems.ContainsKey("remove"));
    Assert.True(setItems.ContainsKey("each"));
  }

  // ---------------------------------------------------------------------------
  // 2. Path Completions (`::`) — Enum, Union, Static Methods & Cross-file Overlay
  // ---------------------------------------------------------------------------

  [Fact]
  public void PathCompletionsCoverEnumUnionStaticMethodsAndUnsavedCrossFileModuleExports() {
    string helperDisk = WriteDiskFile(
        Path.Combine("modules", "Helper.pino"),
        "module Helper\n\npub fn from_disk() int { return 1 }\n");
    string helperUri = LspUri.FilePathToUri(helperDisk);
    string mainUri = FileUri("path_comp.pino");

    string unsavedHelper = string.Join('\n',
        "module Helper",
        "pub val Magic = 42",
        "pub fn from_overlay(x int) int { return x }",
        "fn secret() int { return 0 }");

    string mainSource = string.Join('\n',
        "import Helper",
        "enum Color {",
        "  Red",
        "  Green",
        "  Blue",
        "}",
        "union Shape {",
        "  Circle(radius float)",
        "  Empty",
        "}",
        "struct Counter {",
        "  pub value int",
        "  pub static fn zero() Counter { return Counter { value: 0 } }",
        "  pub fn get() int { return self:value }",
        "}",
        "fn main {",
        "  val a = Color::",
        "  val b = Color::R",
        "  val c = Shape::",
        "  val d = Counter::",
        "  val e = Helper::",
        "}");

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize", p => p.WriteString("rootUri", LspUri.FilePathToUri(_root))),
        DidOpen(helperUri, unsavedHelper),
        DidOpen(mainUri, mainSource),
        CompletionReq(10, mainUri, line: 16, character: 17), // `Color::`
        CompletionReq(11, mainUri, line: 17, character: 18), // `Color::R`
        CompletionReq(12, mainUri, line: 18, character: 17), // `Shape::`
        CompletionReq(13, mainUri, line: 19, character: 19), // `Counter::`
        CompletionReq(14, mainUri, line: 20, character: 18), // `Helper::`
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    Dictionary<string, JsonElement> colorItems = ItemsByLabel(messages, 10);
    Assert.Equal(["Blue", "Green", "Red"], colorItems.Keys.OrderBy(static k => k, StringComparer.Ordinal));

    Dictionary<string, JsonElement> colorPrefix = ItemsByLabel(messages, 11);
    Assert.Equal(["Red"], colorPrefix.Keys);

    Dictionary<string, JsonElement> shapeItems = ItemsByLabel(messages, 12);
    Assert.True(shapeItems.ContainsKey("Circle"));
    Assert.True(shapeItems.ContainsKey("Empty"));
    Assert.Contains("radius float", shapeItems["Circle"].GetProperty("detail").GetString(), StringComparison.Ordinal);

    Dictionary<string, JsonElement> counterItems = ItemsByLabel(messages, 13);
    Assert.Single(counterItems);
    Assert.True(counterItems.ContainsKey("zero"));
    Assert.False(counterItems.ContainsKey("get")); // instance method excluded from `::`

    Dictionary<string, JsonElement> helperItems = ItemsByLabel(messages, 14);
    Assert.True(helperItems.ContainsKey("from_overlay"));
    Assert.True(helperItems.ContainsKey("Magic"));
    Assert.False(helperItems.ContainsKey("secret")); // private symbol excluded
    Assert.False(helperItems.ContainsKey("from_disk")); // unsaved overlay replaced disk
  }

  // ---------------------------------------------------------------------------
  // 3. Lexical Scope Completions, Shadowing & Comment/String Suppression
  // ---------------------------------------------------------------------------

  [Fact]
  public void LexicalCompletionsIncludeScopePreludeKeywordsRespectShadowingAndSuppressInCommentsAndStrings() {
    string uri = FileUri("lexical.pino");
    string source = string.Join('\n',
        "val shadow = 1",            // 0: int
        "fn helper(param string) {", // 1
        "  val shadow = true",       // 2: bool shadows outer int
        "  val localVal = 10",       // 3
        "  # inside comment sq",     // 4: comment at col 21
        "  val txt = \"hello \"",    // 5: plain string at col 19
        "  sq",                      // 6: prefix `sq` at col 4
        "  ",                        // 7: empty lexical position at col 2
        "}");

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        CompletionReq(10, uri, line: 4, character: 21), // inside `# comment` -> empty
        CompletionReq(11, uri, line: 5, character: 18), // inside `"hello "` -> empty
        CompletionReq(12, uri, line: 6, character: 4),  // `sq` -> sqrt
        CompletionReq(13, uri, line: 7, character: 2),  // full lexical scope
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    Assert.Empty(ItemsByLabel(messages, 10));
    Assert.Empty(ItemsByLabel(messages, 11));

    Dictionary<string, JsonElement> sqItems = ItemsByLabel(messages, 12);
    Assert.True(sqItems.ContainsKey("sqrt"));

    Dictionary<string, JsonElement> allItems = ItemsByLabel(messages, 13);
    Assert.True(allItems.ContainsKey("param"));
    Assert.True(allItems.ContainsKey("localVal"));
    Assert.True(allItems.ContainsKey("helper"));
    Assert.True(allItems.ContainsKey("println"));
    Assert.True(allItems.ContainsKey("sqrt"));
    Assert.True(allItems.ContainsKey("struct"));
    Assert.True(allItems.ContainsKey("int"));
    Assert.True(allItems.ContainsKey("shadow"));
    // Innermost `val shadow = true` (bool) wins over outer `val shadow = 1` (int).
    Assert.Contains("bool", allItems["shadow"].GetProperty("detail").GetString(), StringComparison.Ordinal);
  }

  // ---------------------------------------------------------------------------
  // 4. Signature Help
  // ---------------------------------------------------------------------------

  [Fact]
  public void SignatureHelpCoversFunctionsStdlibMethodsBuiltinsUnionConstructorsCrossFileAndOutsideCalls() {
    string mathDisk = WriteDiskFile(
        Path.Combine("modules", "Math.pino"),
        "module Math\n\npub fn add(a int, b int) int { return a + b }\n");
    _ = mathDisk;

    string uri = FileUri("sig_help.pino");
    string source = string.Join('\n',
        "import Math",                                    // 0
        "union Shape {",                                  // 1
        "  Circle(radius float)",                         // 2
        "}",                                              // 3
        "fn combine(first int, second string) bool {",    // 4
        "  return first > 0",                             // 5
        "}",                                              // 6
        "fn main {",                                      // 7
        "  val s = \"hello world\"",                      // 8
        "  val a = combine(1, ",                          // 9: unclosed, activeParameter = 1 (col 22)
        "  val b = s:substring(0, ",                      // 10: unclosed stdlib method, activeParameter = 1 (col 26)
        "  val c = pow(2.0, ",                            // 11: unclosed prelude builtin, activeParameter = 1 (col 20)
        "  val d = Shape::Circle(",                       // 12: unclosed union constructor, activeParameter = 0 (col 25)
        "  val e = Math::add(1, ",                        // 13: unclosed cross-file call, activeParameter = 1 (col 24)
        "  val outside = 42",                             // 14: outside any call (col 18) -> null
        "}");

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize", p => p.WriteString("rootUri", LspUri.FilePathToUri(_root))),
        DidOpen(uri, source),
        SignatureHelpReq(10, uri, line: 9, character: 22),
        SignatureHelpReq(11, uri, line: 10, character: 26),
        SignatureHelpReq(12, uri, line: 11, character: 20),
        SignatureHelpReq(13, uri, line: 12, character: 25),
        SignatureHelpReq(14, uri, line: 13, character: 24),
        SignatureHelpReq(15, uri, line: 14, character: 18),
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    // 1. User function `combine(1, |`
    JsonElement sigCombine = FindResponse(messages, 10).GetProperty("result");
    Assert.Equal(0, sigCombine.GetProperty("activeSignature").GetInt32());
    Assert.Equal(1, sigCombine.GetProperty("activeParameter").GetInt32());
    JsonElement combineInfo = sigCombine.GetProperty("signatures")[0];
    Assert.Contains("fn combine(first int, second string) bool", combineInfo.GetProperty("label").GetString(), StringComparison.Ordinal);
    Assert.Equal(["first int", "second string"],
        combineInfo.GetProperty("parameters").EnumerateArray().Select(p => p.GetProperty("label").GetString()));

    // 2. Stdlib method `s:substring(0, |`
    JsonElement sigSub = FindResponse(messages, 11).GetProperty("result");
    Assert.Equal(1, sigSub.GetProperty("activeParameter").GetInt32());
    JsonElement subInfo = sigSub.GetProperty("signatures")[0];
    Assert.Contains("substring", subInfo.GetProperty("label").GetString(), StringComparison.Ordinal);
    Assert.Equal(["start int", "len int"],
        subInfo.GetProperty("parameters").EnumerateArray().Select(p => p.GetProperty("label").GetString()));

    // 3. Prelude builtin `pow(2.0, |`
    JsonElement sigPow = FindResponse(messages, 12).GetProperty("result");
    Assert.Equal(1, sigPow.GetProperty("activeParameter").GetInt32());
    Assert.Contains("fn pow(x float, y float) float",
        sigPow.GetProperty("signatures")[0].GetProperty("label").GetString(), StringComparison.Ordinal);

    // 4. Union constructor `Shape::Circle(|`
    JsonElement sigCircle = FindResponse(messages, 13).GetProperty("result");
    Assert.Equal(0, sigCircle.GetProperty("activeParameter").GetInt32());
    Assert.Contains("Shape::Circle(radius float)",
        sigCircle.GetProperty("signatures")[0].GetProperty("label").GetString(), StringComparison.Ordinal);

    // 5. Cross-file imported function `Math::add(1, |`
    JsonElement sigMath = FindResponse(messages, 14).GetProperty("result");
    Assert.Equal(1, sigMath.GetProperty("activeParameter").GetInt32());
    Assert.Contains("fn add(a int, b int) int",
        sigMath.GetProperty("signatures")[0].GetProperty("label").GetString(), StringComparison.Ordinal);

    // 6. Outside any call -> null
    Assert.Equal(JsonValueKind.Null, FindResponse(messages, 15).GetProperty("result").ValueKind);
  }

  // ---------------------------------------------------------------------------
  // 5. Type Inlay Hints
  // ---------------------------------------------------------------------------

  [Fact]
  public void InlayHintsEmitForInferredVarsAndLoopBindingsSkipExplicitAndErrorAndRespectRange() {
    string uri = FileUri("inlay.pino");
    string source = string.Join('\n',
        "fn main {",                        // 0
        "  val x = 42",                     // 1: x ends at col 7 -> `: int`
        "  val y int = 42",                 // 2: explicit annotation -> NO hint
        "  var flag = true",                // 3: flag ends at col 10 -> `: bool`
        "  val items = [\"a\", \"b\"]",     // 4: items ends at col 11 -> `: []string`
        "  for idx, item in items {",       // 5: idx ends at col 9 -> `: int`, item ends at col 15 -> `: string`
        "    println(idx, item)",           // 6
        "  }",                              // 7
        "  val broken = nonexistent_var",   // 8: ErrorType -> NO hint
        "}");                               // 9

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        // Full-file range
        InlayHintReq(10, uri, startLine: 0, startChar: 0, endLine: 9, endChar: 1),
        // Sub-range covering only lines 4..6 (excludes lines 1 and 3)
        InlayHintReq(11, uri, startLine: 4, startChar: 0, endLine: 6, endChar: 25),
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    JsonElement[] allHints = FindResponse(messages, 10).GetProperty("result").EnumerateArray().ToArray();
    var actualAll = allHints.Select(h => (
        Line: h.GetProperty("position").GetProperty("line").GetInt32(),
        Col: h.GetProperty("position").GetProperty("character").GetInt32(),
        Label: h.GetProperty("label").GetString()!,
        Kind: h.GetProperty("kind").GetInt32())).ToArray();

    Assert.Equal(
        [
          (1, 7, ": int", 1),
          (3, 10, ": bool", 1),
          (4, 11, ": []string", 1),
          (5, 9, ": int", 1),
          (5, 15, ": string", 1),
        ],
        actualAll);

    JsonElement[] rangedHints = FindResponse(messages, 11).GetProperty("result").EnumerateArray().ToArray();
    var actualRanged = rangedHints.Select(h => (
        Line: h.GetProperty("position").GetProperty("line").GetInt32(),
        Label: h.GetProperty("label").GetString()!)).ToArray();

    Assert.Equal(
        [
          (4, ": []string"),
          (5, ": int"),
          (5, ": string"),
        ],
        actualRanged);
  }

  [Fact]
  public void NestedCallSignatureHelpDeclarationGuardAndGenericStructMemberCompletion() {
    string uri = FileUri("nested_generic.pino");
    string source = string.Join('\n',
        "@@Generic[T]",                           // 0
        "struct Box {",                           // 1
        "  pub value T",                          // 2
        "  pub fn unwrap() T { return self:value }", // 3
        "}",                                      // 4
        "interface Named {",                      // 5
        "  label string",                         // 6
        "  fn greet(prefix string) string",       // 7
        "}",                                      // 8
        "fn add(a int, b int) int { return a + b }", // 9
        "fn pair(first int, second string) bool { return first > 0 }", // 10
        "fn test_all(n Named) {",                 // 11
        "  val b = Box { value: 42 }",            // 12
        "  b:",                                   // 13: col 4 -> value int, fn unwrap() int
        "  n:",                                   // 14: col 4 -> label string, fn greet(prefix string) string
        "  val r1 = pair(add(1, 2), \"ok\")",     // 15: col 24 inside add (param 1), col 28 inside pair (param 1)
        "  val r2 = n:greet(\"hi\")",             // 16: col 20 inside n:greet (param 0)
        "}");                                     // 17

    var (exitCode, messages, stderr) = RunSession(
        Req(1, "initialize"),
        DidOpen(uri, source),
        CompletionReq(10, uri, line: 13, character: 4),    // `b:` on Box[int]
        CompletionReq(11, uri, line: 14, character: 4),    // `n:` on interface Named
        SignatureHelpReq(12, uri, line: 15, character: 24), // inside `add(1, |2)`
        SignatureHelpReq(13, uri, line: 15, character: 28), // inside `pair(add(1, 2), |"ok")`
        SignatureHelpReq(14, uri, line: 16, character: 20), // inside `n:greet(|"hi")`
        SignatureHelpReq(15, uri, line: 9, character: 15),  // inside `fn add(a int, |b int)` decl -> null
        Req(99, "shutdown"),
        Notif("exit"));

    Assert.Equal(0, exitCode);
    Assert.Empty(stderr);

    Dictionary<string, JsonElement> boxItems = ItemsByLabel(messages, 10);
    Assert.Equal("int", boxItems["value"].GetProperty("detail").GetString());
    Assert.Contains("fn unwrap() int", boxItems["unwrap"].GetProperty("detail").GetString(), StringComparison.Ordinal);

    Dictionary<string, JsonElement> namedItems = ItemsByLabel(messages, 11);
    Assert.Equal("string", namedItems["label"].GetProperty("detail").GetString());
    Assert.Contains("fn greet(prefix string) string", namedItems["greet"].GetProperty("detail").GetString(), StringComparison.Ordinal);

    JsonElement sigInner = FindResponse(messages, 12).GetProperty("result");
    Assert.Contains("fn add(a int, b int) int", sigInner.GetProperty("signatures")[0].GetProperty("label").GetString(), StringComparison.Ordinal);
    Assert.Equal(1, sigInner.GetProperty("activeParameter").GetInt32());

    JsonElement sigOuter = FindResponse(messages, 13).GetProperty("result");
    Assert.Contains("fn pair(first int, second string) bool", sigOuter.GetProperty("signatures")[0].GetProperty("label").GetString(), StringComparison.Ordinal);
    Assert.Equal(1, sigOuter.GetProperty("activeParameter").GetInt32());

    JsonElement sigIface = FindResponse(messages, 14).GetProperty("result");
    Assert.Contains("fn greet(prefix string) string", sigIface.GetProperty("signatures")[0].GetProperty("label").GetString(), StringComparison.Ordinal);
    Assert.Equal(0, sigIface.GetProperty("activeParameter").GetInt32());

    Assert.Equal(JsonValueKind.Null, FindResponse(messages, 15).GetProperty("result").ValueKind);
  }
}
