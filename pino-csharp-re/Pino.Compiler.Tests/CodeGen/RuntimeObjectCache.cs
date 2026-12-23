using System.Collections.Concurrent;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;

using Pino.Compiler.CodeGen.C;

namespace Pino.Compiler.Tests.CodeGen;

/// <summary>
/// Thread-safe, cross-process-safe, content-addressed cache for precompiled <c>runtime-re/*.o</c>
/// objects (TCC and GCC/Clang) and standalone C test harnesses, plus a process-wide GCC gate
/// (<see cref="RunWithGccGate{T}"/>) to cap concurrent <c>cc1</c> peak memory.
/// </summary>
public static class RuntimeObjectCache {
  private static readonly string[] s_runtimeReSources = [
    "pino_alloc.c",
    "pino_str.c",
    "pino_io.c",
    "pino_regex.c",
  ];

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
  /// UTC last-write ticks), compiler flags, every <c>runtime-re/*.{c,h}</c> filename + bytes
  /// in sorted order, and any optional extra inputs.
  /// </summary>
  public static string ComputeCacheKey(
      string compilerPath,
      IReadOnlyList<string> compilerFlags,
      string runtimeReDir,
      IReadOnlyList<(string Name, byte[] Content)>? extraInputs = null) {
    ArgumentException.ThrowIfNullOrWhiteSpace(compilerPath);
    ArgumentNullException.ThrowIfNull(compilerFlags);
    ArgumentException.ThrowIfNullOrWhiteSpace(runtimeReDir);

    using var hasher = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);

    string fullCompilerPath = Path.GetFullPath(compilerPath);
    AppendString(hasher, "compiler");
    AppendString(hasher, fullCompilerPath);

    var compilerInfo = new FileInfo(fullCompilerPath);
    if (compilerInfo.Exists) {
      AppendString(hasher, compilerInfo.Length.ToString(CultureInfo.InvariantCulture));
      AppendString(hasher, compilerInfo.LastWriteTimeUtc.Ticks.ToString(CultureInfo.InvariantCulture));
    } else {
      AppendString(hasher, "missing");
    }

    AppendString(hasher, "flags");
    foreach (string flag in compilerFlags) {
      AppendString(hasher, flag);
    }

    AppendString(hasher, "runtime-re");
    string[] runtimeFiles = [.. Directory.EnumerateFiles(runtimeReDir)
        .Where(static f => f.EndsWith(".c", StringComparison.Ordinal) || f.EndsWith(".h", StringComparison.Ordinal))
        .OrderBy(static f => Path.GetFileName(f), StringComparer.Ordinal)];

    foreach (string file in runtimeFiles) {
      AppendString(hasher, Path.GetFileName(file));
      AppendBytes(hasher, File.ReadAllBytes(file));
    }

    if (extraInputs is { Count: > 0 }) {
      AppendString(hasher, "extra");
      foreach ((string name, byte[] content) in extraInputs.OrderBy(static e => e.Name, StringComparer.Ordinal)) {
        AppendString(hasher, name);
        AppendBytes(hasher, content);
      }
    }

    return Convert.ToHexStringLower(hasher.GetHashAndReset());
  }

  /// <summary>
  /// Returns cached <c>runtime-re/*.o</c> object paths compiled with TCC, building them once
  /// per content-addressed cache key. Returns an empty list if TCC is unavailable on this host
  /// (so callers using <see cref="CBuildOptions.PrecompiledRuntimeObjects"/> fall back cleanly
  /// to the system compiler).
  /// </summary>
  public static IReadOnlyList<string> GetOrBuildTccObjects(string repoRoot, bool debugRc, bool stats = false) {
    string? bundledTcc = CCompilerDriver.FindBundledTcc(repoRoot);
    string? tcc = bundledTcc ?? CCompilerDriver.FindOnPath("tcc");
    if (tcc is null) {
      return [];
    }

    bool isBundled = bundledTcc is not null;
    string runtimeReDir = Path.Combine(repoRoot, "runtime-re");

    List<string> flags = ["tcc"];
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

    flags.Add("-c");

    string key = ComputeCacheKey(tcc, flags, runtimeReDir);
    string cacheDir = Path.Combine(CacheRootDirectory, "tcc-" + key);
    string[] targetObjects = [.. s_runtimeReSources.Select(src => Path.Combine(cacheDir, Path.ChangeExtension(src, ".o")))];

    if (AllValidFiles(targetObjects)) {
      return targetObjects;
    }

    SemaphoreSlim keyLock = s_keyLocks.GetOrAdd(cacheDir, static _ => new SemaphoreSlim(1, 1));
    keyLock.Wait();
    try {
      if (AllValidFiles(targetObjects)) {
        return targetObjects;
      }

      Directory.CreateDirectory(cacheDir);
      for (int i = 0; i < s_runtimeReSources.Length; i++) {
        if (IsValidFile(targetObjects[i])) {
          continue;
        }

        string srcPath = Path.Combine(runtimeReDir, s_runtimeReSources[i]);
        string tempObj = Path.Combine(cacheDir, $"{Path.GetFileNameWithoutExtension(s_runtimeReSources[i])}.{Guid.NewGuid():N}.tmp.o");
        try {
          List<string> args = [];
          if (isBundled && !OperatingSystem.IsWindows()) {
            string? tccDir = Path.GetDirectoryName(tcc);
            if (!string.IsNullOrEmpty(tccDir)) {
              args.Add($"-B{tccDir}");
            }
          }

          if (debugRc) {
            args.Add("-DPINO_DEBUG_RC");
          }

          if (stats) {
            args.Add("-DPINO_STATS");
          }

          args.Add($"-I{runtimeReDir}");
          args.Add("-c");
          args.Add(srcPath);
          args.Add("-o");
          args.Add(tempObj);

          CExecResult res = CCompilerDriver.RunProcess(tcc, args, repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(1));
          if (res.TimedOut || res.ExitCode != 0) {
            throw new InvalidOperationException(
                $"TCC failed to compile '{s_runtimeReSources[i]}' (exit {res.ExitCode}):\n{res.Stderr}\n{res.Stdout}");
          }

          AtomicMoveWithRetry(tempObj, targetObjects[i]);
        } catch {
          TryDeleteFile(tempObj);
          throw;
        }
      }

      return targetObjects;
    } finally {
      keyLock.Release();
    }
  }

  /// <summary>
  /// Returns cached <c>runtime-re/*.o</c> object paths compiled with GCC/Clang under strict C99
  /// warning flags (<c>-std=c99 -pedantic-errors -Wall -Wextra -Werror</c>). On a cache miss,
  /// compiles the 4 runtime sources in parallel inside <see cref="RunWithGccGate{T}"/>.
  /// </summary>
  public static IReadOnlyList<string> GetOrBuildGccObjects(
      string repoRoot,
      string ccPath,
      string optFlag,
      bool debugRc,
      bool stats = false) {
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

    flags.Add("-c");

    string key = ComputeCacheKey(ccPath, flags, runtimeReDir);
    string cacheDir = Path.Combine(CacheRootDirectory, "gcc-" + key);
    string[] targetObjects = [.. s_runtimeReSources.Select(src => Path.Combine(cacheDir, Path.ChangeExtension(src, ".o")))];

    if (AllValidFiles(targetObjects)) {
      return targetObjects;
    }

    SemaphoreSlim keyLock = s_keyLocks.GetOrAdd(cacheDir, static _ => new SemaphoreSlim(1, 1));
    keyLock.Wait();
    try {
      if (AllValidFiles(targetObjects)) {
        return targetObjects;
      }

      Directory.CreateDirectory(cacheDir);

      RunWithGccGate(() => {
        int[] missingIndices = [.. Enumerable.Range(0, s_runtimeReSources.Length).Where(i => !IsValidFile(targetObjects[i]))];
        if (missingIndices.Length == 0) {
          return;
        }

        Parallel.ForEach(
            missingIndices,
            new ParallelOptions { MaxDegreeOfParallelism = Math.Min(4, missingIndices.Length) },
            i => {
              string srcName = s_runtimeReSources[i];
              string srcPath = Path.Combine(runtimeReDir, srcName);
              string tempObj = Path.Combine(cacheDir, $"{Path.GetFileNameWithoutExtension(srcName)}.{Guid.NewGuid():N}.tmp.o");
              try {
                List<string> args = ["-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror"];
                if (!string.IsNullOrWhiteSpace(optFlag)) {
                  args.Add(optFlag);
                }

                if (debugRc) {
                  args.Add("-DPINO_DEBUG_RC");
                }

                if (stats) {
                  args.Add("-DPINO_STATS");
                }

                args.Add($"-I{runtimeReDir}");
                args.Add("-c");
                args.Add(srcPath);
                args.Add("-o");
                args.Add(tempObj);

                CExecResult res = CCompilerDriver.RunProcess(ccPath, args, repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(2));
                if (res.TimedOut || res.ExitCode != 0) {
                  throw new InvalidOperationException(
                      $"C compiler '{ccPath}' failed to compile '{srcName}' (exit {res.ExitCode}):\n{res.Stderr}\n{res.Stdout}");
                }

                AtomicMoveWithRetry(tempObj, targetObjects[i]);
              } catch {
                TryDeleteFile(tempObj);
                throw;
              }
            });
      });

      return targetObjects;
    } finally {
      keyLock.Release();
    }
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

    if (IsValidFile(targetExe)) {
      return targetExe;
    }

    SemaphoreSlim keyLock = s_keyLocks.GetOrAdd(cacheDir, static _ => new SemaphoreSlim(1, 1));
    keyLock.Wait();
    try {
      if (IsValidFile(targetExe)) {
        return targetExe;
      }

      Directory.CreateDirectory(cacheDir);
      string tempExe = Path.Combine(cacheDir, $"{cacheTag}.{Guid.NewGuid():N}.tmp{ext}");
      try {
        buildToPath(tempExe);
        if (!IsValidFile(tempExe)) {
          throw new InvalidOperationException($"Cached executable builder for '{cacheTag}' did not produce '{tempExe}'.");
        }

        AtomicMoveWithRetry(tempExe, targetExe);
        return targetExe;
      } catch {
        TryDeleteFile(tempExe);
        throw;
      }
    } finally {
      keyLock.Release();
    }
  }

  private static bool AllValidFiles(string[] paths) {
    foreach (string p in paths) {
      if (!IsValidFile(p)) {
        return false;
      }
    }

    return true;
  }

  private static bool IsValidFile(string path) {
    var info = new FileInfo(path);
    return info.Exists && info.Length > 0;
  }

  private static void AtomicMoveWithRetry(string tempPath, string targetPath) {
    const int MaxAttempts = 8;
    for (int attempt = 1; attempt <= MaxAttempts; attempt++) {
      try {
        File.Move(tempPath, targetPath, overwrite: true);
        return;
      } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
        if (IsValidFile(targetPath)) {
          // Another process or worktree published the identical content-addressed file.
          TryDeleteFile(tempPath);
          return;
        }

        if (attempt == MaxAttempts) {
          throw;
        }

        Thread.Sleep(25 * attempt);
      }
    }
  }

  private static void TryDeleteFile(string path) {
    try {
      if (File.Exists(path)) {
        File.Delete(path);
      }
    } catch (IOException) {
    } catch (UnauthorizedAccessException) {
    }
  }

  private static void AppendString(IncrementalHash hasher, string value) {
    byte[] bytes = Encoding.UTF8.GetBytes(value);
    AppendBytes(hasher, bytes);
  }

  private static void AppendBytes(IncrementalHash hasher, byte[] bytes) {
    byte[] lenPrefix = BitConverter.GetBytes(bytes.Length);
    hasher.AppendData(lenPrefix);
    hasher.AppendData(bytes);
  }
}
