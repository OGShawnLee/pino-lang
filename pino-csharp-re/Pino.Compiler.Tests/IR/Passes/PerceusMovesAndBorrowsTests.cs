using Pino.Cli;
using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Tests.Conformance;
using Pino.Compiler.Tests.Parsing;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.IR.Passes;

/// <summary>
/// Golden, unit, negative-verifier, <c>StrAppendSlot</c>/<c>StrAppendPtr</c>, shadow-RC VM,
/// C <c>--debug-rc</c>, and per-pass conformance verification tests for ticket 067
/// (Passes 2a <see cref="RcMovePass"/>, 2b <see cref="BorrowInferencePass"/>,
/// 2c <see cref="RcFusionPass"/>, and 2f <see cref="UniquenessPass"/>).
/// </summary>
public sealed class PerceusMovesAndBorrowsTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();
  private static readonly string s_conformanceRoot = Path.Combine(s_repoRoot, "conformance");

  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-perceus-067-" + Guid.NewGuid().ToString("N"));

  public PerceusMovesAndBorrowsTests() {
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
  // 1. Golden Tests: sum_vec (Pass 2b + 2c) and Log::record (Pass 2a)
  // ---------------------------------------------------------------------------

  [Fact]
  public void SumVec_FullPipeline_InfersBorrowedParamAndHasZeroRcOpsInLoop() {
    const string Source = """
      fn sum_vec(xs []int) int {
        var total = 0
        for x in xs {
          total += x
        }
        return total
      }

      println(sum_vec([10, 20, 30, 40]))
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "sum_vec");

    Assert.Equal(IrParamOwnership.Borrowed, fn.Parameters[0].Ownership);
    Assert.Equal(0, CountInstructions<RcInc>(fn));
    Assert.Equal(0, CountInstructions<RcDec>(fn));

    string printed = IrPrinter.PrintFunction(module, fn);
    Assert.Contains("fn sum_vec(@borrowed %xs: []int) -> int [pure] {", printed, StringComparison.Ordinal);
    Assert.DoesNotContain("rc_inc", printed, StringComparison.Ordinal);
    Assert.DoesNotContain("rc_dec", printed, StringComparison.Ordinal);

    VerifyRunsCleanOnVmAndC(Source, "100", "sum_vec.pino");
  }

  [Fact]
  public void LogRecord_MovePass_MovesMsgWithZeroRcOps() {
    const string Source = """
      struct Log {
        mut entries []string

        mut fn record(msg string) {
          self:entries:push(msg)
        }
      }

      var log = Log { entries: []string }
      log:record("alpha" + "!")
      log:record("beta" + "?")
      println(log:entries:len, log:entries[0], log:entries[1])
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "Log::record");

    Assert.Equal(IrParamOwnership.Mut, fn.Parameters[0].Ownership);
    Assert.Equal(IrParamOwnership.Owned, fn.Parameters[1].Ownership);
    Assert.Equal(0, CountInstructions<RcInc>(fn));
    Assert.Equal(0, CountInstructions<RcDec>(fn));
    Assert.Equal(1, CountInstructions<Move>(fn));

    string printed = IrPrinter.PrintFunction(module, fn);
    const string Expected = """
      fn Log::record(@mut %self: ptr<Log>, @owned %msg: string) -> void [pure] {
        bb0:
          %t0 = field_addr %self, Log.entries
          ensure_unique %t0
          %t1 = move %msg
          vec.push %t0, %t1
          ret.void
      }

      """;

    Assert.Equal(NormalizeLf(Expected), printed);
    VerifyRunsCleanOnVmAndC(Source, "2 alpha! beta?", "log_record.pino");
  }

  // ---------------------------------------------------------------------------
  // 2. Pass 2f: Uniqueness Propagation (EnsureUnique elision vs preservation)
  // ---------------------------------------------------------------------------

  [Fact]
  public void UniquenessPass_ElidesEnsureUniqueInFreshAccumulatorLoop_AndKeepsWhenShared() {
    const string Source = """
      fn build_unique(n int) []int {
        var out = []int
        var i = 0
        for i < n {
          out:push(i * 2)
          i += 1
        }
        return out
      }

      fn mutate_after_share() int {
        var a = [1, 2, 3]
        val b = a
        a:push(4)
        return a:len * 10 + b:len
      }

      val built = build_unique(5)
      println(built:len, built[4], mutate_after_share())
      """;

    IrModule unopt = CompileStep1Only(Source);
    IrFunction unoptBuild = Assert.Single(unopt.Functions, static f => f.Name == "build_unique");
    Assert.True(CountInstructions<EnsureUnique>(unoptBuild) >= 1, "Expected Step 1 to emit EnsureUnique in build_unique.");

    IrModule opt = CompileAndRunPipeline(Source);
    IrFunction optBuild = Assert.Single(opt.Functions, static f => f.Name == "build_unique");
    IrFunction optShared = Assert.Single(opt.Functions, static f => f.Name == "mutate_after_share");

    Assert.Equal(0, CountInstructions<EnsureUnique>(optBuild));
    Assert.True(CountInstructions<EnsureUnique>(optShared) >= 1, "Expected EnsureUnique to be preserved after vector is shared.");

    VerifyRunsCleanOnVmAndC(Source, "5 8 43", "uniqueness.pino");
  }

  [Fact]
  public void UniquenessPass_PreservesCoWWhenMutatingVectorDuringForInSnapshot() {
    const string Source = """
      fn self_push_during_iter() int {
        var xs = [1, 2, 3]
        for x in xs {
          xs:push(x * 10)
        }
        return xs:len * 100 + xs[5]
      }

      println(self_push_during_iter())
      """;

    IrModule opt = CompileAndRunPipeline(Source);
    IrFunction fn = Assert.Single(opt.Functions, static f => f.Name == "self_push_during_iter");
    Assert.True(CountInstructions<EnsureUnique>(fn) >= 1, "Expected EnsureUnique when mutating a vector aliased by loop $snap.");

    VerifyRunsCleanOnVmAndC(Source, "630", "uniqueness_iter_snap.pino");
  }

  // ---------------------------------------------------------------------------
  // 3. Pass 2b: SCC Borrow Inference, Recursion, and >16B const T* C ABI
  // ---------------------------------------------------------------------------

  [Fact]
  public void BorrowInference_InfersBorrowedAcrossRecursiveSccAndLargeStructConstPtrAbi() {
    const string Source = """
      union Tree {
        Leaf
        Node(Tree, Tree)
      }

      struct BigVec3 {
        x float
        y float
        z float
      }

      fn make_tree(depth int) Tree {
        if depth <= 0 {
          return Tree::Leaf
        }
        return Tree::Node(make_tree(depth - 1), make_tree(depth - 1))
      }

      fn check_tree(t Tree) int {
        return match t {
          when Tree::Leaf { yield 1 }
          when Tree::Node(l, r) { yield 1 + check_tree(l) + check_tree(r) }
        }
      }

      fn dot_self(v BigVec3) float {
        return v:x * v:x + v:y * v:y + v:z * v:z
      }

      fn keep_copy(s string) string {
        return s
      }

      val t = make_tree(4)
      val c = check_tree(t)
      val d = dot_self(BigVec3 { x: 1.0, y: 2.0, z: 2.0 })
      val k = keep_copy("ok" + "!")
      println(c, int(d), k)
      """;

    IrModule module = CompileAndRunPipeline(Source);

    IrFunction checkTree = Assert.Single(module.Functions, static f => f.Name == "check_tree");
    Assert.Equal(IrParamOwnership.Borrowed, checkTree.Parameters[0].Ownership);
    Assert.Equal(0, CountInstructions<RcInc>(checkTree));
    Assert.Equal(0, CountInstructions<RcDec>(checkTree));

    IrFunction dotSelf = Assert.Single(module.Functions, static f => f.Name == "dot_self");
    Assert.Equal(IrParamOwnership.Borrowed, dotSelf.Parameters[0].Ownership);
    Assert.True(module.Types.GetType(dotSelf.Parameters[0].Type).PassByConstPtr);

    // Returned parameter must stay @owned.
    IrFunction keepCopy = Assert.Single(module.Functions, static f => f.Name == "keep_copy");
    Assert.Equal(IrParamOwnership.Owned, keepCopy.Parameters[0].Ownership);

    // Verify C emitter emits `const pt_s_...*` for @borrowed >16B struct parameter.
    string cSource = CEmitter.Emit(module);
    Assert.Contains("const pt_s_", cSource, StringComparison.Ordinal);

    VerifyRunsCleanOnVmAndC(Source, "31 9 ok!", "borrow_scc_abi.pino");
  }

  [Fact]
  public void BorrowInference_HandlesMutualRecursionAndClosureTargetsSafely() {
    const string Source = """
      fn ping(xs []int, n int) int {
        if n <= 0 {
          return xs:len
        }
        return pong(xs, n - 1)
      }

      fn pong(xs []int, n int) int {
        if n <= 0 {
          return xs[0]
        }
        return ping(xs, n - 1)
      }

      fn apply_str(f fn (string) -> int, s string) int {
        return f(s)
      }

      fn str_len_fn(s string) int {
        return s:len
      }

      val nums = [7, 8, 9]
      println(ping(nums, 4), ping(nums, 3), apply_str(str_len_fn, "hello" + "!"))
      """;

    IrModule module = CompileAndRunPipeline(Source);

    // Mutually recursive SCC infers @borrowed on both ping and pong.
    IrFunction ping = Assert.Single(module.Functions, static f => f.Name == "ping");
    IrFunction pong = Assert.Single(module.Functions, static f => f.Name == "pong");
    Assert.Equal(IrParamOwnership.Borrowed, ping.Parameters[0].Ownership);
    Assert.Equal(IrParamOwnership.Borrowed, pong.Parameters[0].Ownership);

    // Closure target `str_len_fn` must remain pinned @owned to match ClosureMake ABI.
    IrFunction strLenFn = Assert.Single(module.Functions, static f => f.Name == "str_len_fn");
    Assert.Equal(IrParamOwnership.Owned, strLenFn.Parameters[0].Ownership);

    VerifyRunsCleanOnVmAndC(Source, "3 7 6", "borrow_mutual_closure.pino");
  }

  // ---------------------------------------------------------------------------
  // 4. StrAppendSlot (089) and StrAppendPtr (096) across ALL 4 passes
  // ---------------------------------------------------------------------------

  [Fact]
  public void StrAppendSlotAndPtr_PreserveOwnershipAliasingAndZeroLeaksAcrossAllFourPasses() {
    const string Source = """
      struct Buffer {
        mut text string

        mut fn add(piece string) {
          self:text += piece
        }

        mut fn add_assign(piece string) {
          self:text = self:text + piece
        }
      }

      fn append_mut(mut s string, piece string) {
        s += piece
      }

      fn local_and_aliasing() string {
        var s = "a"
        val snap1 = s
        s += "b"
        s = s + "c"
        val snap2 = s
        s = s + s
        return snap1 + "|" + snap2 + "|" + s
      }

      fn place_and_aliasing() string {
        var b = Buffer { text: "x" }
        val b_snap = b
        b:add("y")
        b:add_assign("z")

        var xs = ["p", "q"]
        val xs_snap = xs
        xs[0] += "1"
        xs[0] = xs[0] + "2"

        var m = "m"
        val m_snap = m
        append_mut(mut m, "n")

        return b_snap:text + ":" + b:text + "|" + xs_snap[0] + ":" + xs[0] + "|" + m_snap + ":" + m
      }

      println(local_and_aliasing())
      println(place_and_aliasing())
      """;

    IrModule module = CompileAndRunPipelineWithPerPassVerification(Source);

    // StrAppendSlot and StrAppendPtr must still be preserved (never broken by moves/borrows/fusion/uniqueness).
    IrFunction localFn = Assert.Single(module.Functions, static f => f.Name == "local_and_aliasing");
    Assert.True(CountInstructions<StrAppendSlot>(localFn) >= 3);

    IrFunction addFn = Assert.Single(module.Functions, static f => f.Name == "Buffer::add");
    Assert.Equal(1, CountInstructions<StrAppendPtr>(addFn));
    Assert.Equal(IrParamOwnership.Borrowed, addFn.Parameters[1].Ownership);

    IrFunction appendMutFn = Assert.Single(module.Functions, static f => f.Name == "append_mut");
    Assert.Equal(1, CountInstructions<StrAppendPtr>(appendMutFn));
    Assert.Equal(IrParamOwnership.Borrowed, appendMutFn.Parameters[1].Ownership);

    VerifyRunsCleanOnVmAndC(Source, "a|abc|abcabc\nx:xyz|p:p12|m:mn", "str_append_perceus.pino");
  }

  // ---------------------------------------------------------------------------
  // 5. IrVerifier @borrowed Invariant Negative Tests
  // ---------------------------------------------------------------------------

  [Fact]
  public void VerifierPostRc_EnforcesBorrowedParameterInvariants() {
    var types = new IrTypeTable();
    var module = new IrModule(types);

    // 1. Dropping a @borrowed param without matching rc_inc must fail IR-RC-04.
    IrFunction badDrop = module.AddFunction("bad_drop", [new IrParam("s", types.String, IrParamOwnership.Borrowed)], types.Void);
    IrBasicBlock bb0 = badDrop.AddBlock();
    bb0.Instructions.Add(new RcDec(IrOperand.FromParam(0)));
    bb0.Terminator = new RetVoid();

    // 2. Returning a @borrowed param without rc_inc must fail IR-RC-04.
    IrFunction badRet = module.AddFunction("bad_ret", [new IrParam("s", types.String, IrParamOwnership.Borrowed)], types.String);
    badRet.AddBlock().Terminator = new Ret(IrOperand.FromParam(0));

    // 3. Incrementing a @borrowed param and never dropping/consuming it must fail IR-RC-05.
    IrFunction badLeak = module.AddFunction("bad_leak", [new IrParam("s", types.String, IrParamOwnership.Borrowed)], types.Void);
    IrBasicBlock lbb0 = badLeak.AddBlock();
    lbb0.Instructions.Add(new RcInc(IrOperand.FromParam(0)));
    lbb0.Terminator = new RetVoid();

    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-04" && e.FunctionName == "bad_drop" && e.Message.Contains("@borrowed", StringComparison.Ordinal));
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-04" && e.FunctionName == "bad_ret" && e.Message.Contains("@borrowed", StringComparison.Ordinal));
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-05" && e.FunctionName == "bad_leak" && e.Message.Contains("@borrowed", StringComparison.Ordinal));
  }

  // ---------------------------------------------------------------------------
  // 6. Per-Pass IrVerifier Sweep Across 100% of Conformance Suite
  // ---------------------------------------------------------------------------

  [Fact]
  public void ConformanceSuite_IrVerifierPassesAfterEachIndividualPass_2a_2b_2c_2f() {
    var files = Directory.EnumerateFiles(s_conformanceRoot, "*.pino", SearchOption.AllDirectories)
        .Where(static p => File.Exists(Path.ChangeExtension(p, ".out")))
        .Select(ToConformanceRelativePath)
        .Concat(ConformanceRunner.RuntimeErrCases.Keys)
        .Distinct(StringComparer.OrdinalIgnoreCase)
        .OrderBy(static p => p, StringComparer.OrdinalIgnoreCase)
        .ToList();

    Assert.NotEmpty(files);
    var failures = new List<string>();

    foreach (string rel in files) {
      try {
        Compilation compilation = CompileConformanceFile(rel);
        IrModule module = IrLowerer.Lower(compilation);
        RcInsertPass.Run(module);

        RcMovePass.Run(module);
        CheckStage(rel, "2a-RcMovePass", module, failures);

        BorrowInferencePass.Run(module);
        CheckStage(rel, "2b-BorrowInferencePass", module, failures);

        RcFusionPass.Run(module);
        CheckStage(rel, "2c-RcFusionPass", module, failures);

        UniquenessPass.Run(module);
        CheckStage(rel, "2f-UniquenessPass", module, failures);
      } catch (Exception ex) {
        failures.Add($"{rel}: exception {ex.GetType().Name}: {ex.Message}");
      }
    }

    Assert.True(
        failures.Count == 0,
        $"Per-pass verifier sweep had {failures.Count} failure(s) across {files.Count} conformance cases:\n"
        + string.Join("\n", failures.Take(40)));
  }

  [Theory]
  [InlineData("strings/append-aliasing-local.pino")]
  [InlineData("strings/append-aliasing-vector.pino")]
  [InlineData("strings/append-self-concat.pino")]
  [InlineData("strings/append-aliasing-struct.pino")]
  [InlineData("strings/append-aliasing-vec-elem.pino")]
  [InlineData("strings/append-aliasing-mut-param.pino")]
  [InlineData("values/cow-vector.pino")]
  [InlineData("values/cow-map.pino")]
  [InlineData("values/cow-set.pino")]
  [InlineData("values/cow-pool.pino")]
  [InlineData("closures/mutable-capture.pino")]
  [InlineData("interfaces/basic.pino")]
  [InlineData("unions/recursive.pino")]
  public void OptimizedPipeline_ConformanceSpotChecks_PassVmShadowRcAndCDebugRc(string relativePath) {
    string fullPath = Path.Combine(s_conformanceRoot, relativePath.Replace('/', Path.DirectorySeparatorChar));
    if (!File.Exists(fullPath)) {
      return;
    }

    string source = File.ReadAllText(fullPath);
    string expectedPath = Path.ChangeExtension(fullPath, ".out");
    if (!File.Exists(expectedPath)) {
      return;
    }

    string expected = File.ReadAllText(expectedPath).Replace("\r\n", "\n", StringComparison.Ordinal).TrimEnd();
    Compilation compilation = CompileConformanceFile(relativePath);
    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module);

    IrVerificationResult verify = IrVerifier.VerifyAfterRc(module);
    Assert.True(verify.IsValid, $"{relativePath} failed VerifyAfterRc:\n" + string.Join("\n", verify.Errors));

    // ReVm with VerifyRc = true
    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions {
      VerifyRc = true,
      RootSource = compilation.RootModel.Tree.Source,
    });
    PinoVmResult vmResult = vm.Run();
    Assert.Equal(0, vmResult.ExitCode);
    Assert.Null(vmResult.RcError);
    Assert.True(vmResult.LeakReport is null || vmResult.LeakReport.IsClean, vmResult.LeakReport?.Format());
    Assert.Equal(expected, host.StdOut.Replace("\r\n", "\n", StringComparison.Ordinal).TrimEnd());

    // ReC with --debug-rc and PINO_FAIL_ON_LEAK=1
    string cSource = CEmitter.Emit(module, compilation);
    string exePath = Path.Combine(_work, Path.GetFileNameWithoutExtension(relativePath) + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(build.Succeeded, $"TCC build failed for {relativePath}:\n{build.Stderr}\n{build.Stdout}");

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(0, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    Assert.Equal(expected, exec.Stdout.Replace("\r\n", "\n", StringComparison.Ordinal).TrimEnd());
  }

  // ---------------------------------------------------------------------------
  // 7. CLI --no-rc-opt Flag Parity Test
  // ---------------------------------------------------------------------------

  [Fact]
  public void Cli_NoRcOptFlag_DisablesOptimizationAndMatchesDefaultOutput() {
    string file = Path.Combine(_work, "cli_opt.pino");
    File.WriteAllText(
        file,
        """
        fn sum_vec(xs []int) int {
          var total = 0
          for x in xs {
            total += x
          }
          return total
        }

        println(sum_vec([1, 2, 3, 4, 5]))
        """,
        CEmitter.Utf8NoBom);

    var env = new CliEnvironment(_ => null, IsOutputRedirected: true, SupportsAnsi: false);

    string optC = Path.Combine(_work, "opt.c");
    string unoptC = Path.Combine(_work, "unopt.c");

    var stdout1 = new StringWriter();
    var stderr1 = new StringWriter();
    Assert.Equal(0, CliApp.Run(["compile", file, optC], stdout1, stderr1, env));

    var stdout2 = new StringWriter();
    var stderr2 = new StringWriter();
    Assert.Equal(0, CliApp.Run(["--no-rc-opt", "compile", file, unoptC], stdout2, stderr2, env));

    string optText = File.ReadAllText(optC);
    string unoptText = File.ReadAllText(unoptC);

    int optIncCount = CountOccurrences(optText, "pino_inc_");
    int unoptIncCount = CountOccurrences(unoptText, "pino_inc_");
    Assert.True(optIncCount < unoptIncCount, $"Expected optimized C ({optIncCount} pino_inc_) to have fewer RC increments than --no-rc-opt ({unoptIncCount}).");

    // Also verify --no-rc-opt works on `run --vm --verify-rc`.
    var runOut = new StringWriter();
    var runErr = new StringWriter();
    Assert.Equal(0, CliApp.Run(["run", "--vm", "--verify-rc", "--no-rc-opt", file], runOut, runErr, env));
    Assert.Equal("15\n", runOut.ToString().Replace("\r\n", "\n", StringComparison.Ordinal));
  }

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------

  private static void CheckStage(string rel, string stageName, IrModule module, List<string> failures) {
    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    if (!res.IsValid) {
      failures.Add($"{rel} [{stageName}]: {string.Join("; ", res.Errors.Take(3))}");
    }
  }

  private static IrModule CompileStep1Only(string source) {
    var parsed = Parser.Parse(new SourceText(source, "perceus_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    RcInsertPass.Run(module);
    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.True(res.IsValid, string.Join("\n", res.Errors));
    return module;
  }

  private static IrModule CompileAndRunPipeline(string source) =>
      CompileAndRunPipelineWithPerPassVerification(source);

  private static IrModule CompileAndRunPipelineWithPerPassVerification(string source) {
    var parsed = Parser.Parse(new SourceText(source, "perceus_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    RcInsertPass.Run(module);
    AssertValid("Step1", module);

    RcMovePass.Run(module);
    AssertValid("2a-RcMovePass", module);

    BorrowInferencePass.Run(module);
    AssertValid("2b-BorrowInferencePass", module);

    RcFusionPass.Run(module);
    AssertValid("2c-RcFusionPass", module);

    UniquenessPass.Run(module);
    AssertValid("2f-UniquenessPass", module);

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

  private static Compilation CompileConformanceFile(string relativePath) {
    string fullPath = Path.Combine(s_conformanceRoot, relativePath.Replace('/', Path.DirectorySeparatorChar));
    string content = File.ReadAllText(fullPath);
    var parsed = Parser.Parse(new SourceText(content, fullPath));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));
    return compilation;
  }

  private static int CountInstructions<T>(IrFunction fn) where T : IrInstruction =>
      fn.Blocks.Sum(static b => b.Instructions.Count(static i => i is T));

  private static int CountOccurrences(string text, string needle) {
    int count = 0;
    int idx = 0;
    while ((idx = text.IndexOf(needle, idx, StringComparison.Ordinal)) >= 0) {
      count++;
      idx += needle.Length;
    }

    return count;
  }

  private static string ToConformanceRelativePath(string fullPath) =>
      Path.GetRelativePath(s_conformanceRoot, fullPath).Replace('\\', '/');

  private static string NormalizeLf(string text) =>
      text.Replace("\r\n", "\n", StringComparison.Ordinal);
}
