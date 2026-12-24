using System.Text.Json;

using Pino.Cli;
using Pino.Compiler.CodeGen.C;

namespace Pino.Compiler.Tests.Cli;

public sealed class CliMcpTests {
  private static JsonElement Parse(string json) {
    using var doc = JsonDocument.Parse(json);
    return doc.RootElement.Clone();
  }

  private static JsonElement[] Session(string requests, CliEnvironment? environment = null) {
    using var input = new StringReader(requests);
    using var output = new FlushCounter();
    using var error = new StringWriter();
    environment ??= new CliEnvironment(Environment.GetEnvironmentVariable, true, false);
    int exit = CliApp.Run(["mcp"], input, output, error, environment);
    Assert.Equal(0, exit);
    Assert.Empty(error.ToString());
    string[] lines = output.ToString().Split('\n');
    Assert.Empty(lines[^1]);
    Assert.Equal(lines.Length - 1, output.Flushes);
    var replies = lines[..^1].Select(Parse).ToArray();
    Assert.All(replies, r => Assert.Equal("2.0", r.GetProperty("jsonrpc").GetString()));
    return replies;
  }

  private sealed class FlushCounter : StringWriter {
    public int Flushes { get; private set; }
    public override void Flush() => Flushes++;
  }

  private static string Call(string name, string arguments, int id = 1) =>
      $$$"""{"jsonrpc":"2.0","id":{{{id}}},"method":"tools/call","params":{"name":"{{{name}}}","arguments":{{{arguments}}}}}""";

  private static JsonElement Payload(JsonElement response, bool ok = true) {
    var result = response.GetProperty("result");
    var content = Assert.Single(result.GetProperty("content").EnumerateArray());
    Assert.Equal("text", content.GetProperty("type").GetString());
    var payload = Parse(content.GetProperty("text").GetString()!);
    Assert.True(payload.GetProperty("ok").GetBoolean() == ok, payload.GetRawText());
    Assert.Equal(!ok, result.GetProperty("isError").GetBoolean());
    return payload;
  }

  private static JsonElement Invoke(string name, string arguments, bool ok = true) =>
      Payload(Assert.Single(Session(Call(name, arguments))), ok);

  [Fact]
  public void LifecycleIgnoresNotificationsAndListsAllSchemas() {
    var replies = Session("""
        {"jsonrpc":"2.0","id":"hello","method":"initialize","params":{"protocolVersion":"2024-11-05"}}
        {"jsonrpc":"2.0","method":"notifications/initialized"}
        {"jsonrpc":"2.0","method":"notifications/other"}
        {"jsonrpc":"2.0","id":2,"method":"ping"}
        {"jsonrpc":"2.0","id":3,"method":"tools/list"}
        """);
    Assert.Equal(3, replies.Length);
    Assert.Equal("hello", replies[0].GetProperty("id").GetString());
    var init = replies[0].GetProperty("result");
    Assert.Equal("2024-11-05", init.GetProperty("protocolVersion").GetString());
    Assert.Empty(init.GetProperty("capabilities").GetProperty("tools").EnumerateObject());
    Assert.Equal("pino", init.GetProperty("serverInfo").GetProperty("name").GetString());
    Assert.Equal(CliApp.GetVersion(), init.GetProperty("serverInfo").GetProperty("version").GetString());
    Assert.Equal(2, replies[1].GetProperty("id").GetInt32());
    Assert.Empty(replies[1].GetProperty("result").EnumerateObject());

    var tools = replies[2].GetProperty("result").GetProperty("tools").EnumerateArray()
        .ToDictionary(t => t.GetProperty("name").GetString()!);
    Assert.Equal(5, tools.Count);
    foreach (string name in new[] { "pino_check", "pino_run", "pino_ir", "pino_explain", "pino_spec_lookup" }) {
      Assert.NotEmpty(tools[name].GetProperty("description").GetString()!);
      var schema = tools[name].GetProperty("inputSchema");
      Assert.Equal("object", schema.GetProperty("type").GetString());
      string required = name == "pino_spec_lookup" ? "query" : "code";
      Assert.Equal(required, Assert.Single(schema.GetProperty("required").EnumerateArray()).GetString());
      Assert.Equal("string", schema.GetProperty("properties").GetProperty(required).GetProperty("type").GetString());
    }

    var run = tools["pino_run"].GetProperty("inputSchema").GetProperty("properties");
    Assert.Equal("integer", run.GetProperty("max_steps").GetProperty("type").GetString());
    Assert.Equal("boolean", run.GetProperty("check_memory").GetProperty("type").GetString());
    Assert.Equal(["vm", "c"], run.GetProperty("engine").GetProperty("enum").EnumerateArray().Select(x => x.GetString()));
    var ir = tools["pino_ir"].GetProperty("inputSchema").GetProperty("properties");
    Assert.Equal(11, ir.GetProperty("pass").GetProperty("enum").GetArrayLength());
  }

  [Fact]
  public void BadRequestsDoNotEndTheSession() {
    var replies = Session("""
        {bad json
        {"jsonrpc":"2.0","id":1,"method":"missing"}
        {"jsonrpc":"2.0","id":2,"method":"tools/call"}
        {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"pino_check","arguments":{}}}
        {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"pino_run","arguments":{"code":"","max_steps":0}}}
        {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"pino_ir","arguments":{"code":"","pass":"wrong"}}}
        {"jsonrpc":"2.0","id":6,"method":"ping"}
        """);
    Assert.Equal(7, replies.Length);
    Assert.Equal(JsonValueKind.Null, replies[0].GetProperty("id").ValueKind);
    Assert.Equal(-32700, replies[0].GetProperty("error").GetProperty("code").GetInt32());
    Assert.Equal(-32601, replies[1].GetProperty("error").GetProperty("code").GetInt32());
    Assert.All(replies[2..6], r => Assert.Equal(-32602, r.GetProperty("error").GetProperty("code").GetInt32()));
    Assert.Equal(6, replies[6].GetProperty("id").GetInt32());
    Assert.Empty(replies[6].GetProperty("result").EnumerateObject());
  }

  [Fact]
  public void CheckReportsStructuredDiagnostics() {
    var clean = Invoke("pino_check", """{"code":"fn main { println(42) }"}""");
    Assert.Equal(0, clean.GetProperty("errorCount").GetInt32());
    Assert.Empty(clean.GetProperty("diagnostics").EnumerateArray());
    var bad = Invoke("pino_check", """{"code":"fn main {\n val x int = true\n}","filename":"example.pino"}""", false);
    Assert.Equal(1, bad.GetProperty("errorCount").GetInt32());
    Assert.Equal(0, bad.GetProperty("warningCount").GetInt32());
    var error = Assert.Single(bad.GetProperty("diagnostics").EnumerateArray());
    Assert.Equal("example.pino", error.GetProperty("file").GetString());
    Assert.Equal("error", error.GetProperty("severity").GetString());
    Assert.StartsWith("PN", error.GetProperty("code").GetString(), StringComparison.Ordinal);
    Assert.Equal(2, error.GetProperty("line").GetInt32());
    Assert.Equal(2, error.GetProperty("endLine").GetInt32());
    Assert.True(error.GetProperty("endCol").GetInt32() > error.GetProperty("col").GetInt32());
    Assert.NotEmpty(error.GetProperty("message").GetString()!);
    Assert.True(error.TryGetProperty("hint", out _));
  }

  [Fact]
  public void VmSurvivesLoopPanicAndCompileErrorThenRunsWithMemoryChecks() {
    var replies = Session(string.Join('\n',
        Call("pino_run", """{"code":"fn main { for { } }","max_steps":10}"""),
        Call("pino_run", """{"code":"fn main { panic(\"oops\") }"}""", 2),
        Call("pino_run", """{"code":"fn main { val x int = true }"}""", 3),
        Call("pino_run", """{"code":"fn main { println(42) }","check_memory":true}""", 4)));
    Assert.Equal(4, replies.Length);
    var loop = Payload(replies[0], false);
    Assert.Equal(1, loop.GetProperty("exitCode").GetInt32());
    Assert.Contains("step limit", loop.GetProperty("stderr").GetString(), StringComparison.Ordinal);
    Assert.Contains("11 loop iterations", loop.GetProperty("stderr").GetString(), StringComparison.Ordinal);
    var panic = Payload(replies[1], false);
    Assert.Equal(101, panic.GetProperty("exitCode").GetInt32());
    Assert.Contains("oops", panic.GetProperty("stderr").GetString(), StringComparison.Ordinal);
    var bad = Payload(replies[2], false);
    Assert.Equal("<mcp>", bad.GetProperty("diagnostics")[0].GetProperty("file").GetString());
    var run = Payload(replies[3]);
    Assert.Equal(0, run.GetProperty("exitCode").GetInt32());
    Assert.Equal("42\n", run.GetProperty("stdout").GetString());
    Assert.Empty(run.GetProperty("stderr").GetString()!);
  }

  [Fact]
  public void NativeRunReturnsAllocationStats() {
    var run = Invoke("pino_run", """
        {"code":"fn main { val x = [1 2 3] println(x:len) }","engine":"c","opt":"low","stats":true,"check_memory":true}
        """);
    Assert.Equal(0, run.GetProperty("exitCode").GetInt32());
    Assert.Equal("3\n", run.GetProperty("stdout").GetString()!.ReplaceLineEndings("\n"));
    Assert.Contains("PINO_STATS allocs=", run.GetProperty("stderr").GetString(), StringComparison.Ordinal);
    Assert.True(run.GetProperty("stats").GetProperty("allocs").GetInt64() > 0);
  }

  [Theory]
  [InlineData("pre-rc", false)]
  [InlineData("bce", true)]
  [InlineData("all", true)]
  public void IrStopsAtRequestedPass(string pass, bool hasRc) {
    var result = Invoke("pino_ir", $$"""{"code":"fn main { println(42) }","pass":"{{pass}}"}""");
    string ir = result.GetProperty("ir").GetString()!;
    Assert.Contains("fn main(", ir, StringComparison.Ordinal);
    Assert.Equal(hasRc, ir.Contains("rc_dec", StringComparison.Ordinal));
  }

  [Fact]
  public void IrFiltersByFunctionAndReportsErrors() {
    var result = Invoke("pino_ir", """{"code":"fn helper { println(42) }\nfn main { helper() }","fn":"helper","pass":"pre-rc"}""");
    string ir = result.GetProperty("ir").GetString()!;
    Assert.Contains("fn helper(", ir, StringComparison.Ordinal);
    Assert.DoesNotContain("fn main(", ir, StringComparison.Ordinal);
    var missing = Invoke("pino_ir", """{"code":"fn main {}","fn":"absent"}""", false);
    Assert.Contains("absent", missing.GetProperty("error").GetString(), StringComparison.Ordinal);
    var bad = Invoke("pino_ir", """{"code":"fn main { val x int = true }"}""", false);
    Assert.NotEmpty(bad.GetProperty("diagnostics").EnumerateArray());
  }

  [Fact]
  public void ExplainHandlesKnownAndUnknownCodes() {
    var known = Invoke("pino_explain", """{"code":"PN1018"}""");
    Assert.Contains("semicolons", known.GetProperty("explanation").GetString(), StringComparison.Ordinal);
    var unknown = Invoke("pino_explain", """{"code":"PN9999"}""", false);
    Assert.Equal("PN9999", unknown.GetProperty("code").GetString());
    Assert.Contains("PN9999", unknown.GetProperty("error").GetString(), StringComparison.Ordinal);
  }

  [Fact]
  public void SpecLookupRanksExactIdsAndCountsMatchesBeforeLimiting() {
    var replies = Session(string.Join('\n',
        Call("pino_spec_lookup", """{"query":"vec-e4"}"""),
        Call("pino_spec_lookup", """{"query":"borrow","limit":2}""", 2),
        Call("pino_spec_lookup", """{"query":"VeCtOr","limit":2}""", 3),
        Call("pino_spec_lookup", """{"query":"spec/features/","limit":500}""", 4)));
    var exact = Payload(replies[0]).GetProperty("rules")[0];
    Assert.Equal("VEC-E4", exact.GetProperty("id").GetString());
    Assert.Equal("spec/features/vectors.md", exact.GetProperty("file").GetString());
    Assert.True(exact.GetProperty("line").GetInt32() > 0);
    Assert.NotEmpty(exact.GetProperty("section").GetString()!);
    Assert.NotEmpty(exact.GetProperty("summary").GetString()!);

    // Some versions of the index don't mention borrowing.
    string index = Path.Combine(CCompilerDriver.FindRepositoryRoot(), "spec", "rules.json");
    using var doc = JsonDocument.Parse(File.ReadAllBytes(index));
    int count = doc.RootElement.GetProperty("rules").EnumerateArray().Count(rule =>
        new[] { "id", "file", "summary" }.Any(key => rule.GetProperty(key).GetString()!.Contains("borrow", StringComparison.OrdinalIgnoreCase)));
    var borrow = Payload(replies[1]);
    Assert.Equal(count, borrow.GetProperty("totalMatches").GetInt32());
    Assert.Equal(Math.Min(2, count), borrow.GetProperty("rules").GetArrayLength());
    var vector = Payload(replies[2]);
    Assert.True(vector.GetProperty("totalMatches").GetInt32() > 2);
    Assert.Equal(2, vector.GetProperty("rules").GetArrayLength());
    Assert.Equal(100, Payload(replies[3]).GetProperty("rules").GetArrayLength());
  }

  [Fact]
  public void StandaloneInstallReportsMissingSpec() {
    string dir = Path.GetTempPath();
    var env = new CliEnvironment(_ => null, true, false, WorkingDirectory: dir, ExecutablePath: Path.Combine(dir, "pino"));
    var reply = Assert.Single(Session(Call("pino_spec_lookup", """{"query":"VEC-E4"}"""), env));
    Assert.Contains("spec/rules.json", Payload(reply, false).GetProperty("error").GetString(), StringComparison.Ordinal);
  }
}
