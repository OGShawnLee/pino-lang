using System.Text.Json;

using Pino.Cli;
using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Tests.Conformance;
using Pino.Compiler.Tests.Vm;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.Stdlib;

public sealed class TcpStdlibTests {
  private const string Denied = "Result::Failure(IOError::PermissionDenied(\"Network access is disabled.\"))\n";
  private const string Restricted = """
      fn attempt() Result[TCPStream, IOError] { return tcp_connect("invalid host") }
      println(attempt())
      println(tcp_listen("not an address"))
      """;
  private const string Loopback = """
      fn one(s TCPStream) int {
        val data = s:read(1) or { panic("read") }
        return int(data[0])
      }
      fn main {
        val server TCPListener = tcp_listen("127.0.0.1:0") or { panic("listen") }
        val address = server:local_addr() or { panic("local_addr") }
        val client TCPStream = tcp_connect(address) or { panic("connect") }
        val peer = server:accept() or { panic("accept") }
        val alias = client
        println(client:read(0))
        println(peer:read(1048577))
        println(client:write([]byte))
        println(client:write([byte(65), byte(0), byte(255)]))
        println(one(peer), one(peer), one(peer))
        alias:close()
        client:close()
        println(peer:read(8))
        println(client:read(1))
        println(client:write([]byte))
        server:close()
        println(server:local_addr())
        println(server:accept())
        println(tcp_connect("127.0.0.1:0"))
        println(tcp_listen("localhost:0"))
      }
      """;
  private const string Expected = """
      Result::Failure(IOError::Gremlin("The read size must be between 1 and 1048576 bytes."))
      Result::Failure(IOError::Gremlin("The read size must be between 1 and 1048576 bytes."))
      Result::Success
      Result::Success
      65 0 255
      Result::Success([])
      Result::Failure(IOError::Gremlin("This socket is closed."))
      Result::Failure(IOError::Gremlin("This socket is closed."))
      Result::Failure(IOError::Gremlin("This socket is closed."))
      Result::Failure(IOError::Gremlin("This socket is closed."))
      Result::Failure(IOError::Gremlin("Invalid network address."))
      Result::Failure(IOError::Gremlin("Invalid network address."))
      """ + "\n";

  [Theory]
  [InlineData("fn compare(s TCPStream) bool { return s == s }", "cannot be compared")]
  [InlineData("fn compare(l TCPListener) bool { return l != l }", "cannot be compared")]
  [InlineData("val x = TCPListener {}", "not a struct type")]
  [InlineData("val x = TCPStream {}", "not a struct type")]
  [InlineData("fn peek(s TCPStream) { println(s:fd) }", "does not have member")]
  [InlineData("val m = map[TCPStream, int]", "map key")]
  [InlineData("val s = set[TCPListener]", "set element")]
  [InlineData("val s = set[Option[TCPListener]]", "set element")]
  [InlineData("fn eq(s TCPStream) bool { return s in [s] }", "cannot be compared")]
  [InlineData("fn eq(s TCPStream) bool { return [s] == [s] }", "cannot be compared")]
  [InlineData("fn use(s TCPStream) bool { return eq(s) }\n@@Generic[T]\nfn eq(s T) bool { return s == s }", "cannot be compared")]
  [InlineData("@@Generic[T]\nfn bad(x T) { val m = map[T, int] }\nfn use(s TCPStream) { bad(s) }", "map key")]
  [InlineData("@@Generic[T]\nfn eq(s T) bool { return s == s }\n@@Generic[U]\nfn relay(s U) bool { return eq(s) }\nfn use(s TCPStream) bool { return relay(s) }", "cannot be compared")]
  public void OpaqueResourcesAreChecked(string source, string message) {
    var compilation = Compilation.Create(Parser.Parse(new SourceText(source, "main.pino")));
    Assert.Contains(compilation.Diagnostics, d => d.Severity == DiagnosticSeverity.Error && d.Message.Contains(message, StringComparison.Ordinal));
  }

  [Fact]
  public void FeatureIsOptInAndResourcesHaveRcDescriptors() {
    var ordinary = VmTestHarness.BuildPostRc("println(42)");
    Assert.DoesNotContain("pino-features:", CEmitter.Emit(ordinary));
    Assert.DoesNotContain("pino_net.h", CEmitter.Emit(ordinary));
    var module = VmTestHarness.BuildPostRc(Loopback);
    var resources = module.Types.Types.OfType<IrResourceType>().ToArray();
    Assert.Equal(2, resources.Length);
    Assert.All(resources, t => {
      Assert.True(t.IsRcManaged);
      Assert.False(t.IsCoWContainer);
      Assert.Contains(module.RcDescriptors, d => d.Type == t.Id && d.Kind == IrRcDescriptorKind.Resource);
    });
    string c = CEmitter.Emit(module);
    Assert.StartsWith("/* pino-features: v1 net */\n", c, StringComparison.Ordinal);
    Assert.Contains("#include \"pino_net.h\"", c);
  }

  [Fact]
  public void FixedSignatureCallbacksUseTheSameSandbox() {
    var run = VmTestHarness.Run("""
        println(["example.invalid:1"]:map(tcp_connect))
        println(["127.0.0.1:0"]:map(tcp_listen))
        """);
    Assert.Equal($"[{Denied.TrimEnd()}]\n[{Denied.TrimEnd()}]\n", run.Stdout);
    Assert.True(run.Result.LeakReport!.IsClean);
  }

  [Theory]
  [InlineData("--vm")]
  [InlineData("--c")]
  public void TestRunnerDeniesNetwork(string engine) {
    var dir = Directory.CreateTempSubdirectory("pino-test-net-");
    try {
      string path = Path.Combine(dir.FullName, "net_test.pino");
      File.WriteAllText(path, """
          test "sandbox" {
            match tcp_listen("invalid") {
              when Result::Success(server) { server:close() panic("unexpected listener") }
              when Result::Failure(e) {
                match e {
                  when IOError::PermissionDenied(msg) { assert(msg == "Network access is disabled.") }
                  else { panic("network was enabled") }
                }
              }
            }
          }
          """);
      Assert.Contains("1 passed", Invoke(["test", engine, "--strict", path]));
    } finally {
      dir.Delete(recursive: true);
    }
  }

  [Fact]
  public void SandboxDeniesBeforeValidation() {
    var run = VmTestHarness.Run(Restricted);
    Assert.Equal(Denied + Denied, run.Stdout);
    Assert.True(run.Result.LeakReport!.IsClean);
    var playground = PlaygroundRunner.Run(Restricted);
    Assert.True(playground.Succeeded, playground.StdErr);
    Assert.Equal(run.Stdout, playground.StdOut);
  }

  [Theory]
  [InlineData("vm")]
  [InlineData("c")]
  public void McpUsesRestrictedHostBeforeNativeLaunch(string engine) {
    string request = JsonSerializer.Serialize(new {
      jsonrpc = "2.0",
      id = 1,
      method = "tools/call",
      @params = new { name = "pino_run", arguments = new { code = Restricted, engine, check_memory = true } },
    });
    string response = Invoke(["mcp"], request + "\n");
    using var envelope = JsonDocument.Parse(response);
    var result = envelope.RootElement.GetProperty("result");
    using var payload = JsonDocument.Parse(result.GetProperty("content")[0].GetProperty("text").GetString()!);
    Assert.True(payload.RootElement.GetProperty("ok").GetBoolean(), payload.RootElement.GetRawText());
    Assert.Equal(Denied + Denied, payload.RootElement.GetProperty("stdout").GetString());
  }

  private static string Invoke(string[] args, string input = "") {
    using var output = new StringWriter();
    using var error = new StringWriter();
    int code = CliApp.Run(args, new StringReader(input), output, error, new CliEnvironment(Environment.GetEnvironmentVariable, true, false));
    Assert.True(code == 0, $"Exit {code}\n{output}\n{error}");
    Assert.DoesNotContain("LEAK", error.ToString());
    return output.ToString().ReplaceLineEndings("\n");
  }

  [Theory]
  [InlineData("--vm")]
  [InlineData("--c")]
  public void DesktopLoopback(string engine) {
    Assert.Equal(Expected, Invoke(["run", engine, "--check-memory", "-e", Loopback]));
  }

  [Fact]
  public void StrictGccLoopback() {
    if (CCompilerDriver.FindReleaseCompiler() is not { } cc) return;
    string root = ConformanceRunner.RepoRoot;
    var module = IrLowerer.Lower(VmTestHarness.Compile(Loopback, "main.pino", false));
    IrPassPipeline.Run(module);
    var objects = RuntimeObjectCache.GetOrBuildGccObjects(root, cc, "-O2", debugRc: true, features: CBuildFeatures.Net);
    string dir = Directory.CreateTempSubdirectory("pino-tcp-").FullName;
    try {
      string program = Path.Combine(dir, "program.c");
      string exe = Path.Combine(dir, "program.exe");
      File.WriteAllText(program, CEmitter.Emit(module), CEmitter.Utf8NoBom);
      List<string> args = ["-O2", "-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror",
          "-Wno-unused-function", "-DPINO_DEBUG_RC",
          "-Iruntime-re", program, .. objects, "-lm", "-o", exe];
      if (OperatingSystem.IsWindows()) args.Add("-lws2_32");
      var build = RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.RunProcess(cc, args, root, closeStdin: true));
      Assert.True(build.ExitCode == 0, build.Stderr);
      var run = CCompilerDriver.RunExecutable(exe, failOnLeak: true, closeStdin: true, timeout: TimeSpan.FromSeconds(10));
      Assert.True(run.ExitCode == 0, run.Stderr);
      Assert.Equal(Expected, run.Stdout.ReplaceLineEndings("\n"));
    } finally {
      Directory.Delete(dir, recursive: true);
    }
  }

  [Fact]
  public void NetworkConformanceCasesMatchBothEngines() {
    foreach (string path in ConformanceRunner.DiscoverCases().Where(p => p.StartsWith("stdlib-net/", StringComparison.Ordinal))) {
      var prepared = ConformanceRunner.PrepareCase(path);
      foreach (var engine in new[] { ConformanceEngine.ReVm, ConformanceEngine.ReC }) {
        var verdict = ConformanceRunner.Judge(path, ConformanceRunner.Run(engine, prepared));
        Assert.True(verdict.Passed, $"{path} {engine} {verdict.Detail}");
      }
    }
  }

  private sealed class ScriptedNet : IVmNet, IVmTcpStream {
    public int Disposals { get; private set; }
    public List<int> DisposalsAtConnect { get; } = [];
    public long MonotonicMs { get; set; }
    public int DelayMs { get; init; } = 100;
    public List<byte> Written { get; } = [];
    public List<long> Deadlines { get; } = [];

    public VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener) =>
        throw new NotSupportedException();

    public VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream) {
      DisposalsAtConnect.Add(Disposals);
      stream = this;
      return null;
    }

    public VmFileError? Read(Span<byte> buffer, long deadlineMs, out int count) {
      buffer[0] = 42;
      count = 1;
      return null;
    }

    public VmFileError? Write(ReadOnlySpan<byte> buffer, long deadlineMs, out int count) {
      Deadlines.Add(deadlineMs);
      Written.Add(buffer[0]);
      MonotonicMs += DelayMs;
      count = 1;
      return null;
    }

    public void Dispose() => Disposals++;
  }

  [Fact]
  public void PartialWritesShareADeadlineAndAliasCloseInvalidatesTheStream() {
    var module = VmTestHarness.BuildPostRc("""
        val stream = tcp_connect("fake:1") or { panic("connect") }
        val alias = stream
        println(stream:write("abc":bytes()))
        println(stream:read(9))
        alias:close()
        println(stream:read(1))
        """);
    var net = new ScriptedNet();
    var host = new BufferedVmHost { Net = net };
    var result = new PinoVm(module, host).Run();
    Assert.Equal(0, result.ExitCode);
    Assert.True(result.LeakReport!.IsClean);
    Assert.Equal("Result::Success\nResult::Success([42])\nResult::Failure(IOError::Gremlin(\"This socket is closed.\"))\n", host.StdOut);
    Assert.Equal("abc"u8.ToArray(), net.Written);
    Assert.Equal([30000L, 30000L, 30000L], net.Deadlines);
    Assert.Equal(1, net.Disposals);
  }

  [Fact]
  public void PartialProgressDoesNotRestartTheWriteTimeout() {
    var module = VmTestHarness.BuildPostRc("""
        val stream = tcp_connect("fake:1") or { panic("connect") }
        println(stream:write("abcd":bytes()))
        """);
    var net = new ScriptedNet { DelayMs = 15000 };
    var host = new BufferedVmHost { Net = net };
    var result = new PinoVm(module, host).Run();
    Assert.True(result.LeakReport!.IsClean);
    Assert.Equal("ab"u8.ToArray(), net.Written);
    Assert.Equal("Result::Failure(IOError::Gremlin(\"The connection timed out.\"))\n", host.StdOut);
    Assert.Equal(1, net.Disposals);
  }

  [Fact]
  public void FinalReleaseClosesBeforeTheNextCall() {
    var module = VmTestHarness.BuildPostRc("""
        fn once() {
          val stream = tcp_connect("fake:1") or { panic("connect") }
          println(stream:read(1))
        }
        once()
        once()
        """);
    var net = new ScriptedNet();
    var host = new BufferedVmHost { Net = net };
    var result = new PinoVm(module, host).Run();
    Assert.True(result.LeakReport!.IsClean);
    Assert.Equal([0, 1], net.DisposalsAtConnect);
    Assert.Equal(2, net.Disposals);
  }

  [Theory]
  [InlineData("println(s)", PinoVmStopReason.Completed)]
  [InlineData("panic(\"stop\")", PinoVmStopReason.Panicked)]
  [InlineData("exit(5)", PinoVmStopReason.Exited)]
  public void FinalDropAndAbandonedFramesDisposeExactlyOnce(string statement, PinoVmStopReason reason) {
    string source = "fn main { val s = tcp_connect(\"fake:1\") or { panic(\"connect\") }\n" + statement + "\n}";
    var net = new ScriptedNet();
    var host = new BufferedVmHost { Net = net };
    var result = new PinoVm(VmTestHarness.BuildPostRc(source), host).Run();
    Assert.Equal(reason, result.Reason);
    if (reason == PinoVmStopReason.Completed) Assert.True(result.LeakReport!.IsClean);
    Assert.Equal(1, net.Disposals);
  }
}
