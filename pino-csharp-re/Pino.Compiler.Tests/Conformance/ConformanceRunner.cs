using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

using Pino.Cli;
using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Syntax;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.Conformance;

public enum ConformanceEngine {
  ReVm,
  ReC,
}

/// <summary>Raw outcome of running one case on one engine.</summary>
public sealed record EngineRun(
    bool Succeeded,
    int ExitCode,
    string Stdout,
    string Stderr,
    string Message,
    bool IsBuildFailure = false,
    bool IsCompileTimeError = false);

/// <summary>Verdict of an engine run compared against the case expectation.</summary>
public sealed record CaseVerdict(bool Passed, string Detail);

public sealed record KnownFailure(
    ConformanceEngine Engine,
    string CaseName,
    string Line,
    string File,
    bool IsCrash = false);

public sealed record PreparedCase(
    string CaseRelativePath,
    SourceText Source,
    Compilation? Compilation,
    IrModule? Ir,
    EngineRun? CompileTimeOutcome);

public sealed record BatchCInput(string Key, string CSource, string EntryPointName);

public sealed record BatchCOutcome(
    bool Completed,
    int ExitCode,
    string Stdout,
    long LiveCount,
    long LeakCount,
    long CycleLeakCount) {
  public bool IsClean => Completed && ExitCode == 0 && LiveCount == 0 && LeakCount == 0 && CycleLeakCount == 0;
}

public sealed record BatchCRunResult(
    bool BuiltAndExecuted,
    string FailureDetail,
    IReadOnlyDictionary<string, BatchCOutcome> Outcomes);

public sealed record ConformanceShardBatchState(
    IReadOnlyDictionary<string, PreparedCase> PreparedCases,
    BatchCRunResult BatchResult);

public static class BatchedCRunner {
  public static BatchCRunResult ExecuteBatch(
      IReadOnlyList<BatchCInput> items,
      string repoRoot,
      TimeSpan? timeout = null) {
    ArgumentNullException.ThrowIfNull(items);
    ArgumentException.ThrowIfNullOrWhiteSpace(repoRoot);

    var outcomes = new Dictionary<string, BatchCOutcome>(StringComparer.Ordinal);
    if (items.Count == 0) {
      return new BatchCRunResult(true, string.Empty, outcomes);
    }

    string tempDir = Path.Combine(Path.GetTempPath(), "pino-re-batch", Guid.NewGuid().ToString("N"));
    try {
      Directory.CreateDirectory(tempDir);
      string runtimeReDir = Path.Combine(repoRoot, "runtime-re");
      string guid = Guid.NewGuid().ToString("N");

      CBuildFeatures features = CBuildFeatures.None;
      var caseFiles = new List<string>(items.Count);
      var driver = new StringBuilder(items.Count * 220 + 512);
      driver.Append("#include \"pino_rt.h\"\n");
      driver.Append("#include <stdio.h>\n");
      driver.Append("#include <stdlib.h>\n\n");

      for (int i = 0; i < items.Count; i++) {
        string caseFile = $"case_{i}.c";
        features |= CCompilerDriver.ParseFeatureManifest(items[i].CSource);
        caseFiles.Add(caseFile);
        File.WriteAllText(Path.Combine(tempDir, caseFile), items[i].CSource, CEmitter.Utf8NoBom);
        driver.Append("int ").Append(items[i].EntryPointName).Append("(void);\n");
      }

      driver.Append("\nint main(void) {\n");
      driver.Append("  int rc = 0;\n");
      driver.Append("  int64_t live = 0;\n");
      driver.Append("  int64_t leaks = 0;\n");
      driver.Append("  int64_t cycles = 0;\n");

      for (int i = 0; i < items.Count; i++) {
        driver.Append("  fputs(\"<<<PINO_BATCH_BEGIN_").Append(guid).Append(':').Append(i).Append(">>>\", stdout);\n");
        driver.Append("  fflush(stdout);\n");
        driver.Append("  rc = ").Append(items[i].EntryPointName).Append("();\n");
        driver.Append("  fflush(stdout);\n");
        driver.Append("#ifdef PINO_DEBUG_RC\n");
        driver.Append("  live = pino_debug_live_count();\n");
        driver.Append("  cycles = 0;\n");
        driver.Append("  leaks = pino_debug_leak_count(&cycles);\n");
        driver.Append("  pino_debug_reset_leaks();\n");
        driver.Append("#endif\n");
        driver.Append("  printf(\"<<<PINO_BATCH_END_").Append(guid).Append(':').Append(i)
            .Append(":%d:%lld:%lld:%lld>>>\", rc, (long long)live, (long long)leaks, (long long)cycles);\n");
        driver.Append("  fflush(stdout);\n");
      }

      driver.Append("  return 0;\n");
      driver.Append("}\n");

      File.WriteAllText(Path.Combine(tempDir, "driver.c"), driver.ToString(), CEmitter.Utf8NoBom);

      string exePath = Path.Combine(tempDir, OperatingSystem.IsWindows() ? "pino_batch.exe" : "pino_batch");
      CExecResult build = CompileBatchBinary(repoRoot, runtimeReDir, tempDir, caseFiles, features, exePath, out string compilerUsed);
      if (build.TimedOut || build.ExitCode != 0) {
        return new BatchCRunResult(
            false,
            $"Batch C compilation failed ({compilerUsed}, exit {build.ExitCode}):\n{build.Stderr}{build.Stdout}".TrimEnd(),
            outcomes);
      }

      CExecResult exec = CCompilerDriver.RunExecutable(
          exePath,
          workingDirectory: tempDir,
          failOnLeak: true,
          closeStdin: true,
          timeout: timeout ?? TimeSpan.FromSeconds(60));

      ParseBatchStdout(exec.Stdout, guid, items, outcomes);

      if (exec.TimedOut) {
        return new BatchCRunResult(false, "Batch C executable timed out.", outcomes);
      }

      if (exec.ExitCode != 0) {
        if (outcomes.Count == items.Count) {
          // Non-zero exit happened after the last case finished (e.g., atexit error); force fallback.
          outcomes.Clear();
        }

        return new BatchCRunResult(
            false,
            $"Batch C executable exited with code {exec.ExitCode}.\nstderr:\n{exec.Stderr}".TrimEnd(),
            outcomes);
      }

      if (outcomes.Count != items.Count) {
        return new BatchCRunResult(
            false,
            $"Batch C executable produced {outcomes.Count}/{items.Count} case outcomes.",
            outcomes);
      }

      return new BatchCRunResult(true, string.Empty, outcomes);
    } finally {
      try {
        Directory.Delete(tempDir, recursive: true);
      } catch (IOException) {
      } catch (UnauthorizedAccessException) {
      }
    }
  }

  private static CExecResult CompileBatchBinary(
      string repoRoot,
      string runtimeReDir,
      string tempDir,
      IReadOnlyList<string> caseFiles,
      CBuildFeatures features,
      string exePath,
      out string compilerUsed) {
    bool winsock = OperatingSystem.IsWindows() && features.HasFlag(CBuildFeatures.Net);
    string? bundledTcc = CCompilerDriver.FindBundledTcc(repoRoot);
    if (bundledTcc is not null) {
      compilerUsed = bundledTcc;
      IReadOnlyList<string> objs = RuntimeObjectCache.GetOrBuildTccObjects(repoRoot, debugRc: true, features: features);
      List<string> args = ["-DPINO_DEBUG_RC", $"-I{runtimeReDir}", "driver.c"];
      args.AddRange(caseFiles);
      args.AddRange(objs);
      if (winsock) args.Add(Path.Combine(runtimeReDir, "ws2_32.def"));
      args.Add("-o");
      args.Add(exePath);
      return CCompilerDriver.RunProcess(bundledTcc, args, tempDir, closeStdin: true, timeout: TimeSpan.FromMinutes(2));
    }

    string? systemCc = CCompilerDriver.FindSystemCompiler();
    if (systemCc is not null) {
      compilerUsed = systemCc;
      IReadOnlyList<string> objs = RuntimeObjectCache.GetOrBuildGccObjects(repoRoot, systemCc, optFlag: string.Empty, debugRc: true, features: features);
      List<string> args = ["-std=c99", "-DPINO_DEBUG_RC", $"-I{runtimeReDir}", "driver.c"];
      args.AddRange(caseFiles);
      args.AddRange(objs);
      if (winsock) args.Add("-lws2_32");
      args.Add("-lm");
      args.Add("-o");
      args.Add(exePath);
      return RuntimeObjectCache.RunWithGccGate(() =>
          CCompilerDriver.RunProcess(systemCc, args, tempDir, closeStdin: true, timeout: TimeSpan.FromMinutes(2)));
    }

    string? pathTcc = CCompilerDriver.FindOnPath("tcc");
    if (pathTcc is not null) {
      compilerUsed = pathTcc;
      IReadOnlyList<string> objs = RuntimeObjectCache.GetOrBuildTccObjects(repoRoot, debugRc: true, features: features);
      List<string> args = ["-DPINO_DEBUG_RC", $"-I{runtimeReDir}", "driver.c"];
      args.AddRange(caseFiles);
      args.AddRange(objs);
      if (winsock) args.Add(Path.Combine(runtimeReDir, "ws2_32.def"));
      if (!OperatingSystem.IsWindows()) {
        args.Add("-lm");
      }

      args.Add("-o");
      args.Add(exePath);
      return CCompilerDriver.RunProcess(pathTcc, args, tempDir, closeStdin: true, timeout: TimeSpan.FromMinutes(2));
    }

    compilerUsed = "none";
    return new CExecResult(-1, string.Empty, CCompilerDriver.FormatMissingCompilerMessage());
  }

  private static void ParseBatchStdout(
      string stdout,
      string guid,
      IReadOnlyList<BatchCInput> items,
      Dictionary<string, BatchCOutcome> outcomes) {
    int pos = 0;
    for (int i = 0; i < items.Count; i++) {
      string beginMarker = $"<<<PINO_BATCH_BEGIN_{guid}:{i}>>>";
      int beginIdx = stdout.IndexOf(beginMarker, pos, StringComparison.Ordinal);
      if (beginIdx < 0) {
        break;
      }

      int contentStart = beginIdx + beginMarker.Length;
      string endPrefix = $"<<<PINO_BATCH_END_{guid}:{i}:";
      int endIdx = stdout.IndexOf(endPrefix, contentStart, StringComparison.Ordinal);
      if (endIdx < 0) {
        break;
      }

      int metaStart = endIdx + endPrefix.Length;
      int endClose = stdout.IndexOf(">>>", metaStart, StringComparison.Ordinal);
      if (endClose < 0) {
        break;
      }

      string meta = stdout[metaStart..endClose];
      string[] parts = meta.Split(':');
      if (parts.Length != 4
          || !int.TryParse(parts[0], NumberStyles.Integer, CultureInfo.InvariantCulture, out int rc)
          || !long.TryParse(parts[1], NumberStyles.Integer, CultureInfo.InvariantCulture, out long live)
          || !long.TryParse(parts[2], NumberStyles.Integer, CultureInfo.InvariantCulture, out long leaks)
          || !long.TryParse(parts[3], NumberStyles.Integer, CultureInfo.InvariantCulture, out long cycles)) {
        break;
      }

      string caseStdout = stdout[contentStart..endIdx];
      outcomes[items[i].Key] = new BatchCOutcome(
          Completed: true,
          ExitCode: rc,
          Stdout: caseStdout,
          LiveCount: live,
          LeakCount: leaks,
          CycleLeakCount: cycles);
      pos = endClose + 3;
    }
  }
}

public static class ConformanceRunner {
  public static readonly TimeSpan Timeout = TimeSpan.FromSeconds(10);

  /// <summary>
  /// Conformance <c>.err</c> cases whose failure occurs at runtime rather than during lexing,
  /// parsing, or static type checking. Verified non-stale by
  /// <see cref="ConformanceTests.RuntimeErrCasesAreNonStale"/>.
  /// </summary>
  public static readonly IReadOnlyDictionary<string, string> RuntimeErrCases =
      new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) {
        ["errors/main-bubble.pino"] = "Runtime failure bubbled out of main via `?`.",
        ["errors/main-failure.pino"] = "Runtime failure returned from Result main.",
        ["errors/main-none.pino"] = "Runtime None returned from Option main.",
        ["errors/or-panic.pino"] = "Explicit runtime panic inside `or { ... }` recovery.",
        ["errors/panic-as-value.pino"] = "Explicit runtime `panic(...)` expression.",
        ["errors/panic-exit-code.pino"] = "Explicit runtime `panic(...)` exit-code check.",
        ["errors/panic-halts.pino"] = "Explicit runtime `panic(...)` halting execution.",
        ["errors/panic-nested.pino"] = "Explicit runtime `panic(...)` from nested call.",
        ["functions/err-mut-same-slot-runtime.pino"] = "Runtime D-184 exclusivity panic on aliased dynamic mut slots.",
        ["maps/err-missing-key.pino"] = "Runtime lookup of a missing map key.",
        ["pools/err-stale-index.pino"] = "Runtime panic on indexing a Pool[T] with a stale Handle[T].",
        ["stdlib-json/err-depth.pino"] = "JSON nesting exceeds the writer depth limit.",
        ["stdlib-json/err-nonfinite.pino"] = "A non-finite number cannot be written as JSON.",
        ["stdlib-regex/err-backreference.pino"] = "Runtime regex compilation failure on backreference (RGX-E10).",
        ["stdlib-regex/err-invalid-escape.pino"] = "Runtime regex compilation failure on invalid escape (RGX-E6).",
        ["stdlib-regex/err-invalid-pattern.pino"] = "Runtime regex compilation failure on invalid pattern string (RGX-E1).",
        ["stdlib-regex/err-invalid-range.pino"] = "Runtime regex compilation failure on reversed class range (RGX-E9).",
        ["stdlib-regex/err-invalid-repeat-count.pino"] = "Runtime regex compilation failure on invalid repetition count (RGX-E7).",
        ["stdlib-regex/err-lookaround.pino"] = "Runtime regex compilation failure on lookaround (RGX-E11).",
        ["stdlib-regex/err-missing-bracket.pino"] = "Runtime regex compilation failure on missing ] (RGX-E2).",
        ["stdlib-regex/err-missing-paren.pino"] = "Runtime regex compilation failure on missing ) (RGX-E3).",
        ["stdlib-regex/err-nothing-to-repeat.pino"] = "Runtime regex compilation failure on nothing to repeat (RGX-E5).",
        ["stdlib-regex/err-repeat-above-1000.pino"] = "Runtime regex compilation failure on repetition count > 1000 (RGX-E8).",
        ["stdlib-regex/err-unexpected-paren.pino"] = "Runtime regex compilation failure on unexpected ) (RGX-E4).",
        ["stdlib-regex/err-unknown-flag.pino"] = "Runtime regex compilation failure on unknown flag (RGX-E12).",
        ["stdlib-string/err-byte-at-oob.pino"] = "Runtime UTF-8 byte bounds violation (STRLIB-E3).",
        ["stdlib-string/err-index-out-of-range.pino"] = "Runtime string rune-index bounds violation (STRLIB-E2).",
        ["stdlib-string/err-substring-out-of-range.pino"] = "Runtime substring bounds violation on non-constant indices.",
        ["stdlib-vector/err-swap-out-of-range.pino"] = "Runtime vector swap bounds check on out-of-range index.",
        ["testing/assert-outside-test.pino"] = "Runtime assert panic outside a test block (TEST-6).",
        ["types/err-runtime-division-by-zero-float.pino"] = "Runtime float division by non-constant zero.",
        ["types/err-runtime-division-by-zero-int.pino"] = "Runtime int division by non-constant zero.",
        ["types/err-runtime-float-modulo-by-zero.pino"] = "Runtime float modulo by non-constant zero.",
        ["types/err-runtime-floor-division-by-zero.pino"] = "Runtime floor division by non-constant zero.",
        ["types/err-runtime-modulo-by-zero.pino"] = "Runtime modulo by non-constant zero.",
        ["types/err-runtime-int-min-div-overflow.pino"] = "Runtime INT64_MIN // -1 overflow (TYPE-E6).",
        ["vectors/err-index-out-of-range.pino"] = "Runtime vector bounds check on out-of-range index.",
      };

  /// <summary>
  /// Runtime <c>.err</c> cases where <c>main</c> returned a failure (exit code 1);
  /// every other runtime <c>.err</c> case panics (exit code 101).
  /// </summary>
  public static readonly IReadOnlySet<string> MainFailureCases =
      new HashSet<string>(StringComparer.OrdinalIgnoreCase) {
        "errors/main-bubble.pino",
        "errors/main-failure.pino",
        "errors/main-none.pino",
      };

  // ---------------------------------------------------------------- repo layout

  public static string RepoRoot { get; } = FindRepoRoot();

  private static string FindRepoRoot() {
    DirectoryInfo? dir = new(AppContext.BaseDirectory);
    while (dir is not null) {
      if (Directory.Exists(Path.Combine(dir.FullName, "conformance"))
          && Directory.Exists(Path.Combine(dir.FullName, "pino-csharp-re"))) {
        return dir.FullName;
      }

      dir = dir.Parent;
    }

    throw new DirectoryNotFoundException(
        $"Could not find a directory containing 'conformance/' and 'pino-csharp-re/' above '{AppContext.BaseDirectory}'.");
  }

  public static string ConformanceDir => Path.Combine(RepoRoot, "conformance");

  /// <summary>True when a directory segment named "modules" appears below the feature directory (depth 2 or more).</summary>
  private static bool IsInModulesDir(string relativePath) {
    string[] parts = relativePath.Split('/');
    for (int i = 1; i < parts.Length - 1; i++) {
      if (parts[i] == "modules") {
        return true;
      }
    }

    return false;
  }

  /// <summary>Every conformance/**/*.pino (relative to conformance/, '/' separators, sorted), excluding helper modules.</summary>
  public static List<string> DiscoverCases() {
    string root = ConformanceDir;
    var cases = new List<string>();
    foreach (string file in Directory.EnumerateFiles(root, "*.pino", SearchOption.AllDirectories)) {
      string rel = Path.GetRelativePath(root, file).Replace('\\', '/');
      if (IsInModulesDir(rel)) {
        continue;
      }

      cases.Add(rel);
    }

    cases.Sort(StringComparer.Ordinal);
    return cases;
  }

  public static string CaseFullPath(string caseRelativePath) =>
      Path.Combine(ConformanceDir, caseRelativePath.Replace('/', Path.DirectorySeparatorChar));

  /// <summary>First path segment of the case, i.e. the feature directory.</summary>
  public static string FeatureOf(string caseRelativePath) {
    int slash = caseRelativePath.IndexOf('/');
    return slash < 0 ? string.Empty : caseRelativePath[..slash];
  }

  public static string ExpectedPath(string caseRelativePath, string extension) =>
      Path.ChangeExtension(CaseFullPath(caseRelativePath), extension);

  /// <summary>Returns the number of sibling .out/.err files present (a valid case has exactly 1).</summary>
  public static int ExpectationFileCount(string caseRelativePath) {
    int n = 0;
    if (File.Exists(ExpectedPath(caseRelativePath, ".out"))) {
      n++;
    }

    if (File.Exists(ExpectedPath(caseRelativePath, ".err"))) {
      n++;
    }

    return n;
  }

  // ---------------------------------------------------------------- known failures

  public static string KnownFailuresPath(string feature) =>
      Path.Combine(ConformanceDir, feature, "known-failures.txt");

  public static List<KnownFailure> LoadKnownFailures(string feature) {
    string path = KnownFailuresPath(feature);
    var result = new List<KnownFailure>();
    if (!File.Exists(path)) {
      return result;
    }

    foreach (string raw in File.ReadAllLines(path)) {
      string line = raw.Trim();
      if (line.Length == 0 || line.StartsWith('#')) {
        continue;
      }

      string body = line;
      bool isCrash = false;
      int hash = body.IndexOf('#');
      if (hash >= 0) {
        string comment = body[(hash + 1)..].TrimStart();
        isCrash = comment.StartsWith("CRASH", StringComparison.Ordinal);
        body = body[..hash].Trim();
      }

      string[] parts = body.Split(' ', 2, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
      if (parts.Length != 2 || !Enum.TryParse<ConformanceEngine>(parts[0], out ConformanceEngine engine)) {
        throw new FormatException(
            $"Malformed line '{line}' in {path}. Expected '<ReVm|ReC> <case-file-name.pino>  # <reason>'.");
      }

      result.Add(new KnownFailure(engine, parts[1], line, path, isCrash));
    }

    return result;
  }

  public static KnownFailure? FindKnownFailure(ConformanceEngine engine, string caseRelativePath) {
    string feature = FeatureOf(caseRelativePath);
    string name = caseRelativePath[(feature.Length + 1)..];
    foreach (KnownFailure kf in LoadKnownFailures(feature)) {
      if (kf.Engine == engine && kf.CaseName == name) {
        return kf;
      }
    }

    return null;
  }

  // ---------------------------------------------------------------- comparison

  public static string Normalize(string text) => text.Replace("\r\n", "\n", StringComparison.Ordinal).TrimEnd();

  /// <summary>Compares a run against the case's .out / .err expectation.</summary>
  public static CaseVerdict Judge(string caseRelativePath, EngineRun run) {
    int count = ExpectationFileCount(caseRelativePath);
    if (count != 1) {
      return new CaseVerdict(
          false,
          $"{caseRelativePath}: expected exactly one .out or .err sibling file, found {count}.");
    }

    string outPath = ExpectedPath(caseRelativePath, ".out");
    if (File.Exists(outPath)) {
      string expected = Normalize(File.ReadAllText(outPath));
      if (!run.Succeeded) {
        return new CaseVerdict(false, $"expected output but run failed: {run.Message}");
      }

      string actual = Normalize(run.Stdout);
      return string.Equals(actual, expected, StringComparison.Ordinal)
          ? new CaseVerdict(true, string.Empty)
          : new CaseVerdict(false, $"stdout mismatch.\n--- expected ---\n{expected}\n--- actual ---\n{actual}");
    }

    string errText = Normalize(File.ReadAllText(ExpectedPath(caseRelativePath, ".err")));
    if (run.Succeeded) {
      return new CaseVerdict(
          false,
          $"expected failure containing \"{errText}\" but the run succeeded with stdout:\n{Normalize(run.Stdout)}");
    }

    if (run.IsBuildFailure) {
      return new CaseVerdict(
          false,
          $"build/verifier/RC/timeout failure cannot satisfy .err expectation \"{errText}\":\n{run.Message}");
    }

    if (RuntimeErrCases.ContainsKey(caseRelativePath)) {
      if (run.IsCompileTimeError) {
        return new CaseVerdict(
            false,
            $"runtime .err case produced compile-time error(s):\n{run.Message}");
      }

      int expectedExit = MainFailureCases.Contains(caseRelativePath) ? 1 : 101;
      if (run.ExitCode != expectedExit) {
        return new CaseVerdict(
            false,
            $"expected exit code {expectedExit} but got {run.ExitCode}.\n{run.Message}");
      }

      return Normalize(run.Message).Contains(errText, StringComparison.Ordinal)
          ? new CaseVerdict(true, string.Empty)
          : new CaseVerdict(
              false,
              $"failure message does not contain \"{errText}\". Actual message:\n{run.Message}");
    }

    if (!run.IsCompileTimeError) {
      return new CaseVerdict(
          false,
          $"expected compile-time error containing \"{errText}\", but case compiled and failed at runtime:\n{run.Message}");
    }

    return run.Message.Contains(errText, StringComparison.Ordinal)
        ? new CaseVerdict(true, string.Empty)
        : new CaseVerdict(
            false,
            $"compile-time diagnostic(s) do not contain \"{errText}\". Actual diagnostics:\n{run.Message}");
  }

  // ---------------------------------------------------------------- frontend + execution

  /// <summary>
  /// Runs the shared frontend (lex, parse, check, no leaked internal types) and, for executable
  /// cases, lowers to IR, inserts RC operations, and verifies post-RC IR.
  /// </summary>
  public static PreparedCase PrepareCase(string caseRelativePath) {
    string path = CaseFullPath(caseRelativePath);
    string content = File.ReadAllText(path);
    var source = new SourceText(content, path);
    if (IsPinoTestCase(caseRelativePath, content)) {
      return new PreparedCase(caseRelativePath, source, null, null, CompileTimeOutcome: null);
    }

    bool isOutCase = File.Exists(ExpectedPath(caseRelativePath, ".out"));
    bool isRuntimeErrCase = RuntimeErrCases.ContainsKey(caseRelativePath);

    ParseResult parsed = Parser.Parse(source);
    if (isOutCase) {
      Diagnostic[] nonHintParseDiags = [.. parsed.Diagnostics.Where(static d => d.Severity != DiagnosticSeverity.Hint)];
      if (nonHintParseDiags.Length > 0) {
        return new PreparedCase(
            caseRelativePath,
            source,
            null,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                FormatDiagnostics(nonHintParseDiags),
                IsCompileTimeError: true));
      }
    } else {
      Diagnostic[] parseErrors = [.. parsed.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error)];
      if (parseErrors.Length > 0) {
        return new PreparedCase(
            caseRelativePath,
            source,
            null,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                FormatDiagnostics(parseErrors),
                IsCompileTimeError: true));
      }
    }

    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Diagnostic[] compErrors = [.. compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error)];

    if (isOutCase) {
      if (compErrors.Length > 0) {
        return new PreparedCase(
            caseRelativePath,
            source,
            compilation,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                FormatDiagnostics(compErrors),
                IsCompileTimeError: true));
      }

      string? leakedTypeError = FindLeakedInternalType(caseRelativePath, compilation);
      if (leakedTypeError is not null) {
        return new PreparedCase(
            caseRelativePath,
            source,
            compilation,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                leakedTypeError,
                IsBuildFailure: true));
      }
    } else if (isRuntimeErrCase) {
      if (compErrors.Length > 0) {
        return new PreparedCase(
            caseRelativePath,
            source,
            compilation,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                FormatDiagnostics(compErrors),
                IsCompileTimeError: true));
      }
    } else {
      Diagnostic[] checkerErrors = [.. compErrors.Where(static d => d.Code.StartsWith("PN3", StringComparison.Ordinal))];
      if (checkerErrors.Length > 0) {
        return new PreparedCase(
            caseRelativePath,
            source,
            compilation,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                FormatDiagnostics(checkerErrors),
                IsCompileTimeError: true));
      }

      if (compErrors.Length > 0) {
        return new PreparedCase(
            caseRelativePath,
            source,
            compilation,
            null,
            new EngineRun(
                false,
                -1,
                string.Empty,
                string.Empty,
                FormatDiagnostics(compErrors),
                IsCompileTimeError: true));
      }

      return new PreparedCase(
          caseRelativePath,
          source,
          compilation,
          null,
          new EngineRun(
              true,
              0,
              string.Empty,
              string.Empty,
              "Expected compile-time checker error, but compilation succeeded with 0 errors."));
    }

    IrModule ir = IrLowerer.Lower(compilation);
    RcInsertPass.Run(ir);
    IrVerificationResult verification = IrVerifier.Verify(ir, IrVerifyStage.PostRc);
    if (!verification.IsValid) {
      return new PreparedCase(
          caseRelativePath,
          source,
          compilation,
          ir,
          new EngineRun(
              false,
              -1,
              string.Empty,
              string.Empty,
              "IR verification failed:\n" + string.Join("\n", verification.Errors),
              IsBuildFailure: true));
    }

    return new PreparedCase(caseRelativePath, source, compilation, ir, CompileTimeOutcome: null);
  }

  public static EngineRun Run(ConformanceEngine engine, PreparedCase prepared) {
    if (prepared.CompileTimeOutcome is not null) {
      return prepared.CompileTimeOutcome;
    }

    if (IsPinoTestCase(prepared.CaseRelativePath, prepared.Source.Text)) {
      return RunPinoTestCase(engine, prepared);
    }

    return engine switch {
      ConformanceEngine.ReVm => RunReVm(prepared),
      ConformanceEngine.ReC => RunReC(prepared),
      _ => throw new ArgumentOutOfRangeException(nameof(engine)),
    };
  }

  private static readonly Regex s_testDurationRegex = new(@"\(\d+\.\d{2} s\)", RegexOptions.Compiled);

  private static bool IsPinoTestCase(string caseRelativePath, string content) {
    if (!string.Equals(FeatureOf(caseRelativePath), "testing", StringComparison.Ordinal)) {
      return false;
    }

    bool explicitRunner = false;
    foreach (string rawLine in content.Split('\n')) {
      string line = rawLine.Trim();
      if (!line.StartsWith('#')) {
        break;
      }

      if (string.Equals(line, "# test-mode: run", StringComparison.Ordinal)) {
        return false;
      }

      if (string.Equals(line, "# test-runner", StringComparison.Ordinal)) {
        explicitRunner = true;
      }
    }

    if (explicitRunner) {
      return true;
    }

    return !File.Exists(ExpectedPath(caseRelativePath, ".err"));
  }

  private static EngineRun RunPinoTestCase(ConformanceEngine engine, PreparedCase prepared) {
    int expectedExit = 0;
    var extraArgs = new List<string>();
    foreach (string rawLine in prepared.Source.Text.Split('\n')) {
      string line = rawLine.Trim();
      if (!line.StartsWith('#')) {
        break;
      }

      if (line.StartsWith("# test-exit:", StringComparison.Ordinal)) {
        expectedExit = int.Parse(line["# test-exit:".Length..].Trim(), System.Globalization.CultureInfo.InvariantCulture);
      } else if (line.StartsWith("# test-args:", StringComparison.Ordinal)) {
        string raw = line["# test-args:".Length..].Trim();
        extraArgs.AddRange(raw.Split(' ', StringSplitOptions.RemoveEmptyEntries));
      }
    }

    string fullPath = CaseFullPath(prepared.CaseRelativePath);
    string workDir = Path.GetDirectoryName(fullPath)!;
    string fileName = Path.GetFileName(fullPath);

    var args = new List<string> {
      "test",
      "--color",
      "never",
      "--voice",
      "plain",
      engine == ConformanceEngine.ReVm ? "--vm" : "--c",
    };
    args.AddRange(extraArgs);
    args.Add(fileName);

    var stdout = new StringWriter { NewLine = "\n" };
    var stderr = new StringWriter { NewLine = "\n" };
    var env = new CliEnvironment(
        _ => null,
        IsOutputRedirected: true,
        SupportsAnsi: false,
        Notes: new Dictionary<string, string>(),
        WorkingDirectory: workDir);
    int exitCode = CliApp.Run([.. args], TextReader.Null, stdout, stderr, env);

    string normalizedOut = s_testDurationRegex.Replace(
        stdout.ToString().Replace("\r\n", "\n", StringComparison.Ordinal),
        "(<time>)");
    string normalizedErr = stderr.ToString().Replace("\r\n", "\n", StringComparison.Ordinal);

    bool isErrCase = File.Exists(ExpectedPath(prepared.CaseRelativePath, ".err"));
    if (isErrCase) {
      bool matchedExit = exitCode == expectedExit;
      return new EngineRun(
          Succeeded: false,
          ExitCode: exitCode,
          Stdout: normalizedOut,
          Stderr: normalizedErr,
          Message: matchedExit
              ? normalizedOut
              : $"expected exit code {expectedExit} but got {exitCode}\nstdout:\n{normalizedOut}\nstderr:\n{normalizedErr}".TrimEnd(),
          IsBuildFailure: !matchedExit,
          IsCompileTimeError: matchedExit);
    }

    bool ok = exitCode == expectedExit;
    string message = ok
        ? string.Empty
        : $"expected exit code {expectedExit} but got {exitCode}\nstdout:\n{normalizedOut}\nstderr:\n{normalizedErr}".TrimEnd();
    return new EngineRun(ok, exitCode, normalizedOut, normalizedErr, message);
  }

  private static string FormatDiagnostics(IEnumerable<Diagnostic> diagnostics) {
    var sb = new StringBuilder();
    foreach (Diagnostic d in diagnostics) {
      if (sb.Length > 0) {
        sb.Append('\n');
      }

      sb.Append($"{d.Code}: {d.Message}");
      if (!string.IsNullOrWhiteSpace(d.Help)) {
        sb.Append('\n').Append(d.Help);
      }
    }

    return sb.ToString();
  }

  private static string? FindLeakedInternalType(string relativePath, Compilation compilation) {
    foreach (SemanticModel model in compilation.SemanticModels) {
      var stack = new Stack<SyntaxNode>();
      stack.Push(model.Tree.Root);
      while (stack.Count > 0) {
        SyntaxNode current = stack.Pop();
        if (current is ExpressionSyntax expr) {
          TypeSymbol? type = model.GetType(expr);
          if (type is null) {
            return $"{relativePath}: expression {expr.GetType().Name} has no resolved type.";
          }

          if (type is TypeVariableType) {
            return $"{relativePath}: leaked TypeVariableType on {expr.GetType().Name}.";
          }

          if (type is PendingReturnType) {
            return $"{relativePath}: leaked PendingReturnType on {expr.GetType().Name}.";
          }
        }

        foreach (SyntaxElement elem in current.GetChildren()) {
          if (elem.IsNode) {
            stack.Push(elem.AsNode());
          }
        }
      }
    }

    return null;
  }

  private static EngineRun RunReVm(PreparedCase prepared) {
    var host = new BufferedVmHost();
    using var cts = new CancellationTokenSource(Timeout);
    PinoVmResult result;
    try {
      var vm = new PinoVm(prepared.Ir!, host, new PinoVmOptions {
        VerifyRc = true,
        RootSource = prepared.Source,
        CancellationToken = cts.Token,
      });
      result = vm.Run();
    } catch (OperationCanceledException) {
      return new EngineRun(false, -1, host.StdOut, host.StdErr, "timeout", IsBuildFailure: true);
    }

    if (result.RcError is not null) {
      return new EngineRun(
          false,
          result.ExitCode,
          host.StdOut,
          host.StdErr,
          $"shadow-RC error: {result.RcError}",
          IsBuildFailure: true);
    }

    if (result.ExitCode != 0) {
      return new EngineRun(
          false,
          result.ExitCode,
          host.StdOut,
          host.StdErr,
          $"exit code {result.ExitCode}\nstdout:\n{host.StdOut}\nstderr:\n{host.StdErr}".TrimEnd());
    }

    if (result.LeakReport is { IsClean: false } leaky) {
      return new EngineRun(
          false,
          result.ExitCode,
          host.StdOut,
          host.StdErr,
          $"shadow-RC leaks:\n{leaky.Format()}",
          IsBuildFailure: true);
    }

    return new EngineRun(true, 0, host.StdOut, host.StdErr, string.Empty);
  }

  public static bool IsBatchableOutCase(string caseRelativePath) {
    if (!File.Exists(ExpectedPath(caseRelativePath, ".out"))) {
      return false;
    }

    if (string.Equals(FeatureOf(caseRelativePath), "testing", StringComparison.Ordinal)) {
      string content = File.ReadAllText(CaseFullPath(caseRelativePath));
      if (IsPinoTestCase(caseRelativePath, content)) {
        return false;
      }
    }

    return true;
  }

  /// <summary>
  /// Distributes conformance cases across <paramref name="shardCount"/> shards by separating
  /// batchable <c>.out</c> cases, <c>testing/</c> CLI cases, runtime <c>.err</c> cases, and
  /// compile-time <c>.err</c> cases before round-robin assignment so all shards carry equal
  /// executable weight.
  /// </summary>
  public static IReadOnlyList<string>[] PartitionBalancedShards(int shardCount) {
    var shards = new List<string>[shardCount];
    for (int s = 0; s < shardCount; s++) {
      shards[s] = [];
    }

    var batchableOut = new List<string>();
    var pinoTestCases = new List<string>();
    var runtimeErr = new List<string>();
    var compileErr = new List<string>();

    foreach (string casePath in DiscoverCases()) {
      if (string.Equals(FeatureOf(casePath), "testing", StringComparison.Ordinal)
          && IsPinoTestCase(casePath, File.ReadAllText(CaseFullPath(casePath)))) {
        pinoTestCases.Add(casePath);
      } else if (File.Exists(ExpectedPath(casePath, ".out"))) {
        batchableOut.Add(casePath);
      } else if (RuntimeErrCases.ContainsKey(casePath)) {
        runtimeErr.Add(casePath);
      } else {
        compileErr.Add(casePath);
      }
    }

    int cursor = 0;
    DistributeRoundRobin(batchableOut, shards, ref cursor);
    DistributeRoundRobin(pinoTestCases, shards, ref cursor);
    DistributeRoundRobin(runtimeErr, shards, ref cursor);
    DistributeRoundRobin(compileErr, shards, ref cursor);
    return shards;
  }

  private static void DistributeRoundRobin(List<string> bucket, List<string>[] shards, ref int cursor) {
    for (int i = 0; i < bucket.Count; i++) {
      shards[cursor % shards.Length].Add(bucket[i]);
      cursor++;
    }
  }

  public static ConformanceShardBatchState PrepareAndRunShardBatch(
      IReadOnlyList<string> shardCases) {
    var preparedCases = new Dictionary<string, PreparedCase>(StringComparer.Ordinal);
    var batchInputs = new List<BatchCInput>();

    foreach (string casePath in shardCases) {
      if (!IsBatchableOutCase(casePath)) {
        continue;
      }

      KnownFailure? known = FindKnownFailure(ConformanceEngine.ReC, casePath);
      if (known is { IsCrash: true }) {
        continue;
      }

      PreparedCase prepared = PrepareCase(casePath);
      preparedCases[casePath] = prepared;
      if (prepared.CompileTimeOutcome is not null || prepared.Ir is null) {
        continue;
      }

      string entryName = $"pino_case_{batchInputs.Count}_main";
      string cSource = CEmitter.Emit(
          prepared.Ir,
          prepared.Compilation,
          new CEmitOptions(EmitLineDirectives: false, EntryPointName: entryName));
      batchInputs.Add(new BatchCInput(casePath, cSource, entryName));
    }

    BatchCRunResult batchResult = BatchedCRunner.ExecuteBatch(batchInputs, RepoRoot, timeout: TimeSpan.FromSeconds(60));
    return new ConformanceShardBatchState(preparedCases, batchResult);
  }

  public static EngineRun RunReC(PreparedCase prepared) {
    string cSource = CEmitter.Emit(prepared.Ir!, prepared.Compilation);
    return RunSingleCSource(cSource);
  }

  public static EngineRun RunSingleCSource(string cSource) {
    string tempDir = Path.Combine(Path.GetTempPath(), "pino-re-conformance", Guid.NewGuid().ToString("N"));
    try {
      Directory.CreateDirectory(tempDir);
      string exePath = Path.Combine(tempDir, OperatingSystem.IsWindows() ? "pino_re_case.exe" : "pino_re_case");
      IReadOnlyList<string>? precompiled = CCompilerDriver.FindBundledTcc(RepoRoot) is not null
          ? RuntimeObjectCache.GetOrBuildTccObjects(RepoRoot, debugRc: true)
          : null;
      CBuildResult build = CCompilerDriver.Build(new CBuildOptions(
          CSource: cSource,
          OutputExecutablePath: exePath,
          Release: false,
          DebugRc: true,
          RepoRoot: RepoRoot,
          PrecompiledRuntimeObjects: precompiled));
      if (!build.Succeeded) {
        return new EngineRun(
            false,
            -1,
            string.Empty,
            build.Stderr,
            $"TCC compilation failed ({build.CompilerUsed}):\n{build.Stderr}{build.Stdout}".TrimEnd(),
            IsBuildFailure: true);
      }

      CExecResult exec = CCompilerDriver.RunExecutable(
          exePath,
          workingDirectory: tempDir,
          failOnLeak: true,
          closeStdin: true,
          timeout: Timeout);
      if (exec.TimedOut) {
        return new EngineRun(false, -1, exec.Stdout, exec.Stderr, "timeout", IsBuildFailure: true);
      }

      if (exec.ExitCode != 0) {
        return new EngineRun(
            false,
            exec.ExitCode,
            exec.Stdout,
            exec.Stderr,
            $"exit code {exec.ExitCode}\nstdout:\n{exec.Stdout}\nstderr:\n{exec.Stderr}".TrimEnd());
      }

      if (exec.Stderr.Contains("LEAK:", StringComparison.Ordinal)) {
        return new EngineRun(
            false,
            exec.ExitCode,
            exec.Stdout,
            exec.Stderr,
            $"RC leak detected:\n{exec.Stderr}".TrimEnd(),
            IsBuildFailure: true);
      }

      return new EngineRun(true, 0, exec.Stdout, exec.Stderr, string.Empty);
    } finally {
      try {
        Directory.Delete(tempDir, recursive: true);
      } catch (IOException) {
      } catch (UnauthorizedAccessException) {
      }
    }
  }
}
