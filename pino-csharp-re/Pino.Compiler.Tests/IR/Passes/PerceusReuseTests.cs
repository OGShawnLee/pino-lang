using System.Collections.Immutable;
using System.Diagnostics;
using System.Text.RegularExpressions;

using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.Conformance;
using Pino.Compiler.Tests.Parsing;
using Pino.Compiler.Text;
using Pino.Vm;

using Xunit.Abstractions;

namespace Pino.Compiler.Tests.IR.Passes;

/// <summary>
/// Golden, allocation-count, negative-verifier, VM shadow-RC, C <c>--debug-rc</c> / <c>-DPINO_STATS</c>,
/// and per-pass conformance verification tests for ticket 068:
/// Pass 2d (<see cref="DropSpecPass"/>), Pass 2e (<see cref="ResetReusePass"/>), and
/// <see cref="Reset"/>/<see cref="Reuse"/> execution in <see cref="PinoVm"/> and <see cref="CEmitter"/>.
/// </summary>
public sealed class PerceusReuseTests : IDisposable {
  private static readonly string s_repoRoot = ParserTestHelpers.FindRepositoryRoot();
  private static readonly string s_conformanceRoot = Path.Combine(s_repoRoot, "conformance");

  private readonly ITestOutputHelper _output;
  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-perceus-068-" + Guid.NewGuid().ToString("N"));

  public PerceusReuseTests(ITestOutputHelper output) {
    _output = output;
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
  // 1. Pass 2e: Reset/Reuse on recursive List::Cons map & reverse (0 new allocs when unique)
  // ---------------------------------------------------------------------------

  [Fact]
  public void ListMap_Unique_EmitsResetReuseAndZeroNewHeapAllocationsInVmAndC() {
    const string BaseDefs = """
      union List {
        Nil
        Cons(head int, tail List)
      }

      fn build_list(n int) List {
        var acc = List::Nil
        var i = n
        for i > 0 {
          acc = List::Cons(i, acc)
          i -= 1
        }
        return acc
      }

      fn map_double(xs List) List {
        return match xs {
          when List::Nil -> List::Nil
          when List::Cons(h, t) -> List::Cons(h * 2, map_double(t))
        }
      }

      fn sum_list(xs List) int {
        return match xs {
          when List::Nil -> 0
          when List::Cons(h, t) -> h + sum_list(t)
        }
      }
      """;

    const string BuildOnlySource = BaseDefs + "\nval xs = build_list(200)\nprintln(sum_list(xs))\n";
    const string BuildAndMapSource = BaseDefs + "\nval xs = map_double(map_double(build_list(200)))\nprintln(sum_list(xs))\n";

    IrModule optModule = CompileAndRunFullPipelineVerified(BuildAndMapSource);
    IrFunction mapFn = Assert.Single(optModule.Functions, static f => f.Name == "map_double");

    // Pass 2e must emit Reset + Reuse for List::Cons and keep %xs @owned.
    Assert.Equal(IrParamOwnership.Owned, mapFn.Parameters[0].Ownership);
    Assert.Equal(1, CountInstructions<Reset>(mapFn));
    Assert.Equal(1, CountInstructions<Reuse>(mapFn));

    // Read-only sum_list has no UnionNew so Pass 2b still infers @borrowed %xs.
    IrFunction sumFn = Assert.Single(optModule.Functions, static f => f.Name == "sum_list");
    Assert.Equal(IrParamOwnership.Borrowed, sumFn.Parameters[0].Ownership);

    string printed = IrPrinter.PrintFunction(optModule, mapFn);
    Assert.Contains("reset %xs", printed, StringComparison.Ordinal);
    Assert.Contains("reuse ", printed, StringComparison.Ordinal);

    // VM allocation count proof: build_list(200) vs build_list(200) + 2x map_double.
    // In VM, List::Nil allocates 1 boxed PinoVmUnion per base case (+2 for 2 map_double calls);
    // all 400 List::Cons rewrites reuse in place with 0 new Cons allocations!
    (string outBuild, long vmAllocsBuild) = RunOnVmWithAllocCount(BuildOnlySource);
    (string outMap, long vmAllocsMap) = RunOnVmWithAllocCount(BuildAndMapSource);
    Assert.Equal("20100", outBuild);
    Assert.Equal("80400", outMap);
    Assert.True(vmAllocsMap - vmAllocsBuild <= 2, $"Expected <= 2 extra VM allocs (2 base-case Nil boxes) across 400 Cons rewrites, got {vmAllocsMap - vmAllocsBuild}.");

    // C --debug-rc + PINO_FAIL_ON_LEAK=1 proof
    VerifyRunsCleanOnCDebug(BuildAndMapSource, "80400", "list_map_unique.pino");

    // C -DPINO_STATS exact allocation count proof: 200 Cons nodes allocated by build_list(200),
    // and 0 additional heap allocations across 400 Cons rewrites in map_double(map_double(...))!
    (string cOutBuild, long cAllocsBuild, long cFreesBuild) = RunOnCWithStats(BuildOnlySource, "list_map_build_only");
    (string cOutMap, long cAllocsMap, long cFreesMap) = RunOnCWithStats(BuildAndMapSource, "list_map_twice");
    Assert.Equal("20100", cOutBuild);
    Assert.Equal("80400", cOutMap);
    Assert.Equal(cAllocsBuild, cFreesBuild);
    Assert.Equal(cAllocsMap, cFreesMap);
    Assert.Equal(cAllocsBuild, cAllocsMap);
  }

  [Fact]
  public void ListReverse_Unique_EmitsResetReuseAndZeroNewHeapAllocationsInVmAndC() {
    const string BaseDefs = """
      union List {
        Nil
        Cons(head int, tail List)
      }

      fn build_list(n int) List {
        var acc = List::Nil
        var i = n
        for i > 0 {
          acc = List::Cons(i, acc)
          i -= 1
        }
        return acc
      }

      fn rev_acc(xs List, acc List) List {
        return match xs {
          when List::Nil -> acc
          when List::Cons(h, t) -> rev_acc(t, List::Cons(h, acc))
        }
      }

      fn first_or(xs List, fallback int) int {
        return match xs {
          when List::Nil -> fallback
          when List::Cons(h, _) -> h
        }
      }
      """;

    const string BuildOnlySource = BaseDefs + "\nval xs = build_list(200)\nprintln(first_or(xs, -1))\n";
    const string BuildAndRevSource = BaseDefs + "\nval xs = rev_acc(build_list(200), List::Nil)\nprintln(first_or(xs, -1))\n";

    IrModule optModule = CompileAndRunFullPipelineVerified(BuildAndRevSource);
    IrFunction revFn = Assert.Single(optModule.Functions, static f => f.Name == "rev_acc");
    Assert.Equal(IrParamOwnership.Owned, revFn.Parameters[0].Ownership);
    Assert.Equal(1, CountInstructions<Reset>(revFn));
    Assert.Equal(1, CountInstructions<Reuse>(revFn));

    // VM: build_list(200) vs build_list(200) + rev_acc(..., List::Nil) -> only the extra Nil singleton box in VM (1 alloc),
    // zero Cons node allocations! Compare against rev_acc called twice with existing tail to verify 0 Cons allocs.
    const string RevTwiceSource = BaseDefs + "\nval xs = rev_acc(rev_acc(build_list(200), List::Nil), List::Nil)\nprintln(first_or(xs, -1))\n";
    (string outOnce, long vmAllocsOnce) = RunOnVmWithAllocCount(BuildAndRevSource);
    (string outTwice, long vmAllocsTwice) = RunOnVmWithAllocCount(RevTwiceSource);
    Assert.Equal("200", outOnce);
    Assert.Equal("1", outTwice);
    // In VM, List::Nil is a boxed PinoVmUnion (1 alloc per Nil literal); 200 Cons nodes reuse in place (0 extra Cons allocs).
    Assert.True(vmAllocsTwice - vmAllocsOnce <= 1, $"Expected <= 1 extra alloc (List::Nil literal) for 200-node reverse, got {vmAllocsTwice - vmAllocsOnce}.");

    // In C, List::Nil is an immortal singleton (0 allocs), so build_only == rev_once == rev_twice!
    (string cOutBuild, long cAllocsBuild, long cFreesBuild) = RunOnCWithStats(BuildOnlySource, "list_rev_build_only");
    (string cOutOnce, long cAllocsOnce, long cFreesOnce) = RunOnCWithStats(BuildAndRevSource, "list_rev_once");
    (string cOutTwice, long cAllocsTwice, long cFreesTwice) = RunOnCWithStats(RevTwiceSource, "list_rev_twice");
    Assert.Equal("1", cOutBuild);
    Assert.Equal("200", cOutOnce);
    Assert.Equal("1", cOutTwice);
    Assert.Equal(cAllocsBuild, cFreesBuild);
    Assert.Equal(cAllocsOnce, cFreesOnce);
    Assert.Equal(cAllocsTwice, cFreesTwice);
    Assert.Equal(cAllocsBuild, cAllocsOnce);
    Assert.Equal(cAllocsBuild, cAllocsTwice);

    VerifyRunsCleanOnCDebug(RevTwiceSource, "1", "list_rev_unique.pino");
  }

  [Fact]
  public void ListMapAndReverse_Shared_AllocatesFreshAndLeavesOriginalUnmutated() {
    const string Source = """
      union List {
        Nil
        Cons(head int, tail List)
      }

      fn build_list(n int) List {
        var acc = List::Nil
        var i = n
        for i > 0 {
          acc = List::Cons(i, acc)
          i -= 1
        }
        return acc
      }

      fn map_add(xs List, delta int) List {
        return match xs {
          when List::Nil -> List::Nil
          when List::Cons(h, t) -> List::Cons(h + delta, map_add(t, delta))
        }
      }

      fn rev_acc(xs List, acc List) List {
        return match xs {
          when List::Nil -> acc
          when List::Cons(h, t) -> rev_acc(t, List::Cons(h, acc))
        }
      }

      fn sum_list(xs List) int {
        return match xs {
          when List::Nil -> 0
          when List::Cons(h, t) -> h + sum_list(t)
        }
      }

      fn head_or(xs List, d int) int {
        return match xs {
          when List::Nil -> d
          when List::Cons(h, _) -> h
        }
      }

      val orig = build_list(50)
      val shifted = map_add(orig, 100)
      val reversed = rev_acc(orig, List::Nil)
      println(sum_list(orig), head_or(orig, -1), sum_list(shifted), head_or(shifted, -1), sum_list(reversed), head_or(reversed, -1))
      """;

    IrModule module = CompileAndRunFullPipelineVerified(Source);
    IrFunction mapFn = Assert.Single(module.Functions, static f => f.Name == "map_add");
    IrFunction revFn = Assert.Single(module.Functions, static f => f.Name == "rev_acc");
    Assert.Equal(1, CountInstructions<Reset>(mapFn));
    Assert.Equal(1, CountInstructions<Reuse>(mapFn));
    Assert.Equal(1, CountInstructions<Reset>(revFn));
    Assert.Equal(1, CountInstructions<Reuse>(revFn));

    // Original must be completely untouched: sum(1..50)=1275, head=1; shifted: sum=6275, head=101; reversed: sum=1275, head=50.
    const string Expected = "1275 1 6275 101 1275 50";
    VerifyRunsCleanOnVmAndC(Source, Expected, "list_shared.pino");

    // C -DPINO_STATS: orig (50) + shifted (50) + reversed (50) = 150 Cons allocs, all freed cleanly.
    (string statsOut, long allocs, long frees) = RunOnCWithStats(Source, "list_shared_stats");
    Assert.Equal(Expected, statsOut);
    Assert.Equal(allocs, frees);
    Assert.True(allocs >= 150, $"Expected fresh allocation for shared transforms (>= 150 allocs), got {allocs}.");
  }

  [Fact]
  public void TreeMirror_RecursiveUnion_ReusesUniqueAndPreservesShared() {
    const string Source = """
      union Tree {
        Leaf(v int)
        Node(left Tree, right Tree)
      }

      fn make(d int, v int) Tree {
        if d == 0 {
          return Tree::Leaf(v)
        }
        return Tree::Node(make(d - 1, v * 2), make(d - 1, v * 2 + 1))
      }

      fn mirror(t Tree) Tree {
        return match t {
          when Tree::Leaf(v) -> Tree::Leaf(v)
          when Tree::Node(l, r) -> Tree::Node(mirror(r), mirror(l))
        }
      }

      fn leftmost(t Tree) int {
        return match t {
          when Tree::Leaf(v) -> v
          when Tree::Node(l, _) -> leftmost(l)
        }
      }

      val unique_left = leftmost(mirror(make(4, 1)))
      val shared = make(4, 1)
      val mirrored = mirror(shared)
      println(unique_left, leftmost(shared), leftmost(mirrored))
      """;

    IrModule module = CompileAndRunFullPipelineVerified(Source);
    IrFunction mirrorFn = Assert.Single(module.Functions, static f => f.Name == "mirror");
    Assert.Equal(2, CountInstructions<Reset>(mirrorFn));
    Assert.Equal(2, CountInstructions<Reuse>(mirrorFn));

    // depth 4 from root 1: leaves are 16..31. Original leftmost = 16, mirrored leftmost = 31.
    VerifyRunsCleanOnVmAndC(Source, "31 16 31", "tree_mirror.pino");
  }

  // ---------------------------------------------------------------------------
  // 2. Pass 2d: Drop Specialization for Inline Unions
  // ---------------------------------------------------------------------------

  [Fact]
  public void DropSpec_OptionString_ElidesNoneDropAndFusesSomeMoveOut() {
    const string Source = """
      fn make_opt(flag bool) Option[string] {
        return if flag then Option::Some("hello" + " world") else Option::None
      }

      fn unwrap_local(flag bool, fallback string) string {
        val opt = make_opt(flag)
        return match opt {
          when Option::Some(s) -> s
          when Option::None -> fallback
        }
      }

      val a = unwrap_local(true, "def")
      val b = unwrap_local(false, "fall" + "back")
      println(a, b)
      """;

    IrModule opt = CompileAndRunFullPipelineVerified(Source);
    IrFunction fn = Assert.Single(opt.Functions, static f => f.Name == "unwrap_local");

    // In unwrap_local, `opt` is an owned Option[string]:
    // - None arm elides rc_dec on Option[string] (0 RC fields)
    // - Some(s) arm fuses union.field + rc_inc %s + rc_dec %opt into union.field + move!
    // No generic rc_dec on Option[string] remains anywhere in unwrap_local.
    bool dropsOptionUnion = fn.Blocks.Any(b => b.Instructions.Any(i =>
        i is RcDec rd && opt.Types.GetType(IrPassHelpers.GetOperandTypeId(fn, rd.Value)) is IrUnionType));
    Assert.False(dropsOptionUnion, $"Expected DropSpecPass to specialize all Option[string] drops:\n{IrPrinter.PrintFunction(opt, fn)}");
    Assert.True(CountInstructions<Move>(fn) >= 1, $"Expected DropSpecPass to fuse Option::Some extraction into Move:\n{IrPrinter.PrintFunction(opt, fn)}");

    VerifyRunsCleanOnVmAndC(Source, "hello world fallback", "drop_spec_option.pino");
  }

  [Fact]
  public void DropSpec_MultiRcFieldInlineUnion_InlinesDirectFieldDropsAndElidesEmptyArm() {
    const string Source = """
      union PairOrEmpty {
        Empty
        Both(a string, b string)
      }

      fn first_len(p PairOrEmpty) int {
        return match p {
          when PairOrEmpty::Empty -> 0
          when PairOrEmpty::Both(a, b) -> a:len + b:len
        }
      }

      fn consume_pair(p PairOrEmpty) int {
        return first_len(p)
      }

      fn make_and_drop(flag bool) int {
        val x = if flag then PairOrEmpty::Both("al" + "pha", "be" + "ta") else PairOrEmpty::Empty
        return match x {
          when PairOrEmpty::Empty -> 1
          when PairOrEmpty::Both(a, _) -> a:len
        }
      }

      println(consume_pair(PairOrEmpty::Both("hi" + "!", "yo")), make_and_drop(true), make_and_drop(false))
      """;

    IrModule opt = CompileAndRunFullPipelineVerified(Source);
    IrFunction makeDrop = Assert.Single(opt.Functions, static f => f.Name == "make_and_drop");

    // Inside make_and_drop's match on owned inline union PairOrEmpty:
    // - Empty arm elides the union drop completely
    // - Both arm replaces generic rc_dec on PairOrEmpty with direct UnionField + RcDec on its string fields!
    bool dropsWholeUnion = makeDrop.Blocks.Any(b => b.Instructions.Any(i =>
        i is RcDec rd && opt.Types.GetType(IrPassHelpers.GetOperandTypeId(makeDrop, rd.Value)) is IrUnionType { Name: "PairOrEmpty" }));
    Assert.False(dropsWholeUnion, $"Expected DropSpecPass to specialize all PairOrEmpty drops:\n{IrPrinter.PrintFunction(opt, makeDrop)}");

    VerifyRunsCleanOnVmAndC(Source, "5 5 1", "drop_spec_multi_field.pino");
  }

  // ---------------------------------------------------------------------------
  // 3. IrVerifier Negative Tests for Reset / Reuse Token Liveness & Types
  // ---------------------------------------------------------------------------

  [Fact]
  public void IrVerifier_RejectsLeakedUnconsumedResetToken() {
    (IrModule module, IrTypeId listType, IrTypeId ptrList) = CreateRecursiveListModule();
    IrFunction fn = module.AddFunction("leak_tok", [new IrParam("xs", listType, IrParamOwnership.Owned)], module.Types.Int);
    IrBasicBlock bb0 = fn.AddBlock();
    IrTempId tok = fn.AddTemp(ptrList, "tok");
    IrTempId zero = fn.AddTemp(module.Types.Int, "z");
    bb0.Instructions.Add(new Reset(tok, IrOperand.FromParam(0)));
    bb0.Instructions.Add(new ConstInt(zero, 0));
    bb0.Terminator = new Ret(IrOperand.FromTemp(zero));

    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-05" && e.Message.Contains("reset token", StringComparison.OrdinalIgnoreCase));
  }

  [Fact]
  public void IrVerifier_RejectsDoubleConsumedResetToken() {
    (IrModule module, IrTypeId listType, IrTypeId ptrList) = CreateRecursiveListModule();
    IrFunction fn = module.AddFunction("double_reuse", [new IrParam("xs", listType, IrParamOwnership.Owned)], listType);
    IrBasicBlock bb0 = fn.AddBlock();
    IrTempId tok = fn.AddTemp(ptrList, "tok");
    IrTempId one = fn.AddTemp(module.Types.Int, "one");
    IrTempId nil1 = fn.AddTemp(listType, "nil1");
    IrTempId nil2 = fn.AddTemp(listType, "nil2");
    IrTempId r1 = fn.AddTemp(listType, "r1");
    IrTempId r2 = fn.AddTemp(listType, "r2");
    bb0.Instructions.Add(new Reset(tok, IrOperand.FromParam(0)));
    bb0.Instructions.Add(new ConstInt(one, 1));
    bb0.Instructions.Add(new UnionNew(nil1, 0, [], AllocRegion.Heap));
    bb0.Instructions.Add(new UnionNew(nil2, 0, [], AllocRegion.Heap));
    bb0.Instructions.Add(new Reuse(r1, IrOperand.FromTemp(tok), 1, [IrOperand.FromTemp(one), IrOperand.FromTemp(nil1)], AllocRegion.Heap));
    bb0.Instructions.Add(new RcDec(IrOperand.FromTemp(r1)));
    bb0.Instructions.Add(new Reuse(r2, IrOperand.FromTemp(tok), 1, [IrOperand.FromTemp(one), IrOperand.FromTemp(nil2)], AllocRegion.Heap));
    bb0.Terminator = new Ret(IrOperand.FromTemp(r2));

    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-04" && e.Message.Contains("reuse token", StringComparison.OrdinalIgnoreCase));
  }

  [Fact]
  public void IrVerifier_RejectsResetOnBorrowedParamWithoutInc() {
    (IrModule module, IrTypeId listType, IrTypeId ptrList) = CreateRecursiveListModule();
    IrFunction fn = module.AddFunction("reset_borrowed", [new IrParam("xs", listType, IrParamOwnership.Borrowed)], listType);
    IrBasicBlock bb0 = fn.AddBlock();
    IrTempId tok = fn.AddTemp(ptrList, "tok");
    IrTempId one = fn.AddTemp(module.Types.Int, "one");
    IrTempId nil1 = fn.AddTemp(listType, "nil1");
    IrTempId r1 = fn.AddTemp(listType, "r1");
    bb0.Instructions.Add(new Reset(tok, IrOperand.FromParam(0)));
    bb0.Instructions.Add(new ConstInt(one, 1));
    bb0.Instructions.Add(new UnionNew(nil1, 0, [], AllocRegion.Heap));
    bb0.Instructions.Add(new Reuse(r1, IrOperand.FromTemp(tok), 1, [IrOperand.FromTemp(one), IrOperand.FromTemp(nil1)], AllocRegion.Heap));
    bb0.Terminator = new Ret(IrOperand.FromTemp(r1));

    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-04" && e.Message.Contains("@borrowed", StringComparison.Ordinal));
  }

  [Fact]
  public void IrVerifier_RejectsResetOnNonRecursiveUnion() {
    const string OptSource = """
      union Opt {
        Some(v string)
        None
      }
      val _ = Opt::None
      """;
    var parsed = Parser.Parse(new SourceText(OptSource, "opt_helper.pino"));
    Compilation compilation = Compilation.Create(parsed);
    IrModule module = IrLowerer.Lower(compilation);
    RcInsertPass.Run(module);
    IrTypeId optType = module.Types.Types.First(static t => t is IrUnionType { Name: "Opt" }).Id;
    IrTypeId ptrOpt = module.Types.GetPtr(optType);
    IrFunction fn = module.AddFunction("reset_inline", [new IrParam("o", optType, IrParamOwnership.Owned)], module.Types.Int);
    IrBasicBlock bb0 = fn.AddBlock();
    IrTempId tok = fn.AddTemp(ptrOpt, "tok");
    IrTempId z = fn.AddTemp(module.Types.Int, "z");
    bb0.Instructions.Add(new Reset(tok, IrOperand.FromParam(0)));
    bb0.Instructions.Add(new ConstInt(z, 0));
    bb0.Terminator = new Ret(IrOperand.FromTemp(z));

    IrVerificationResult res = IrVerifier.Verify(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-02" && e.Message.Contains("recursive union", StringComparison.OrdinalIgnoreCase));
  }

  [Fact]
  public void IrVerifier_RejectsInconsistentResetTokenAcrossMerge() {
    (IrModule module, IrTypeId listType, IrTypeId ptrList) = CreateRecursiveListModule();
    IrFunction fn = module.AddFunction(
        "inconsistent_tok",
        [new IrParam("flag", module.Types.Bool, IrParamOwnership.Owned), new IrParam("xs", listType, IrParamOwnership.Owned)],
        module.Types.Int);
    IrBasicBlock bb0 = fn.AddBlock();
    IrBasicBlock bb1 = fn.AddBlock();
    IrBasicBlock bb2 = fn.AddBlock();
    IrBasicBlock bb3 = fn.AddBlock();

    IrTempId tok = fn.AddTemp(ptrList, "tok");
    IrTempId one = fn.AddTemp(module.Types.Int, "one");
    IrTempId nil1 = fn.AddTemp(listType, "nil1");
    IrTempId r1 = fn.AddTemp(listType, "r1");
    IrTempId z = fn.AddTemp(module.Types.Int, "z");

    bb0.Instructions.Add(new Reset(tok, IrOperand.FromParam(1)));
    bb0.Terminator = new BrIf(IrOperand.FromParam(0), bb1.Id, bb2.Id);

    bb1.Instructions.Add(new ConstInt(one, 1));
    bb1.Instructions.Add(new UnionNew(nil1, 0, [], AllocRegion.Heap));
    bb1.Instructions.Add(new Reuse(r1, IrOperand.FromTemp(tok), 1, [IrOperand.FromTemp(one), IrOperand.FromTemp(nil1)], AllocRegion.Heap));
    bb1.Instructions.Add(new RcDec(IrOperand.FromTemp(r1)));
    bb1.Terminator = new Br(bb3.Id);

    bb2.Terminator = new Br(bb3.Id);

    bb3.Instructions.Add(new ConstInt(z, 0));
    bb3.Terminator = new Ret(IrOperand.FromTemp(z));

    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    Assert.False(res.IsValid);
    Assert.Contains(res.Errors, static e => e.RuleCode == "IR-RC-04" && e.Message.Contains("reset token", StringComparison.OrdinalIgnoreCase));
  }

  // ---------------------------------------------------------------------------
  // 4. Full Conformance Per-Pass Verification Sweep (including 2d and 2e)
  // ---------------------------------------------------------------------------

  [Fact]
  public void AllConformancePrograms_PassIrVerifierAfterEveryPassIncluding2dAnd2e() {
    var files = Directory.EnumerateFiles(s_conformanceRoot, "*.pino", SearchOption.AllDirectories)
        .Where(static p => File.Exists(Path.ChangeExtension(p, ".out")))
        .Select(static p => Path.GetRelativePath(s_conformanceRoot, p).Replace('\\', '/'))
        .Concat(ConformanceRunner.RuntimeErrCases.Keys)
        .Distinct(StringComparer.OrdinalIgnoreCase)
        .OrderBy(static p => p, StringComparer.OrdinalIgnoreCase)
        .ToList();

    Assert.True(files.Count > 300, $"Expected >300 conformance cases, got {files.Count}.");
    var failures = new List<string>();

    foreach (string rel in files) {
      try {
        string fullPath = Path.Combine(s_conformanceRoot, rel.Replace('/', Path.DirectorySeparatorChar));
        string content = File.ReadAllText(fullPath);
        var parsed = Parser.Parse(new SourceText(content, fullPath));
        if (parsed.Diagnostics.Any(static d => d.Severity == DiagnosticSeverity.Error)) {
          continue;
        }

        Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
        if (compilation.Diagnostics.Any(static d => d.Severity == DiagnosticSeverity.Error)) {
          continue;
        }

        IrModule module = IrLowerer.Lower(compilation);
        RcInsertPass.Run(module);
        CheckStage(rel, "Step1", module, failures);

        RcMovePass.Run(module);
        CheckStage(rel, "2a-Move", module, failures);

        ResetReusePass.Run(module);
        CheckStage(rel, "2e-ResetReuse", module, failures);

        BorrowInferencePass.Run(module);
        CheckStage(rel, "2b-Borrow", module, failures);

        RcFusionPass.Run(module);
        CheckStage(rel, "2c-Fusion", module, failures);

        DropSpecPass.Run(module);
        CheckStage(rel, "2d-DropSpec", module, failures);

        UniquenessPass.Run(module);
        CheckStage(rel, "2f-Uniqueness", module, failures);
      } catch (Exception ex) {
        failures.Add($"{rel}: exception {ex.GetType().Name}: {ex.Message}");
      }
    }

    Assert.True(failures.Count == 0, $"Per-pass verifier failures ({failures.Count}):\n" + string.Join("\n", failures.Take(20)));
  }

  // ---------------------------------------------------------------------------
  // 5. AD-002 Experiments E2 (static IsCycleCapable across conformance/) & E4 (0 closure allocs)
  // ---------------------------------------------------------------------------

  [Fact]
  public void E4_InlineCallbacks_MapAndFilter_EmitZeroClosureAllocations() {
    const string Source = """
      fn transform(xs []int, factor int) []int {
        val scaled = xs:map(fn(v int) -> v * factor)
        val filtered = scaled:filter(it > 5)
        return filtered:map(it + 1)
      }

      val out = transform([1, 2, 3, 4, 5], 3)
      println(out:len, out[0], out[out:len - 1])
      """;

    IrModule module = CompileAndRunFullPipelineVerified(Source);
    IrFunction fn = Assert.Single(module.Functions, static f => f.Name == "transform");

    // E4: inline vector callbacks (map/filter with explicit fn and implicit `it`, even capturing `factor`)
    // lower directly to loops with 0 EnvNew, 0 ClosureMake, and 0 CallClosure allocations!
    Assert.Equal(0, CountInstructions<EnvNew>(fn));
    Assert.Equal(0, CountInstructions<ClosureMake>(fn));
    Assert.Equal(0, CountInstructions<CallClosure>(fn));

    VerifyRunsCleanOnVmAndC(Source, "4 7 16", "e4_inline_callbacks.pino");
  }

  [Fact]
  public void E2_Conformance_StaticCycleCapableTypesCountedAndDataTypesAcyclic() {
    var files = Directory.EnumerateFiles(s_conformanceRoot, "*.pino", SearchOption.AllDirectories)
        .Where(static p => File.Exists(Path.ChangeExtension(p, ".out")))
        .Select(static p => Path.GetRelativePath(s_conformanceRoot, p).Replace('\\', '/'))
        .Concat(ConformanceRunner.RuntimeErrCases.Keys)
        .Distinct(StringComparer.OrdinalIgnoreCase)
        .OrderBy(static p => p, StringComparer.OrdinalIgnoreCase)
        .ToList();

    int programsChecked = 0;
    int programsWithCycleTypes = 0;
    int totalTypes = 0;
    int totalRcTypes = 0;
    int cycleCapableTypes = 0;
    var cycleExamples = new List<string>();

    foreach (string rel in files) {
      string fullPath = Path.Combine(s_conformanceRoot, rel.Replace('/', Path.DirectorySeparatorChar));
      string content = File.ReadAllText(fullPath);
      var parsed = Parser.Parse(new SourceText(content, fullPath));
      if (parsed.Diagnostics.Any(static d => d.Severity == DiagnosticSeverity.Error)) {
        continue;
      }

      Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
      if (compilation.Diagnostics.Any(static d => d.Severity == DiagnosticSeverity.Error)) {
        continue;
      }

      IrModule module = IrLowerer.Lower(compilation);
      programsChecked++;

      bool progHasCycle = false;
      foreach (IrType t in module.Types.Types) {
        totalTypes++;
        if (t.IsRcManaged) {
          totalRcTypes++;
        }

        if (t.IsCycleCapable) {
          cycleCapableTypes++;
          progHasCycle = true;
          cycleExamples.Add($"{rel}: {t.Kind} {t.Name}");
        }
      }

      if (progHasCycle) {
        programsWithCycleTypes++;
      }
    }

    _output.WriteLine(
        $"E2_STATS programs={programsChecked} programsWithCycleTypes={programsWithCycleTypes} "
        + $"totalTypes={totalTypes} totalRcTypes={totalRcTypes} cycleCapableTypes={cycleCapableTypes}");
    foreach (string ex in cycleExamples) {
      _output.WriteLine($"  CYCLE: {ex}");
    }

    Assert.True(programsChecked > 300);
    // Virtually all Pino types are statically acyclic (<1% of RC types are cycle-capable).
    Assert.True(cycleCapableTypes * 100 < totalRcTypes, $"Expected <1% cycle-capable RC types, got {cycleCapableTypes}/{totalRcTypes}.");
  }

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------

  private static (IrModule Module, IrTypeId ListType, IrTypeId PtrListType) CreateRecursiveListModule() {
    const string Source = """
      union List {
        Nil
        Cons(head int, tail List)
      }
      val _ = List::Nil
      """;
    var parsed = Parser.Parse(new SourceText(Source, "list_helper.pino"));
    Compilation compilation = Compilation.Create(parsed);
    IrModule module = IrLowerer.Lower(compilation);
    RcInsertPass.Run(module);
    IrTypeId listType = module.Types.Types.First(static t => t is IrUnionType { Name: "List" }).Id;
    IrTypeId ptrList = module.Types.GetPtr(listType);
    return (module, listType, ptrList);
  }

  private static void CheckStage(string rel, string stageName, IrModule module, List<string> failures) {
    IrVerificationResult res = IrVerifier.VerifyAfterRc(module);
    if (!res.IsValid) {
      failures.Add($"{rel} [{stageName}]: {string.Join("; ", res.Errors.Take(3))}");
    }
  }

  private static IrModule CompileAndRunFullPipelineVerified(string source) {
    var parsed = Parser.Parse(new SourceText(source, "reuse_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    RcInsertPass.Run(module);
    AssertValid("Step1", module);

    RcMovePass.Run(module);
    AssertValid("2a-Move", module);

    ResetReusePass.Run(module);
    AssertValid("2e-ResetReuse", module);

    BorrowInferencePass.Run(module);
    AssertValid("2b-Borrow", module);

    RcFusionPass.Run(module);
    AssertValid("2c-Fusion", module);

    DropSpecPass.Run(module);
    AssertValid("2d-DropSpec", module);

    UniquenessPass.Run(module);
    AssertValid("2f-Uniqueness", module);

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

  private static (string Output, long AllocCount) RunOnVmWithAllocCount(string source) {
    var src = new SourceText(source, "reuse_vm.pino");
    var parsed = Parser.Parse(src);
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module);
    AssertValid("Pipeline", module);

    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = true, RootSource = src });
    PinoVmResult result = vm.Run();
    Assert.Equal(0, result.ExitCode);
    Assert.Null(result.RcError);
    Assert.True(result.LeakReport is null || result.LeakReport.IsClean, result.LeakReport?.Format());
    return (NormalizeLf(host.StdOut).TrimEnd(), vm.RcTracker.AllocationCount);
  }

  private void VerifyRunsCleanOnVmAndC(string source, string expectedOutput, string fileName) {
    (string vmOut, _) = RunOnVmWithAllocCount(source);
    Assert.Equal(expectedOutput, vmOut);
    VerifyRunsCleanOnCDebug(source, expectedOutput, fileName);
  }

  private void VerifyRunsCleanOnCDebug(string source, string expectedOutput, string fileName) {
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

    string cSource = CEmitter.Emit(module, compilation);
    string exePath = Path.Combine(_work, Path.GetFileNameWithoutExtension(fileName) + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));
    CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
        CSource: cSource,
        OutputExecutablePath: exePath,
        Release: false,
        DebugRc: true,
        RepoRoot: s_repoRoot));
    Assert.True(build.Succeeded, $"TCC --debug-rc build failed for {fileName}:\n{build.Stderr}\n{build.Stdout}");

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: true, closeStdin: true);
    Assert.Equal(0, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    Assert.Equal(expectedOutput, NormalizeLf(exec.Stdout).TrimEnd());
  }

  private (string Output, long Allocs, long Frees) RunOnCWithStats(string source, string tag) {
    string pinoPath = Path.Combine(_work, tag + ".pino");
    File.WriteAllText(pinoPath, source, CEmitter.Utf8NoBom);
    var src = new SourceText(source, pinoPath);
    var parsed = Parser.Parse(src);
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint));
    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module);
    AssertValid("Pipeline", module);

    string cSource = CEmitter.Emit(module, compilation);
    string cPath = Path.Combine(_work, tag + ".c");
    File.WriteAllText(cPath, cSource, CEmitter.Utf8NoBom);
    string exePath = Path.Combine(_work, tag + (OperatingSystem.IsWindows() ? ".exe" : string.Empty));

    string? cc = CCompilerDriver.FindBundledTcc(s_repoRoot) ?? CCompilerDriver.FindSystemCompiler();
    Assert.NotNull(cc);

    var args = new List<string> { "-DPINO_STATS", "-Iruntime-re", cPath, "runtime-re/pino_alloc.c", "runtime-re/pino_str.c", "runtime-re/pino_io.c", "runtime-re/pino_regex.c" };
    if (!OperatingSystem.IsWindows()) {
      args.Add("-lm");
    }

    args.AddRange(["-o", exePath]);

    ProcessStartInfo psi = new(cc!) {
      WorkingDirectory = s_repoRoot,
      RedirectStandardOutput = true,
      RedirectStandardError = true,
      UseShellExecute = false,
    };
    foreach (string arg in args) {
      psi.ArgumentList.Add(arg);
    }

    using Process proc = Process.Start(psi) ?? throw new InvalidOperationException("Failed to start C compiler.");
    string buildOut = proc.StandardOutput.ReadToEnd();
    string buildErr = proc.StandardError.ReadToEnd();
    proc.WaitForExit();
    Assert.True(proc.ExitCode == 0, $"Stats C build failed for {tag}:\n{buildErr}\n{buildOut}");

    CExecResult exec = CCompilerDriver.RunExecutable(exePath, _work, failOnLeak: false, closeStdin: true);
    Assert.Equal(0, exec.ExitCode);

    Match m = Regex.Match(exec.Stderr, @"PINO_STATS allocs=(\d+) reallocs=\d+ frees=(\d+)");
    Assert.True(m.Success, $"Missing PINO_STATS line in stderr: {exec.Stderr}");
    long allocs = long.Parse(m.Groups[1].Value, System.Globalization.CultureInfo.InvariantCulture);
    long frees = long.Parse(m.Groups[2].Value, System.Globalization.CultureInfo.InvariantCulture);
    return (NormalizeLf(exec.Stdout).TrimEnd(), allocs, frees);
  }

  private static int CountInstructions<T>(IrFunction fn) where T : IrInstruction =>
      fn.Blocks.Sum(static b => b.Instructions.Count(static i => i is T));

  private static string NormalizeLf(string text) =>
      text.Replace("\r\n", "\n", StringComparison.Ordinal);
}
