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
/// Regression tests for ticket 128:
/// <list type="bullet">
///   <item><c>RcFusionPass.SinkBranchDrops</c> never splitting atomic slot-drop/overwrite idioms across <c>assert</c> branches,</item>
///   <item><c>assert false</c> and value-producing <c>or</c>/<c>match</c> block fallthroughs never leaving result slots <c>MaybeInit</c>,</item>
///   <item><c>IrVerifier</c> preserving 0-RC-field inline-union facts across multi-variant merges while still catching leaked RC-bearing variants.</item>
/// </list>
/// </summary>
public sealed class TestBlockAndComplexCfgRcTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();
  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-ir-128-" + Guid.NewGuid().ToString("N"));

  public TestBlockAndComplexCfgRcTests() {
    Directory.CreateDirectory(_work);
  }

  public void Dispose() {
    try {
      Directory.Delete(_work, recursive: true);
    } catch (IOException) {
    } catch (UnauthorizedAccessException) {
    }
  }

  [Theory]
  [InlineData(true)]
  [InlineData(false)]
  public void TestBlock_VectorInitAndAssert_VerifiesAndRunsCleanlyOnBothPipelines(bool optimizeRc) {
    const string Source = """
      test "vec init pass" {
        val xs = []int { len: 4, init: it + 1 }
        assert xs:len == 4
        assert xs[3] == 4
      }

      test "vec init fail" {
        val xs = []int { len: 4, init: it + 1 }
        assert xs:len == 99
      }

      test "mut vec and map callbacks" {
        val mut ys = [1, 2, 3]
        ys:push(4)
        val doubled = ys:map(it * 2)
        assert doubled:len == 4
        assert doubled[3] == 8
      }
      """;

    (SourceText src, Compilation _, IrModule ir) = CompileAndVerify(Source, includeTests: true, optimizeRc);

    // Passing tests must complete with 0 RC errors and 0 leaks.
    foreach (int passIdx in new[] { 0, 2 }) {
      var host = new BufferedVmHost();
      var vm = new PinoVm(ir, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
      PinoVmResult res = vm.RunTest(ir.Tests[passIdx].FuncId);
      Assert.Equal(PinoVmStopReason.Completed, res.Reason);
      Assert.Equal(0, res.ExitCode);
      Assert.Null(res.RcError);
      Assert.True(res.LeakReport is null || res.LeakReport.IsClean, res.LeakReport?.Format());
    }

    // Failing assert must panic cleanly as an assertion failure with no RC violation.
    {
      var host = new BufferedVmHost();
      var vm = new PinoVm(ir, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
      PinoVmResult res = vm.RunTest(ir.Tests[1].FuncId);
      Assert.Equal(PinoVmStopReason.Panicked, res.Reason);
      Assert.True(res.PanicIsAssert);
      Assert.Null(res.RcError);
      Assert.Contains("xs:len is 4", res.PanicMessage ?? string.Empty, StringComparison.Ordinal);
    }
  }

  [Theory]
  [InlineData(true)]
  [InlineData(false)]
  public void TestBlock_OrAssertFalse_WithoutAndWithYield_VerifiesAndRunsCleanly(bool optimizeRc) {
    const string Source = """
      fn parse_ok(ok bool) Result[string, string] {
        if ok {
          return Result::Success("hello-" + "world-" + "beyond-sso-threshold")
        }
        return Result::Failure("boom")
      }

      test "or assert false without yield passes on success" {
        val s = parse_ok(true) or {
          assert false
        }
        assert s:len > 10
      }

      test "or assert false with yield passes on success" {
        val s = parse_ok(true) or {
          assert false
          yield "fallback"
        }
        assert s:len > 10
      }

      test "or assert false fails on failure" {
        val s = parse_ok(false) or {
          assert false
        }
        assert s:len > 0
      }

      test "or assert false with yield fails on failure" {
        val s = parse_ok(false) or {
          assert false
          yield "fallback"
        }
        assert s:len > 0
      }
      """;

    (SourceText src, Compilation _, IrModule ir) = CompileAndVerify(Source, includeTests: true, optimizeRc);

    foreach (int passIdx in new[] { 0, 1 }) {
      var host = new BufferedVmHost();
      var vm = new PinoVm(ir, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
      PinoVmResult res = vm.RunTest(ir.Tests[passIdx].FuncId);
      Assert.Equal(PinoVmStopReason.Completed, res.Reason);
      Assert.Equal(0, res.ExitCode);
      Assert.Null(res.RcError);
      Assert.True(res.LeakReport is null || res.LeakReport.IsClean, res.LeakReport?.Format());
    }

    foreach (int failIdx in new[] { 2, 3 }) {
      var host = new BufferedVmHost();
      var vm = new PinoVm(ir, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
      PinoVmResult res = vm.RunTest(ir.Tests[failIdx].FuncId);
      Assert.Equal(PinoVmStopReason.Panicked, res.Reason);
      Assert.True(res.PanicIsAssert);
      Assert.Null(res.RcError);
      Assert.Contains("`false` was false.", res.PanicMessage ?? string.Empty, StringComparison.Ordinal);
    }
  }

  [Fact]
  public void InlineUnion_MultipleZeroRcVariantsMergedWithDroppedDefault_VerifiesAndRunsCleanOnVmAndC() {
    // Reproduces Checker::type_check_match_stmt (inlined multi-if over Int/Float/Bool + RC-bearing List)
    // and Checker::type_check_loop_stmt (direct match over Bool/Int + RC-bearing default).
    const string Source = """
      union Invariant {
        Int(int)
        Float(float)
        Bool(bool)
        List([]string)
        Variant
      }

      fn inv_str(inv Invariant) string {
        if inv is Invariant::Int(n) {
          return str(n)
        }
        if inv is Invariant::Float(f) {
          return str(f)
        }
        if inv is Invariant::Bool(b) {
          return str(b)
        }
        return "variant"
      }

      fn make_inv(k int) Invariant {
        return match k {
          when 0 -> Invariant::Int(42)
          when 1 -> Invariant::Float(3.5)
          when 2 -> Invariant::Bool(true)
          when 3 -> Invariant::List(["alpha-long-string-value-01", "beta-long-string-value-02"])
          else -> Invariant::Variant
        }
      }

      fn check_match_like(xs []int, target Invariant) []string {
        val mut errs = []string
        var has_match = false
        for k in xs {
          val cur = make_inv(k)
          if has_match {
            if cur != target {
              val s = inv_str(cur)
              errs:push("redundant:" + s)
            }
            continue
          }
          has_match = target != Invariant::Variant and target == cur
        }
        return errs
      }

      fn check_loop_like(k int, has_ret bool) bool {
        val cond = make_inv(k)
        match cond {
          when Invariant::Int(n) {
            if n <= 0 {
              println("non-positive")
            }
          }
          when Invariant::Bool(b) {
            if not b {
              println("false")
            }
          }
          else {}
        }
        val ok = match cond {
          when Invariant::Bool(b) -> b
          when Invariant::Int(n) -> n > 0
          else -> false
        }
        return ok and has_ret
      }

      val errs = check_match_like([0, 1, 2, 3, 4], Invariant::Int(42))
      println(errs:len)
      for e in errs {
        println(e)
      }
      println(check_loop_like(0, true))
      println(check_loop_like(2, true))
      println(check_loop_like(3, true))
      """;

    const string Expected = "4\nredundant:3.5\nredundant:true\nredundant:variant\nredundant:variant\ntrue\ntrue\nfalse";
    VerifyProgramRunsCleanOnVmAndC(Source, Expected, "inline_union_zero_rc_merge.pino");
  }

  [Fact]
  public void MatchExprBlockArm_ConditionalYieldFallthrough_VerifiesAndRunsCleanOnVmAndC() {
    // Reproduces Checker::eval_const_expr where a match expression block arm has a conditional `yield`
    // without a trailing fallback `yield` (must never read uninitialized `$res`, and must panic cleanly if reached).
    const string Source = """
      enum BinOp {
        Add
        Rem
      }

      union Val {
        Int(int)
        Float(float)
        List([]string)
        None
      }

      fn eval_op(op BinOp, a Val, b Val) Val {
        return match op {
          when BinOp::Add {
            if a is Val::Int(la) and b is Val::Int(rb) {
              yield Val::Int(la + rb)
            }
            yield Val::None
          }
          when BinOp::Rem {
            if a is Val::Int(la) and b is Val::Int(rb) {
              if rb == 0 {
                return Val::None
              }
              yield Val::Int(la % rb)
            }
          }
        }
      }

      println(eval_op(BinOp::Add, Val::Int(3), Val::Int(4)))
      println(eval_op(BinOp::Rem, Val::Int(10), Val::Int(3)))
      println(eval_op(BinOp::Rem, Val::Int(10), Val::Int(0)))
      """;

    const string Expected = "Val::Int(7)\nVal::Int(1)\nVal::None";
    VerifyProgramRunsCleanOnVmAndC(Source, Expected, "match_arm_conditional_yield.pino");

    // Also confirm that actually falling off the arm panics cleanly with exit code 101 on both VM and C.
    const string FallthroughSource = """
      enum BinOp {
        Rem
      }

      union Val {
        Int(int)
        List([]string)
      }

      fn eval_op(op BinOp, a Val) Val {
        return match op {
          when BinOp::Rem {
            if a is Val::Int(n) {
              yield Val::Int(n)
            }
          }
        }
      }

      println(eval_op(BinOp::Rem, Val::List(["x"])))
      """;

    (SourceText src, Compilation comp, IrModule ir) = CompileAndVerify(FallthroughSource, includeTests: false, optimizeRc: true);
    var host = new BufferedVmHost();
    var vm = new PinoVm(ir, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
    PinoVmResult vmRes = vm.Run();
    Assert.Equal(PinoVmStopReason.Panicked, vmRes.Reason);
    Assert.Equal(101, vmRes.ExitCode);
    Assert.Contains("ended without producing a value", vmRes.PanicMessage ?? string.Empty, StringComparison.Ordinal);

    string cSource = CEmitter.Emit(ir, comp);
    string exePath = Path.Combine(_work, "match_fallthrough_panic" + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(build.Succeeded, $"TCC build failed:\n{build.Stderr}\n{build.Stdout}");
    CExecResult cExec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: false, closeStdin: true);
    Assert.Equal(101, cExec.ExitCode);
    Assert.Contains("ended without producing a value", cExec.Stderr, StringComparison.Ordinal);
  }

  [Fact]
  public void IrVerifier_ZeroRcInlineUnionMergedWithUndroppedRcVariant_StillReportsLeakAndBalanceMismatch() {
    // Negative soundness proof: ZeroRcInlineUnions intersection MUST drop the 0-RC fact whenever
    // ANY incoming edge holds a variant with RC-managed fields, so IR-RC-04 / IR-RC-05 still fire.
    var types = new IrTypeTable();
    IrTypeId unionId = types.DeclareUnion("Mixed");
    types.DefineUnionVariants(unionId, [
      new IrUnionVariant("Num", 0, [new IrUnionVariantField(null, types.Int)]),
      new IrUnionVariant("Text", 1, [new IrUnionVariantField(null, types.String)]),
    ]);

    var module = new IrModule(types);
    IrFunction fn = module.AddFunction(
        "leaks_text_variant",
        [new IrParam("u", unionId, IrParamOwnership.Owned)],
        types.Void);

    IrTempId tag = fn.AddTemp(types.Int, "tag");
    IrBasicBlock bb0 = fn.AddBlock();
    IrBasicBlock bbNum = fn.AddBlock();
    IrBasicBlock bbText = fn.AddBlock();
    IrBasicBlock bbMerge = fn.AddBlock();

    bb0.Instructions.Add(new UnionTag(tag, IrOperand.FromParam(0)));
    bb0.Terminator = new Switch(tag, [(0, bbNum.Id), (1, bbText.Id)], null);

    // bbNum has 0 RC fields (valid to skip rc_dec if merged only with 0-RC variants or dropped paths).
    bbNum.Terminator = new Br(bbMerge.Id);

    // bbText has an RC-managed string payload and intentionally FAILS to drop %u!
    bbText.Terminator = new Br(bbMerge.Id);

    bbMerge.Terminator = new RetVoid();

    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-05" && e.Message.Contains("Leaked @owned parameter '%u'", StringComparison.Ordinal));
  }

  private (SourceText Source, Compilation Compilation, IrModule Ir) CompileAndVerify(
      string source,
      bool includeTests,
      bool optimizeRc) {
    var src = new SourceText(source, "test_128.pino");
    var parsed = Parser.Parse(src);
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule ir = IrLowerer.Lower(compilation, includeTests: includeTests);
    IrVerificationResult pre = IrVerifier.Verify(ir);
    Assert.True(pre.IsValid, "Pre-RC verification failed:\n" + string.Join("\n", pre.Errors));

    IrPassPipeline.Run(ir, new IrPassOptions(OptimizeRc: optimizeRc));
    IrVerificationResult post = IrVerifier.VerifyAfterRc(ir);
    Assert.True(post.IsValid, $"Post-RC (optimizeRc={optimizeRc}) verification failed:\n" + string.Join("\n", post.Errors));

    return (src, compilation, ir);
  }

  private void VerifyProgramRunsCleanOnVmAndC(string source, string expectedOutput, string fileName) {
    foreach (bool optimizeRc in new[] { false, true }) {
      (SourceText src, Compilation comp, IrModule ir) = CompileAndVerify(source, includeTests: false, optimizeRc);

      var host = new BufferedVmHost();
      var vm = new PinoVm(ir, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
      PinoVmResult vmRes = vm.Run();
      Assert.Equal(0, vmRes.ExitCode);
      Assert.Null(vmRes.RcError);
      Assert.True(vmRes.LeakReport is null || vmRes.LeakReport.IsClean, vmRes.LeakReport?.Format());
      Assert.Equal(expectedOutput, NormalizeLf(host.StdOut).TrimEnd());

      string cSource = CEmitter.Emit(ir, comp);
      string tag = Path.GetFileNameWithoutExtension(fileName) + (optimizeRc ? "_opt" : "_noopt");
      string exePath = Path.Combine(_work, tag + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));
      CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
          CSource: cSource,
          OutputExecutablePath: exePath,
          Release: false,
          DebugRc: true,
          RepoRoot: s_repoRoot,
          PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
      Assert.True(build.Succeeded, $"TCC --debug-rc build failed for {tag}:\n{build.Stderr}\n{build.Stdout}");

      CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
      Assert.Equal(0, exec.ExitCode);
      Assert.Equal(string.Empty, exec.Stderr.Trim());
      Assert.Equal(expectedOutput, NormalizeLf(exec.Stdout).TrimEnd());
    }
  }

  private static string NormalizeLf(string text) =>
      text.Replace("\r\n", "\n", StringComparison.Ordinal);
}
