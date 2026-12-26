using System.Text.Json;

using Pino.Cli;
using Pino.Compiler.Tests.Vm;
using Pino.Vm;

namespace Pino.Compiler.Tests.Cli;

public sealed class ProcessAndStderrTests {
  private const string Disabled = "Result::Failure(IOError::PermissionDenied(\"Process execution is disabled.\"))\n";
  private const string DeniedSource = """
      fn attempt() Result[ProcessResult, IOError] {
        return exec_process("pino-missing-command-152", []string)
      }
      println(attempt())
      """;

  [Fact]
  public void BufferedAndPlaygroundHostsDenyExecutionAndHideTempPaths() {
    string source = DeniedSource + "\nprintln(temp_dir())\neprintln(\"denied\", 42)";
    PlaygroundResult playground = PlaygroundRunner.Run(source);
    Assert.Equal(0, playground.ExitCode);
    Assert.Equal(Disabled + "/tmp\n", playground.StdOut);
    Assert.Equal("denied 42\n", playground.StdErr);
    VmRun buffered = VmTestHarness.Run(source);
    Assert.Equal(0, buffered.Result.ExitCode);
    Assert.Equal(playground.StdOut, buffered.Stdout);
    Assert.Equal(playground.StdErr, buffered.Stderr);
  }

  [Theory]
  [InlineData("vm")]
  [InlineData("c")]
  public void McpDeniesProcessBeforeNativeLaunch(string engine) {
    string request = JsonSerializer.Serialize(new {
      jsonrpc = "2.0",
      id = 1,
      method = "tools/call",
      @params = new { name = "pino_run", arguments = new { code = DeniedSource, engine, check_memory = true } },
    });
    using var output = new StringWriter();
    using var error = new StringWriter();
    var environment = new CliEnvironment(_ => null, true, false);
    Assert.Equal(0, CliApp.Run(["mcp"], new StringReader(request + "\n"), output, error, environment));
    Assert.Empty(error.ToString());
    using var response = JsonDocument.Parse(output.ToString());
    var result = response.RootElement.GetProperty("result");
    using var payload = JsonDocument.Parse(result.GetProperty("content")[0].GetProperty("text").GetString()!);
    Assert.True(payload.RootElement.GetProperty("ok").GetBoolean(), payload.RootElement.GetRawText());
    Assert.Equal(Disabled, payload.RootElement.GetProperty("stdout").GetString());
  }

  [Fact]
  public void DesktopRunsUseExactArgumentsClosedInputAndSeparateStreams() {
    DirectoryInfo root = Directory.CreateTempSubdirectory("pino process ");
    try {
      var environment = new CliEnvironment(Environment.GetEnvironmentVariable, true, false, WorkingDirectory: root.FullName);
      string child = Path.Combine(root.FullName, OperatingSystem.IsWindows() ? "child tool.exe" : "child tool");
      File.WriteAllText(Path.Combine(root.FullName, "child.pino"), """
          fn main {
            val input = readline() or { yield "eof" }
            if args():len == 0 {
              println(input)
              eprintln("child error π")
              return
            }
            println(args()[0], args()[1], args()[2]:len, args()[3], args()[4])
            for 2048 {
              eprintln("error-0123456789")
              println("output-0123456789")
            }
            exit(37)
          }
          """);
      Invoke(["build", "child.pino", "-o", child], environment);
      File.WriteAllText(Path.Combine(root.FullName, "main.pino"), """
          fn main {
            eprintln("warning", 42, true)
            eprintln()
            val values = [1, 2]
            values:each(eprintln)
            println(is_dir(temp_dir()))
            val ok ProcessResult = exec_process(args()[0], []string) or { panic("launch failed") }
            println(ok:exit_code, ok:stdout:trim(), ok:stderr:trim())
            val arguments = ["two words", "a\"b", "", "end\\", "& * | ;"]
            val big = exec_process(args()[0], arguments) or { panic("second launch failed") }
            println(big:exit_code, big:stdout:len > 16384, big:stderr:len > 16384)
            println(big:stdout:starts_with("two words a\"b 0 end\\ & * | ;"), big:stderr:starts_with("error-"))
            println(big:stdout:trim():ends_with("output-0123456789"), big:stderr:trim():ends_with("error-0123456789"))
            println(exec_process("pino-missing-command-152", []string))
            val nul = str(rune(0))
            println(exec_process("bad" + nul, []string))
            println(exec_process(args()[0], [nul]))
          }
          """);
      foreach (string engine in new[] { "--vm", "--c" }) {
        var (stdout, stderr) = Invoke(["run", engine, "--check-memory", "main.pino", "--", child], environment);
        Assert.Equal("warning 42 true\n\n1\n2\n", stderr);
        Assert.Equal("""
            true
            0 eof child error π
            37 true true
            true true
            true true
            Result::Failure(IOError::NotFound("pino-missing-command-152"))
            Result::Failure(IOError::Gremlin("Process arguments cannot contain NUL."))
            Result::Failure(IOError::Gremlin("Process arguments cannot contain NUL."))
            """ + "\n", stdout);
      }
    } finally {
      root.Delete(recursive: true);
    }
  }

  private static (string Stdout, string Stderr) Invoke(string[] args, CliEnvironment environment) {
    using var output = new StringWriter();
    using var error = new StringWriter();
    int code = CliApp.Run(args, TextReader.Null, output, error, environment);
    Assert.True(code == 0, $"Exit {code}\n{output}\n{error}");
    return (output.ToString().ReplaceLineEndings("\n"), error.ToString().ReplaceLineEndings("\n"));
  }
}
