using System.Collections.Concurrent;
using System.Globalization;
using System.Security.Cryptography;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace Pino.Compiler.CodeGen.C;

public enum COptLevel { Low, Medium, High }

public sealed record CBuildOptions(
    string CSource,
    string OutputExecutablePath,
    bool Release = false,
    bool DebugRc = false,
    string? EmitCPath = null,
    string? RepoRoot = null,
    string? ExecutableDirectory = null,
    string? WorkingDirectory = null,
    string? PathOverride = null,
    OSPlatform? TargetPlatform = null,
    bool Stats = false,
    IReadOnlyList<string>? PrecompiledRuntimeObjects = null,
    COptLevel? OptLevel = null,
    bool UseRuntimeCache = true,
    string? RuntimeCacheDirectory = null);

public sealed record CBuildResult(
    bool Succeeded,
    string CompilerUsed,
    string OutputPath,
    string? EmittedCPath,
    string Stdout,
    string Stderr,
    TimeSpan CompileElapsed,
    bool IsUserFacingError = false);

public sealed record CExecResult(
    int ExitCode,
    string Stdout,
    string Stderr,
    bool TimedOut = false);

/// <summary>
/// Compiles generated C99 + <c>runtime-re/*.c</c> via bundled TCC (dev),
/// falling back to the system C compiler (<c>cc</c>, <c>clang</c>, <c>gcc</c>) when no bundled TCC
/// exists, or GCC/Clang (<c>--release</c>), and runs compiled binaries.
/// </summary>
public static class CCompilerDriver {
  private static readonly string[] s_runtimeReSources = [
    "pino_alloc.c",
    "pino_str.c",
    "pino_io.c",
    "pino_regex.c",
  ];

  public static bool HasRuntimeLayout(string? directory) =>
      !string.IsNullOrWhiteSpace(directory)
      && File.Exists(Path.Combine(directory, "runtime-re", "pino_rt.h"))
      && File.Exists(Path.Combine(directory, "runtime-re", "pino_regex.c"));

  public static string? GetDefaultExecutableDirectory() {
    string? processPath = Environment.ProcessPath;
    if (!string.IsNullOrWhiteSpace(processPath)) {
      string? processDir = Path.GetDirectoryName(Path.GetFullPath(processPath));
      if (!string.IsNullOrWhiteSpace(processDir)) {
        return processDir;
      }
    }

    return AppContext.BaseDirectory;
  }

  public static string FindRepositoryRoot(string? startDirectory = null, string? executableDirectory = null) {
    // 1. Installed layout: the folder of the running pino executable wins whenever it holds
    //    runtime-re/pino_rt.h and runtime-re/pino_regex.c, regardless of the current working directory.
    string? exeDir = executableDirectory ?? GetDefaultExecutableDirectory();
    if (!string.IsNullOrWhiteSpace(exeDir)) {
      string fullExeDir = Path.GetFullPath(exeDir);
      if (HasRuntimeLayout(fullExeDir)) {
        return fullExeDir;
      }
    }

    // 2. Development layout: walk up from the start/current directory, then from the
    //    executable/AppContext base directory.
    string?[] seeds = startDirectory is not null
        ? [startDirectory, Environment.CurrentDirectory, exeDir, AppContext.BaseDirectory]
        : [Environment.CurrentDirectory, exeDir, AppContext.BaseDirectory];

    foreach (string? seed in seeds) {
      if (string.IsNullOrWhiteSpace(seed)) {
        continue;
      }

      for (DirectoryInfo? dir = new(Path.GetFullPath(seed)); dir is not null; dir = dir.Parent) {
        if (HasRuntimeLayout(dir.FullName)) {
          return dir.FullName;
        }
      }
    }

    throw new DirectoryNotFoundException(
        "Could not locate the Pino runtime directory (runtime-re/pino_rt.h and runtime-re/pino_regex.c).");
  }

  public static string? FindBundledTcc(string repoRoot, OSPlatform? platform = null) {
    OSPlatform os = platform ?? CurrentPlatform();
    if (os != OSPlatform.Windows) {
      return null;
    }

    string bundled = Path.Combine(repoRoot, "tooling", "tcc", "tcc.exe");
    return File.Exists(bundled) ? bundled : null;
  }

  public static string? FindTcc(string repoRoot, string? pathOverride = null, OSPlatform? platform = null) =>
      FindBundledTcc(repoRoot, platform) ?? FindOnPath("tcc", pathOverride, platform);

  public static string? FindSystemCompiler(string? pathOverride = null, OSPlatform? platform = null) =>
      FindOnPath("cc", pathOverride, platform)
      ?? FindOnPath("clang", pathOverride, platform)
      ?? FindOnPath("gcc", pathOverride, platform);

  public static string? FindReleaseCompiler(string? pathOverride = null, OSPlatform? platform = null) =>
      FindOnPath("gcc", pathOverride, platform)
      ?? FindOnPath("clang", pathOverride, platform)
      ?? FindOnPath("cc", pathOverride, platform);

  public static string? FindOnPath(string toolName, string? pathOverride = null, OSPlatform? platform = null) {
    OSPlatform os = platform ?? CurrentPlatform();
    string[] extensions = os == OSPlatform.Windows ? [".exe", ".cmd", ".bat"] : [string.Empty];
    string path = pathOverride ?? Environment.GetEnvironmentVariable("PATH") ?? string.Empty;
    foreach (string dir in path.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries)) {
      foreach (string ext in extensions) {
        string candidate = Path.Combine(dir, toolName + ext);
        if (File.Exists(candidate)) {
          return candidate;
        }
      }
    }

    return null;
  }

  public static string FormatMissingCompilerMessage(OSPlatform? platform = null) {
    OSPlatform os = platform ?? CurrentPlatform();
    if (os == OSPlatform.OSX) {
      return "pino: --c needs a C compiler. Install Apple's command line tools with: xcode-select --install";
    }

    if (os == OSPlatform.Windows) {
      return "pino: --c needs TinyCC, which should come with Pino. Reinstall Pino, or put gcc or clang on your PATH.";
    }

    return "pino: --c needs a C compiler and the C library headers (for example: sudo apt install build-essential).";
  }

  public static string FormatMissingLinuxHeadersMessage() =>
      "pino: --c needs the C library headers (for example: sudo apt install libc6-dev, or glibc-devel on Fedora).";

  public static bool LooksLikeMissingLinuxLibcHeaders(string stderr) {
    if (string.IsNullOrWhiteSpace(stderr)) {
      return false;
    }

    return stderr.Contains("crt1.o", StringComparison.Ordinal)
        || stderr.Contains("crti.o", StringComparison.Ordinal)
        || stderr.Contains("crtn.o", StringComparison.Ordinal)
        || stderr.Contains("include file 'stdio.h' not found", StringComparison.Ordinal)
        || stderr.Contains("include file 'stdlib.h' not found", StringComparison.Ordinal)
        || stderr.Contains("include file 'stdint.h' not found", StringComparison.Ordinal)
        || stderr.Contains("stdio.h: No such file or directory", StringComparison.Ordinal)
        || stderr.Contains("'stdio.h' file not found", StringComparison.Ordinal);
  }

  private static OSPlatform CurrentPlatform() =>
      OperatingSystem.IsWindows()
          ? OSPlatform.Windows
          : OperatingSystem.IsMacOS()
              ? OSPlatform.OSX
              : OSPlatform.Linux;

  public static CBuildResult Build(CBuildOptions options) {
    ArgumentNullException.ThrowIfNull(options);
    OSPlatform targetPlatform = options.TargetPlatform ?? CurrentPlatform();
    string repoRoot = options.RepoRoot ?? FindRepositoryRoot(options.WorkingDirectory, options.ExecutableDirectory);
    string runtimeReDir = Path.Combine(repoRoot, "runtime-re");

    string? tempDir = null;
    string cFilePath;
    if (!string.IsNullOrWhiteSpace(options.EmitCPath)) {
      cFilePath = Path.GetFullPath(options.EmitCPath);
      string? cParent = Path.GetDirectoryName(cFilePath);
      if (!string.IsNullOrEmpty(cParent)) {
        Directory.CreateDirectory(cParent);
      }
    } else {
      tempDir = Path.Combine(Path.GetTempPath(), "pino-build-" + Guid.NewGuid().ToString("N"));
      Directory.CreateDirectory(tempDir);
      cFilePath = Path.Combine(tempDir, "pino_program.c");
    }

    string outExe = Path.GetFullPath(options.OutputExecutablePath);
    string? outParent = Path.GetDirectoryName(outExe);
    if (!string.IsNullOrEmpty(outParent)) {
      Directory.CreateDirectory(outParent);
    }

    try {
      // Always emit BOM-less UTF-8 (TCC 0.9.27 rejects a UTF-8 BOM).
      File.WriteAllText(cFilePath, options.CSource, CEmitter.Utf8NoBom);

      var sw = Stopwatch.StartNew();
      COptLevel level = options.OptLevel ?? (options.Release ? COptLevel.High : COptLevel.Low);
      string? tcc = level == COptLevel.Low ? FindBundledTcc(repoRoot, targetPlatform) : null;
      string? cc = level == COptLevel.Low
          ? tcc ?? FindSystemCompiler(options.PathOverride, targetPlatform)
          : FindReleaseCompiler(options.PathOverride, targetPlatform);
      if (cc is null && level == COptLevel.Low) {
        cc = tcc = FindOnPath("tcc", options.PathOverride, targetPlatform);
      }

      if (cc is null) {
        return new CBuildResult(false, level == COptLevel.Low ? "none" : "gcc/clang",
            outExe, options.EmitCPath, string.Empty, FormatMissingCompilerMessage(targetPlatform),
            sw.Elapsed, IsUserFacingError: true);
      }

      var flags = CompilerFlags(level, options.DebugRc, options.Stats, tcc is not null);
      var objects = options.PrecompiledRuntimeObjects;
      if (objects is null && options.UseRuntimeCache && level != COptLevel.High) {
        objects = TryCacheRuntime(cc, repoRoot, runtimeReDir, flags, options.RuntimeCacheDirectory);
      }

      CExecResult Compile(IReadOnlyList<string>? runtimeObjects) {
        var args = tcc is null
            ? BuildSystemCompilerArgs(cFilePath, runtimeReDir, outExe, level, options.DebugRc, options.Stats, runtimeObjects)
            : BuildLinkArgs(flags, cFilePath, runtimeReDir, outExe, runtimeObjects, linkMath: targetPlatform != OSPlatform.Windows);
        return RunProcess(cc, args, repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(tcc is null ? 2 : 1));
      }

      CExecResult res = Compile(objects);
      if (res.ExitCode != 0 && objects is not null && options.PrecompiledRuntimeObjects is null) {
        // A cached object may have disappeared or become unreadable before linking.
        res = Compile(null);
      }

      return FinishCompileResult(res, cc, outExe, options.EmitCPath, sw.Elapsed, targetPlatform);
    } finally {
      if (tempDir is not null) {
        try {
          Directory.Delete(tempDir, recursive: true);
        } catch (IOException) {
        } catch (UnauthorizedAccessException) {
        }
      }
    }
  }

  internal static List<string> BuildSystemCompilerArgs(
      string cFilePath,
      string runtimeReDir,
      string outExe,
      COptLevel level,
      bool debugRc,
      bool stats = false,
      IReadOnlyList<string>? precompiledRuntimeObjects = null) =>
      BuildLinkArgs(CompilerFlags(level, debugRc, stats, false), cFilePath, runtimeReDir, outExe,
          precompiledRuntimeObjects, linkMath: true);

  private static List<string> CompilerFlags(COptLevel level, bool debugRc, bool stats, bool tcc) {
    List<string> flags = tcc ? [] : level switch {
      COptLevel.Low => ["-O0", "-std=c99"],
      COptLevel.Medium => ["-O2", "-std=c99"],
      COptLevel.High => ["-O3", "-flto", "-std=c99"],
      _ => throw new ArgumentOutOfRangeException(nameof(level)),
    };
    if (debugRc) {
      flags.Add("-DPINO_DEBUG_RC");
    }

    if (stats) {
      flags.Add("-DPINO_STATS");
    }

    return flags;
  }

  private static List<string> BuildLinkArgs(
      List<string> flags, string source, string runtimeDir, string output,
      IReadOnlyList<string>? objects, bool linkMath) {
    List<string> args = [.. flags, $"-I{runtimeDir}", source];
    args.AddRange(objects is { Count: > 0 } ? objects : s_runtimeReSources.Select(src => Path.Combine(runtimeDir, src)));
    if (linkMath) {
      args.Add("-lm");
    }

    args.Add("-o");
    args.Add(output);
    return args;
  }

  private static readonly ConcurrentDictionary<string, SemaphoreSlim> s_cacheLocks = new();

  private static string DefaultCacheDirectory() {
    string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    return string.IsNullOrEmpty(home)
        ? Path.Combine(Path.GetTempPath(), "pino-rt-cache")
        : Path.Combine(home, ".pino", "cache", "rt");
  }

  private static string[]? TryCacheRuntime(
      string compiler, string repoRoot, string runtimeDir, List<string> flags, string? cacheRoot) {
    try {
      return BuildRuntimeObjects(compiler, repoRoot, runtimeDir, flags, cacheRoot ?? DefaultCacheDirectory());
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException
        or NotSupportedException or System.ComponentModel.Win32Exception or InvalidOperationException) {
      return null;
    }
  }

  internal static string[] BuildRuntimeObjects(
      string compiler, string repoRoot, string runtimeDir, IReadOnlyList<string> flags, string cacheRoot,
      string prefix = "", Action<int[], Action<int>>? schedule = null) {
    string key = ComputeCacheKey(compiler, flags, runtimeDir);
    string dir = Path.Combine(Path.GetFullPath(cacheRoot), prefix + key);
    string[] objects = [.. s_runtimeReSources.Select(src => Path.Combine(dir, Path.ChangeExtension(src, ".o")))];
    if (objects.All(IsValidFile)) {
      return objects;
    }

    var gate = s_cacheLocks.GetOrAdd(dir, static _ => new SemaphoreSlim(1, 1));
    gate.Wait();
    try {
      Directory.CreateDirectory(dir);
      int[] missing = [.. Enumerable.Range(0, objects.Length).Where(i => !IsValidFile(objects[i]))];
      if (schedule is null) {
        Array.ForEach(missing, Compile);
      } else if (missing.Length > 0) {
        schedule(missing, Compile);
      }
      return objects;
    } finally {
      gate.Release();
    }

    void Compile(int i) {
      string source = Path.Combine(runtimeDir, s_runtimeReSources[i]);
      string temp = Path.Combine(dir, $"{Guid.NewGuid():N}.tmp.o");
      try {
        var result = RunProcess(compiler, [.. flags, $"-I{runtimeDir}", "-c", source, "-o", temp],
            repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(2));
        if (result.TimedOut || result.ExitCode != 0 || !IsValidFile(temp)) {
          throw new InvalidOperationException(
              $"{compiler} failed to compile '{source}' (exit {result.ExitCode}):\n{result.Stderr}\n{result.Stdout}");
        }
        AtomicMoveWithRetry(temp, objects[i]);
      } finally {
        TryDeleteFile(temp);
      }
    }
  }

  internal static string ComputeCacheKey(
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
    AppendString(hasher, compilerFlags.Count.ToString(CultureInfo.InvariantCulture));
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

  internal static bool IsValidFile(string path) {
    var info = new FileInfo(path);
    return info.Exists && info.Length > 0;
  }

  internal static void AtomicMoveWithRetry(string tempPath, string targetPath) {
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

  internal static void TryDeleteFile(string path) {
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

  private static CBuildResult FinishCompileResult(
      CExecResult res,
      string compilerUsed,
      string outExe,
      string? emitCPath,
      TimeSpan elapsed,
      OSPlatform targetPlatform) {
    bool succeeded = !res.TimedOut && res.ExitCode == 0;
    if (!succeeded && targetPlatform == OSPlatform.Linux && LooksLikeMissingLinuxLibcHeaders(res.Stderr)) {
      string detail = res.Stderr.Trim();
      string message = string.IsNullOrEmpty(detail)
          ? FormatMissingLinuxHeadersMessage()
          : FormatMissingLinuxHeadersMessage() + "\n" + detail;
      return new CBuildResult(
          Succeeded: false,
          CompilerUsed: compilerUsed,
          OutputPath: outExe,
          EmittedCPath: emitCPath,
          Stdout: res.Stdout,
          Stderr: message,
          CompileElapsed: elapsed,
          IsUserFacingError: true);
    }

    return new CBuildResult(
        Succeeded: succeeded,
        CompilerUsed: compilerUsed,
        OutputPath: outExe,
        EmittedCPath: emitCPath,
        Stdout: res.Stdout,
        Stderr: res.Stderr,
        CompileElapsed: elapsed);
  }

  public static CExecResult RunExecutable(
      string executablePath,
      string? workingDirectory = null,
      bool failOnLeak = false,
      bool closeStdin = false,
      TimeSpan? timeout = null) {
    return RunProcess(
        executablePath,
        [],
        workingDirectory ?? Environment.CurrentDirectory,
        failOnLeak: failOnLeak,
        closeStdin: closeStdin,
        timeout: timeout ?? TimeSpan.FromSeconds(30));
  }

  public static CExecResult RunProcess(
      string fileName,
      IReadOnlyList<string> args,
      string workingDirectory,
      bool failOnLeak = false,
      bool closeStdin = false,
      TimeSpan? timeout = null) {
    var startInfo = new ProcessStartInfo(fileName) {
      WorkingDirectory = workingDirectory,
      RedirectStandardOutput = true,
      RedirectStandardError = true,
      RedirectStandardInput = closeStdin,
      StandardOutputEncoding = CEmitter.Utf8NoBom,
      StandardErrorEncoding = CEmitter.Utf8NoBom,
      UseShellExecute = false,
      CreateNoWindow = true,
    };

    foreach (string arg in args) {
      startInfo.ArgumentList.Add(arg);
    }

    if (failOnLeak) {
      startInfo.Environment["PINO_FAIL_ON_LEAK"] = "1";
    }

    using Process process = Process.Start(startInfo)
        ?? throw new InvalidOperationException($"Could not start '{fileName}'.");
    if (closeStdin) {
      process.StandardInput.Close();
    }

    Task<string> stdoutTask = process.StandardOutput.ReadToEndAsync();
    Task<string> stderrTask = process.StandardError.ReadToEndAsync();

    TimeSpan effectiveTimeout = timeout ?? TimeSpan.FromSeconds(30);
    if (!process.WaitForExit((int) effectiveTimeout.TotalMilliseconds)) {
      try {
        process.Kill(entireProcessTree: true);
      } catch (InvalidOperationException) {
      }

      process.WaitForExit();
      return new CExecResult(-1, string.Empty, "Process timed out.", TimedOut: true);
    }

    process.WaitForExit();
    return new CExecResult(
        process.ExitCode,
        stdoutTask.GetAwaiter().GetResult(),
        stderrTask.GetAwaiter().GetResult(),
        TimedOut: false);
  }
}
