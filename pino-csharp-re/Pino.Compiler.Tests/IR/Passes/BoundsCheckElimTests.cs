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
/// Golden IR, CoW-aliasing, negative soundness, benchmark elision, and C99 <c>PINO_RESTRICT</c>
/// tests for ticket 100 (<see cref="BoundsCheckElimPass"/> and unchecked vector C emission).
/// </summary>
public sealed class BoundsCheckElimTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();

  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-bce-100-" + Guid.NewGuid().ToString("N"));

  public BoundsCheckElimTests() {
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
  // 1. Positive Golden IR Tests
  // ---------------------------------------------------------------------------

  [Fact]
  public void CanonicalCountingLoops_ElideVecGetAndVecElemAddr() {
    const string Source = """
      fn sum_while(v []int) int {
        var total = 0
        var i = 0
        for i < v:len {
          total += v[i]
          i += 1
        }
        return total
      }

      fn double_for_in_len(mut v []int) {
        for i in v:len {
          v[i] = v[i] * 2
        }
      }

      fn sum_for_in_n(v []int) int {
        val n = v:len
        var total = 0
        for i in n {
          total += v[i]
        }
        return total
      }

      var xs = [1, 2, 3, 4]
      double_for_in_len(mut xs)
      println(sum_while(xs), sum_for_in_n(xs))
      """;

    IrModule module = CompileAndRunPipeline(Source);

    foreach (string fnName in new[] { "sum_while", "double_for_in_len", "sum_for_in_n" }) {
      IrFunction fn = Assert.Single(module.Functions, f => f.Name == fnName);
      (int total, int uncheckedCount) = CountVecChecks(fn);
      Assert.True(total > 0, $"Expected vector accesses in {fnName}.");
      Assert.Equal(total, uncheckedCount);
    }

    IrFunction doubleFn = Assert.Single(module.Functions, static f => f.Name == "double_for_in_len");
    string printed = IrPrinter.PrintFunction(module, doubleFn);
    Assert.Contains("vec.get.unchecked", printed, StringComparison.Ordinal);
    Assert.Contains("vec.elem_addr", printed, StringComparison.Ordinal);
    Assert.Contains("[unchecked]", printed, StringComparison.Ordinal);

    VerifyRunsCleanOnVmAndC(Source, "20 20", "canonical_loops.pino");
  }

  [Fact]
  public void NestedTriangularLoop_NBodyPattern_ElidesAllBoundsChecks() {
    const string Source = """
      fn pair_accumulate(mut xs []int) int {
        val n = xs:len
        var acc = 0
        var i = 0
        for i < n {
          var j = i + 1
          for j < n {
            val a = xs[i]
            val b = xs[j]
            acc += a * b
            xs[i] = a + 1
            xs[j] = b + 2
            j += 1
          }
          i += 1
        }
        return acc
      }

      var data = [1, 2, 3, 4]
      val total = pair_accumulate(mut data)
      println(total, data[0], data[1], data[2], data[3])
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "pair_accumulate");
    (int total, int uncheckedCount) = CountVecChecks(fn);
    Assert.Equal(4, total);
    Assert.Equal(4, uncheckedCount);

    VerifyRunsCleanOnVmAndC(Source, "126 4 6 8 10", "nested_triangular.pino");
  }

  [Fact]
  public void GuardedAccesses_AndAndEarlyReturnOr_ElideBoundsChecks() {
    const string Source = """
      fn get_guarded_and(v []int, i int) int {
        if i >= 0 and i < v:len {
          return v[i]
        }
        return -1
      }

      fn set_guarded_early_return(mut v []int, i int, x int) int {
        if i < 0 or i >= v:len {
          return -1
        }
        v[i] = x
        return v[i]
      }

      var xs = [10, 20, 30]
      val r0 = get_guarded_and(xs, 1)
      val r1 = get_guarded_and(xs, -1)
      val r2 = get_guarded_and(xs, 3)
      val r3 = set_guarded_early_return(mut xs, 2, 99)
      val r4 = set_guarded_early_return(mut xs, 5, 77)
      println(r0, r1, r2, r3, r4, xs[2])
      """;

    IrModule module = CompileAndRunPipeline(Source);
    foreach (string fnName in new[] { "get_guarded_and", "set_guarded_early_return" }) {
      IrFunction fn = Assert.Single(module.Functions, f => f.Name == fnName);
      (int total, int uncheckedCount) = CountVecChecks(fn);
      Assert.True(total > 0);
      Assert.Equal(total, uncheckedCount);
    }

    VerifyRunsCleanOnVmAndC(Source, "20 -1 -1 99 -1 99", "guarded_accesses.pino");
  }

  [Fact]
  public void DominatedRedundantChecks_ElideSecondAccessAndSwap() {
    const string Source = """
      fn bump_at(mut v []int, i int) int {
        val x = v[i]
        v[i] = x + 1
        return v[i]
      }

      fn read_then_swap(mut v []int, i int, j int) int {
        val a = v[i]
        val b = v[j]
        v:swap(i, j)
        return a + b
      }

      var xs = [5, 10, 15]
      val bumped = bump_at(mut xs, 1)
      val sum = read_then_swap(mut xs, 0, 2)
      println(bumped, sum, xs[0], xs[1], xs[2])
      """;

    IrModule module = CompileAndRunPipeline(Source);

    IrFunction bumpFn = Assert.Single(module.Functions, static f => f.Name == "bump_at");
    List<VecGet> bumpGets = [.. AllInstructions<VecGet>(bumpFn)];
    List<VecElemAddr> bumpAddrs = [.. AllInstructions<VecElemAddr>(bumpFn)];
    Assert.Equal(2, bumpGets.Count);
    Assert.Single(bumpAddrs);
    // First read stays checked; dominated write and second read become unchecked.
    Assert.False(bumpGets[0].Unchecked);
    Assert.True(bumpAddrs[0].Unchecked);
    Assert.True(bumpGets[1].Unchecked);

    IrFunction swapFn = Assert.Single(module.Functions, static f => f.Name == "read_then_swap");
    List<VecGet> swapGets = [.. AllInstructions<VecGet>(swapFn)];
    VecSwap swapInstr = Assert.Single(AllInstructions<VecSwap>(swapFn));
    Assert.Equal(2, swapGets.Count);
    Assert.False(swapGets[0].Unchecked);
    Assert.False(swapGets[1].Unchecked);
    Assert.True(swapInstr.Unchecked);
    Assert.Contains("[unchecked]", IrPrinter.PrintFunction(module, swapFn), StringComparison.Ordinal);

    VerifyRunsCleanOnVmAndC(Source, "11 20 15 11 5", "dominated_redundant.pino");
  }

  [Fact]
  public void ProvenConstantBounds_AndCountdownLoop_ElideValidAccessesOnly() {
    const string Source = """
      fn fresh_const() int {
        val v = [10, 20, 30]
        return v[0] + v[2]
      }

      fn len_guard_const(v []int) int {
        if v:len >= 3 {
          return v[0] + v[2]
        }
        return 0
      }

      fn countdown_sum(v []int) int {
        var total = 0
        var i = v:len - 1
        for i >= 0 {
          total += v[i]
          i -= 1
        }
        return total
      }

      println(fresh_const(), len_guard_const([4, 5, 6]), countdown_sum([1, 2, 3, 4]))
      """;

    IrModule module = CompileAndRunPipeline(Source);
    foreach (string fnName in new[] { "fresh_const", "len_guard_const", "countdown_sum" }) {
      IrFunction fn = Assert.Single(module.Functions, f => f.Name == fnName);
      (int total, int uncheckedCount) = CountVecChecks(fn);
      Assert.True(total > 0);
      Assert.Equal(total, uncheckedCount);
    }

    VerifyRunsCleanOnVmAndC(Source, "40 10 10", "const_and_countdown.pino");
  }

  // ---------------------------------------------------------------------------
  // 2. CoW Soundness Test for Unchecked VecSwap on Shared Vector
  // ---------------------------------------------------------------------------

  [Fact]
  public void CowSoundness_UncheckedVecSwapOnSharedVector_PreservesAliasWithZeroLeaks() {
    const string Source = """
      fn reverse_copy_ints() {
        var a = [1, 2, 3, 4, 5]
        val b = a
        val n = a:len
        var i = 0
        for i < n // 2 {
          val j = n - 1 - i
          if j >= 0 and j < n {
            a:swap(i, j)
          }
          i += 1
        }
        println(a[0], a[4], b[0], b[4])
      }

      fn swap_shared_strings() {
        var a = ["alpha" + "!", "beta" + "?", "gamma" + "#"]
        val b = a
        var i = 0
        for i < a:len - 1 {
          a:swap(i, i + 1)
          i += 1
        }
        println(a[0], a[1], a[2], "|", b[0], b[1], b[2])
      }

      reverse_copy_ints()
      swap_shared_strings()
      """;

    IrModule module = CompileAndRunPipeline(Source);
    IrFunction strSwapFn = Assert.Single(module.Functions, static f => f.Name == "swap_shared_strings");
    VecSwap swapInstr = Assert.Single(AllInstructions<VecSwap>(strSwapFn));
    Assert.True(swapInstr.Unchecked, "Expected VecSwap in 0..len-1 loop to be marked Unchecked.");

    string cSource = CEmitter.Emit(module);
    Assert.Contains("_swap_unchecked(", cSource, StringComparison.Ordinal);

    VerifyRunsCleanOnVmAndC(
        Source,
        "5 1 1 5\nbeta? gamma# alpha! | alpha! beta? gamma#",
        "cow_swap_shared.pino");
  }

  // ---------------------------------------------------------------------------
  // 3. Negative Soundness Tests (Must Stay Checked & Trigger VEC-E4)
  // ---------------------------------------------------------------------------

  [Fact]
  public void NegativeSoundness_ResizeInsideLoop_StaysCheckedAndPanicsVecE4() {
    const string PopSource = """
      fn pop_in_loop(mut v []int) int {
        val n = v:len
        var sum = 0
        var i = 0
        for i < n {
          sum += v[i]
          val _ = v:pop()
          i += 1
        }
        return sum
      }

      var xs = [10, 20, 30]
      println(pop_in_loop(mut xs))
      """;

    IrModule popModule = CompileAndRunPipeline(PopSource);
    IrFunction popFn = Assert.Single(popModule.Functions, static f => f.Name == "pop_in_loop");
    VecGet popGet = Assert.Single(AllInstructions<VecGet>(popFn));
    Assert.False(popGet.Unchecked, "VecGet must stay checked when loop pops from vector.");
    VerifyPanicsVecE4OnVmAndC(PopSource, "neg_pop_loop.pino");

    const string PushBeforeReadSource = """
      fn push_then_read(mut v []int) int {
        var i = 0
        for i < v:len {
          v:push(99)
          val x = v[i]
          return x
        }
        return 0
      }

      var xs = [1]
      println(push_then_read(mut xs))
      """;

    IrModule pushModule = CompileAndRunPipeline(PushBeforeReadSource);
    IrFunction pushFn = Assert.Single(pushModule.Functions, static f => f.Name == "push_then_read");
    VecGet pushGet = Assert.Single(AllInstructions<VecGet>(pushFn));
    Assert.False(pushGet.Unchecked, "VecGet after VecPush must stay checked after length invalidation.");
  }

  [Fact]
  public void NegativeSoundness_NegativeIndexAndDecrementWithoutGuard_StayCheckedAndPanicVecE4() {
    const string NegStartSource = """
      fn read_from_neg(v []int) int {
        var i = -1
        for i < v:len {
          return v[i]
        }
        return 0
      }

      println(read_from_neg([10, 20]))
      """;

    IrModule negStartMod = CompileAndRunPipeline(NegStartSource);
    IrFunction negStartFn = Assert.Single(negStartMod.Functions, static f => f.Name == "read_from_neg");
    Assert.False(Assert.Single(AllInstructions<VecGet>(negStartFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(NegStartSource, "neg_start.pino");

    const string DecNoGuardSource = """
      fn dec_without_guard(v []int) int {
        var total = 0
        var i = v:len - 1
        for i < v:len {
          total += v[i]
          i -= 1
        }
        return total
      }

      println(dec_without_guard([1, 2]))
      """;

    IrModule decMod = CompileAndRunPipeline(DecNoGuardSource);
    IrFunction decFn = Assert.Single(decMod.Functions, static f => f.Name == "dec_without_guard");
    Assert.False(Assert.Single(AllInstructions<VecGet>(decFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(DecNoGuardSource, "neg_dec_no_guard.pino");
  }

  [Fact]
  public void NegativeSoundness_OffByOneLeLen_AndUncheckedExpr_StayCheckedAndPanicVecE4() {
    const string OffByOneSource = """
      fn off_by_one(v []int) int {
        var total = 0
        var i = 0
        for i <= v:len {
          total += v[i]
          i += 1
        }
        return total
      }

      println(off_by_one([10, 20]))
      """;

    IrModule offMod = CompileAndRunPipeline(OffByOneSource);
    IrFunction offFn = Assert.Single(offMod.Functions, static f => f.Name == "off_by_one");
    Assert.False(Assert.Single(AllInstructions<VecGet>(offFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(OffByOneSource, "neg_off_by_one.pino");

    const string UncheckedExprSource = """
      fn index_expr(v []int, k int) int {
        return v[k * 2 + 1]
      }

      println(index_expr([10, 20], 5))
      """;

    IrModule exprMod = CompileAndRunPipeline(UncheckedExprSource);
    IrFunction exprFn = Assert.Single(exprMod.Functions, static f => f.Name == "index_expr");
    Assert.False(Assert.Single(AllInstructions<VecGet>(exprFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(UncheckedExprSource, "neg_expr.pino");
  }

  [Fact]
  public void NegativeSoundness_ResizingMutCalleeAndGlobalMutation_StayCheckedAndPanicVecE4() {
    const string ResizingCalleeSource = """
      fn shrink(mut v []int) {
        val _ = v:pop()
      }

      fn loop_with_shrink(mut v []int) int {
        val n = v:len
        var total = 0
        var i = 0
        for i < n {
          shrink(mut v)
          total += v[i]
          i += 1
        }
        return total
      }

      var xs = [1, 2]
      println(loop_with_shrink(mut xs))
      """;

    IrModule calleeMod = CompileAndRunPipeline(ResizingCalleeSource);
    IrFunction loopFn = Assert.Single(calleeMod.Functions, static f => f.Name == "loop_with_shrink");
    Assert.False(Assert.Single(AllInstructions<VecGet>(loopFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(ResizingCalleeSource, "neg_resizing_callee.pino");

    const string GlobalMutationSource = """
      var g = [10, 20]

      fn pop_global() {
        val _ = g:pop()
      }

      fn read_global_loop() int {
        val n = g:len
        var sum = 0
        var i = 0
        for i < n {
          pop_global()
          sum += g[i]
          i += 1
        }
        return sum
      }

      println(read_global_loop())
      """;

    IrModule globalMod = CompileAndRunPipeline(GlobalMutationSource);
    IrFunction readGlobalFn = Assert.Single(globalMod.Functions, static f => f.Name == "read_global_loop");
    Assert.False(Assert.Single(AllInstructions<VecGet>(readGlobalFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(GlobalMutationSource, "neg_global_mutation.pino");
  }

  // ---------------------------------------------------------------------------
  // 4. Pipeline Option Independence & Benchmark Elision Verification
  // ---------------------------------------------------------------------------

  [Fact]
  public void PipelineOptions_EnableBceIsIndependentOfOptimizeRc() {
    const string Source = """
      fn sum_vec(v []int) int {
        var total = 0
        var i = 0
        for i < v:len {
          total += v[i]
          i += 1
        }
        return total
      }

      println(sum_vec([1, 2, 3]))
      """;

    IrModule bceOnly = CompileWithOptions(Source, new IrPassOptions(OptimizeRc: false, EnableBce: true));
    IrFunction bceOnlyFn = Assert.Single(bceOnly.Functions, static f => f.Name == "sum_vec");
    Assert.True(Assert.Single(AllInstructions<VecGet>(bceOnlyFn)).Unchecked);
    Assert.Equal(IrParamOwnership.Owned, bceOnlyFn.Parameters[0].Ownership);

    IrModule rcOnly = CompileWithOptions(Source, new IrPassOptions(OptimizeRc: true, EnableBce: false));
    IrFunction rcOnlyFn = Assert.Single(rcOnly.Functions, static f => f.Name == "sum_vec");
    Assert.False(Assert.Single(AllInstructions<VecGet>(rcOnlyFn)).Unchecked);
    Assert.Equal(IrParamOwnership.Borrowed, rcOnlyFn.Parameters[0].Ownership);
  }

  [Fact]
  public void Benchmarks_NBodyAndSort_EliminateExpectedBoundsChecks() {
    IrModule nbody = CompileFileAndRunPipeline(Path.Combine(s_repoRoot, "benchmarks", "nbody", "main.pino"));
    int nbodyTotal = 0;
    int nbodyUnchecked = 0;
    foreach (IrFunction fn in nbody.Functions) {
      (int t, int u) = CountVecChecks(fn);
      nbodyTotal += t;
      nbodyUnchecked += u;
    }

    Assert.True(nbodyTotal >= 20, $"Expected >= 20 vector accesses in nbody, saw {nbodyTotal}.");
    Assert.Equal(nbodyTotal, nbodyUnchecked);

    IrModule sort = CompileFileAndRunPipeline(Path.Combine(s_repoRoot, "benchmarks", "sort", "main.pino"));
    IrFunction qs = Assert.Single(sort.Functions, static f => f.Name == "quicksort");
    VecSwap qsSwap = Assert.Single(AllInstructions<VecSwap>(qs));
    Assert.True(qsSwap.Unchecked, "Expected quicksort's arr:swap(i, j) to be proven Unchecked.");
  }

  [Fact]
  public void Benchmark_SpectralNorm_EliminatesAllVectorBoundsChecks() {
    IrModule spectral = CompileFileAndRunPipeline(Path.Combine(s_repoRoot, "benchmarks", "spectral-norm", "main.pino"));
    foreach (string fnName in new[] { "eval_a_times_u", "eval_at_times_u", "main" }) {
      IrFunction fn = Assert.Single(spectral.Functions, f => f.Name == fnName);
      (int total, int uncheckedCount) = CountVecChecks(fn);
      Assert.True(total > 0, $"Expected vector accesses in {fnName}.");
      Assert.Equal(total, uncheckedCount);
    }
  }

  [Fact]
  public void InterproceduralBce_NegativeSoundness_AddressTakenRecursiveAndMismatchedCallers_StayChecked() {
    // 1. Address-taken closure target: direct caller passes valid n == xs:len, indirect caller passes OOB n = 10.
    const string AddressTakenSource = """
      fn sum_n(n int, v []int) int {
        var total = 0
        var i = 0
        for i < n {
          total += v[i]
          i += 1
        }
        return total
      }

      fn call_indirect(f fn (int, []int) -> int, n int, v []int) int {
        return f(n, v)
      }

      fn main() {
        val xs = [10, 20]
        val ok = sum_n(xs:len, xs)
        val f = sum_n
        val bad = call_indirect(f, 10, xs)
        println(ok, bad)
      }
      """;

    IrModule addrMod = CompileWithOptions(AddressTakenSource, new IrPassOptions(EnableInlining: false));
    IrFunction addrFn = Assert.Single(addrMod.Functions, static f => f.Name == "sum_n");
    Assert.False(Assert.Single(AllInstructions<VecGet>(addrFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(AddressTakenSource, "neg_interproc_addr_taken.pino");

    // 2. Recursive function: external caller passes n == xs:len, self-call passes n + 1.
    const string RecursiveSource = """
      fn rec_sum(n int, v []int, depth int) int {
        var total = 0
        var i = 0
        for i < n {
          total += v[i]
          i += 1
        }
        if depth == 0 {
          return total + rec_sum(n + 1, v, 1)
        }
        return total
      }

      fn main() {
        val xs = [10, 20]
        println(rec_sum(xs:len, xs, 0))
      }
      """;

    IrModule recMod = CompileWithOptions(RecursiveSource, new IrPassOptions(EnableInlining: false));
    IrFunction recFn = Assert.Single(recMod.Functions, static f => f.Name == "rec_sum");
    Assert.False(Assert.Single(AllInstructions<VecGet>(recFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(RecursiveSource, "neg_interproc_recursive.pino");

    // 3. Multiple callers: one passes valid n == xs:len, another passes mismatched OOB n = 5.
    const string MismatchedSource = """
      fn prefix_sum(n int, v []int) int {
        var total = 0
        var i = 0
        for i < n {
          total += v[i]
          i += 1
        }
        return total
      }

      fn main() {
        val xs = [10, 20]
        val a = prefix_sum(xs:len, xs)
        val b = prefix_sum(5, xs)
        println(a, b)
      }
      """;

    IrModule mismatchMod = CompileWithOptions(MismatchedSource, new IrPassOptions(EnableInlining: false));
    IrFunction mismatchFn = Assert.Single(mismatchMod.Functions, static f => f.Name == "prefix_sum");
    Assert.False(Assert.Single(AllInstructions<VecGet>(mismatchFn)).Unchecked);
    VerifyPanicsVecE4OnVmAndC(MismatchedSource, "neg_interproc_mismatched.pino");
  }

  // ---------------------------------------------------------------------------
  // 5. C99 PINO_RESTRICT Emission & Strict GCC / TCC Compilation
  // ---------------------------------------------------------------------------

  [Fact]
  public void EmittedC_PinoRestrict_AppliesStrictlyToMutAndLargeBorrowedConstPtr_AndCompilesZeroWarnings() {
    const string Source = """
      struct BigVec3 {
        mut x float
        y float
        z float
        w float
      }

      interface Metric {
        fn measure(b BigVec3) float
        mut fn bump(delta float)
      }

      struct Acc {
        mut total float

        fn measure(b BigVec3) float {
          return self:total + b:x + b:y + b:z + b:w
        }

        mut fn bump(delta float) {
          self:total += delta
        }
      }

      fn read_big(b BigVec3) float {
        return b:x + b:y + b:z + b:w
      }

      fn mutate_big(mut b BigVec3, mut xs []int) int {
        b:x += 1.0
        var sum = 0
        var i = 0
        for i < xs:len {
          sum += xs[i]
          i += 1
        }
        return sum
      }

      fn dot_same_vec(a []int, b []int) int {
        val n = a:len
        var total = 0
        var i = 0
        for i < n {
          if i < b:len {
            total += a[i] * b[i]
          }
          i += 1
        }
        return total
      }

      fn apply_closure(f fn (BigVec3) -> float, b BigVec3) float {
        return f(b)
      }

      fn main() {
        var b = BigVec3 { x: 1.0, y: 2.0, z: 3.0, w: 4.0 }
        var xs = [2, 3, 4]
        val d = dot_same_vec(xs, xs)
        val m = mutate_big(mut b, mut xs)
        val r = read_big(b)
        val c = apply_closure(fn (v BigVec3) { return v:x + v:w }, b)
        var acc Metric = Acc { total: 5.0 }
        acc:bump(2.0)
        val mv = acc:measure(b)
        println(d, m, int(r), int(c), int(mv))
      }
      """;

    string pinoPath = Path.Combine(_work, "restrict_test.pino");
    File.WriteAllText(pinoPath, Source, CEmitter.Utf8NoBom);
    var parsed = Parser.Parse(new SourceText(Source, pinoPath));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    // Keep the indirect call in the C fixture even when the lambda is small.
    IrPassPipeline.Run(module, new IrPassOptions(EnableInlining: false));
    AssertValid("RestrictPipeline", module);

    string cSource = CEmitter.Emit(module, compilation);

    Assert.Contains("(PinoClosure){(void (*)(void))", cSource, StringComparison.Ordinal);
    Assert.Contains("((_cl_fn_t)_cl.fn_ptr)", cSource, StringComparison.Ordinal);

    // 1. Macro definition present.
    Assert.Contains("#ifndef PINO_RESTRICT", cSource, StringComparison.Ordinal);
    Assert.Contains("#define PINO_RESTRICT __restrict__", cSource, StringComparison.Ordinal);

    // 2. @borrowed >16B struct param gets `const T* PINO_RESTRICT`.
    Match readBigProto = Regex.Match(cSource, @"static inline double pf_\d+_read_big\(([^)]*)\);");
    Assert.True(readBigProto.Success, "Expected read_big prototype.");
    Assert.Contains("const ", readBigProto.Groups[1].Value, StringComparison.Ordinal);
    Assert.Contains("* PINO_RESTRICT ", readBigProto.Groups[1].Value, StringComparison.Ordinal);

    // 3. @mut pointer params get `T* PINO_RESTRICT`.
    Match mutateBigProto = Regex.Match(cSource, @"static inline int64_t pf_\d+_mutate_big\(([^)]*)\);");
    Assert.True(mutateBigProto.Success, "Expected mutate_big prototype.");
    Assert.Equal(2, CountOccurrences(mutateBigProto.Groups[1].Value, "* PINO_RESTRICT "));

    // 4. Value-passed RC heap pointers (PinoVec*) NEVER get PINO_RESTRICT (dot_same_vec(xs, xs) aliases!).
    Match dotProto = Regex.Match(cSource, @"static inline int64_t pf_\d+_dot_same_vec\(([^)]*)\);");
    Assert.True(dotProto.Success, "Expected dot_same_vec prototype.");
    Assert.DoesNotContain("PINO_RESTRICT", dotProto.Groups[1].Value, StringComparison.Ordinal);

    // 5. Closure thunks, vtable thunks, vtable structs, and function-pointer typedefs NEVER get PINO_RESTRICT.
    foreach (Match m in Regex.Matches(cSource, @"static [^\n;]*\b(pclos_|pvt_m_)[^\n]*")) {
      Assert.DoesNotContain("PINO_RESTRICT", m.Value, StringComparison.Ordinal);
    }

    foreach (Match m in Regex.Matches(cSource, @"typedef [^\n]*\(\*_cl_fn_t\)[^\n]*")) {
      Assert.DoesNotContain("PINO_RESTRICT", m.Value, StringComparison.Ordinal);
    }

    VerifyTccBuildAndRun(cSource, "restrict_tcc", "29 9 11 6 18");
    const string PedanticSource = """
      struct BigVec3 {
        mut x float
        y float
        z float
        w float
      }
      interface Metric {
        fn measure(b BigVec3) float
        mut fn bump(delta float)
      }
      struct Acc {
        mut total float
        fn measure(b BigVec3) float {
          return self:total + b:x + b:y + b:z + b:w
        }
        mut fn bump(delta float) {
          self:total += delta
        }
      }
      fn read_big(b BigVec3) float {
        return b:x + b:y + b:z + b:w
      }
      fn mutate_big(mut b BigVec3, mut xs []int) int {
        b:x += 1.0
        var sum = 0
        var i = 0
        for i < xs:len {
          sum += xs[i]
          xs[i] = xs[i] + 1
          i += 1
        }
        var j = 0
        for j < xs:len - 1 {
          xs:swap(j, j + 1)
          j += 1
        }
        return sum
      }
      fn dot_same_vec(a []int, b []int) int {
        val n = a:len
        var total = 0
        var i = 0
        for i < n {
          if i < b:len {
            total += a[i] * b[i]
          }
          i += 1
        }
        return total
      }
      fn main() {
        var b = BigVec3 { x: 1.0, y: 2.0, z: 3.0, w: 4.0 }
        var xs = [2, 3, 4]
        val d = dot_same_vec(xs, xs)
        val m = mutate_big(mut b, mut xs)
        val r = read_big(b)
        var acc Metric = Acc { total: 5.0 }
        acc:bump(2.0)
        val mv = acc:measure(b)
        println(d, m, int(r), int(mv), xs[0], xs[2])
      }
      """;
    IrModule pedanticMod = CompileAndRunPipeline(PedanticSource);
    string pedanticC = CEmitter.Emit(pedanticMod);
    VerifyTccBuildAndRun(pedanticC, "pedantic_tcc", "29 9 11 18 4 3");
    if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
      VerifyGccStrictBuildAndRun(cSource, "restrict_closures", "29 9 11 6 18", gcc);
      VerifyGccStrictBuildAndRun(pedanticC, "restrict_pedantic", "29 9 11 18 4 3", gcc);
    }
  }

  [Fact]
  public void MathPreservesUniqueAndBoundsFactsAcrossSqrt() {
    const string Source = """
      fn advance(mut bodies []float, dsq float) {
        for i in bodies:len {
          bodies:swap(i, i)
          val distance = sqrt(dsq)
          bodies[i] = distance
        }
      }
      fn main() {
        var bodies = [1.0, 2.0]
        advance(mut bodies, 9.0)
        var local_bodies = [1.0, 2.0]
        val alias = local_bodies
        for i in local_bodies:len {
          local_bodies:swap(i, i)
          val distance = sqrt(9.0)
          local_bodies[i] = distance
        }
        println(bodies[1], local_bodies[1], alias[0])
      }
      """;
    IrModule module = CompileWithOptions(Source, new IrPassOptions(EnableInlining: false));
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "advance");
    Assert.Single(AllInstructions<CallRuntime>(fn), static call => call.Op == IrRuntimeOp.Sqrt);
    // Inter-procedural @mut uniqueness eliminates EnsureUnique inside advance; sqrt preserves it.
    Assert.Empty(AllInstructions<EnsureUnique>(fn));
    Assert.True(Assert.Single(AllInstructions<VecSwap>(fn)).Unchecked);
    Assert.True(Assert.Single(AllInstructions<VecElemAddr>(fn)).Unchecked);

    // For a locally shared vector, sqrt preserves uniqueness established before/by the swap.
    IrFunction mainFn = Assert.Single(module.Functions, static f => f.Name == "main");
    Assert.Single(AllInstructions<EnsureUnique>(mainFn));

    string source = CEmitter.Emit(module);
    Assert.Contains(" = sqrt(", source, StringComparison.Ordinal);
    VerifyTccBuildAndRun(source, "sqrt_tcc", "3.0 3.0 1.0");
    if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
      VerifyGccStrictBuildAndRun(source, "sqrt_gcc", "3.0 3.0 1.0", gcc);
    }
  }

  [Fact]
  public void MinimalProgramOmitsUnusedHelpersAndEntryLabel() {
    string source = CEmitter.Emit(CompileAndRunPipeline("fn main() { println(42) }"));
    foreach (string unused in new[] { "bb_0:", "pino_fb_", "pino_eprintln(", "pino_str_decode_at(", "pino_str_next_pos(" }) {
      Assert.DoesNotContain(unused, source, StringComparison.Ordinal);
    }
    VerifyTccBuildAndRun(source, "minimal_tcc", "42");
    if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
      VerifyGccStrictBuildAndRun(source, "minimal_gcc", "42", gcc);
    }
  }

  private void VerifyTccBuildAndRun(string cSource, string name, string expectedOutput) {
    string tccExe = Path.Combine(_work, OperatingSystem.IsWindows() ? name + ".exe" : name);
    CBuildResult tccBuild = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: tccExe,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot,
        PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(s_repoRoot, debugRc: true)));
    Assert.True(tccBuild.Succeeded, $"TCC build failed:\n{tccBuild.Stderr}\n{tccBuild.Stdout}");

    Assert.Empty(tccBuild.Stderr.Trim());
    CExecResult tccExec = CCompilerDriver.RunExecutable(tccExe, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(0, tccExec.ExitCode);
    Assert.Equal(expectedOutput, NormalizeLf(tccExec.Stdout).TrimEnd());
    Assert.Equal(string.Empty, tccExec.Stderr.Trim());
  }

  private void VerifyGccStrictBuildAndRun(
      string cSource,
      string name,
      string expectedOutput,
      string gcc) {
    string cPath = Path.Combine(_work, $"{name}.c");
    string gccExe = Path.Combine(_work, OperatingSystem.IsWindows() ? $"{name}.exe" : name);
    File.WriteAllText(cPath, cSource, CEmitter.Utf8NoBom);
    string runtimeReDir = Path.Combine(s_repoRoot, "runtime-re");

    List<string> args = ["-std=c99", "-pedantic-errors"];
    args.AddRange([
      "-Wall",
      "-Wextra",
      "-Werror",
      "-Wno-unused-function",
      "-O3",
      "-flto",
      "-DPINO_DEBUG_RC",
      $"-I{runtimeReDir}",
      cPath,
      Path.Combine(runtimeReDir, "pino_alloc.c"),
      Path.Combine(runtimeReDir, "pino_str.c"),
      Path.Combine(runtimeReDir, "pino_io.c"),
      Path.Combine(runtimeReDir, "pino_regex.c"),
      "-lm",
      "-o",
      gccExe,
    ]);

    CExecResult gccBuild = RuntimeObjectCache.RunWithGccGate(() =>
        CCompilerDriver.RunProcess(gcc, args, s_repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(2)));
    Assert.True(gccBuild.ExitCode == 0, $"Strict GCC build ({name}) failed:\n{gccBuild.Stderr}\n{gccBuild.Stdout}");
    Assert.Equal(string.Empty, gccBuild.Stderr.Trim());

    CExecResult gccExec = CCompilerDriver.RunExecutable(gccExe, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(0, gccExec.ExitCode);
    Assert.Equal(expectedOutput, NormalizeLf(gccExec.Stdout).TrimEnd());
    Assert.Equal(string.Empty, gccExec.Stderr.Trim());
  }

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------

  private static IrModule CompileAndRunPipeline(string source) =>
      CompileWithOptions(source, new IrPassOptions());

  private static IrModule CompileWithOptions(string source, IrPassOptions options) {
    var parsed = Parser.Parse(new SourceText(source, "bce_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module, options);
    AssertValid("Pipeline", module);
    return module;
  }

  private static IrModule CompileFileAndRunPipeline(string fullPath) {
    string content = File.ReadAllText(fullPath);
    var parsed = Parser.Parse(new SourceText(content, fullPath));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module);
    AssertValid(Path.GetFileName(fullPath), module);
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

  private void VerifyPanicsVecE4OnVmAndC(string source, string fileName) {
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

    // 1. VM panics with VEC-E4 (exit code 101, "out of range")
    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = false, RootSource = src });
    PinoVmResult vmResult = vm.Run();
    Assert.Equal(101, vmResult.ExitCode);
    Assert.Contains("out of range", host.StdErr, StringComparison.Ordinal);

    // 2. C binary panics with identical VEC-E4 message (exit code 101, "out of range")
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
    Assert.Contains("out of range", exec.Stderr, StringComparison.Ordinal);
  }

  private static (int Total, int UncheckedCount) CountVecChecks(IrFunction fn) {
    int total = 0;
    int uncheckedCount = 0;
    foreach (IrBasicBlock bb in fn.Blocks) {
      foreach (IrInstruction instr in bb.Instructions) {
        switch (instr) {
          case VecGet vg:
            total++;
            if (vg.Unchecked) {
              uncheckedCount++;
            }
            break;

          case VecElemAddr vea:
            total++;
            if (vea.Unchecked) {
              uncheckedCount++;
            }
            break;

          case VecSwap vs:
            total++;
            if (vs.Unchecked) {
              uncheckedCount++;
            }
            break;
        }
      }
    }

    return (total, uncheckedCount);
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
