using System.Collections.Concurrent;

using Pino.Compiler.CodeGen.C;

namespace Pino.Compiler.Tests.CodeGen;

/// <summary>
/// Thread-safe, cross-process-safe, content-addressed cache for precompiled <c>runtime-re/*.o</c>
/// objects (TCC and GCC/Clang) and standalone C test harnesses, plus a process-wide GCC gate
/// (<see cref="RunWithGccGate{T}"/>) to cap concurrent <c>cc1</c> peak memory.
/// </summary>
public static class RuntimeObjectCache {
  private static readonly ConcurrentDictionary<string, SemaphoreSlim> s_keyLocks = new(StringComparer.Ordinal);
  private static readonly SemaphoreSlim s_gccGate = new(1, 1);

  public static string CacheRootDirectory => Path.Combine(Path.GetTempPath(), "pino-rt-cache");

  /// <summary>
  /// Serializes GCC/Clang test invocations across parallel xUnit collections to cap peak
  /// <c>cc1</c> working set on memory-constrained hosts.
  /// </summary>
  public static T RunWithGccGate<T>(Func<T> action) {
    ArgumentNullException.ThrowIfNull(action);
    s_gccGate.Wait();
    try {
      return action();
    } finally {
      s_gccGate.Release();
    }
  }

  /// <inheritdoc cref="RunWithGccGate{T}"/>
  public static void RunWithGccGate(Action action) {
    ArgumentNullException.ThrowIfNull(action);
    s_gccGate.Wait();
    try {
      action();
    } finally {
      s_gccGate.Release();
    }
  }

  /// <summary>
  /// Computes a deterministic SHA-256 cache key over compiler identity (path, file size,
  /// UTC last-write ticks), compiler flags, selected runtime files, and optional extra inputs.
  /// </summary>
  public static string ComputeCacheKey(
      string compilerPath,
      IReadOnlyList<string> compilerFlags,
      string runtimeReDir,
      IReadOnlyList<(string Name, byte[] Content)>? extraInputs = null,
      CBuildFeatures features = CBuildFeatures.None) =>
      CCompilerDriver.ComputeCacheKey(compilerPath, compilerFlags, runtimeReDir, extraInputs, features);

  /// <summary>
  /// Returns cached <c>runtime-re/*.o</c> object paths compiled with TCC, building them once
  /// per content-addressed cache key. Returns an empty list if TCC is unavailable on this host
  /// (so callers using <see cref="CBuildOptions.PrecompiledRuntimeObjects"/> fall back cleanly
  /// to the system compiler).
  /// </summary>
  public static IReadOnlyList<string> GetOrBuildTccObjects(string repoRoot, bool debugRc, bool stats = false,
      CBuildFeatures features = CBuildFeatures.None) {
    string? bundledTcc = CCompilerDriver.FindBundledTcc(repoRoot);
    string? tcc = bundledTcc ?? CCompilerDriver.FindOnPath("tcc");
    if (tcc is null) {
      return [];
    }

    bool isBundled = bundledTcc is not null;
    string runtimeReDir = Path.Combine(repoRoot, "runtime-re");

    List<string> flags = [];
    if (isBundled && !OperatingSystem.IsWindows()) {
      string? tccDir = Path.GetDirectoryName(tcc);
      if (!string.IsNullOrEmpty(tccDir)) {
        flags.Add($"-B{tccDir}");
      }
    }

    if (debugRc) {
      flags.Add("-DPINO_DEBUG_RC");
    }

    if (stats) {
      flags.Add("-DPINO_STATS");
    }

    return CCompilerDriver.BuildRuntimeObjects(tcc, repoRoot, runtimeReDir, flags, CacheRootDirectory, "tcc-",
        features: features);
  }

  /// <summary>
  /// Returns cached <c>runtime-re/*.o</c> object paths compiled with GCC/Clang under strict C99
  /// warning flags (<c>-std=c99 -pedantic-errors -Wall -Wextra -Werror</c>). On a cache miss,
  /// compiles the selected runtime sources in parallel inside <see cref="RunWithGccGate{T}"/>.
  /// </summary>
  public static IReadOnlyList<string> GetOrBuildGccObjects(
      string repoRoot,
      string ccPath,
      string optFlag,
      bool debugRc,
      bool stats = false,
      CBuildFeatures features = CBuildFeatures.None) {
    ArgumentException.ThrowIfNullOrWhiteSpace(repoRoot);
    ArgumentException.ThrowIfNullOrWhiteSpace(ccPath);

    string runtimeReDir = Path.Combine(repoRoot, "runtime-re");
    List<string> flags = ["-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror"];
    if (!string.IsNullOrWhiteSpace(optFlag)) {
      flags.Add(optFlag);
    }

    if (debugRc) {
      flags.Add("-DPINO_DEBUG_RC");
    }

    if (stats) {
      flags.Add("-DPINO_STATS");
    }

    return CCompilerDriver.BuildRuntimeObjects(ccPath, repoRoot, runtimeReDir, flags, CacheRootDirectory, "gcc-",
        (missing, compile) => RunWithGccGate(() => Parallel.ForEach(missing, compile)), features);
  }

  /// <summary>
  /// Generic content-addressed atomic cache for standalone native test harnesses (such as
  /// <c>re_harness.exe</c>).
  /// </summary>
  public static string GetOrBuildCachedExecutable(string cacheTag, string contentKey, Action<string> buildToPath) {
    ArgumentException.ThrowIfNullOrWhiteSpace(cacheTag);
    ArgumentException.ThrowIfNullOrWhiteSpace(contentKey);
    ArgumentNullException.ThrowIfNull(buildToPath);

    string ext = OperatingSystem.IsWindows() ? ".exe" : string.Empty;
    string cacheDir = Path.Combine(CacheRootDirectory, $"{cacheTag}-{contentKey}");
    string targetExe = Path.Combine(cacheDir, cacheTag + ext);

    if (CCompilerDriver.IsValidFile(targetExe)) {
      return targetExe;
    }

    SemaphoreSlim keyLock = s_keyLocks.GetOrAdd(cacheDir, static _ => new SemaphoreSlim(1, 1));
    keyLock.Wait();
    try {
      if (CCompilerDriver.IsValidFile(targetExe)) {
        return targetExe;
      }

      Directory.CreateDirectory(cacheDir);
      string tempExe = Path.Combine(cacheDir, $"{cacheTag}.{Guid.NewGuid():N}.tmp{ext}");
      try {
        buildToPath(tempExe);
        if (!CCompilerDriver.IsValidFile(tempExe)) {
          throw new InvalidOperationException($"Cached executable builder for '{cacheTag}' did not produce '{tempExe}'.");
        }

        CCompilerDriver.AtomicMoveWithRetry(tempExe, targetExe);
        return targetExe;
      } catch {
        CCompilerDriver.TryDeleteFile(tempExe);
        throw;
      }
    } finally {
      keyLock.Release();
    }
  }
}
