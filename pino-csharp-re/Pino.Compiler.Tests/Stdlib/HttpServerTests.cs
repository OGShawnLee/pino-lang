using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Text;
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

public sealed class HttpServerTests {
  private const string Server = """
      fn routes(prefix string) fn (HTTPRequest) -> HTTPResponse {
        var calls = 0
        return fn (req HTTPRequest) {
          calls = calls + 1
          if req:target == "/bad" {
            return HTTPResponse { status: 200, headers: [HTTPHeader { name: "ConNection", value: "keep-alive" }], body: "" }
          }
          if req:target == "/empty" {
            return HTTPResponse { status: 204, headers: []HTTPHeader, body: "" }
          }
          if req:target == "/inspect?q" {
            return HTTPResponse { status: 200, headers: []HTTPHeader, body: req:method + req:target + req:headers[1]:name + req:headers[1]:value + req:headers[2]:value + req:body }
          }
          val parsed = json_parse(req:body) or { panic("unexpected request") }
          val header = HTTPHeader { name: "X-Route", value: prefix + str(calls) }
          return HTTPResponse { status: 200, headers: [header], body: json_stringify(parsed) }
        }
      }
      fn main {
        println(http_serve("127.0.0.1:0", routes("a captured value longer than SSO ")))
      }
      """;

  private const string Client = """
      fn client(addr string) {
        var i = 0
        for i < 12 {
          val res = http_request("POST", "http://" + addr + "/json", []HTTPHeader, "[ \"hé\", true ]") or { panic("client failed") }
          println(res:status, res:headers[2]:name, res:headers[2]:value, res:body)
          i = i + 1
        }
      }
      """;

  private const string Success = "Result::Success\n";
  private const string Denied = "Result::Failure(IOError::PermissionDenied(\"Network access is disabled.\"))\n";
  private const string Bad = "GET /bad HTTP/1.1\r\nHost: test\r\n\r\n";
  private const string Empty = "GET /empty HTTP/1.1\r\nHost: test\r\n\r\n";
  private const string Inspect = "GET /inspect?q HTTP/1.1\r\nHost: a\r\nX: one\r\nx: two\r\n\r\n";

  [Theory]
  [InlineData("fn (req string) -> 42")]
  [InlineData("fn (req HTTPRequest) -> req:body")]
  [InlineData("42")]
  public void ChecksHandlerSignature(string handler) {
    var compilation = Compilation.Create(Parser.Parse(new SourceText($"http_serve(\"a\", {handler})", "main.pino")));
    Assert.Contains(compilation.Diagnostics, d => d.Severity == DiagnosticSeverity.Error);
  }

  [Fact]
  public void ServerIsOneOrdinaryLoopAndTheSandboxDeniesBeforeListen() {
    const string Source = """
        fn reply(req HTTPRequest) HTTPResponse {
          return HTTPResponse { status: 200, headers: []HTTPHeader, body: req:body }
        }
        println(http_serve("invalid", reply))
        println(http_serve("invalid", reply))
        """;
    var run = VmTestHarness.Run(Source);
    Assert.True(run.Result.LeakReport!.IsClean);
    Assert.Equal(Denied + Denied, run.Stdout);
    var server = Assert.Single(run.Module.Functions, f => f.Name == "__pino_http_serve");
    var instructions = server.Blocks.SelectMany(b => b.Instructions).ToList();
    Assert.Single(instructions.OfType<CallClosure>());
    Assert.Contains(instructions, i => i is CallRuntime { Op: IrRuntimeOp.HttpReadRequest });
    Assert.Contains(instructions, i => i is CallRuntime { Op: IrRuntimeOp.HttpWriteResponse });
    Assert.StartsWith("/* pino-features: v1 net http */\n", CEmitter.Emit(run.Module), StringComparison.Ordinal);
    Assert.Equal(run.Stdout, PlaygroundRunner.Run(Source).StdOut);

    string request = JsonSerializer.Serialize(new {
      jsonrpc = "2.0",
      id = 1,
      method = "tools/call",
      @params = new { name = "pino_run", arguments = new { code = Source, engine = "c", check_memory = true } },
    });
    using var output = new StringWriter();
    using var error = new StringWriter();
    Assert.Equal(0, CliApp.Run(["mcp"], new StringReader(request + "\n"), output, error,
        new CliEnvironment(Environment.GetEnvironmentVariable, true, false)));
    using var envelope = JsonDocument.Parse(output.ToString());
    var text = envelope.RootElement.GetProperty("result").GetProperty("content")[0].GetProperty("text");
    using var payload = JsonDocument.Parse(text.GetString()!);
    Assert.Equal(run.Stdout, payload.RootElement.GetProperty("stdout").GetString());
  }

  [Fact]
  public void BadBindPropagatesThroughBothEngines() {
    const string Path = "stdlib-http/server.pino";
    var prepared = ConformanceRunner.PrepareCase(Path);
    foreach (var engine in new[] { ConformanceEngine.ReVm, ConformanceEngine.ReC }) {
      var verdict = ConformanceRunner.Judge(Path, ConformanceRunner.Run(engine, prepared));
      Assert.True(verdict.Passed, verdict.Detail);
    }
  }

  private sealed class Peer(string input, bool timeout = false, bool failWrite = false, Action? onClose = null) : IVmTcpStream {
    private readonly byte[] _input = Encoding.UTF8.GetBytes(input);
    private int _offset;
    private readonly List<byte> _output = [];
    public string Output => Encoding.UTF8.GetString([.. _output]);
    public int Disposals { get; private set; }

    public VmFileError? Read(Span<byte> buffer, long deadlineMs, out int count) {
      count = 0;
      if (timeout) return new(VmFileErrorKind.Other, "The connection timed out.");
      if (_offset < _input.Length) {
        buffer[0] = _input[_offset++];
        count = 1;
      }
      return null;
    }

    public VmFileError? Write(ReadOnlySpan<byte> buffer, long deadlineMs, out int count) {
      count = 0;
      if (failWrite && _output.Count > 0) return new(VmFileErrorKind.Other, "peer closed");
      _output.Add(buffer[0]);
      count = 1;
      return null;
    }

    public void Dispose() {
      Disposals++;
      onClose?.Invoke();
    }
  }

  private sealed class ScriptedNet(Peer[] peers, bool fail = false) : IVmNet, IVmTcpListener {
    public int Accepted { get; private set; }
    public int Disposals { get; private set; }
    public long MonotonicMs => 0;
    public VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream) => throw new NotSupportedException();
    public VmFileError? LocalAddress(out string address) => throw new NotSupportedException();

    public VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener) {
      listener = this;
      return null;
    }

    public VmFileError? Accept(out IVmTcpStream? stream) {
      if (Accepted > 0) Assert.Equal(1, peers[Accepted - 1].Disposals);
      stream = Accepted < peers.Length ? peers[Accepted++] : null;
      return stream is null && fail ? new(VmFileErrorKind.Other, "listener failed") : null;
    }

    public void Dispose() => Disposals++;
  }

  private static string RunServer(IVmNet net, bool optimized, string source = Server) {
    var module = IrLowerer.Lower(VmTestHarness.Compile(source, "server.pino", false));
    if (optimized) IrPassPipeline.Run(module);
    else RcInsertPass.Run(module);
    var verification = IrVerifier.VerifyAfterRc(module);
    Assert.True(verification.IsValid, string.Join("\n", verification.Errors));
    var host = new BufferedVmHost { Net = net };
    var result = new PinoVm(module, host, new PinoVmOptions { VerifyRc = true }).Run();
    Assert.True(result.ExitCode == 0, host.StdErr + result.PanicMessage);
    Assert.True(result.LeakReport!.IsClean);
    return host.StdOut;
  }

  [Theory]
  [InlineData(true, false)]
  [InlineData(false, true)]
  public void InvalidPeersSkipHandlerAndBadRepliesDoNotStopService(bool optimized, bool fail) {
    Peer[] peers = [
      new("GET / HTTP/1.1\r\n\r\n"),
      new("GET / HTTP/1.1\r\nHost: a\r\nHOST: b\r\n\r\n"),
      new("GET / HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx"),
      new("", timeout: true),
      new("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1048577\r\n\r\n"),
      new("GET / HTTP/1.1\r\nHost: a\r\n" + string.Concat(Enumerable.Repeat("X: x\r\n", 100)) + "\r\n"),
      new("PUT / HTTP/1.1\r\nHost: a\r\n\r\n"),
      new("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"),
      new(Bad), new(Empty, failWrite: true), new(Inspect), new(Empty),
    ];
    var net = new ScriptedNet(peers, fail);
    Assert.Equal(fail ? "Result::Failure(IOError::Gremlin(\"listener failed\"))\n" : Success, RunServer(net, optimized));
    Assert.Equal(1, net.Disposals);
    Assert.All(peers, p => Assert.Equal(1, p.Disposals));
    string[] expected = ["400 Bad Request", "400 Bad Request", "400 Bad Request", "408 Request Timeout",
        "413 Payload Too Large", "431 Request Header Fields Too Large", "501 Not Implemented", "501 Not Implemented",
        "500 Internal Server Error"];
    for (int i = 0; i < expected.Length; i++) {
      Assert.Equal($"HTTP/1.1 {expected[i]}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n", peers[i].Output);
    }
    Assert.Equal("H", peers[^3].Output);
    Assert.EndsWith("\r\n\r\nGET/inspect?qxonetwo", peers[^2].Output, StringComparison.Ordinal);
    Assert.Equal("HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n", peers[^1].Output);
  }

  [Fact]
  public void StepBudgetStillAppliesAcrossMalformedPeers() {
    var peers = Enumerable.Range(0, 100).Select(_ => new Peer("bad\r\n")).ToArray();
    var net = new ScriptedNet(peers);
    var result = new PinoVm(VmTestHarness.BuildPostRc(Server), new BufferedVmHost { Net = net },
        new PinoVmOptions { MaxSteps = 10 }).Run();
    Assert.Equal(PinoVmStopReason.StepLimit, result.Reason);
    Assert.Equal(11, result.Steps);
    Assert.InRange(net.Accepted, 1, peers.Length - 1);
    Assert.Equal(1, net.Disposals);
    Assert.All(peers.Take(net.Accepted), p => Assert.Equal(1, p.Disposals));
  }

  [Fact]
  public void CancellationAfterPeerClosePreventsAnotherAccept() {
    using var cancel = new CancellationTokenSource();
    var first = new Peer(Empty, onClose: cancel.Cancel);
    var net = new ScriptedNet([first, new Peer(Empty)]);
    var vm = new PinoVm(VmTestHarness.BuildPostRc(Server), new BufferedVmHost { Net = net },
        new PinoVmOptions { CancellationToken = cancel.Token });
    Assert.Throws<OperationCanceledException>(() => vm.Run());
    Assert.Equal(1, net.Accepted);
    Assert.Equal(1, first.Disposals);
    Assert.Equal(1, net.Disposals);
  }

  // Use the desktop TCP implementation with a bounded accept policy. Binding
  // port zero avoids a race between finding an unused port and starting service.
  private const int Exchanges = 14;

  private sealed class LoopbackNet : IVmNet, IVmTcpListener {
    private IVmTcpListener? _listener;
    private int _remaining = Exchanges;
    public TaskCompletionSource<string> Address { get; } = new(TaskCreationOptions.RunContinuationsAsynchronously);
    public long MonotonicMs => CliApp.DesktopNet.Instance.MonotonicMs;
    public VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream) => throw new NotSupportedException();
    public VmFileError? LocalAddress(out string address) => _listener!.LocalAddress(out address);

    public VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener) {
      listener = this;
      var error = CliApp.DesktopNet.Instance.Listen(address, out _listener);
      if (error is not null) return error;
      error = LocalAddress(out var bound);
      if (error is null) Address.SetResult(bound);
      return error;
    }

    public VmFileError? Accept(out IVmTcpStream? stream) {
      stream = null;
      return _remaining-- == 0 ? null : _listener!.Accept(out stream);
    }

    public void Dispose() => Interlocked.Exchange(ref _listener, null)?.Dispose();
  }

  private static async Task CheckRejections(string address, CancellationToken token) {
    foreach (var (input, status) in new[] { ("GET / HTTP/1.1\r\n\r\n", "400 Bad Request"), (Bad, "500 Internal Server Error") }) {
      using var socket = new TcpClient();
      await socket.ConnectAsync(IPEndPoint.Parse(address), token);
      using var stream = socket.GetStream();
      await stream.WriteAsync(Encoding.ASCII.GetBytes(input), token);
      using var reader = new StreamReader(stream);
      Assert.Equal($"HTTP/1.1 {status}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n", await reader.ReadToEndAsync(token));
    }
  }

  // Only /bad invokes the handler before the JSON requests, so the first
  // successful response must have sequence number two.
  private static string ExpectedJson => string.Concat(Enumerable.Range(2, 12).Select(i =>
      $"200 x-route a captured value longer than SSO {i} [\"hé\",true]\n"));

  [Fact]
  public async Task VmJsonLoopback() {
    using var net = new LoopbackNet();
    using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(30));
    var server = Task.Run(() => RunServer(net, true), stop.Token);
    if (await Task.WhenAny(server, net.Address.Task).WaitAsync(stop.Token) == server) {
      Assert.Fail(await server);
    }
    string address = await net.Address.Task.WaitAsync(stop.Token);
    await CheckRejections(address, stop.Token);
    string client = RunServer(CliApp.DesktopNet.Instance, true, Client + $"\nclient(\"{address}\")");
    Assert.Equal(ExpectedJson, client);
    Assert.Equal(Success, await server.WaitAsync(stop.Token));
  }

  // Wrap only accept in the test translation unit. All bind, accept, read,
  // write, close, callback and RC code runs unchanged in the native server.
  private const string BoundedAccept = """
      #include "pino_net.h"
      #include <stdio.h>
      static PinoTcpStreamResult bounded_accept(PinoTcpListener* listener) {
        static int accepted = 0;
        if (!accepted) {
          PinoNetAddrResult addr = pino_tcp_listener_local_addr(listener);
          printf("%.*s\n", (int)pino_str_len(&addr.value), pino_str_data(&addr.value));
          fflush(stdout);
          pino_str_release(addr.value);
        }
        if (accepted++ == MAX_PEERS) return (PinoTcpStreamResult){0, PINO_STR_EMPTY, NULL};
        return pino_tcp_listener_accept(listener);
      }
      #define pino_tcp_listener_accept bounded_accept

      """;

  [Theory]
  [InlineData(true)]
  [InlineData(false)]
  public async Task NativeJsonLoopback(bool gcc) {
    string root = ConformanceRunner.RepoRoot;
    string? cc = gcc ? CCompilerDriver.FindReleaseCompiler() : CCompilerDriver.FindBundledTcc(root);
    if (cc is null) return;
    var dir = Directory.CreateTempSubdirectory("pino-serve-");
    try {
      string program = Path.Combine(dir.FullName, "program.c");
      string exe = Path.Combine(dir.FullName, "program.exe");
      string source = Client + "\n" + Server.Replace("fn main {", "fn main {\n  if args():len > 0 { client(args()[0]) return }");
      var module = IrLowerer.Lower(VmTestHarness.Compile(source, "main.pino", false));
      IrPassPipeline.Run(module);
      string emitted = CEmitter.Emit(module);
      var features = CCompilerDriver.ParseFeatureManifest(emitted);
      Assert.Equal(CBuildFeatures.Json | CBuildFeatures.Http | CBuildFeatures.Net, features);
      File.WriteAllText(program, BoundedAccept + emitted, CEmitter.Utf8NoBom);
      var objects = gcc
          ? RuntimeObjectCache.GetOrBuildGccObjects(root, cc, "-O2", debugRc: true, features: features)
          : RuntimeObjectCache.GetOrBuildTccObjects(root, debugRc: true, features: features);
      List<string> args = gcc
          ? ["-O2", "-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function"]
          : [];
      args.AddRange(["-DPINO_DEBUG_RC", $"-DMAX_PEERS={Exchanges}", "-Iruntime-re", program, .. objects, "-o", exe]);
      if (gcc) args.Add("-lm");
      if (OperatingSystem.IsWindows()) args.Add(gcc ? "-lws2_32" : Path.Combine(root, "runtime-re", "ws2_32.def"));
      var build = RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.RunProcess(cc, args, root, closeStdin: true));
      Assert.True(build.ExitCode == 0, build.Stderr);

      using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(45));
      using var process = Process.Start(new ProcessStartInfo(exe) {
        UseShellExecute = false,
        CreateNoWindow = true,
        RedirectStandardInput = true,
        RedirectStandardOutput = true,
        RedirectStandardError = true,
        Environment = { ["PINO_FAIL_ON_LEAK"] = "1" },
      })!;
      try {
        process.StandardInput.Close();
        var error = process.StandardError.ReadToEndAsync(stop.Token);
        string? address = await process.StandardOutput.ReadLineAsync(stop.Token);
        Assert.NotNull(address);
        await CheckRejections(address, stop.Token);
        var client = CCompilerDriver.RunProcess(exe, [address], root, failOnLeak: true, closeStdin: true, timeout: TimeSpan.FromSeconds(20));
        Assert.True(client.ExitCode == 0, client.Stderr);
        Assert.Equal(ExpectedJson, client.Stdout.ReplaceLineEndings("\n"));
        await process.WaitForExitAsync(stop.Token);
        Assert.True(process.ExitCode == 0, await error);
        Assert.Equal(Success, (await process.StandardOutput.ReadToEndAsync(stop.Token)).ReplaceLineEndings("\n"));
      } finally {
        if (!process.HasExited) {
          process.Kill();
          await process.WaitForExitAsync();
        }
      }
    } finally {
      dir.Delete(recursive: true);
    }
  }
}
