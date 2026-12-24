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
/// Golden IR, callback devirtualization, backtrace preservation, borrowed <c>for</c>-loop element,
/// negative soundness, VM shadow-RC, C <c>--debug-rc</c>, and conformance verifier tests for
/// ticket 101 (<see cref="InlinePass"/> and extended <see cref="RcFusionPass"/>).
/// </summary>
public sealed class InlineAndLoopBorrowTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();
  private static readonly string s_conformanceRoot = Path.Combine(s_repoRoot, "conformance");

  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-inline-101-" + Guid.NewGuid().ToString("N"));

  public InlineAndLoopBorrowTests() {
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
  // 1. Small Non-Panicking Leaf Helpers Inline Cleanly
  // ---------------------------------------------------------------------------

  [Fact]
  public void SmallNonPanickingHelpers_InlineCleanly_WithZeroCallDirectRemaining() {
    const string Source = """
      fn is_digit(c rune) bool {
        return c >= '0' and c <= '9'
      }

      fn sqr(x int) int {
        return x * x
      }

      fn add_pair(a int, b int) int {
        return a + b
      }

      fn compute(c rune, x int, y int) int {
        val bonus = if is_digit(c) then 10 else 0
        return add_pair(sqr(x), sqr(y)) + bonus
      }

      println(compute('7', 3, 4), compute('z', 2, 5))
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction computeFn = Assert.Single(module.Functions, static f => f.Name == "compute");

    Assert.Equal(0, CountInstructions<CallDirect>(computeFn));
    VerifyRunsCleanOnVmAndC(Source, "35 29", "inline_small_helpers.pino");
  }

  // ---------------------------------------------------------------------------
  // 2. Direct-Callback Devirtualization & Higher-Order Inlining
  // ---------------------------------------------------------------------------

  [Fact]
  public void DirectCallback_ApplyWithLambdaAndNamedFunction_DevirtualizesAndInlines() {
    const string Source = """
      fn apply(f fn (int) -> int, x int) int {
        return f(x)
      }

      fn triple(n int) int {
        return n * 3
      }

      fn run_callbacks(base int) int {
        val a = apply(fn (n int) { return n * 2 }, 5)
        val b = apply(triple, 4)
        val c = apply(fn (n int) { return n + base }, 7)
        return a + b + c
      }

      println(run_callbacks(10))
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction runFn = Assert.Single(module.Functions, static f => f.Name == "run_callbacks");

    Assert.Equal(0, CountInstructions<CallClosure>(runFn));
    Assert.Equal(0, CountInstructions<CallDirect>(runFn));
    Assert.Equal(0, CountInstructions<ClosureMake>(runFn));
    Assert.Equal(0, CountInstructions<EnvNew>(runFn));

    VerifyRunsCleanOnVmAndC(Source, "39", "inline_callbacks.pino");
  }

  // ---------------------------------------------------------------------------
  // 3. Panicking Callees & Backtrace Preservation (Not Inlined)
  // ---------------------------------------------------------------------------

  [Fact]
  public void PanickingCallees_AndTransitivePanics_AreNotInlined_PreservingExactBacktrace() {
    const string ExplicitPanicSource = """
      fn inner_boom() {
        panic("boom from inner")
      }

      fn outer_caller() {
        inner_boom()
      }

      outer_caller()
      """;

    IrModule panicMod = CompileAndRunPipeline(ExplicitPanicSource);
    IrFunction outerFn = Assert.Single(panicMod.Functions, static f => f.Name == "outer_caller");
    Assert.Equal(1, CountInstructions<CallDirect>(outerFn));

    IrFunction entryFn = Assert.Single(panicMod.Functions, f => f.Id == panicMod.EntryFuncId);
    Assert.Contains(
        AllInstructions<CallDirect>(entryFn),
        c => panicMod.Functions[c.Callee.Index].Name == "outer_caller");

    VerifyPanicBacktraceOnVmAndC(
        ExplicitPanicSource,
        "boom from inner",
        ["0: inner_boom", "1: outer_caller"],
        "backtrace_explicit.pino");

    const string DivZeroSource = """
      fn safe_div(a int, b int) int {
        return a // b
      }

      fn run_div(x int) int {
        return safe_div(x, 0)
      }

      println(run_div(10))
      """;

    IrModule divMod = CompileAndRunPipeline(DivZeroSource);
    IrFunction runDivFn = Assert.Single(divMod.Functions, static f => f.Name == "run_div");
    Assert.Equal(1, CountInstructions<CallDirect>(runDivFn));

    VerifyPanicBacktraceOnVmAndC(
        DivZeroSource,
        "Cannot divide by zero.",
        ["0: safe_div", "1: run_div"],
        "backtrace_div_zero.pino");
  }

  [Fact]
  public void RecursiveCallees_AndPanickingCallbacks_AreNotInlined() {
    const string Source = """
      fn fact(n int) int {
        if n <= 1 {
          return 1
        }
        return n * fact(n - 1)
      }

      fn apply(f fn (int) -> int, x int) int {
        return f(x)
      }

      fn trigger_cb_panic() int {
        return apply(fn (n int) {
          panic("callback boom")
          return n
        }, 5)
      }

      println(fact(5))
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction factFn = Assert.Single(module.Functions, static f => f.Name == "fact");
    Assert.Equal(1, CountInstructions<CallDirect>(factFn));

    IrFunction triggerFn = Assert.Single(module.Functions, static f => f.Name == "trigger_cb_panic");
    Assert.Equal(1, CountInstructions<CallDirect>(triggerFn));
    Assert.Equal(0, CountInstructions<CallClosure>(triggerFn));

    VerifyRunsCleanOnVmAndC(Source, "120", "recursive_no_inline.pino");
  }

  [Fact]
  public void PipelineOptions_EnableInliningAndOptimizeRc_GateInlinePassCleanly() {
    const string Source = """
      fn dbl(x int) int {
        return x * 2
      }

      fn caller(x int) int {
        return dbl(x) + 1
      }

      println(caller(21))
      """;

    IrModule disabled = CompileWithOptions(Source, new IrPassOptions(EnableInlining: false));
    Assert.Equal(1, CountInstructions<CallDirect>(Assert.Single(disabled.Functions, static f => f.Name == "caller")));

    IrModule noRcOpt = CompileWithOptions(Source, new IrPassOptions(OptimizeRc: false, EnableInlining: true));
    Assert.Equal(1, CountInstructions<CallDirect>(Assert.Single(noRcOpt.Functions, static f => f.Name == "caller")));

    IrModule enabled = CompileWithOptions(Source, new IrPassOptions(OptimizeRc: true, EnableInlining: true));
    Assert.Equal(0, CountInstructions<CallDirect>(Assert.Single(enabled.Functions, static f => f.Name == "caller")));
  }

  // ---------------------------------------------------------------------------
  // 4. Borrowed `for`-Loop Element Iteration (0 rc_inc / 0 rc_dec in Loop Body)
  // ---------------------------------------------------------------------------

  [Fact]
  public void BorrowedForLoopElements_LongStringsStructsMapsSetsPools_HaveZeroRcOpsInLoopBody() {
    const string Source = """
      struct Person {
        name string
        age int
      }

      val global_long_strings = [
        "global_long_string_exceeding_twenty_two_bytes_alpha",
        "global_long_string_exceeding_twenty_two_bytes_beta"
      ]

      fn sum_local_long_strings() int {
        val xs = [
          "local_long_string_exceeding_twenty_two_bytes_one",
          "local_long_string_exceeding_twenty_two_bytes_two"
        ]
        var total = 0
        for s in xs {
          total += s:len
        }
        return total
      }

      fn sum_indexed_loop_slot(xs []string) int {
        var total = 0
        var i = 0
        for i < xs:len {
          var elem = xs[i]
          total += elem:len
          i += 1
        }
        return total
      }

      fn sum_structs_with_rc() int {
        val ps = [
          Person { name: "person_long_string_name_exceeding_twenty_two_bytes_1", age: 30 },
          Person { name: "person_long_string_name_exceeding_twenty_two_bytes_2", age: 40 }
        ]
        var total = 0
        for p in ps {
          total += p:name:len
        }
        return total
      }

      fn sum_long_str_map() int {
        val m = map[string, string] {
          "map_long_key_exceeding_twenty_two_bytes_alpha" -> "map_long_val_exceeding_twenty_two_bytes_alpha"
          "map_long_key_exceeding_twenty_two_bytes_beta" -> "map_long_val_exceeding_twenty_two_bytes_beta"
        }
        var total = 0
        for k, v in m {
          total += k:len + v:len
        }
        return total
      }

      fn sum_long_str_set() int {
        val s = set[string] {
          "set_long_elem_exceeding_twenty_two_bytes_first",
          "set_long_elem_exceeding_twenty_two_bytes_second"
        }
        var total = 0
        for item in s {
          total += item:len
        }
        return total
      }

      fn sum_long_str_pool() int {
        var pool = Pool[string]
        val h1 = pool:add("pool_long_elem_exceeding_twenty_two_bytes_first")
        val h2 = pool:add("pool_long_elem_exceeding_twenty_two_bytes_second")
        var total = 0
        for h, item in pool {
          if h == h1 or h == h2 {
            total += item:len
          }
        }
        return total
      }

      fn sum_global_long_strings() int {
        var total = 0
        for s in global_long_strings {
          total += s:len
        }
        return total
      }

      val sample = [
        "indexed_long_string_exceeding_twenty_two_bytes_1",
        "indexed_long_string_exceeding_twenty_two_bytes_2"
      ]
      println(
        sum_local_long_strings(),
        sum_indexed_loop_slot(sample),
        sum_structs_with_rc(),
        sum_long_str_map(),
        sum_long_str_set(),
        sum_long_str_pool(),
        sum_global_long_strings()
      )
      """;

    IrModule module = CompileAndRunPipeline(Source);

    string[] loopFns = [
      "sum_local_long_strings",
      "sum_indexed_loop_slot",
      "sum_structs_with_rc",
      "sum_long_str_map",
      "sum_long_str_set",
      "sum_long_str_pool",
      "sum_global_long_strings",
    ];

    foreach (string fnName in loopFns) {
      IrFunction fn = Assert.Single(module.Functions, f => f.Name == fnName);
      (int loopIncs, int loopDecs) = CountRcOpsInsideNaturalLoops(fn);
      Assert.True(
          loopIncs == 0 && loopDecs == 0,
          $"Expected 0 rc_inc / 0 rc_dec inside loop body of {fnName}, found rc_inc={loopIncs}, rc_dec={loopDecs}.\n"
          + IrPrinter.PrintFunction(module, fn));
    }

    VerifyRunsCleanOnVmAndC(Source, "96 96 104 178 93 95 101", "borrowed_loop_elements.pino");
  }

  [Fact]
  public void ConditionallyConsumedLoopElement_SinksRcIncOffHotBorrowPath() {
    const string Source = """
      fn count_words(words []string) int {
        var counts = map[string, int]
        var total = 0
        for w in words {
          if w:len == 0 {
            continue
          }
          total += 1
          if w in counts {
            counts[w] += 1
          } else {
            counts[w] = 1
          }
        }
        return total * 100 + counts:len
      }

      val w1 = "repeated_long_word_exceeding_twenty_two_bytes_alpha"
      val w2 = "repeated_long_word_exceeding_twenty_two_bytes_beta"
      println(count_words([w1, "", w1, w2, w1, w2]))
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "count_words");

    // Selective borrow sinking removes the eager rc_inc after vec.get and all rc_dec on borrow paths.
    (int loopIncs, int loopDecs) = CountRcOpsInsideNaturalLoops(fn);
    Assert.Equal(1, loopIncs); // Only on the rare `counts[w] = 1` insertion path.
    Assert.Equal(0, loopDecs); // Zero rc_dec on `continue` and `w in counts` hot paths!

    VerifyRunsCleanOnVmAndC(Source, "502", "conditional_loop_consume.pino");
  }

  // ---------------------------------------------------------------------------
  // 5. Negative Soundness Tests (Local/Global Mutation & Escaping Element)
  // ---------------------------------------------------------------------------

  [Fact]
  public void NegativeSoundness_MutatingLocalOrGlobalContainerInLoop_PreservesSnapshotSemanticsWithZeroLeaks() {
    const string Source = """
      var g_items = [
        "global_item_exceeding_twenty_two_bytes_alpha",
        "global_item_exceeding_twenty_two_bytes_beta"
      ]

      fn mutate_global_items() {
        g_items:push("global_item_exceeding_twenty_two_bytes_gamma")
        g_items[0] = "replaced_global_item_exceeding_twenty_two_bytes"
      }

      fn mutate_local_push_during_iter() int {
        var xs = [
          "local_item_exceeding_twenty_two_bytes_alpha",
          "local_item_exceeding_twenty_two_bytes_beta"
        ]
        var total = 0
        for s in xs {
          xs:push(s + "_copy")
          total += s:len
        }
        return total * 10 + xs:len
      }

      fn mutate_local_index_during_iter() int {
        var xs = [
          "orig_element_exceeding_twenty_two_bytes_first",
          "orig_element_exceeding_twenty_two_bytes_second"
        ]
        var total = 0
        for s in xs {
          xs[0] = "overwritten_element_exceeding_twenty_two_bytes"
          total += s:len
        }
        return total
      }

      fn mutate_global_during_iter() int {
        var total = 0
        for s in g_items {
          mutate_global_items()
          total += s:len
        }
        return total * 10 + g_items:len
      }

      println(
        mutate_local_push_during_iter(),
        mutate_local_index_during_iter(),
        mutate_global_during_iter()
      )
      """;

    IrModule module = CompileAndRunPipeline(Source);

    // Every mutating loop MUST retain its snapshot rc_inc/rc_dec (never collapse $snap into mutated container!).
    foreach (string fnName in new[] { "mutate_local_push_during_iter", "mutate_local_index_during_iter", "mutate_global_during_iter" }) {
      IrFunction fn = Assert.Single(module.Functions, f => f.Name == fnName);
      Assert.True(CountInstructions<RcInc>(fn) >= 1, $"Expected snapshot RcInc retained in {fnName}.");
      Assert.True(CountInstructions<RcDec>(fn) >= 1, $"Expected snapshot RcDec retained in {fnName}.");
    }

    VerifyRunsCleanOnVmAndC(Source, "854 91 874", "neg_loop_mutation_soundness.pino");
  }

  [Fact]
  public void NegativeSoundness_EscapingLoopElementIntoCollection_RetainsRcWithZeroLeaks() {
    const string Source = """
      fn collect_long_strings(xs []string) []string {
        var out = []string
        for s in xs {
          out:push(s)
        }
        return out
      }

      val src = [
        "escaping_long_string_exceeding_twenty_two_bytes_1",
        "escaping_long_string_exceeding_twenty_two_bytes_2"
      ]
      val copied = collect_long_strings(src)
      println(copied:len, copied[0]:len, copied[1]:len)
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "collect_long_strings");
    (int loopIncs, _) = CountRcOpsInsideNaturalLoops(fn);
    Assert.True(loopIncs >= 1, "Expected RcInc retained when loop element escapes into out:push(s).");

    VerifyRunsCleanOnVmAndC(Source, "2 49 49", "neg_escaping_loop_elem.pino");
  }

  // ---------------------------------------------------------------------------
  // 6. Full Conformance Corpus IrVerifier Sweep (Inline + Perceus + Loop Borrow + BCE)
  // ---------------------------------------------------------------------------

  [Fact]
  public void ConformanceCorpus_AllValidPrograms_VerifyAfterFullPipeline() {
    var failures = new List<string>();
    int checkedCount = 0;

    foreach (string fullPath in Directory.EnumerateFiles(s_conformanceRoot, "*.pino", SearchOption.AllDirectories)) {
      string content = File.ReadAllText(fullPath);
      var parsed = Parser.Parse(new SourceText(content, fullPath));
      if (parsed.Diagnostics.Any(static d => d.Severity == DiagnosticSeverity.Error)) {
        continue;
      }

      Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
      if (compilation.Diagnostics.Any(static d => d.Severity == DiagnosticSeverity.Error)) {
        continue;
      }

      checkedCount++;
      IrModule module = IrLowerer.Lower(compilation);
      IrPassPipeline.Run(module);
      IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
      if (!res.IsValid) {
        string rel = Path.GetRelativePath(s_conformanceRoot, fullPath).Replace('\\', '/');
        failures.Add($"{rel}: {string.Join(" | ", res.Errors)}");
      }
    }

    Assert.True(checkedCount >= 450, $"Expected >= 450 valid conformance programs, checked {checkedCount}.");
    Assert.Empty(failures);
  }

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------

  private static IrModule CompileAndRunPipeline(string source) =>
      CompileWithOptions(source, new IrPassOptions());

  private static IrModule CompileWithOptions(string source, IrPassOptions options) {
    var parsed = Parser.Parse(new SourceText(source, "inline_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module, options);
    AssertValid("Pipeline", module);
    return module;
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

    // 2. C emitter with TCC + --debug-rc + PINO_FAIL_ON_LEAK=1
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

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(0, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    Assert.Equal(expectedOutput, NormalizeLf(exec.Stdout).TrimEnd());
  }

  private void VerifyPanicBacktraceOnVmAndC(
      string source,
      string expectedMessage,
      string[] expectedFrames,
      string fileName) {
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

    // 1. VM backtrace
    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = false, RootSource = src });
    PinoVmResult vmResult = vm.Run();
    Assert.Equal(101, vmResult.ExitCode);
    Assert.Contains(expectedMessage, host.StdErr, StringComparison.Ordinal);
    foreach (string frame in expectedFrames) {
      Assert.Contains(frame, host.StdErr, StringComparison.Ordinal);
    }

    // 2. C backtrace
    string cSource = CEmitter.Emit(module, compilation);
    string exePath = Path.Combine(_work, Path.GetFileNameWithoutExtension(fileName) + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: false,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: false)));
    Assert.True(build.Succeeded, $"TCC build failed for {fileName}:\n{build.Stderr}\n{build.Stdout}");

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: false, closeStdin: true);
    Assert.Equal(101, exec.ExitCode);
    Assert.Contains(expectedMessage, exec.Stderr, StringComparison.Ordinal);
    foreach (string frame in expectedFrames) {
      Assert.Contains(frame, exec.Stderr, StringComparison.Ordinal);
    }
  }

  private static (int LoopRcIncs, int LoopRcDecs) CountRcOpsInsideNaturalLoops(IrFunction fn) {
    IrCfg cfg = IrCfg.Build(fn);
    var loopBlocks = new HashSet<int>();
    foreach (IrNaturalLoop loop in cfg.ComputeNaturalLoops()) {
      foreach (int b in loop.Body) {
        loopBlocks.Add(b);
      }
    }

    int incs = 0;
    int decs = 0;
    foreach (int b in loopBlocks) {
      foreach (IrInstruction instr in fn.Blocks[b].Instructions) {
        if (instr is RcInc) {
          incs++;
        } else if (instr is RcDec) {
          decs++;
        }
      }
    }

    return (incs, decs);
  }

  private static int CountInstructions<T>(IrFunction fn) where T : IrInstruction =>
      fn.Blocks.Sum(static b => b.Instructions.Count(static i => i is T));

  private static IEnumerable<T> AllInstructions<T>(IrFunction fn) where T : IrInstruction =>
      fn.Blocks.SelectMany(static b => b.Instructions).OfType<T>();

  private static string NormalizeLf(string text) =>
      text.Replace("\r\n", "\n", StringComparison.Ordinal);
}
