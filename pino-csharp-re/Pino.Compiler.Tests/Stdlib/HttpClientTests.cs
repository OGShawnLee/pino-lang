using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

using Pino.Cli;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Tests.Conformance;
using Pino.Compiler.Tests.Vm;
using Pino.Vm;

namespace Pino.Compiler.Tests.Stdlib;

public sealed class HttpClientTests {
  private const string Report = """
      fn report(result Result[HTTPResponse, IOError]) {
        match result {
          when Result::Success(r) {
            var text = ""
            for h in r:headers { text = text + h:name + "=" + h:value + "|" }
            println(str(r:status) + ":" + r:body + ":" + text)
          }
          when Result::Failure(e) { println(e) }
        }
      }
      """ + "\n";
  private const string Get = """report(http_get("http://example.org"))""";
  private const string Post = """
      report(http_request("POST", "http://example.org:8080?x=1", [
        HTTPHeader { name: "X-Test", value: "one" },
        HTTPHeader { name: "X-Test", value: "two" }
      ], "hé"))
      """;
  private const string Invalid = "IOError::Gremlin(\"Invalid HTTP response.\")\n";
  private const string Denied = "Result::Failure(IOError::PermissionDenied(\"Network access is disabled.\"))";
  private const string Restricted = """
      println(http_request("POST", "https://invalid", []HTTPHeader, "body"))
      println(["http://example.invalid/"]:map(http_get))
      """;

  private sealed record Frame(byte[] Bytes, string Expected);
  private static readonly string[] Corpus = File.ReadAllLines(
      Path.Combine(ConformanceRunner.RepoRoot, "conformance", "stdlib-http", "frames.inc"));

  // The C suite includes this file directly. Its literals are escaped octets.
  private static byte[] Octets(string text) => Encoding.Latin1.GetBytes(Regex.Unescape(text));
  private static string RequestBytes(bool post) =>
      Encoding.UTF8.GetString(Octets(Corpus[post ? 1 : 0].Split('"')[1]));

  private static IEnumerable<Frame> Frames() {
    foreach (string line in Corpus.Skip(2)) {
      var fields = line.Split('"');
      string status = fields[0]["HTTP_CASE(".Length..].TrimEnd(' ', ',');
      string body = Encoding.UTF8.GetString(Octets(fields[3]));
      yield return new(Octets(fields[1]), status == "0" ? Invalid : $"{status}:{body}:{fields[5]}\n");
    }
  }

  private sealed class ScriptedNet(byte[] response, int fragment = 1) : IVmNet, IVmTcpStream {
    public int ReadDelay { get; init; }
    public int WriteDelay { get; init; }
    public long MonotonicMs { get; private set; }
    public string? Address { get; private set; }
    public List<byte> Sent { get; } = [];
    public int Disposed { get; private set; }
    public int Reads { get; private set; }
    private int _offset;
    private long? _readDeadline;

    public VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener) => throw new NotSupportedException();

    public VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream) {
      Assert.Null(Address);
      Address = Encoding.UTF8.GetString(address);
      stream = this;
      return null;
    }

    public VmFileError? Read(Span<byte> buffer, long deadlineMs, out int count) {
      _readDeadline ??= MonotonicMs + 30000;
      Assert.Equal(_readDeadline.Value, deadlineMs);
      Reads++;
      count = Math.Min(Math.Min(fragment, response.Length - _offset), buffer.Length);
      response.AsSpan(_offset, count).CopyTo(buffer);
      _offset += count;
      MonotonicMs += ReadDelay;
      return null;
    }

    public VmFileError? Write(ReadOnlySpan<byte> buffer, long deadlineMs, out int count) {
      Assert.Equal(30000, deadlineMs);
      count = Math.Min(fragment, buffer.Length);
      Sent.AddRange(buffer[..count]);
      MonotonicMs += WriteDelay;
      return null;
    }

    public void Dispose() => Disposed++;
  }

  private static string RunScript(IrModule module, ScriptedNet net) {
    var host = new BufferedVmHost { Net = net };
    var run = new PinoVm(module, host).Run();
    Assert.True(run.ExitCode == 0, host.StdErr);
    Assert.True(run.LeakReport!.IsClean);
    Assert.Equal(net.Address is null ? 0 : 1, net.Disposed);
    return host.StdOut;
  }

  [Fact]
  public void ScriptedFragmentsMatchTheSharedCorpus() {
    var get = VmTestHarness.BuildPostRc(Report + Get);
    var post = VmTestHarness.BuildPostRc(Report + Post);
    Assert.StartsWith("/* pino-features: v1 net http */\n", CEmitter.Emit(get), StringComparison.Ordinal);
    string plain = CEmitter.Emit(VmTestHarness.BuildPostRc("println(HTTPHeader { name: \"x\", value: \"y\" })"));
    Assert.DoesNotContain("pino-features:", plain);
    Assert.DoesNotContain("pino_http.h", plain);
    foreach (var frame in Frames()) {
      foreach (bool sendBody in new[] { false, true }) {
        var net = new ScriptedNet(frame.Bytes);
        Assert.Equal(frame.Expected, RunScript(sendBody ? post : get, net));
        Assert.Equal(sendBody ? "example.org:8080" : "example.org:80", net.Address);
        Assert.Equal(Encoding.UTF8.GetBytes(RequestBytes(sendBody)), net.Sent);
        if (frame.Expected.StartsWith("204:", StringComparison.Ordinal) || frame.Expected.StartsWith("304:", StringComparison.Ordinal)) {
          Assert.Equal(frame.Bytes.Length, net.Reads);
        }
      }
    }
  }

  [Fact]
  public void ReadAndWriteDeadlinesCoverTheEntirePhase() {
    var module = VmTestHarness.BuildPostRc(Report + Get);
    const string Timeout = "IOError::Gremlin(\"The connection timed out.\")\n";
    var slowRead = new ScriptedNet(Frames().First().Bytes) { ReadDelay = 15000, WriteDelay = 1 };
    Assert.Equal(Timeout, RunScript(module, slowRead));
    Assert.Equal(2, slowRead.Reads);
    var slowWrite = new ScriptedNet([]) { WriteDelay = 15000 };
    Assert.Equal(Timeout, RunScript(module, slowWrite));
    Assert.Equal("GE"u8.ToArray(), slowWrite.Sent);
    Assert.Equal(0, slowWrite.Reads);
  }

  [Fact]
  public void ResponseLimitsIncludeFramingAndBoundEof() {
    var module = VmTestHarness.BuildPostRc(Report + Get);
    string Run(string frame) => RunScript(module, new ScriptedNet(Encoding.ASCII.GetBytes(frame), 8192));
    const string Start = "HTTP/1.1 200 ";
    const string Ok = Start + "OK\r\n";
    Assert.Equal("200::\n", Run(Start.PadRight(8192, 'x') + "\r\n\r\n"));
    Assert.Equal(Invalid, Run(Start.PadRight(8193, 'x') + "\r\n\r\n"));
    Assert.Equal(Invalid, Run(Ok + "X:" + new string('a', 32763) + "\r\n\r\n"));
    Assert.StartsWith("200::x=", Run(Ok + "X:" + new string('a', 32762) + "\r\n\r\n"), StringComparison.Ordinal);
    Assert.Equal(Invalid, Run(Ok + string.Concat(Enumerable.Repeat("X: x\r\n", 101)) + "\r\n"));
    Assert.StartsWith("200::x=", Run(Ok + string.Concat(Enumerable.Repeat("X: x\r\n", 100)) + "\r\n"), StringComparison.Ordinal);
    string large = new('a', 1048576);
    Assert.Equal("200:" + large + ":\n", Run(Ok + "\r\n" + large));
    Assert.Equal(Invalid, Run(Ok + "\r\n" + large + "x"));
  }

  [Fact]
  public void InvalidOutputNeverConnects() {
    const string Source = """
        for url in ["https://a", "http://user@a", "http://a#b", "http://a/a b", "http://a/%gg",
                    "http://a:0", "http://a:65536", "http://a\r\nX:x", "http://a" + str(rune(0))] {
          report(http_get(url))
        }
        for name in ["Host", "connection", "CONTENT-LENGTH", "Transfer-Encoding", "bad name", ""] {
          report(http_request("GET", "http://a", [HTTPHeader { name, value: "x" }], ""))
        }
        report(http_request("POST", "http://a", [HTTPHeader { name: "X", value: "bad\r\nX: x" }], ""))
        report(http_request("TRACE", "http://a", []HTTPHeader, ""))
        var fields = []HTTPHeader
        var i = 0
        for i < 98 {
          fields:push(HTTPHeader { name: "X", value: "v" })
          i = i + 1
        }
        report(http_request("GET", "http://a", fields, ""))
        var data = "a"
        i = 0
        for i < 20 {
          data = data + data
          i = i + 1
          if i == 13 { report(http_get("http://a/" + data)) }
          if i == 15 {
            report(http_request("POST", "http://a", [HTTPHeader { name: "X", value: data }], ""))
          }
        }
        report(http_request("POST", "http://a", []HTTPHeader, data + "x"))
        """;
    var net = new ScriptedNet([]);
    string expected = string.Concat(Enumerable.Repeat("IOError::Gremlin(\"Invalid HTTP request.\")\n", 21));
    Assert.Equal(expected, RunScript(VmTestHarness.BuildPostRc(Report + Source), net));
    Assert.Null(net.Address);
    Assert.Equal(expected, Invoke(["run", "--c", "--check-memory", "-e", Report + Source]));
  }

  private static string Invoke(string[] args, string input = "") {
    using var output = new StringWriter();
    using var error = new StringWriter();
    int code = CliApp.Run(args, new StringReader(input), output, error, new CliEnvironment(Environment.GetEnvironmentVariable, true, false));
    Assert.True(code == 0, $"Exit {code}\n{output}\n{error}");
    Assert.DoesNotContain("LEAK", error.ToString());
    return output.ToString().ReplaceLineEndings("\n");
  }

  [Fact]
  public void SandboxAndNativeMcpUseTheRestrictedHostBeforeValidation() {
    var vm = VmTestHarness.Run(Restricted);
    Assert.True(vm.Result.LeakReport!.IsClean);
    Assert.Equal($"{Denied}\n[{Denied}]\n", vm.Stdout);
    Assert.Equal(vm.Stdout, PlaygroundRunner.Run(Restricted).StdOut);
    string request = JsonSerializer.Serialize(new {
      jsonrpc = "2.0",
      id = 1,
      method = "tools/call",
      @params = new { name = "pino_run", arguments = new { code = Restricted, engine = "c", check_memory = true } },
    });
    using var envelope = JsonDocument.Parse(Invoke(["mcp"], request + "\n"));
    var text = envelope.RootElement.GetProperty("result").GetProperty("content")[0].GetProperty("text");
    using var payload = JsonDocument.Parse(text.GetString()!);
    Assert.Equal(vm.Stdout, payload.RootElement.GetProperty("stdout").GetString());
  }

  [Fact]
  public void NativeTestRunnerUsesTheRestrictedHost() {
    var dir = Directory.CreateTempSubdirectory("pino-http-test-");
    try {
      string path = Path.Combine(dir.FullName, "http_test.pino");
      File.WriteAllText(path, """
          test "denied" {
            match http_get("invalid") {
              when Result::Success(r) { panic("unexpected success") }
              when Result::Failure(e) {
                match e {
                  when IOError::PermissionDenied(msg) { assert(msg == "Network access is disabled.") }
                  else { panic("network was enabled") }
                }
              }
            }
          }
          """);
      Assert.Contains("1 passed", Invoke(["test", "--c", "--strict", path]));
    } finally {
      dir.Delete(recursive: true);
    }
  }

  [Fact]
  public void ConformanceMatchesBothEnginesAndBatchLinking() {
    const string path = "stdlib-http/client.pino";
    var prepared = ConformanceRunner.PrepareCase(path);
    foreach (var engine in new[] { ConformanceEngine.ReVm, ConformanceEngine.ReC }) {
      var verdict = ConformanceRunner.Judge(path, ConformanceRunner.Run(engine, prepared));
      Assert.True(verdict.Passed, verdict.Detail);
    }
    var batch = ConformanceRunner.PrepareAndRunShardBatch([path]).BatchResult;
    Assert.True(batch.BuiltAndExecuted, batch.FailureDetail);
    Assert.True(batch.Outcomes[path].IsClean);
  }

  [Theory]
  [InlineData("--vm")]
  [InlineData("--c")]
  [InlineData("gcc")]
  public async Task LoopbackMatchesSharedFrames(string engine) {
    if (engine == "gcc" && CCompilerDriver.FindReleaseCompiler() is null) return;
    using var listener = new TcpListener(IPAddress.Loopback, 0);
    listener.Start();
    string endpoint = listener.LocalEndpoint.ToString()!;
    Frame[] frames = [.. Frames()];
    string source = Report + Post.Replace("example.org:8080", endpoint) + "\nvar i = 1\nfor i < " + frames.Length
        + " {\n" + Get.Replace("example.org", endpoint) + "\ni = i + 1\n}";
    using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(90));
    async Task Serve() {
      for (int i = 0; i < frames.Length; i++) {
        using var client = await listener.AcceptTcpClientAsync(stop.Token);
        using var stream = client.GetStream();
        string wire = RequestBytes(i == 0).Replace(i == 0 ? "example.org:8080" : "example.org", endpoint);
        byte[] request = new byte[Encoding.UTF8.GetByteCount(wire)];
        await stream.ReadExactlyAsync(request, stop.Token);
        Assert.Equal(wire, Encoding.UTF8.GetString(request));
        var bytes = frames[i].Bytes;
        await stream.WriteAsync(bytes.AsMemory(0, 1), stop.Token);
        await stream.WriteAsync(bytes.AsMemory(1), stop.Token);
      }
    }
    var server = Serve();
    try {
      string actual = engine == "gcc" ? StrictGcc(source) : Invoke(["run", engine, "--check-memory", "-e", source]);
      await server;
      Assert.Equal(string.Concat(frames.Select(frame => frame.Expected)), actual);
    } finally {
      await stop.CancelAsync();
    }
  }

  private static string StrictGcc(string source) {
    string cc = CCompilerDriver.FindReleaseCompiler()!;
    string root = ConformanceRunner.RepoRoot;
    var module = IrLowerer.Lower(VmTestHarness.Compile(source, "main.pino", false));
    IrPassPipeline.Run(module);
    var objects = RuntimeObjectCache.GetOrBuildGccObjects(root, cc, "-O2", debugRc: true, features: CBuildFeatures.Http);
    var dir = Directory.CreateTempSubdirectory("pino-http-");
    try {
      string program = Path.Combine(dir.FullName, "program.c");
      string exe = Path.Combine(dir.FullName, "program.exe");
      File.WriteAllText(program, CEmitter.Emit(module), CEmitter.Utf8NoBom);
      List<string> args = ["-O2", "-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
          "-Wno-unused-function", "-DPINO_DEBUG_RC",
          "-Iruntime-re", program, .. objects, "-lm", "-o", exe];
      if (OperatingSystem.IsWindows()) args.Add("-lws2_32");
      var build = RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.RunProcess(cc, args, root, closeStdin: true));
      Assert.True(build.ExitCode == 0, build.Stderr);
      var run = CCompilerDriver.RunExecutable(exe, failOnLeak: true, closeStdin: true, timeout: TimeSpan.FromSeconds(20));
      Assert.True(run.ExitCode == 0, run.Stderr);
      return run.Stdout.ReplaceLineEndings("\n");
    } finally {
      dir.Delete(recursive: true);
    }
  }
}
