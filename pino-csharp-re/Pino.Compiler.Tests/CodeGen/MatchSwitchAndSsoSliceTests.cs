using System.Text.RegularExpressions;

using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.Parsing;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.CodeGen;

/// <summary>
/// C99 codegen, runtime parity (VM, TCC, strict GCC), and panic-wording tests for ticket 146:
/// C99 <c>switch</c> lowering for scalar/enum <c>match</c> chains, <c>switch (pino_str_len)</c>
/// + inline <c>memcmp</c> lowering for string-literal <c>match</c> chains (&gt;= 3 literals), and
/// the <c>static inline</c> ASCII &lt;= 22 B SSO fast path for <c>pino_str_substring</c>.
/// </summary>
public sealed class MatchSwitchAndSsoSliceTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();

  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-match-switch-146-" + Guid.NewGuid().ToString("N"));

  public MatchSwitchAndSsoSliceTests() {
    Directory.CreateDirectory(_work);
  }

  public void Dispose() {
    try {
      Directory.Delete(_work, recursive: true);
    } catch (IOException) {
    } catch (UnauthorizedAccessException) {
    }
  }

  // ---------------------------------------------------------------------------
  // 1. Scalar & enum `match` -> C99 `switch`
  // ---------------------------------------------------------------------------

  [Fact]
  public void ScalarAndEnumMatch_EmitCSwitchAndPreserveFirstMatchSemantics() {
    const string Source = """
      enum Color { Red, Green, Blue, Yellow }

      fn match_byte(c byte) int {
        if c == byte('(') {
          return 1
        } else if c == byte(')') {
          return 2
        } else if c == byte('[') {
          return 3
        } else if c == byte(']') {
          return 4
        } else {
          return 0
        }
      }

      fn match_int(x int) int {
        return match x {
          when -9223372036854775808 -> -100
          when -1 -> 10
          when 0 -> 20
          when 1 -> 30
          when 0 -> 99
          else -> 0
        }
      }

      fn match_rune(r rune) int {
        return match r {
          when '(' -> 1
          when ')' -> 2
          when '{' -> 3
          when '}' -> 4
          when 'a' -> 10
          when 'é' -> 20
          when 'a' -> 99
          else -> 0
        }
      }

      fn match_enum_dup(c Color) int {
        return match c {
          when Color::Red -> 1
          when Color::Green -> 2
          when Color::Red -> 99
          when Color::Blue -> 3
          else -> 0
        }
      }

      fn main() {
        println(match_byte(byte('(')), match_byte(byte(')')), match_byte(byte('[')), match_byte(byte(']')), match_byte(byte('z')))
        println(match_int(-9223372036854775808), match_int(-1), match_int(0), match_int(1), match_int(42))
        println(match_rune('('), match_rune(')'), match_rune('{'), match_rune('}'), match_rune('a'), match_rune('é'), match_rune('x'))
        println(match_enum_dup(Color::Red), match_enum_dup(Color::Green), match_enum_dup(Color::Blue), match_enum_dup(Color::Yellow))
      }
      """;

    (IrModule module, Compilation compilation) = CompileSource(Source, "scalar_switch.pino", new IrPassOptions(EnableInlining: false));
    string cSource = CEmitter.Emit(module, compilation);

    Assert.Contains("switch (", ExtractCFunctionBody(cSource, "match_byte"), StringComparison.Ordinal);
    Assert.Contains("switch (", ExtractCFunctionBody(cSource, "match_int"), StringComparison.Ordinal);
    Assert.Contains("INT64_MIN", ExtractCFunctionBody(cSource, "match_int"), StringComparison.Ordinal);
    Assert.Contains("switch (", ExtractCFunctionBody(cSource, "match_rune"), StringComparison.Ordinal);
    Assert.Contains("switch (", ExtractCFunctionBody(cSource, "match_enum_dup"), StringComparison.Ordinal);

    VerifyVmTccAndStrictGccParity(Source, "scalar_switch", "1 2 3 4 0\n-100 10 20 30 0\n1 2 3 4 10 20 0\n1 2 3 0");
  }

  // ---------------------------------------------------------------------------
  // 2. String-literal `match` -> `switch (pino_str_len)` + inline `memcmp`
  // ---------------------------------------------------------------------------

  [Fact]
  public void StringMatch_EmitsLengthSwitchWithMemcmpAndHandlesUtf8EmptyAndDuplicates() {
    const string Source = """
      fn classify(s string) int {
        return match s {
          when "" -> 1
          when "a" -> 2
          when "b" -> 3
          when "val", "var", "fn" -> 10
          when "if", "in", "is" -> 20
          when "for" -> 30
          when "val" -> 99
          when "café" -> 40
          when "日本語" -> 50
          when "😀" -> 60
          when "😀" -> 199
          else -> 0
        }
      }

      fn small_match(s string) int {
        return match s {
          when "alpha" -> 1
          when "beta" -> 2
          else -> 0
        }
      }

      fn main() {
        val inputs = ["", "a", "b", "c", "val", "var", "fn", "if", "in", "is", "for", "café", "日本語", "😀", "nope"]
        for s in inputs {
          println(classify(s))
        }
        println(small_match("alpha"), small_match("beta"), small_match("gamma"))
      }
      """;

    (IrModule module, Compilation compilation) = CompileSource(Source, "string_switch.pino", new IrPassOptions(EnableInlining: false));
    string cSource = CEmitter.Emit(module, compilation);

    string classifyC = ExtractCFunctionBody(cSource, "classify");
    Assert.Contains("switch (pino_str_len(", classifyC, StringComparison.Ordinal);
    Assert.Contains("memcmp(", classifyC, StringComparison.Ordinal);
    Assert.Contains("case 0LL:", classifyC, StringComparison.Ordinal);
    Assert.DoesNotContain("pino_str_eq(", classifyC, StringComparison.Ordinal);

    // Fewer than 3 literals stays on pino_str_eq (no switch overhead).
    string smallC = ExtractCFunctionBody(cSource, "small_match");
    Assert.DoesNotContain("switch (pino_str_len(", smallC, StringComparison.Ordinal);
    Assert.Contains("pino_str_eq(", smallC, StringComparison.Ordinal);

    VerifyVmTccAndStrictGccParity(
        Source,
        "string_switch",
        "1\n2\n3\n0\n10\n10\n10\n20\n20\n20\n30\n40\n50\n60\n0\n1 2 0");
  }

  // ---------------------------------------------------------------------------
  // 3. Inline ASCII SSO `pino_str_substring` fast path & OOB panic parity
  // ---------------------------------------------------------------------------

  [Fact]
  public void Substring_CoversEmptyInlineBoundaryHeapAndUtf8() {
    const string Source = """
      fn main() {
        val ascii_heap = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
        val ascii_inline = "hello world"
        val utf8 = "aé日本語😀z"

        # Empty, 1-byte, 5-byte, exact 22-byte SSO boundary, and >22-byte heap slices.
        println(ascii_heap:substring(0, 0))
        println(ascii_heap:substring(10, 1))
        println(ascii_heap:substring(10, 5))
        println(ascii_heap:substring(10, 22))
        println(ascii_heap:substring(10, 23))
        println(ascii_heap:substring(0, 40))

        # Inline ASCII source slices.
        println(ascii_inline:substring(0, 0))
        println(ascii_inline:substring(0, 5))
        println(ascii_inline:substring(6, 5))
        println(ascii_inline:substring(11, 0))

        # Multi-byte UTF-8 (falls back to pino_str_substring_slow).
        println(utf8:substring(0, 0))
        println(utf8:substring(0, 2))
        println(utf8:substring(2, 3))
        println(utf8:substring(5, 2))
      }
      """;

    VerifyVmTccAndStrictGccParity(
        Source,
        "sso_substring",
        "\na\nabcde\nabcdefghijklmnopqrstuv\nabcdefghijklmnopqrstuvw\n0123456789abcdefghijklmnopqrstuvwxyzABCD\n\nhello\nworld\n\n\naé\n日本語\n😀z");
  }

  [Theory]
  [InlineData("\"hello\"", -1, 2, "Substring starting at -1 with length 2 is out of range for a string of length 5.")]
  [InlineData("\"hello\"", 1, -1, "Substring starting at 1 with length -1 is out of range for a string of length 5.")]
  [InlineData("\"hello\"", 6, 0, "Substring starting at 6 with length 0 is out of range for a string of length 5.")]
  [InlineData("\"hello\"", 3, 5, "Substring starting at 3 with length 5 is out of range for a string of length 5.")]
  [InlineData("\"aé😀\"", 2, 2, "Substring starting at 2 with length 2 is out of range for a string of length 3.")]
  public void Substring_OutOfRangePanicsWithExactMessage(string expr, int start, int len, string expectedPanic) {
    string source = $"fn main() {{\n  val s = {expr}\n  println(s:substring({start}, {len}))\n}}\n";
    VerifyPanicParity(source, expectedPanic, "sso_substring_oob");
  }

  // ---------------------------------------------------------------------------
  // 4. Lexer benchmark C codegen check
  // ---------------------------------------------------------------------------

  [Fact]
  public void LexerBenchmark_UsesSwitchForKeywordsAndMarkers() {
    string lexerPath = Path.Combine(s_repoRoot, "benchmarks", "lexer", "main.pino");
    (IrModule module, Compilation compilation) = CompileSource(
        File.ReadAllText(lexerPath),
        lexerPath,
        new IrPassOptions(EnableInlining: false));
    string cSource = CEmitter.Emit(module, compilation);

    string isKeywordC = ExtractCFunctionBody(cSource, "is_keyword");
    Assert.Contains("switch (pino_str_len(", isKeywordC, StringComparison.Ordinal);
    Assert.Contains("memcmp(", isKeywordC, StringComparison.Ordinal);

    string getMarkerC = ExtractCFunctionBody(cSource, "get_marker");
    Assert.Contains("switch (", getMarkerC, StringComparison.Ordinal);
  }

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------

  private static (IrModule Module, Compilation Compilation) CompileSource(
      string source,
      string fileName,
      IrPassOptions? options = null) {
    var parsed = Parser.Parse(new SourceText(source, fileName));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module, options ?? new IrPassOptions());
    IrVerificationResult ver = IrVerifier.VerifyAfterRc(module);
    Assert.True(ver.IsValid, string.Join("\n", ver.Errors));
    return (module, compilation);
  }

  private void VerifyVmTccAndStrictGccParity(string source, string name, string? expectedOutput = null) {
    (IrModule module, Compilation compilation) = CompileSource(source, $"{name}.pino");

    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = true });
    PinoVmResult vmResult = vm.Run();
    Assert.Equal(0, vmResult.ExitCode);
    Assert.Null(vmResult.RcError);
    Assert.True(vmResult.LeakReport is null || vmResult.LeakReport.IsClean, vmResult.LeakReport?.Format());
    string vmOut = NormalizeLf(host.StdOut).TrimEnd();
    if (expectedOutput is not null) {
      Assert.Equal(expectedOutput, vmOut);
    }

    string cSource = CEmitter.Emit(module, compilation);
    string tccOut = BuildAndRunTcc(cSource, $"{name}_tcc", expectExitCode: 0);
    Assert.Equal(vmOut, tccOut);

    if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
      string gccOut = BuildAndRunStrictGcc(cSource, $"{name}_gcc", gcc, expectExitCode: 0);
      Assert.Equal(vmOut, gccOut);
    }
  }

  private void VerifyPanicParity(string source, string expectedPanic, string name) {
    (IrModule module, Compilation compilation) = CompileSource(source, $"{name}.pino");

    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = true });
    PinoVmResult vmResult = vm.Run();
    Assert.Equal(101, vmResult.ExitCode);
    Assert.Equal(expectedPanic, vmResult.PanicMessage);

    string cSource = CEmitter.Emit(module, compilation);
    string tccStderr = BuildAndRunTccExpectPanic(cSource, $"{name}_tcc_{Guid.NewGuid():N}");
    Assert.Contains(expectedPanic, tccStderr, StringComparison.Ordinal);

    if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
      string gccStderr = BuildAndRunStrictGccExpectPanic(cSource, $"{name}_gcc_{Guid.NewGuid():N}", gcc);
      Assert.Contains(expectedPanic, gccStderr, StringComparison.Ordinal);
    }
  }

  private string BuildAndRunTcc(string cSource, string name, int expectExitCode) {
    string exePath = Path.Combine(_work, OperatingSystem.IsWindows() ? name + ".exe" : name);
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(build.Succeeded, $"TCC build failed ({name}):\n{build.Stderr}\n{build.Stdout}");
    Assert.Equal(string.Empty, build.Stderr.Trim());

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(expectExitCode, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    return NormalizeLf(exec.Stdout).TrimEnd();
  }

  private string BuildAndRunTccExpectPanic(string cSource, string name) {
    string exePath = Path.Combine(_work, OperatingSystem.IsWindows() ? name + ".exe" : name);
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(build.Succeeded, $"TCC build failed ({name}):\n{build.Stderr}\n{build.Stdout}");
    Assert.Equal(string.Empty, build.Stderr.Trim());

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: false, closeStdin: true);
    Assert.Equal(101, exec.ExitCode);
    return NormalizeLf(exec.Stderr);
  }

  private string BuildAndRunStrictGcc(string cSource, string name, string gcc, int expectExitCode) {
    string exePath = BuildStrictGccExecutable(cSource, name, gcc);
    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(expectExitCode, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    return NormalizeLf(exec.Stdout).TrimEnd();
  }

  private string BuildAndRunStrictGccExpectPanic(string cSource, string name, string gcc) {
    string exePath = BuildStrictGccExecutable(cSource, name, gcc);
    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: false, closeStdin: true);
    Assert.Equal(101, exec.ExitCode);
    return NormalizeLf(exec.Stderr);
  }

  private string BuildStrictGccExecutable(string cSource, string name, string gcc) {
    string cPath = Path.Combine(_work, $"{name}.c");
    string exePath = Path.Combine(_work, OperatingSystem.IsWindows() ? name + ".exe" : name);
    File.WriteAllText(cPath, cSource, CEmitter.Utf8NoBom);
    string runtimeReDir = Path.Combine(s_repoRoot, "runtime-re");
    IReadOnlyList<string> objects = RuntimeObjectCache.GetOrBuildGccObjects(s_repoRoot, gcc, "-O2", debugRc: true);

    List<string> args = [
      "-std=c99",
      "-pedantic-errors",
      "-Wall",
      "-Wextra",
      "-Werror",
      "-Wno-unused-function",
      "-O2",
      "-DPINO_DEBUG_RC",
      $"-I{runtimeReDir}",
      cPath,
      .. objects,
      "-lm",
      "-o",
      exePath,
    ];

    CExecResult result = RuntimeObjectCache.RunWithGccGate(() =>
        CCompilerDriver.RunProcess(gcc, args, _work, closeStdin: true, timeout: TimeSpan.FromMinutes(2)));
    Assert.True(result.ExitCode == 0, $"Strict GCC build ({name}) failed:\n{result.Stderr}\n{result.Stdout}");
    Assert.Equal(string.Empty, result.Stderr.Trim());
    return exePath;
  }

  private static string ExtractCFunctionBody(string cSource, string fnSuffix) {
    Match m = Regex.Match(
        cSource,
        $@"static [^\n]*\bpf_\d+_{Regex.Escape(fnSuffix)}\([^)]*\)\s*\{{",
        RegexOptions.Multiline);
    Assert.True(m.Success, $"Could not find C function definition for '{fnSuffix}'.");

    int braceStart = m.Index + m.Length - 1;
    int depth = 0;
    for (int i = braceStart; i < cSource.Length; i++) {
      if (cSource[i] == '{') {
        depth++;
      } else if (cSource[i] == '}') {
        depth--;
        if (depth == 0) {
          return cSource[braceStart..(i + 1)];
        }
      }
    }

    throw new InvalidOperationException($"Unbalanced braces extracting '{fnSuffix}'.");
  }

  private static string NormalizeLf(string text) =>
      text.Replace("\r\n", "\n", StringComparison.Ordinal);
}
