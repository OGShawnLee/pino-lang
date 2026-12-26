using System.Text.RegularExpressions;

using Pino.Compiler.CodeGen.C;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Tests.Vm;

namespace Pino.Compiler.Tests.CodeGen;

public sealed class TcoAndFusedVecTests {
  [Fact]
  public void Sort_ForwardsMutPointerOnlyOnRightAndProvesUniqueRecursively() {
    var (module, c) = Benchmark("sort");
    IrFunction sort = Assert.Single(module.Functions, f => f.Name == "quicksort");
    VecSwap swap = Assert.Single(sort.Blocks.SelectMany(b => b.Instructions).OfType<VecSwap>());
    Assert.True(swap.KnownUnique);
    Assert.True(swap.Unchecked);
    Assert.Contains("[unique]", IrPrinter.PrintFunction(module, sort), StringComparison.Ordinal);

    string body = Body(c, "quicksort");
    Assert.DoesNotContain("hdr.rc", body, StringComparison.Ordinal);
    Assert.DoesNotContain("ensure_unique", body, StringComparison.Ordinal);
    Assert.Matches(@"pf_\d+_quicksort\(pl_p0_arr, pl_p1_lo, ptmp_\d+\);", body);
    Assert.Matches(@"(?s)PINO_FRAME_POP\(\);\s+goto tail_\d+;.*tail_\d+:;[^{}]*pf_\d+_quicksort\(pl_p0_arr, ptmp_\d+, pl_p2_hi\);\s+return;", body);
  }

  [Fact]
  public void TailResults_KeepNestedBacktracesAndReleaseOverflowPages() {
    const string Source = """
      fn down(n int) int {
        if n == 0 { return 42 }
        return down(n - 1)
      }
      fn fail(n int) int {
        if n == 0 { panic("tail failure") }
        return fail(n - 1)
      }
      fn forward(n int) int { return fail(n) }
      println(down(600))
      println(down(600))
      """;
    var (module, c) = Compile(Source);
    Assert.Matches(@"return pf_\d+_down\(", Body(c, "down"));
    CheckOutput(module, c, "42\n42");

    var (_, panicC) = Compile(Source + "\nprintln(forward(2))");
    CExecResult result = Run(panicC, panic: true);
    Assert.Contains("tail failure", result.Stderr, StringComparison.Ordinal);
    Assert.Contains("  0: fail\n  1: fail\n  2: fail\n  3: forward", VmTestHarness.Normalize(result.Stderr), StringComparison.Ordinal);
    Assert.DoesNotContain(": down", result.Stderr, StringComparison.Ordinal);
  }

  [Fact]
  public void LocalAddressesAndPostCallDropsRetainTheCallerFrame() {
    const string Source = """
      fn change(mut n int) { n += 1 }
      fn local() {
        var x = 1
        change(mut x)
      }
      fn first(v []int) int { return v[0] }
      fn cleanup() int {
        val v = [42]
        return first(v)
      }
      local()
      println(cleanup())
      """;
    var (module, c) = Compile(Source);
    Assert.Matches(@"(?s)pf_\d+_change\(ptmp_\d+\);.*PINO_FRAME_POP", Body(c, "local"));
    Assert.Matches(@"(?s)pf_\d+_first\(.*?;.*?(?:dec|drop).*?PINO_FRAME_POP", Body(c, "cleanup"));
    CheckOutput(module, c, "42");
  }

  [Fact]
  public void SharedRecursiveSwapDetachesBeforeTheCallAndHasACheckedFallback() {
    const string Source = """
      fn reverse(mut v []int, n int) {
        if n > 0 {
          reverse(mut v, n - 1)
          return
        }
        var i = 0
        for i < v:len // 2 {
          v:swap(i, v:len - 1 - i)
          i += 1
        }
      }
      fn main {
        var v = [1, 2, 3, 4]
        val copy = v
        reverse(mut v, 1)
        println(v[0], v[1], copy[0], copy[1])
      }
      """;
    var (module, c) = Compile(Source);
    Assert.Matches(@"(?s)ensure_unique.*pf_\d+_reverse\(", Body(c, "main"));
    CheckOutput(module, c, "4 3 1 2");

    // Exercise C's own detachment path without the front end's explicit
    // guards. The VM relies on those guards, so run only C on this variant.
    foreach (IrBasicBlock block in module.Functions.SelectMany(f => f.Blocks)) {
      block.Instructions.RemoveAll(i => i is EnsureUnique);
    }
    UniquenessPass.Run(module);
    c = CEmitter.Emit(module);
    IrFunction reverse = Assert.Single(module.Functions, f => f.Name == "reverse");
    Assert.False(Assert.Single(reverse.Blocks.SelectMany(b => b.Instructions).OfType<VecSwap>()).KnownUnique);
    Assert.Matches(@"(?s)_v->hdr.rc != 1.*ensure_unique.*_vec_data_\d+ = _v->data", Body(c, "reverse"));
    Assert.Equal("4 3 1 2", VmTestHarness.Normalize(Run(c).Stdout));
  }

  [Fact]
  public void NonLoopSwapUsesProofOnlyUntilAnAliasIsCreated() {
    const string Source = """
      fn main {
        var v = [1, 2]
        v:swap(0, 1)
        val copy = v
        v:swap(0, 1)
        println(v[0], copy[0])
      }
      """;
    var (module, c) = Compile(Source);
    IrFunction main = Assert.Single(module.Functions, f => f.Name == "main");
    Assert.Collection(main.Blocks.SelectMany(b => b.Instructions).Where(i => i is VecSwap or EnsureUnique),
        first => Assert.True(Assert.IsType<VecSwap>(first).KnownUnique),
        guard => Assert.IsType<EnsureUnique>(guard),
        second => Assert.True(Assert.IsType<VecSwap>(second).KnownUnique));
    Assert.DoesNotMatch(@"_swap(_unchecked)?\(", Body(c, "main"));
    CheckOutput(module, c, "1 2");
  }

  [Fact]
  public void Nbody_AdvanceReadsOnlyFieldsAndUsesTheExistingDivisionGuard() {
    var (_, c) = Benchmark("nbody");
    string body = Body(c, "advance");
    Assert.Equal(8, Regex.Count(body, @" = _vec_data_0\[\w+\]\.pfld_"));
    Assert.DoesNotMatch(@" = _vec_data_\d+\[\w+\];", body);
    Assert.DoesNotContain("pino_div_f64(", body, StringComparison.Ordinal);
    Assert.Contains("pino_panic_at(", body, StringComparison.Ordinal);
  }

  [Fact]
  public void CheckedFieldReadsFuseMultipleUsesButKeepSnapshotsAcrossMutation() {
    const string Source = """
      struct Point { mut x int y int }
      fn sum(v []Point, i int) int {
        val p = v[i]
        return p:x + p:y
      }
      fn snapshot(mut v []Point) int {
        val p = v[0]
        v[0]:x = 99
        return p:x
      }
      fn whole(v []Point) Point { return v[0] }
      var points = [Point { x: 3, y: 4 }]
      println(sum(points, 0))
      println(snapshot(mut points))
      println(whole(points):x)
      """;
    var (module, c) = Compile(Source);
    string sum = Body(c, "sum");
    Assert.Equal(2, Regex.Count(sum, @"->data\[\w+\]\.pfld_"));
    Assert.Equal(1, Regex.Count(sum, "pino_vec_oob_panic"));
    Assert.Matches(@"pino_vec_t\d+_get\(", Body(c, "snapshot"));
    Assert.Matches(@"pino_vec_t\d+_get\(", Body(c, "whole"));
    CheckOutput(module, c, "7\n3\n99");
    var (_, panicC) = Compile(Source + "\nprintln(sum(points, -1))");
    Assert.Contains("Index -1 is out of range for a vector of length 1.", Run(panicC, panic: true).Stderr, StringComparison.Ordinal);
  }

  [Fact]
  public void DynamicDivisionUsesOneGuardAndRetainsCheckedFallback() {
    const string Source = """
      fn ints(a int, b int) { println(a // b, a % b) }
      fn floats(a float, b float) { println(a / b, a // b, a % b) }
      ints(-7, 3)
      ints(7, -3)
      ints(-6, -3)
      ints(-9223372036854775808, 3)
      floats(-7.5, 2.0)
      floats(7.5, -2.0)
      """;
    var (module, c) = Compile(Source);
    string[] helpers = ["pino_div_f64(", "pino_floordiv_i64(", "pino_floormod_i64(", "pino_floordiv_f64(", "pino_floormod_f64("];
    foreach (string helper in helpers) {
      Assert.DoesNotContain(helper, c, StringComparison.Ordinal);
    }
    Assert.Contains("pino_floor_f64(", c, StringComparison.Ordinal);
    Assert.Contains("pino_fmod_f64(", c, StringComparison.Ordinal);
    CheckOutput(module, c);

    foreach (IrBasicBlock block in module.Functions.SelectMany(f => f.Blocks)) {
      for (int i = 0; i < block.Instructions.Count; i++) {
        block.Instructions[i] = block.Instructions[i] switch {
          DivF64 d => d with { Unchecked = false },
          FloorDiv d => d with { Unchecked = false },
          FloorMod m => m with { Unchecked = false },
          var other => other,
        };
      }
    }
    string fallback = CEmitter.Emit(module);
    foreach (string helper in helpers) {
      Assert.Contains(helper, fallback, StringComparison.Ordinal);
    }
  }

  [Theory]
  [InlineData("float", "1.0", "/", "-0.0", IrLowerer.PanicDivByZero)]
  [InlineData("float", "1.0", "%", "0.0", IrLowerer.PanicDivByZero)]
  [InlineData("int", "1", "//", "0", IrLowerer.PanicDivByZero)]
  [InlineData("int", "-9223372036854775808", "//", "-1", IrLowerer.PanicIntMinDivOverflow)]
  [InlineData("int", "-9223372036854775808", "%", "-1", IrLowerer.PanicIntMinDivOverflow)]
  public void GuardedPanicsKeepTheirMessageAndCaller(string type, string left, string op, string right, string message) {
    var (_, c) = Compile($$"""
      fn calc(a {{type}}, b {{type}}) {{type}} { return a {{op}} b }
      fn forward(b {{type}}) {{type}} { return calc({{left}}, b) }
      println(forward({{right}}))
      """);
    CExecResult result = Run(c, panic: true);
    Assert.Contains(message, result.Stderr, StringComparison.Ordinal);
    Assert.Contains("  0: calc\n  1: forward", VmTestHarness.Normalize(result.Stderr), StringComparison.Ordinal);
  }

  private static (IrModule, string) Benchmark(string name) =>
      Compile(File.ReadAllText(Path.Combine(VmTestHarness.RepoRoot, "benchmarks", name, "main.pino")), inline: true);

  private static (IrModule, string) Compile(string source, bool inline = false) {
    var compilation = VmTestHarness.Compile(source, "tail.pino", useFileSystemModules: false);
    IrModule module = IrPassPipeline.Run(IrLowerer.Lower(compilation), new IrPassOptions(EnableInlining: inline));
    IrVerificationResult verification = IrVerifier.VerifyAfterRc(module);
    Assert.True(verification.IsValid, string.Join("\n", verification.Errors));
    return (module, CEmitter.Emit(module, compilation));
  }

  private static string Body(string c, string name) {
    Match match = Regex.Match(c, $@"(?s)\bpf_\d+_{name}\([^)]*\) \{{.*?\n\}}");
    Assert.True(match.Success, $"Missing C body for {name}");
    return match.Value;
  }

  private static void CheckOutput(IrModule module, string c, string? expected = null) {
    VmRun vm = VmTestHarness.Execute(module, verifyRc: true, input: "", source: null);
    Assert.Equal(0, vm.Result.ExitCode);
    Assert.Null(vm.Result.RcError);
    string output = VmTestHarness.Normalize(vm.Stdout);
    if (expected is not null) {
      Assert.Equal(expected, output);
    }
    Assert.Equal(output, VmTestHarness.Normalize(Run(c).Stdout));
  }

  private static CExecResult Run(string c, bool panic = false) {
    string root = VmTestHarness.RepoRoot;
    DirectoryInfo work = Directory.CreateTempSubdirectory("pino-tail-");
    try {
      string exe = Path.Combine(work.FullName, OperatingSystem.IsWindows() ? "test.exe" : "test");
      CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
          CSource: c, OutputExecutablePath: exe, Release: false, DebugRc: true, RepoRoot: root,
          PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(root, debugRc: true)));
      Assert.True(build.Succeeded, build.Stderr);
      Assert.Empty(build.Stderr.Trim());
      CExecResult result = CCompilerDriver.RunExecutable(exe, work.FullName, failOnLeak: !panic, closeStdin: true);
      Assert.Equal(panic ? 101 : 0, result.ExitCode);
      if (!panic) {
        Assert.Empty(result.Stderr.Trim());
      }
      return result;
    } finally {
      work.Delete(recursive: true);
    }
  }
}
