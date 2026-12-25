using System.Text.RegularExpressions;

using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Tests.Parsing;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.IR.Passes;

/// <summary>
/// Regression, soundness, benchmark IR/C, and strict C99 tests for ticket 122:
/// loop-invariant <see cref="EnsureUnique"/> hoisting, inter-procedural <c>@mut</c> uniqueness,
/// <see cref="DeadFunctionElimPass"/>, and loop-invariant <c>pino_str_data</c> hoisting.
/// </summary>
public sealed class LoopHoistAndDfeTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();

  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-hoist-dfe-122-" + Guid.NewGuid().ToString("N"));

  public LoopHoistAndDfeTests() {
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
  // 1. Benchmark IR & C Proofs
  // ---------------------------------------------------------------------------

  [Fact]
  public void NBodyBenchmark_AdvanceHasZeroEnsureUnique_AndDeadHelpersRemoved() {
    (IrModule module, Compilation compilation) = CompileFile(Path.Combine(s_repoRoot, "benchmarks", "nbody", "main.pino"));

    IrFunction advance = Assert.Single(module.Functions, static f => f.Name == "advance");
    Assert.Empty(AllInstructions<EnsureUnique>(advance));
    Assert.DoesNotContain(module.Functions, static f => f.Name == "round_int");

    string cSource = CEmitter.Emit(module, compilation);
    string advanceC = ExtractCFunctionBody(cSource, "advance");
    Assert.DoesNotContain("ensure_unique", advanceC, StringComparison.Ordinal);
  }

  [Fact]
  public void LexerBenchmark_ZeroEnsureUnique_DeadHelpersRemoved_AndHoistedStrData() {
    (IrModule module, Compilation compilation) = CompileFile(Path.Combine(s_repoRoot, "benchmarks", "lexer", "main.pino"));

    IrFunction lexProgram = Assert.Single(module.Functions, static f => f.Name == "lex_program");
    Assert.Empty(AllInstructions<EnsureUnique>(lexProgram));
    Assert.DoesNotContain(module.Functions, static f => f.Name == "is_ident_char");
    Assert.DoesNotContain(module.Functions, static f => f.Name == "is_num_char");

    string cSource = CEmitter.Emit(module, compilation);
    string lexC = ExtractCFunctionBody(cSource, "lex_program");
    Assert.Contains("const uint8_t* _str_data_0 = (const uint8_t*)pino_str_data(", lexC, StringComparison.Ordinal);
    Assert.Contains("_str_data_0[", lexC, StringComparison.Ordinal);
    // Only the single hoisted pino_str_data call at the top of lex_program; zero inside the scan loop.
    Assert.Equal(1, CountOccurrences(lexC, "pino_str_data("));
  }

  [Fact]
  public void SortBenchmark_QuicksortHasZeroEnsureUniqueAndUncheckedSwap() {
    (IrModule module, _) = CompileFile(Path.Combine(s_repoRoot, "benchmarks", "sort", "main.pino"));

    IrFunction qs = Assert.Single(module.Functions, static f => f.Name == "quicksort");
    Assert.Empty(AllInstructions<EnsureUnique>(qs));
    Assert.True(Assert.Single(AllInstructions<VecSwap>(qs)).Unchecked);
  }

  // ---------------------------------------------------------------------------
  // 2. Guarded Preheader EnsureUnique Hoisting & CoW Soundness
  // ---------------------------------------------------------------------------

  [Fact]
  public void LoopEnsureUniqueHoisting_GuardedPreheader_HoistsOutOfLoopAndPreservesSharedAlias() {
    const string Source = """
      fn inc_local_shared(n int) {
        var a = [10, 20, 30]
        val b = a
        var i = 0
        for i < n {
          a[i] = a[i] + 1
          i += 1
        }
        println(a[0], a[2], b[0], b[2])
      }

      fn inc_all(mut xs []int) {
        var i = 0
        for i < xs:len {
          xs[i] = xs[i] + 1
          i += 1
        }
      }

      fn tag_all(mut xs []string) {
        var i = 0
        for i < xs:len {
          xs[i] = xs[i] + "!"
          i += 1
        }
      }

      fn main() {
        inc_local_shared(0)
        inc_local_shared(3)

        var empty = []int
        val empty_alias = empty
        inc_all(mut empty)

        var a = [10, 20, 30]
        val b = a
        inc_all(mut a)

        var sa = ["alpha" + "_1", "beta" + "_2"]
        val sb = sa
        tag_all(mut sa)

        println(empty:len, empty_alias:len, a[0], a[2], b[0], b[2], sa[0], sb[0])
      }
      """;

    IrModule module = CompileAndRunPipeline(Source, new IrPassOptions(EnableInlining: false));

    // Inter-procedural @mut uniqueness eliminates EnsureUnique inside inc_all.
    IrFunction incAll = Assert.Single(module.Functions, static f => f.Name == "inc_all");
    Assert.Empty(AllInstructions<EnsureUnique>(incAll));

    // Locally shared vector hoists EnsureUnique OUT of the loop into a guarded preheader.
    IrFunction incLocal = Assert.Single(module.Functions, static f => f.Name == "inc_local_shared");
    Assert.Single(AllInstructions<EnsureUnique>(incLocal));
    HashSet<IrBlockId> loopBlocks = CollectLoopBlocks(incLocal);
    Assert.NotEmpty(loopBlocks);
    foreach (IrBasicBlock bb in incLocal.Blocks) {
      if (loopBlocks.Contains(bb.Id)) {
        Assert.DoesNotContain(bb.Instructions, static i => i is EnsureUnique);
      }
    }

    VerifyRunsCleanOnVmAndC(
        Source,
        "10 30 10 30\n11 31 10 30\n0 0 11 31 10 30 alpha_1! alpha_1",
        "hoist_guarded_cow.pino");
  }

  [Fact]
  public void NegativeCow_ConditionalMutationAndInnerLoopAlias_PreserveSharedAliasesWithZeroLeaks() {
    const string Source = """
      fn conditional_zero(mut xs []int, threshold int) {
        var i = 0
        for i < xs:len {
          if xs[i] > threshold {
            xs[i] = 0
          }
          i += 1
        }
      }

      fn snapshot_and_mutate(mut xs []int) [][]int {
        var snaps = [][]int
        var i = 0
        for i < xs:len {
          val copy = xs
          snaps:push(copy)
          xs[i] = xs[i] * 10
          i += 1
        }
        return snaps
      }

      fn main() {
        var a = [1, 2, 3]
        val a_alias = a
        conditional_zero(mut a, 100)

        var b = [1, 20, 3]
        val b_alias = b
        conditional_zero(mut b, 10)

        var c = [2, 3, 4]
        val snaps = snapshot_and_mutate(mut c)
        println(
          a[1], a_alias[1],
          b[1], b_alias[1],
          snaps[0][0], snaps[1][0], snaps[2][1],
          c[0], c[1], c[2]
        )
      }
      """;

    // Verify IR and runtime CoW soundness: inner-loop aliasing must NOT hoist EnsureUnique out of snapshot_and_mutate.
    IrModule module = CompileAndRunPipeline(Source, new IrPassOptions(EnableInlining: false));
    IrFunction snapFn = Assert.Single(module.Functions, static f => f.Name == "snapshot_and_mutate");
    HashSet<IrBlockId> loopBlocks = CollectLoopBlocks(snapFn);
    Assert.Contains(
        snapFn.Blocks.Where(b => loopBlocks.Contains(b.Id)).SelectMany(static b => b.Instructions),
        static i => i is EnsureUnique);

    VerifyRunsCleanOnVmAndC(Source, "2 2 0 20 2 20 30 20 30 40", "neg_cow_alias.pino");
  }

  // ---------------------------------------------------------------------------
  // 3. Loop-Invariant pino_str_data Hoisting & Negative Soundness
  // ---------------------------------------------------------------------------

  [Fact]
  public void NegativeStrDataHoist_LoopMutatingOrReassigningString_DoesNotUseStalePointer() {
    const string Source = """
      fn grow_str(mut s string) {
        s = s + "_extended_past_twenty_two_bytes"
      }

      fn scan_mutating_local() int {
        var s = "abc"
        var total = 0
        var i = 0
        for i < 3 {
          total += int(s:byte_at(i))
          if i == 0 {
            # Transition SSO (<=22B) -> heap (>22B)
            s = "ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789"
          } else if i == 1 {
            # Transition heap -> SSO
            s = "xyz"
          }
          i += 1
        }
        return total
      }

      fn scan_mutated_by_callee() int {
        var s = "short"
        var total = 0
        var i = 0
        for i < 2 {
          total += int(s:byte_at(i))
          grow_str(mut s)
          i += 1
        }
        return total
      }

      fn main() {
        # 'a'(97) + 'B'(66) + 'z'(122) = 285
        # 's'(115) + 'h'(104) = 219
        println(scan_mutating_local(), scan_mutated_by_callee())
      }
      """;

    IrModule module = CompileAndRunPipeline(Source, new IrPassOptions(EnableInlining: false));
    string cSource = CEmitter.Emit(module);

    string localC = ExtractCFunctionBody(cSource, "scan_mutating_local");
    Assert.DoesNotContain("_str_data_", localC, StringComparison.Ordinal);

    string calleeC = ExtractCFunctionBody(cSource, "scan_mutated_by_callee");
    Assert.DoesNotContain("_str_data_", calleeC, StringComparison.Ordinal);

    VerifyRunsCleanOnVmAndC(Source, "285 219", "neg_str_hoist.pino");
  }

  // ---------------------------------------------------------------------------
  // 4. Dead Function Elimination (DFE)
  // ---------------------------------------------------------------------------

  [Fact]
  public void DeadFunctionElimPass_RemovesDeadHelpers_PreservesRootsClosuresAndVtables() {
    const string Source = """
      interface Greeter {
        fn greet() int
      }

      struct Bot {
        code int

        fn greet() int {
          var acc = self:code
          var i = 0
          for i < 2 {
            acc += i
            i += 1
          }
          return acc
        }
      }

      fn init_seed() int {
        return 10
      }

      val GLOBAL_SEED = init_seed()

      fn tiny_inlined(x int) int {
        return x + 5
      }

      fn never_called_dead(x int) int {
        return x * 999
      }

      fn closure_target(x int) int {
        return x + GLOBAL_SEED
      }

      fn apply(f fn (int) -> int, v int) int {
        return f(v)
      }

      fn main() {
        val g Greeter = Bot { code: 40 }
        val f = fn (x int) { return closure_target(x) }
        println(tiny_inlined(2), apply(f, 3), g:greet())
      }
      """;

    IrModule withDfe = CompileAndRunPipeline(Source, new IrPassOptions(EnableDfe: true));
    Assert.DoesNotContain(withDfe.Functions, static f => f.Name == "never_called_dead");
    Assert.DoesNotContain(withDfe.Functions, static f => f.Name == "tiny_inlined");
    IrVTable vt = Assert.Single(withDfe.VTables);
    Assert.NotEmpty(vt.MethodFuncIds);
    Assert.True((uint) vt.MethodFuncIds[0].Index < (uint) withDfe.Functions.Count);
    Assert.Contains(withDfe.Functions, f => f.Id == vt.MethodFuncIds[0]);

    IrModule withoutDfe = CompileAndRunPipeline(Source, new IrPassOptions(EnableDfe: false));
    Assert.Contains(withoutDfe.Functions, static f => f.Name == "never_called_dead");
    Assert.Contains(withoutDfe.Functions, static f => f.Name == "tiny_inlined");

    VerifyRunsCleanOnVmAndC(Source, "7 13 41", "dfe_roots.pino");
  }

  [Fact]
  public void DeadFunctionElimPass_PreservesTestEntriesAndRemovesUnreachableHelpers() {
    const string Source = """
      fn live_for_test(n int) int {
        if n <= 0 {
          return 0
        }
        return n + live_for_test(n - 1)
      }

      fn dead_unused(x int) int {
        return x - 1
      }

      test "dfe preserves test root" {
        assert live_for_test(4) == 10
      }

      test "second test stays indexed" {
        assert live_for_test(3) == 6
      }
      """;

    // Default pipeline keeps IrTestEntry.FuncId indices stable for pre-pipeline test snapshots (CliApp.Test).
    var parsed = Parser.Parse(new SourceText(Source, "dfe_tests.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule pipelineMod = IrLowerer.Lower(compilation, includeTests: true);
    IrFuncId[] prePipelineIds = [.. pipelineMod.Tests.Select(static t => t.FuncId)];
    IrPassPipeline.Run(pipelineMod, new IrPassOptions(EnableDfe: true));
    AssertValid("PipelineTestModule", pipelineMod);
    Assert.Equal(prePipelineIds, pipelineMod.Tests.Select(static t => t.FuncId));
    foreach (IrFuncId id in prePipelineIds) {
      var vm = new PinoVm(pipelineMod, new BufferedVmHost(), new PinoVmOptions { VerifyRc = true });
      PinoVmResult vmRes = vm.RunTest(id);
      Assert.Equal(0, vmRes.ExitCode);
      Assert.Null(vmRes.RcError);
    }

    // Opt-in test-ID compaction removes unreachable helpers while preserving all test roots and live callees.
    DeadFunctionElimPass.Run(pipelineMod, allowTestIdRemap: true);
    AssertValid("DfeTestCompact", pipelineMod);
    Assert.Equal(2, pipelineMod.Tests.Count);
    Assert.Contains(pipelineMod.Functions, static f => f.Name == "live_for_test");
    Assert.DoesNotContain(pipelineMod.Functions, static f => f.Name == "dead_unused");
    foreach (IrTestEntry entry in pipelineMod.Tests) {
      var vm = new PinoVm(pipelineMod, new BufferedVmHost(), new PinoVmOptions { VerifyRc = true });
      PinoVmResult vmRes = vm.RunTest(entry.FuncId);
      Assert.Equal(0, vmRes.ExitCode);
      Assert.Null(vmRes.RcError);
    }
  }

  // ---------------------------------------------------------------------------
  // 5. Strict C99 Compilation (GCC -Wall -Wextra -Werror -pedantic-errors + TCC)
  // ---------------------------------------------------------------------------

  [Fact]
  public void StrictC99Compilation_BenchmarksAndClosures_CompileZeroWarningsUnderGccAndTcc() {
    string[] benchmarkFiles = [
      Path.Combine(s_repoRoot, "benchmarks", "nbody", "main.pino"),
      Path.Combine(s_repoRoot, "benchmarks", "spectral-norm", "main.pino"),
      Path.Combine(s_repoRoot, "benchmarks", "lexer", "main.pino"),
    ];

    string? gcc = CCompilerDriver.FindReleaseCompiler();

    foreach (string path in benchmarkFiles) {
      string benchName = Path.GetFileName(Path.GetDirectoryName(path)!)!;
      (IrModule module, Compilation compilation) = CompileFile(path);
      string cSource = CEmitter.Emit(module, compilation);
      VerifyTccCompileZeroWarnings(cSource, $"tcc_{benchName}");
      if (gcc is not null) {
        VerifyGccStrictSyntaxOnly(cSource, $"gcc_{benchName}", gcc);
      }
    }

    const string ClosureFixture = """
      interface Scorer {
        fn score(s string) int
      }

      struct ByteScorer {
        weight int

        fn score(s string) int {
          var total = 0
          var i = 0
          for i < s:len {
            total += int(s:byte_at(i)) * self:weight
            i += 1
          }
          return total
        }
      }

      fn run_closure(f fn (string) -> int, s string) int {
        return f(s)
      }

      fn main() {
        val scorer Scorer = ByteScorer { weight: 2 }
        val bias = 7
        val f = fn (s string) {
          var total = bias
          var i = 0
          for i < s:len {
            total += int(s:byte_at(i))
            i += 1
          }
          return total
        }
        println(scorer:score("AB"), run_closure(f, "AB"))
      }
      """;

    IrModule closureMod = CompileAndRunPipeline(ClosureFixture);
    string closureC = CEmitter.Emit(closureMod);
    VerifyTccCompileZeroWarnings(closureC, "tcc_closures");
    if (gcc is not null) {
      VerifyGccStrictSyntaxOnly(closureC, "gcc_closures", gcc);
    }

    VerifyRunsCleanOnVmAndC(ClosureFixture, "262 138", "strict_closures.pino");
  }

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------

  private static IrModule CompileAndRunPipeline(string source, IrPassOptions? options = null, bool includeTests = false) {
    var parsed = Parser.Parse(new SourceText(source, "hoist_dfe_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation, includeTests: includeTests);
    IrPassPipeline.Run(module, options ?? new IrPassOptions());
    AssertValid("Pipeline", module);
    return module;
  }

  private static (IrModule Module, Compilation Compilation) CompileFile(string fullPath) {
    string content = File.ReadAllText(fullPath);
    var parsed = Parser.Parse(new SourceText(content, fullPath));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module);
    AssertValid(Path.GetFileName(fullPath), module);
    return (module, compilation);
  }

  private static void AssertValid(string stage, IrModule module) {
    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.True(
        res.IsValid,
        $"[{stage}] IrVerifier.VerifyAfterRc failed:\n"
        + string.Join("\n", res.Errors)
        + "\n\n--- IR ---\n"
        + IrPrinter.Print(module));
  }

  private void VerifyRunsCleanOnVmAndC(string source, string expectedOutput, string fileName) {
    string pinoPath = Path.Combine(_work, fileName);
    File.WriteAllText(pinoPath, source, CEmitter.Utf8NoBom);
    var src = new SourceText(source, pinoPath);
    var parsed = Parser.Parse(src);
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module);
    AssertValid("Pipeline", module);

    // 1. VM with shadow-RC leak checking
    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
    PinoVmResult vmResult = vm.Run();
    Assert.Equal(0, vmResult.ExitCode);
    Assert.Null(vmResult.RcError);
    Assert.True(vmResult.LeakReport is null || vmResult.LeakReport.IsClean, vmResult.LeakReport?.Format());
    Assert.Equal(expectedOutput, NormalizeLf(host.StdOut).TrimEnd());

    // 2. C binary with TCC + --debug-rc + PINO_FAIL_ON_LEAK=1
    string cSource = CEmitter.Emit(module, compilation);
    string exePath = Path.Combine(_work, Path.GetFileNameWithoutExtension(fileName) + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(build.Succeeded, $"TCC build failed for {fileName}:\n{build.Stderr}\n{build.Stdout}");
    Assert.Equal(string.Empty, build.Stderr.Trim());

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(0, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    Assert.Equal(expectedOutput, NormalizeLf(exec.Stdout).TrimEnd());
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

  private void VerifyGccStrictSyntaxOnly(string cSource, string name, string gcc) {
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
      "-fsyntax-only",
      $"-I{runtimeReDir}",
      cPath,
    ];

    CExecResult result = RuntimeObjectCache.RunWithGccGate(() =>
        CCompilerDriver.RunProcess(gcc, args, s_repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(1)));
    Assert.True(result.ExitCode == 0, $"Strict GCC syntax check ({name}) failed:\n{result.Stderr}\n{result.Stdout}");
    Assert.Equal(string.Empty, result.Stderr.Trim());
  }

  private static HashSet<IrBlockId> CollectLoopBlocks(IrFunction fn) {
    var result = new HashSet<IrBlockId>();
    if (fn.Blocks.Count == 0) {
      return result;
    }

    var preds = new Dictionary<IrBlockId, List<IrBlockId>>(fn.Blocks.Count);
    foreach (IrBasicBlock bb in fn.Blocks) {
      preds[bb.Id] = [];
    }

    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrBlockId succ in GetSuccessors(bb.Terminator)) {
        if (preds.TryGetValue(succ, out List<IrBlockId>? list)) {
          list.Add(bb.Id);
        }
      }
    }

    IrBlockId entry = fn.Blocks[0].Id;
    var dom = new Dictionary<IrBlockId, HashSet<IrBlockId>>(fn.Blocks.Count);
    var all = new HashSet<IrBlockId>(fn.Blocks.Select(static b => b.Id));
    foreach (IrBasicBlock bb in fn.Blocks) {
      dom[bb.Id] = bb.Id == entry ? [entry] : [.. all];
    }

    bool changed = true;
    while (changed) {
      changed = false;
      foreach (IrBasicBlock bb in fn.Blocks) {
        if (bb.Id == entry || preds[bb.Id].Count == 0) {
          continue;
        }

        HashSet<IrBlockId>? next = null;
        foreach (IrBlockId p in preds[bb.Id]) {
          if (next is null) {
            next = [.. dom[p]];
          } else {
            next.IntersectWith(dom[p]);
          }
        }

        next ??= [];
        next.Add(bb.Id);
        if (!next.SetEquals(dom[bb.Id])) {
          dom[bb.Id] = next;
          changed = true;
        }
      }
    }

    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrBlockId succ in GetSuccessors(bb.Terminator)) {
        if (dom[bb.Id].Contains(succ)) {
          result.Add(succ);
          var work = new Stack<IrBlockId>();
          if (result.Add(bb.Id)) {
            work.Push(bb.Id);
          }

          while (work.Count > 0) {
            IrBlockId cur = work.Pop();
            foreach (IrBlockId p in preds[cur]) {
              if (p != succ && result.Add(p)) {
                work.Push(p);
              }
            }
          }
        }
      }
    }

    return result;
  }

  private static IEnumerable<IrBlockId> GetSuccessors(IrTerminator? term) {
    switch (term) {
      case Br br:
        yield return br.Target;
        break;
      case BrIf brIf:
        yield return brIf.TrueTarget;
        yield return brIf.FalseTarget;
        break;
      case Switch sw:
        foreach ((_, IrBlockId target) in sw.Cases) {
          yield return target;
        }
        if (sw.DefaultTarget is { } defTarget) {
          yield return defTarget;
        }
        break;
    }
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

  private static IEnumerable<T> AllInstructions<T>(IrFunction fn) where T : IrInstruction =>
      fn.Blocks.SelectMany(static b => b.Instructions).OfType<T>();

  private static int CountOccurrences(string text, string needle) {
    int count = 0;
    int idx = 0;
    while ((idx = text.IndexOf(needle, idx, StringComparison.Ordinal)) >= 0) {
      count++;
      idx += needle.Length;
    }

    return count;
  }

  private static string NormalizeLf(string text) =>
      text.Replace("\r\n", "\n", StringComparison.Ordinal);
}
