using System.Text;

using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Text;

namespace Pino.Compiler.Tests.Conformance;

public abstract class ConformanceShardBatchFixture(int shardIndex) {
  private readonly Lazy<ConformanceShardBatchState> _state = new(
      () => ConformanceRunner.PrepareAndRunShardBatch(ConformanceShardBase.GetShardCaseList(shardIndex)),
      LazyThreadSafetyMode.ExecutionAndPublication);

  public ConformanceShardBatchState State => _state.Value;
}

public sealed class ConformanceShard0Fixture() : ConformanceShardBatchFixture(0);
public sealed class ConformanceShard1Fixture() : ConformanceShardBatchFixture(1);
public sealed class ConformanceShard2Fixture() : ConformanceShardBatchFixture(2);
public sealed class ConformanceShard3Fixture() : ConformanceShardBatchFixture(3);
public sealed class ConformanceShard4Fixture() : ConformanceShardBatchFixture(4);
public sealed class ConformanceShard5Fixture() : ConformanceShardBatchFixture(5);
public sealed class ConformanceShard6Fixture() : ConformanceShardBatchFixture(6);
public sealed class ConformanceShard7Fixture() : ConformanceShardBatchFixture(7);

/// <summary>
/// Shared runner logic for sharded conformance test classes (<see cref="ConformanceEngine.ReVm"/> and
/// <see cref="ConformanceEngine.ReC"/>). Each case runs at most once per engine per test run and
/// verifies exact <c>.out</c> stdout, <c>.err</c> diagnostics/exit codes, zero RC leaks on both
/// engines, and identical ReVm-vs-ReC output.
/// </summary>
public abstract class ConformanceShardBase(ConformanceShardBatchFixture batchFixture) {
  public const int ShardCount = 8;

  private static readonly Lazy<IReadOnlyList<string>[]> s_balancedShards = new(
      static () => ConformanceRunner.PartitionBalancedShards(ShardCount),
      LazyThreadSafetyMode.ExecutionAndPublication);

  public static IReadOnlyList<string> GetShardCaseList(int shardIndex) => s_balancedShards.Value[shardIndex];

  public static TheoryData<string> ShardCases(int shardIndex) {
    var data = new TheoryData<string>();
    foreach (string casePath in s_balancedShards.Value[shardIndex]) {
      data.Add(casePath);
    }

    return data;
  }

  protected void RunCaseCore(string caseRelativePath) {
    ConformanceShardBatchState? batchState = ConformanceRunner.IsBatchableOutCase(caseRelativePath)
        ? batchFixture.State
        : null;

    PreparedCase prepared = batchState is not null
        && batchState.PreparedCases.TryGetValue(caseRelativePath, out PreparedCase? cachedPrepared)
        ? cachedPrepared
        : ConformanceRunner.PrepareCase(caseRelativePath);

    var failures = new List<string>();
    var runs = new Dictionary<ConformanceEngine, EngineRun>();
    var hasKnownFailure = new HashSet<ConformanceEngine>();

    foreach (ConformanceEngine engine in Enum.GetValues<ConformanceEngine>()) {
      KnownFailure? known = ConformanceRunner.FindKnownFailure(engine, caseRelativePath);
      if (known is not null) {
        hasKnownFailure.Add(engine);
      }

      if (known is { IsCrash: true }) {
        continue; // crash-marked: skip running so the test host cannot crash
      }

      EngineRun run = engine == ConformanceEngine.ReC && batchState is not null && prepared.CompileTimeOutcome is null
          ? ResolveBatchedReCWithFallback(
              caseRelativePath,
              batchState.BatchResult,
              expectedOutput: ConformanceRunner.Normalize(File.ReadAllText(ConformanceRunner.ExpectedPath(caseRelativePath, ".out"))),
              fallbackRunner: () => ConformanceRunner.RunReC(prepared),
              out _)
          : ConformanceRunner.Run(engine, prepared);

      runs[engine] = run;
      CaseVerdict verdict = ConformanceRunner.Judge(caseRelativePath, run);

      if (known is not null) {
        if (verdict.Passed) {
          failures.Add($"Known failure now passes: remove '{known.Line}' from {known.File}");
        }

        continue;
      }

      if (!verdict.Passed) {
        failures.Add($"[{engine}] {caseRelativePath}: {verdict.Detail}");
      }
    }

    // Differential check: when both engines ran with no known failures on an executable case,
    // verify identical exit code, normalized stdout, and normalized runtime panic/failure stderr.
    if (failures.Count == 0
        && prepared.CompileTimeOutcome is null
        && hasKnownFailure.Count == 0
        && runs.TryGetValue(ConformanceEngine.ReVm, out EngineRun? vmRun)
        && runs.TryGetValue(ConformanceEngine.ReC, out EngineRun? cRun)) {
      if (vmRun.ExitCode != cRun.ExitCode) {
        failures.Add(
            $"[Differential] {caseRelativePath}: exit code mismatch (ReVm={vmRun.ExitCode}, ReC={cRun.ExitCode}).");
      }

      string vmOut = ConformanceRunner.Normalize(vmRun.Stdout);
      string cOut = ConformanceRunner.Normalize(cRun.Stdout);
      if (!string.Equals(vmOut, cOut, StringComparison.Ordinal)) {
        failures.Add(
            $"[Differential] {caseRelativePath}: stdout mismatch between ReVm and ReC.\n--- ReVm ---\n{vmOut}\n--- ReC ---\n{cOut}");
      }

      if (vmRun.ExitCode != 0 || cRun.ExitCode != 0) {
        string vmErr = NormalizeRuntimeStderr(vmRun.Stderr);
        string cErr = NormalizeRuntimeStderr(cRun.Stderr);
        if (!string.Equals(vmErr, cErr, StringComparison.Ordinal)) {
          failures.Add(
              $"[Differential] {caseRelativePath}: stderr mismatch between ReVm and ReC.\n--- ReVm ---\n{vmErr}\n--- ReC ---\n{cErr}");
        }
      }
    }

    Assert.True(failures.Count == 0, string.Join("\n\n", failures));
  }

  /// <summary>
  /// Evaluates a case's batched C outcome and automatically falls back to single-case execution on
  /// batch build/crash failure, per-case leak, non-zero exit, or stdout mismatch. Never silently
  /// swallows a batch leak or mismatch even if the standalone fallback unexpectedly succeeds.
  /// </summary>
  internal static EngineRun ResolveBatchedReCWithFallback(
      string caseKey,
      BatchCRunResult batchResult,
      string expectedOutput,
      Func<EngineRun> fallbackRunner,
      out bool fallbackTriggered) {
    if (batchResult.Outcomes.TryGetValue(caseKey, out BatchCOutcome? outcome)) {
      if (outcome.IsClean) {
        string actualNorm = ConformanceRunner.Normalize(outcome.Stdout);
        if (string.Equals(actualNorm, expectedOutput, StringComparison.Ordinal)) {
          fallbackTriggered = false;
          return new EngineRun(true, 0, outcome.Stdout, string.Empty, string.Empty);
        }

        // Stdout mismatch in batch -> re-run single-case to get exact standalone diagnostic.
        fallbackTriggered = true;
        EngineRun singleMismatch = fallbackRunner();
        if (singleMismatch.Succeeded
            && string.Equals(ConformanceRunner.Normalize(singleMismatch.Stdout), expectedOutput, StringComparison.Ordinal)) {
          return new EngineRun(
              false,
              0,
              outcome.Stdout,
              string.Empty,
              $"Batched stdout mismatch (standalone fallback matched expected, indicating batch isolation bug).\n--- expected ---\n{expectedOutput}\n--- batched ---\n{actualNorm}",
              IsBuildFailure: true);
        }

        return singleMismatch;
      }

      // Per-case leak or non-zero exit in batch -> re-run single-case for full leak/panic report.
      fallbackTriggered = true;
      EngineRun singleLeakOrErr = fallbackRunner();
      if (singleLeakOrErr.Succeeded) {
        return new EngineRun(
            false,
            outcome.ExitCode,
            outcome.Stdout,
            string.Empty,
            $"Batched ReC run failed (exit={outcome.ExitCode}, live={outcome.LiveCount}, leaks={outcome.LeakCount}, cycles={outcome.CycleLeakCount}) even though standalone fallback succeeded.",
            IsBuildFailure: true);
      }

      return singleLeakOrErr;
    }

    // Batch failed to compile, crashed before this case, or timed out -> run case individually.
    fallbackTriggered = true;
    return fallbackRunner();
  }

  /// <summary>
  /// Normalizes runtime panic/failure stderr for cross-engine comparison: unifies line endings and
  /// file-path separators, and strips the engine-specific backtrace section (open <c>D-081</c>).
  /// </summary>
  private static string NormalizeRuntimeStderr(string stderr) {
    string normalized = ConformanceRunner.Normalize(stderr).Replace('\\', '/');
    int btIndex = normalized.IndexOf("\nstack backtrace:", StringComparison.Ordinal);
    if (btIndex >= 0) {
      normalized = normalized[..btIndex];
    } else {
      int frameIndex = normalized.IndexOf("\n  0:", StringComparison.Ordinal);
      if (frameIndex >= 0) {
        normalized = normalized[..frameIndex];
      }
    }

    return normalized.TrimEnd();
  }
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard0Tests(ConformanceShard0Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard0Fixture> {
  public static TheoryData<string> Cases() => ShardCases(0);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard1Tests(ConformanceShard1Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard1Fixture> {
  public static TheoryData<string> Cases() => ShardCases(1);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard2Tests(ConformanceShard2Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard2Fixture> {
  public static TheoryData<string> Cases() => ShardCases(2);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard3Tests(ConformanceShard3Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard3Fixture> {
  public static TheoryData<string> Cases() => ShardCases(3);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard4Tests(ConformanceShard4Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard4Fixture> {
  public static TheoryData<string> Cases() => ShardCases(4);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard5Tests(ConformanceShard5Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard5Fixture> {
  public static TheoryData<string> Cases() => ShardCases(5);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard6Tests(ConformanceShard6Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard6Fixture> {
  public static TheoryData<string> Cases() => ShardCases(6);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

[Trait("Category", "Slow")]
public sealed class ConformanceShard7Tests(ConformanceShard7Fixture fixture)
    : ConformanceShardBase(fixture), IClassFixture<ConformanceShard7Fixture> {
  public static TheoryData<string> Cases() => ShardCases(7);

  [Theory]
  [MemberData(nameof(Cases))]
  public void RunCase(string caseRelativePath) => RunCaseCore(caseRelativePath);
}

/// <summary>
/// Conformance suite invariants, batched C fallback tests, and status report generation.
/// </summary>
public sealed class ConformanceTests {
  [Fact]
  public void ShardsCoverAllCasesExactlyOnce() {
    List<string> expected = ConformanceRunner.DiscoverCases();
    TheoryData<string>[] shards = [
      ConformanceShard0Tests.Cases(),
      ConformanceShard1Tests.Cases(),
      ConformanceShard2Tests.Cases(),
      ConformanceShard3Tests.Cases(),
      ConformanceShard4Tests.Cases(),
      ConformanceShard5Tests.Cases(),
      ConformanceShard6Tests.Cases(),
      ConformanceShard7Tests.Cases(),
    ];

    var seen = new List<string>(expected.Count);
    int minOutPerShard = int.MaxValue;
    int maxOutPerShard = 0;
    foreach (TheoryData<string> shard in shards) {
      int shardOut = 0;
      foreach (string row in shard) {
        seen.Add(row);
        if (ConformanceRunner.IsBatchableOutCase(row)) {
          shardOut++;
        }
      }

      minOutPerShard = Math.Min(minOutPerShard, shardOut);
      maxOutPerShard = Math.Max(maxOutPerShard, shardOut);
    }

    Assert.Equal(expected.Count, seen.Count);
    Assert.True(
        maxOutPerShard - minOutPerShard <= 1,
        $"Expected balanced batchable .out distribution across shards, got min={minOutPerShard}, max={maxOutPerShard}.");
    seen.Sort(StringComparer.Ordinal);
    Assert.Equal(expected, seen);
  }

  [Fact]
  public void RuntimeErrCasesAreNonStale() {
    List<string> allCases = ConformanceRunner.DiscoverCases();
    int outCount = allCases.Count(static c => File.Exists(ConformanceRunner.ExpectedPath(c, ".out")));
    Assert.True(outCount >= 421, $"Expected at least 421 .out conformance cases, found {outCount}.");

    var allNegative = new HashSet<string>(
        allCases.Where(static c => File.Exists(ConformanceRunner.ExpectedPath(c, ".err"))),
        StringComparer.OrdinalIgnoreCase);

    foreach ((string runtimeCase, string reason) in ConformanceRunner.RuntimeErrCases) {
      Assert.True(allNegative.Contains(runtimeCase), $"Stale RuntimeErrCases entry: {runtimeCase}");
      Assert.False(string.IsNullOrWhiteSpace(reason), $"Missing reason for RuntimeErrCases entry: {runtimeCase}");
    }
  }

  [Fact]
  public void BatchedRunner_DetectsIntentionalPerCaseLeak_AndTriggersSingleCaseFallback() {
    string clean0 = EmitPinoForBatch("println(\"case0 ok\")", "pino_case_0_main");
    const string LeakyCase1 = """
      #include "pino_rt.h"
      #include <stdio.h>

      int pino_case_1_main(void);
      int pino_case_1_main(void) {
        void* p = PINO_ALLOC(pino_cur_alloc, 48, "intentional batch leak");
        (void)p;
        puts("case1 leaky");
        return 0;
      }
      """;
    const string LeakyStandalone = """
      #include "pino_rt.h"
      #include <stdio.h>

      int main(void) {
        void* p = PINO_ALLOC(pino_cur_alloc, 48, "intentional batch leak");
        (void)p;
        puts("case1 leaky");
        return 0;
      }
      """;
    string clean2 = EmitPinoForBatch("println(\"case2 ok\")", "pino_case_2_main");

    BatchCRunResult batch = BatchedCRunner.ExecuteBatch(
        [
          new BatchCInput("case0", clean0, "pino_case_0_main"),
          new BatchCInput("case1", LeakyCase1, "pino_case_1_main"),
          new BatchCInput("case2", clean2, "pino_case_2_main"),
        ],
        ConformanceRunner.RepoRoot);

    Assert.True(batch.BuiltAndExecuted, batch.FailureDetail);
    Assert.True(batch.Outcomes["case0"].IsClean);
    Assert.Equal("case0 ok", ConformanceRunner.Normalize(batch.Outcomes["case0"].Stdout));

    BatchCOutcome leakyOutcome = batch.Outcomes["case1"];
    Assert.True(leakyOutcome.Completed);
    Assert.False(leakyOutcome.IsClean);
    Assert.Equal(1, leakyOutcome.LiveCount);
    Assert.Equal(1, leakyOutcome.LeakCount);

    // Neighboring case2 must still run cleanly with zero leaks after pino_debug_reset_leaks().
    Assert.True(batch.Outcomes["case2"].IsClean);
    Assert.Equal("case2 ok", ConformanceRunner.Normalize(batch.Outcomes["case2"].Stdout));

    // Automatic single-case fallback must fail case1 with the exact standalone leak diagnostic.
    EngineRun resolvedLeak = ConformanceShardBase.ResolveBatchedReCWithFallback(
        "case1",
        batch,
        expectedOutput: "case1 leaky",
        fallbackRunner: () => ConformanceRunner.RunSingleCSource(LeakyStandalone),
        out bool fallbackTriggered);

    Assert.True(fallbackTriggered);
    Assert.False(resolvedLeak.Succeeded);
    Assert.Equal(102, resolvedLeak.ExitCode);
    Assert.Contains("LEAK: intentional batch leak", resolvedLeak.Stderr, StringComparison.Ordinal);

    // Even if a standalone fallback unexpectedly succeeded, a batch leak must never be swallowed.
    EngineRun neverSwallowed = ConformanceShardBase.ResolveBatchedReCWithFallback(
        "case1",
        batch,
        expectedOutput: "case1 leaky",
        fallbackRunner: static () => new EngineRun(true, 0, "case1 leaky\n", string.Empty, string.Empty),
        out bool fallbackTriggered2);

    Assert.True(fallbackTriggered2);
    Assert.False(neverSwallowed.Succeeded);
    Assert.Contains("live=1", neverSwallowed.Message, StringComparison.Ordinal);
  }

  [Fact]
  public void BatchedRunner_DetectsStdoutMismatch_AndTriggersSingleCaseFallback() {
    string goodC = EmitPinoForBatch("println(\"alpha\")", "pino_case_0_main");
    string mismatchBatchC = EmitPinoForBatch("println(\"wrong\")", "pino_case_1_main");
    string mismatchStandaloneC = EmitPinoForBatch("println(\"wrong\")", "main");

    BatchCRunResult batch = BatchedCRunner.ExecuteBatch(
        [
          new BatchCInput("good", goodC, "pino_case_0_main"),
          new BatchCInput("mismatch", mismatchBatchC, "pino_case_1_main"),
        ],
        ConformanceRunner.RepoRoot);

    Assert.True(batch.BuiltAndExecuted, batch.FailureDetail);

    EngineRun goodRun = ConformanceShardBase.ResolveBatchedReCWithFallback(
        "good",
        batch,
        expectedOutput: "alpha",
        fallbackRunner: static () => throw new InvalidOperationException("Fallback should not run for a matching case."),
        out bool goodFallback);
    Assert.False(goodFallback);
    Assert.True(goodRun.Succeeded);
    Assert.Equal("alpha", ConformanceRunner.Normalize(goodRun.Stdout));

    EngineRun mismatchRun = ConformanceShardBase.ResolveBatchedReCWithFallback(
        "mismatch",
        batch,
        expectedOutput: "expected-beta",
        fallbackRunner: () => ConformanceRunner.RunSingleCSource(mismatchStandaloneC),
        out bool mismatchFallback);
    Assert.True(mismatchFallback);
    Assert.True(mismatchRun.Succeeded);
    Assert.Equal("wrong", ConformanceRunner.Normalize(mismatchRun.Stdout));
    Assert.NotEqual("expected-beta", ConformanceRunner.Normalize(mismatchRun.Stdout));
  }

  private static string EmitPinoForBatch(string pinoSource, string entryPointName) {
    var parsed = Parser.Parse(new SourceText(pinoSource, "batch_negative_test.pino"));
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));
    Compilation compilation = Compilation.Create(parsed);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));
    IrModule ir = IrLowerer.Lower(compilation);
    RcInsertPass.Run(ir);
    return CEmitter.Emit(ir, compilation, new CEmitOptions(EntryPointName: entryPointName));
  }

  /// <summary>
  /// Regenerates <c>conformance/STATUS.md</c>. Only runs when <c>PINO_CONFORMANCE_STATUS=1</c>.
  /// Counts a case as passed only when the engine meets the expectation (known failures count as not passed).
  /// </summary>
  [Fact]
  public void GenerateStatusReport() {
    if (Environment.GetEnvironmentVariable("PINO_CONFORMANCE_STATUS") != "1") {
      return;
    }

    ConformanceEngine[] engines = Enum.GetValues<ConformanceEngine>();
    IReadOnlyList<string>[] shards = ConformanceRunner.PartitionBalancedShards(ConformanceShardBase.ShardCount);
    var shardPassed = new Dictionary<string, int[]>[shards.Length];
    var shardTotals = new Dictionary<string, int>[shards.Length];

    Parallel.For(
        0,
        shards.Length,
        new ParallelOptions { MaxDegreeOfParallelism = Math.Min(Environment.ProcessorCount, 6) },
        shardIndex => {
          IReadOnlyList<string> shardCases = shards[shardIndex];
          ConformanceShardBatchState batchState = ConformanceRunner.PrepareAndRunShardBatch(shardCases);
          var localPassed = new Dictionary<string, int[]>(StringComparer.Ordinal);
          var localTotals = new Dictionary<string, int>(StringComparer.Ordinal);

          foreach (string casePath in shardCases) {
            string feature = ConformanceRunner.FeatureOf(casePath);
            if (!localPassed.TryGetValue(feature, out int[]? counts)) {
              counts = new int[engines.Length];
              localPassed[feature] = counts;
              localTotals[feature] = 0;
            }

            localTotals[feature]++;
            bool isBatchable = ConformanceRunner.IsBatchableOutCase(casePath);
            PreparedCase prepared = isBatchable
                && batchState.PreparedCases.TryGetValue(casePath, out PreparedCase? cachedPrepared)
                ? cachedPrepared
                : ConformanceRunner.PrepareCase(casePath);

            for (int i = 0; i < engines.Length; i++) {
              KnownFailure? known = ConformanceRunner.FindKnownFailure(engines[i], casePath);
              if (known is { IsCrash: true }) {
                continue;
              }

              EngineRun run = engines[i] == ConformanceEngine.ReC
                  && isBatchable
                  && prepared.CompileTimeOutcome is null
                  ? ConformanceShardBase.ResolveBatchedReCWithFallback(
                      casePath,
                      batchState.BatchResult,
                      expectedOutput: ConformanceRunner.Normalize(File.ReadAllText(ConformanceRunner.ExpectedPath(casePath, ".out"))),
                      fallbackRunner: () => ConformanceRunner.RunReC(prepared),
                      out _)
                  : ConformanceRunner.Run(engines[i], prepared);

              if (ConformanceRunner.Judge(casePath, run).Passed) {
                counts[i]++;
              }
            }
          }

          shardPassed[shardIndex] = localPassed;
          shardTotals[shardIndex] = localTotals;
        });

    var passed = new SortedDictionary<string, int[]>(StringComparer.Ordinal);
    var totals = new SortedDictionary<string, int>(StringComparer.Ordinal);
    for (int s = 0; s < shards.Length; s++) {
      foreach ((string feature, int total) in shardTotals[s]) {
        totals[feature] = totals.GetValueOrDefault(feature) + total;
      }

      foreach ((string feature, int[] counts) in shardPassed[s]) {
        if (!passed.TryGetValue(feature, out int[]? agg)) {
          agg = new int[engines.Length];
          passed[feature] = agg;
        }

        for (int i = 0; i < engines.Length; i++) {
          agg[i] += counts[i];
        }
      }
    }

    var sb = new StringBuilder();
    sb.Append("# Conformance Status\n\n");
    sb.Append("Generated by `GenerateStatusReport` (see `conformance/README.md`). Cells are `passed/total`; known failures count as not passed.\n\n");
    sb.Append("| Feature | ReVm | ReC |\n");
    sb.Append("| :--- | :--- | :--- |\n");
    foreach (string feature in passed.Keys) {
      sb.Append($"| {feature} ");
      for (int i = 0; i < engines.Length; i++) {
        sb.Append($"| {passed[feature][i]}/{totals[feature]} ");
      }

      sb.Append("|\n");
    }

    File.WriteAllText(Path.Combine(ConformanceRunner.ConformanceDir, "STATUS.md"), sb.ToString(), new UTF8Encoding(false));
  }
}
