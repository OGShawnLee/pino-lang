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
/// IR, C99 codegen, CoW soundness, panic-wording, and strict GCC/TCC tests for ticket 145:
/// constant non-zero divisor folding, natural-loop <c>[]T</c> <c>(data, len)</c> hoisting,
/// and <c>static inline</c> unsigned bounds checks with <c>PINO_UNLIKELY</c> + cold panic helpers.
/// </summary>
public sealed class VecLoopHoistAndConstDivTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();

  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-vec-hoist-div-145-" + Guid.NewGuid().ToString("N"));

  public VecLoopHoistAndConstDivTests() {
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
  // 1. Constant non-zero divisor folding (// and %)
  // ---------------------------------------------------------------------------

  [Fact]
  public void ConstDivisors_FoldDeadChecksAndPreserveExactFlooredSemantics() {
    const string Source = """
      fn eval_divs(x int) string {
        val d1 = x // 1
        val m1 = x % 1
        val d2 = x // 2
        val m2 = x % 2
        val d8 = x // 8
        val m8 = x % 8
        val d3 = x // 3
        val m3 = x % 3
        val dm2 = x // -2
        val mm2 = x % -2
        val dm3 = x // -3
        val mm3 = x % -3
        val dbig = x // 2147483648
        val mbig = x % 2147483648
        return "$d1,$m1,$d2,$m2,$d8,$m8,$d3,$m3,$dm2,$mm2,$dm3,$mm3,$dbig,$mbig"
      }

      fn neg_one_div(x int) string {
        val q = x // -1
        val r = x % -1
        return "$q,$r"
      }

      fn main() {
        val min_i64 = -9223372036854775808
        val max_i64 = 9223372036854775807
        val inputs = [0, 1, -1, 2, -2, 7, -7, 8, -8, 9, -9, max_i64, min_i64]
        for x in inputs {
          println(eval_divs(x))
        }
        println(neg_one_div(0), neg_one_div(7), neg_one_div(-7), neg_one_div(max_i64))
      }
      """;

    (IrModule module, Compilation compilation) = CompileSource(Source, "const_div_fold.pino", new IrPassOptions(EnableInlining: false));

    // eval_divs has ONLY non-zero, non-(-1) constant divisors -> 0 Panic terminators!
    IrFunction evalDivs = Assert.Single(module.Functions, static f => f.Name == "eval_divs");
    Assert.DoesNotContain(evalDivs.Blocks, static b => b.Terminator is Panic);

    // neg_one_div has divisor -1 -> omits div-by-zero panic, keeps ONLY the INT64_MIN overflow panic!
    IrFunction negOneDiv = Assert.Single(module.Functions, static f => f.Name == "neg_one_div");
    Assert.Equal(2, negOneDiv.Blocks.Count(static b => b.Terminator is Panic));
    string negOneIr = IrPrinter.PrintFunction(module, negOneDiv);
    Assert.DoesNotContain(IrLowerer.PanicDivByZero, negOneIr, StringComparison.Ordinal);
    Assert.Contains(IrLowerer.PanicIntMinDivOverflow, negOneIr, StringComparison.Ordinal);

    string cSource = CEmitter.Emit(module, compilation);
    string evalDivsC = ExtractCFunctionBody(cSource, "eval_divs");
    Assert.Contains("pino_floordiv_pow2(", evalDivsC, StringComparison.Ordinal);
    Assert.Contains("ULL)", evalDivsC, StringComparison.Ordinal);
    Assert.DoesNotContain("pino_floordiv_i64(", evalDivsC, StringComparison.Ordinal);
    Assert.DoesNotContain("pino_floormod_i64(", evalDivsC, StringComparison.Ordinal);

    VerifyVmTccAndStrictGccParity(Source, "const_div_fold");
  }

  [Theory]
  [InlineData("val x = -9223372036854775808\nprintln(x // -1)", IrLowerer.PanicIntMinDivOverflow)]
  [InlineData("val x = -9223372036854775808\nprintln(x % -1)", IrLowerer.PanicIntMinDivOverflow)]
  [InlineData("val x = 42\nvar z = 0\nprintln(x // z)", IrLowerer.PanicDivByZero)]
  [InlineData("val x = 42\nvar z = 0\nprintln(x % z)", IrLowerer.PanicDivByZero)]
  public void ConstDivisors_OverflowAndZeroStillPanicWithExactMessage(string body, string expectedPanic) {
    string source = $"fn main() {{\n{body}\n}}\n";
    VerifyPanicParity(source, expectedPanic, "const_div_panic");
  }

  // ---------------------------------------------------------------------------
  // 2. Sort benchmark IR & C inspection
  // ---------------------------------------------------------------------------

  [Fact]
  public void SortBenchmark_QuicksortHasFoldedDivHoistedVecAndInlineUnsignedBce() {
    string sortPath = Path.Combine(s_repoRoot, "benchmarks", "sort", "main.pino");
    (IrModule module, Compilation compilation) = CompileFile(sortPath);

    IrFunction qs = Assert.Single(module.Functions, static f => f.Name == "quicksort");
    Assert.DoesNotContain(qs.Blocks, static b => b.Terminator is Panic);
    string qsIr = IrPrinter.PrintFunction(module, qs);
    Assert.DoesNotContain(IrLowerer.PanicDivByZero, qsIr, StringComparison.Ordinal);
    Assert.DoesNotContain(IrLowerer.PanicIntMinDivOverflow, qsIr, StringComparison.Ordinal);

    string cSource = CEmitter.Emit(module, compilation);
    Assert.Contains("#ifndef PINO_UNLIKELY", cSource, StringComparison.Ordinal);
    Assert.Contains("static PINO_COLD PINO_NORETURN void pino_vec_oob_panic(", cSource, StringComparison.Ordinal);
    Assert.Matches(@"static inline int64_t pino_vec_t\d+_get\(", cSource);
    Assert.Matches(@"static inline int64_t\* pino_vec_t\d+_elem_addr\(", cSource);
    Assert.Matches(@"static inline void pino_vec_t\d+_swap\(", cSource);

    string qsC = ExtractCFunctionBody(cSource, "quicksort");
    Assert.Contains("pino_floordiv_pow2(", qsC, StringComparison.Ordinal);
    Assert.DoesNotContain("pino_floordiv_i64(", qsC, StringComparison.Ordinal);
    Assert.Contains("_vec_data_0", qsC, StringComparison.Ordinal);
    Assert.Contains("_vec_len_0", qsC, StringComparison.Ordinal);
    Assert.Contains("PINO_UNLIKELY((uint64_t)", qsC, StringComparison.Ordinal);
    Assert.Contains("pino_vec_oob_panic(", qsC, StringComparison.Ordinal);

    VerifyTccCompileZeroWarnings(cSource, "sort_tcc");
    if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
      VerifyGccStrictCompile(cSource, "sort_gcc", gcc);
    }
  }

  // ---------------------------------------------------------------------------
  // 3. Vector OOB panic parity (negative & >= len) under unsigned check
  // ---------------------------------------------------------------------------

  [Theory]
  [InlineData("val v = [10, 20, 30]\nvar i = -1\nprintln(v[i])", "Index -1 is out of range for a vector of length 3.")]
  [InlineData("val v = [10, 20, 30]\nvar i = 3\nprintln(v[i])", "Index 3 is out of range for a vector of length 3.")]
  [InlineData("val v = []int\nvar i = 0\nprintln(v[i])", "Index 0 is out of range for a vector of length 0.")]
  [InlineData("val v = [10, 20, 30]\nvar i = -9223372036854775808\nprintln(v[i])", "Index -9223372036854775808 is out of range for a vector of length 3.")]
  [InlineData("var v = [10, 20, 30]\nvar i = -1\nv[i] = 99", "Index -1 is out of range for a vector of length 3.")]
  [InlineData("var v = [10, 20, 30]\nvar i = 4\nv[i] = 99", "Index 4 is out of range for a vector of length 3.")]
  [InlineData("var v = [10, 20, 30]\nv:swap(-1, 0)", "Index -1 is out of range for a vector of length 3.")]
  [InlineData("var v = [10, 20, 30]\nv:swap(0, 3)", "Index 3 is out of range for a vector of length 3.")]
  [InlineData("fn loop_oob(v []int, k int) int {\n  var s = 0\n  var i = 0\n  for i < k {\n    s += v[i]\n    i += 1\n  }\n  return s\n}\nprintln(loop_oob([1, 2], 5))", "Index 2 is out of range for a vector of length 2.")]
  [InlineData("fn loop_neg(v []int, start int) int {\n  var s = 0\n  var i = start\n  for i <= 0 {\n    s += v[i]\n    i += 1\n  }\n  return s\n}\nprintln(loop_neg([1, 2], -1))", "Index -1 is out of range for a vector of length 2.")]
  public void VectorOutOfBounds_NegativeAndUpperBound_PreserveExactMessage(string body, string expectedPanic) {
    string source = $"fn main() {{\n{body}\n}}\n";
    VerifyPanicParity(source, expectedPanic, "vec_oob_panic");
  }

  // ---------------------------------------------------------------------------
  // 4. Vector hoisting positive & negative soundness (push/pop/clear/reserve/reassign/CoW)
  // ---------------------------------------------------------------------------

  [Fact]
  public void VectorHoisting_HoistsReadOnlySwapOnlyAndPointerElements_PreservesSharedAliasOnSwap() {
    const string Source = """
      fn sum_readonly(v []int) int {
        var total = 0
        var i = 0
        for i < v:len {
          total += v[i]
          i += 1
        }
        return total
      }

      fn reverse_swap(mut v []int) {
        var i = 0
        var j = v:len - 1
        for i < j {
          v:swap(i, j)
          i += 1
          j -= 1
        }
      }

      fn sum_nested(grid [][]int) int {
        var total = 0
        var r = 0
        for r < grid:len {
          val row = grid[r]
          var c = 0
          for c < row:len {
            total += row[c]
            c += 1
          }
          r += 1
        }
        return total
      }

      fn main() {
        var xs = [1, 2, 3, 4, 5]
        val alias = xs
        reverse_swap(mut xs)
        val grid = [[1, 2], [3, 4, 5]]
        println(sum_readonly(xs), xs[0], xs[4], alias[0], alias[4], sum_nested(grid))
      }
      """;

    (IrModule module, Compilation compilation) = CompileSource(Source, "vec_hoist_pos.pino", new IrPassOptions(EnableInlining: false));
    string cSource = CEmitter.Emit(module, compilation);

    Assert.Contains("_vec_data_0", ExtractCFunctionBody(cSource, "sum_readonly"), StringComparison.Ordinal);
    Assert.Contains("_vec_data_0", ExtractCFunctionBody(cSource, "reverse_swap"), StringComparison.Ordinal);
    Assert.Contains("_vec_data_0", ExtractCFunctionBody(cSource, "sum_nested"), StringComparison.Ordinal);

    VerifyVmTccAndStrictGccParity(Source, "vec_hoist_pos", expectedOutput: "15 5 1 1 5 15");
  }

  [Fact]
  public void VectorHoisting_DoesNotHoistAcrossPushPopClearReserveReassignCalleeOrCowDetach() {
    const string Source = """
      fn grow_helper(mut v []int, x int) {
        v:push(x)
      }

      fn loop_push() int {
        var v = [1, 2]
        var sum = 0
        var i = 0
        for i < 20 {
          sum += v[i]
          v:push(i + 10)
          i += 1
        }
        return sum + v:len
      }

      fn loop_pop() int {
        var v = [10, 20, 30, 40]
        var sum = 0
        for v:len > 0 {
          sum += v[v:len - 1]
          val _ = v:pop()
        }
        return sum
      }

      fn loop_clear() int {
        var v = [5, 6, 7]
        var sum = 0
        var i = 0
        for i < 2 {
          if v:len > 0 {
            sum += v[0]
          }
          v:clear()
          v:push(100 + i)
          i += 1
        }
        return sum + v[0]
      }

      fn loop_reserve() int {
        var v = [1, 2, 3]
        var sum = 0
        var i = 0
        for i < 3 {
          sum += v[i]
          v:reserve(100 * (i + 1))
          i += 1
        }
        return sum
      }

      fn loop_reassign() int {
        var v = [1, 2, 3]
        var sum = 0
        var i = 0
        for i < 3 {
          sum += v[0]
          if i == 0 {
            v = [10, 20, 30, 40, 50]
          } else if i == 1 {
            v = [100]
          }
          i += 1
        }
        return sum
      }

      fn loop_callee_mut() int {
        var v = [3, 4]
        var sum = 0
        var i = 0
        for i < 16 {
          sum += v[i]
          grow_helper(mut v, i + 1)
          i += 1
        }
        return sum
      }

      fn loop_cow_detach(threshold int) int {
        var v = [1, 50, 2]
        val alias = v
        var sum = 0
        var i = 0
        for i < v:len {
          if v[i] > threshold {
            v[i] = v[i] * 2
          }
          sum += v[i]
          i += 1
        }
        return sum + alias[1]
      }

      fn loop_cow_inner_alias(mut v []int) int {
        var snaps = [][]int
        var sum = 0
        var i = 0
        for i < v:len {
          val copy = v
          snaps:push(copy)
          v[i] = v[i] * 10
          sum += v[i]
          i += 1
        }
        return sum + snaps[0][0] + snaps[1][0]
      }

      fn main() {
        var v_alias = [2, 3, 4]
        val inner_sum = loop_cow_inner_alias(mut v_alias)
        println(
          loop_push(),
          loop_pop(),
          loop_clear(),
          loop_reserve(),
          loop_reassign(),
          loop_callee_mut(),
          loop_cow_detach(10),
          inner_sum,
          v_alias[0],
          v_alias[2]
        )
      }
      """;

    (IrModule module, Compilation compilation) = CompileSource(Source, "vec_hoist_neg.pino", new IrPassOptions(EnableInlining: false));
    string cSource = CEmitter.Emit(module, compilation);

    foreach (string fnName in new[] {
      "loop_push",
      "loop_pop",
      "loop_clear",
      "loop_reserve",
      "loop_reassign",
      "loop_callee_mut",
      "loop_cow_detach",
      "loop_cow_inner_alias",
    }) {
      string fnC = ExtractCFunctionBody(cSource, fnName);
      Assert.DoesNotContain("_vec_data_", fnC, StringComparison.Ordinal);
    }

    VerifyVmTccAndStrictGccParity(Source, "vec_hoist_neg");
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

  private static (IrModule Module, Compilation Compilation) CompileFile(string fullPath) {
    string content = File.ReadAllText(fullPath);
    return CompileSource(content, fullPath);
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

  private void VerifyTccCompileZeroWarnings(string cSource, string name) {
    string exePath = Path.Combine(_work, OperatingSystem.IsWindows() ? name + ".exe" : name);
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(build.Succeeded, $"TCC compile failed ({name}):\n{build.Stderr}\n{build.Stdout}");
    Assert.Equal(string.Empty, build.Stderr.Trim());
  }

  private void VerifyGccStrictCompile(string cSource, string name, string gcc) {
    string cPath = Path.Combine(_work, $"{name}.c");
    File.WriteAllText(cPath, cSource, CEmitter.Utf8NoBom);
    string runtimeReDir = Path.Combine(s_repoRoot, "runtime-re");

    List<string> args = [
      "-std=c99",
      "-pedantic-errors",
      "-Wall",
      "-Wextra",
      "-Werror",
      "-Wno-unused-function",
      "-O2",
      "-fsyntax-only",
      $"-I{runtimeReDir}",
      cPath,
    ];

    CExecResult result = RuntimeObjectCache.RunWithGccGate(() =>
        CCompilerDriver.RunProcess(gcc, args, s_repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(1)));
    Assert.True(result.ExitCode == 0, $"Strict GCC check ({name}) failed:\n{result.Stderr}\n{result.Stdout}");
    Assert.Equal(string.Empty, result.Stderr.Trim());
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
