using System.Collections.Concurrent;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

namespace Pino.Compiler.CodeGen.C;

public enum COptLevel { Low, Medium, High }

[Flags]
public enum CBuildFeatures {
  None = 0,
  Json = 1 << 0,
  Net = 1 << 1,
  Http = 1 << 2,
  Threads = 1 << 3,
}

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
  private const string ManifestPrefix = "/* pino-features:";
  private const string ManifestV1 = ManifestPrefix + " v1";
  private static readonly (CBuildFeatures Feature, string Token)[] s_manifestTokens = [
    (CBuildFeatures.Json, " json"),
    (CBuildFeatures.Net, " net"),
    (CBuildFeatures.Http, " http"),
    (CBuildFeatures.Threads, " threads"),
  ];

  private static CBuildFeatures Normalize(CBuildFeatures features) =>
      features.HasFlag(CBuildFeatures.Http) ? features | CBuildFeatures.Net : features;

  public static string FormatFeatureManifest(CBuildFeatures features) {
    if (features == CBuildFeatures.None) {
      return string.Empty;
    }

    features = Normalize(features);
    var line = new StringBuilder(ManifestV1);
    foreach (var (feature, token) in s_manifestTokens) {
      if (features.HasFlag(feature)) {
        line.Append(token);
      }
    }
    return line.Append(" */").ToString();
  }

  public static CBuildFeatures ParseFeatureManifest(string cSource) {
    if (!cSource.StartsWith(ManifestPrefix, StringComparison.Ordinal)) {
      return CBuildFeatures.None;
    }

    ReadOnlySpan<char> line = cSource.AsSpan();
    int end = line.IndexOfAny('\r', '\n');
    if (end >= 0) {
      line = line[..end];
    }

    if (line.StartsWith(ManifestV1, StringComparison.Ordinal)) {
      line = line[ManifestV1.Length..];
      CBuildFeatures features = CBuildFeatures.None;
      foreach (var (feature, token) in s_manifestTokens) {
        if (line.StartsWith(token, StringComparison.Ordinal)) {
          features |= feature;
          line = line[token.Length..];
        }
      }
      if (features != CBuildFeatures.None && line.SequenceEqual(" */")) {
        return Normalize(features);
      }
    }

    throw new FormatException("pino: The first line of the C file has an invalid or unsupported feature list.");
  }

  private static readonly string[] s_baseSources = [
    "pino_alloc.c",
    "pino_str.c",
    "pino_io.c",
    "pino_regex.c",
  ];

  public static IReadOnlyList<string> GetRuntimeSources(CBuildFeatures features) {
    features = Normalize(features);
    List<string> sources = [.. s_baseSources];
    if (features.HasFlag(CBuildFeatures.Json)) {
      sources.Add("pino_json.c");
    }
    if (features.HasFlag(CBuildFeatures.Net)) {
      sources.Add("pino_net.c");
    }
    if (features.HasFlag(CBuildFeatures.Http)) {
      sources.Add("pino_http.c");
    }
    if (features.HasFlag(CBuildFeatures.Threads)) {
      sources.Add("pino_thread.c");
      sources.Add("pino_channel.c");
    }
    return sources;
  }

  public static bool HasRuntimeLayout(string? directory) =>
      !string.IsNullOrWhiteSpace(directory)
      && File.Exists(Path.Combine(directory, "runtime-re", "pino_rt.h"))
      && File.Exists(Path.Combine(directory, "runtime-re", "pino_regex.c"));

  // Locate the installed runtime first, then diagnose missing optional files there.
  // Otherwise discovery could silently select a different runtime from the working directory.
  private static IEnumerable<string> RequiredRuntimeFiles(CBuildFeatures features, OSPlatform platform) {
    foreach (string source in GetRuntimeSources(features)) {
      yield return source;
    }
    if (platform == OSPlatform.Windows && Normalize(features).HasFlag(CBuildFeatures.Net)) {
      yield return "ws2_32.def";
    }
  }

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
    string runtimeReDir = Path.GetFullPath(Path.Combine(repoRoot, "runtime-re"));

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
      CBuildFeatures features;
      try {
        features = ParseFeatureManifest(options.CSource);
      } catch (FormatException ex) {
        return new CBuildResult(false, "none", outExe, options.EmitCPath, string.Empty,
            ex.Message, sw.Elapsed, IsUserFacingError: true);
      }

      if (features != CBuildFeatures.None) {
        foreach (string file in RequiredRuntimeFiles(features, targetPlatform)) {
          string path = Path.Combine(runtimeReDir, file);
          if (!File.Exists(path)) {
            return new CBuildResult(false, "none", outExe, options.EmitCPath, string.Empty,
                $"pino: The required runtime file '{path}' is missing. Reinstall Pino.",
                sw.Elapsed, IsUserFacingError: true);
          }
        }
      }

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
      // Caller-supplied objects carry no feature manifest and cover only the base runtime.
      var supplied = features == CBuildFeatures.None ? options.PrecompiledRuntimeObjects : null;
      var objects = supplied;
      if (objects is null && options.UseRuntimeCache && level != COptLevel.High) {
        objects = TryCacheRuntime(cc, repoRoot, runtimeReDir, flags, options.RuntimeCacheDirectory, features, targetPlatform);
      }

      CExecResult Compile(IReadOnlyList<string>? runtimeObjects) {
        var args = BuildLinkArgs(flags, cFilePath, runtimeReDir, outExe, runtimeObjects, features, targetPlatform, tcc is not null);
        return RunProcess(cc, args, repoRoot, closeStdin: true, timeout: TimeSpan.FromMinutes(tcc is null ? 2 : 1));
      }

      CExecResult res = Compile(objects);
      if (res.ExitCode != 0 && objects is not null && supplied is null) {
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
          precompiledRuntimeObjects, CBuildFeatures.None, CurrentPlatform(), tcc: false);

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

  private static bool NeedsPthread(CBuildFeatures features, OSPlatform platform) =>
      features.HasFlag(CBuildFeatures.Threads) && (platform == OSPlatform.Linux || platform == OSPlatform.OSX);

  private static List<string> FeatureFlags(IReadOnlyList<string> flags, CBuildFeatures features) {
    List<string> result = [.. flags];
    if (features.HasFlag(CBuildFeatures.Threads)) {
      result.Add("-DPINO_THREADS");
    }
    return result;
  }

  internal static List<string> RuntimeCompileFlags(
      IReadOnlyList<string> flags, CBuildFeatures features, OSPlatform platform) {
    var result = FeatureFlags(flags, features);
    if (NeedsPthread(features, platform)) {
      result.Add("-pthread");
    }
    return result;
  }

  internal static List<string> BuildLinkArgs(
      IReadOnlyList<string> flags, string source, string runtimeDir, string output,
      IReadOnlyList<string>? objects, CBuildFeatures features, OSPlatform platform, bool tcc) {
    var args = FeatureFlags(flags, features);
    args.Add($"-I{runtimeDir}");
    args.Add(source);
    args.AddRange(objects is { Count: > 0 } ? objects : GetRuntimeSources(features).Select(src => Path.Combine(runtimeDir, src)));
    if (platform == OSPlatform.Windows && Normalize(features).HasFlag(CBuildFeatures.Net)) {
      args.Add(tcc ? Path.GetFullPath(Path.Combine(runtimeDir, "ws2_32.def")) : "-lws2_32");
    }
    if (NeedsPthread(features, platform)) {
      args.Add("-pthread");
    }
    if (!tcc || platform != OSPlatform.Windows) {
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
      string compiler, string repoRoot, string runtimeDir, List<string> flags, string? cacheRoot,
      CBuildFeatures features, OSPlatform platform) {
    try {
      return BuildRuntimeObjects(compiler, repoRoot, runtimeDir, flags, cacheRoot ?? DefaultCacheDirectory(),
          features: features, targetPlatform: platform);
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException
        or NotSupportedException or System.ComponentModel.Win32Exception or InvalidOperationException) {
      return null;
    }
  }

  internal static string[] BuildRuntimeObjects(
      string compiler, string repoRoot, string runtimeDir, IReadOnlyList<string> flags, string cacheRoot,
      string prefix = "", Action<int[], Action<int>>? schedule = null,
      CBuildFeatures features = CBuildFeatures.None, OSPlatform? targetPlatform = null) {
    OSPlatform platform = targetPlatform ?? CurrentPlatform();
    var sources = GetRuntimeSources(features);
    var compileFlags = RuntimeCompileFlags(flags, features, platform);
    string key = ComputeCacheKey(compiler, compileFlags, runtimeDir, features: features, targetPlatform: platform);
    string dir = Path.Combine(Path.GetFullPath(cacheRoot), prefix + key);
    string[] objects = [.. sources.Select(src => Path.Combine(dir, Path.ChangeExtension(src, ".o")))];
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
      string source = Path.Combine(runtimeDir, sources[i]);
      string temp = Path.Combine(dir, $"{Guid.NewGuid():N}.tmp.o");
      try {
        var result = RunProcess(compiler, [.. compileFlags, $"-I{runtimeDir}", "-c", source, "-o", temp],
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
      IReadOnlyList<(string Name, byte[] Content)>? extraInputs = null,
      CBuildFeatures features = CBuildFeatures.None, OSPlatform? targetPlatform = null) {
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

    OSPlatform platform = targetPlatform ?? CurrentPlatform();
    AppendString(hasher, platform.ToString());
    AppendString(hasher, FormatFeatureManifest(features));
    AppendString(hasher, "runtime-re");
    foreach (string file in RequiredRuntimeFiles(features, platform)) {
      AppendString(hasher, file);
      AppendBytes(hasher, File.ReadAllBytes(Path.Combine(runtimeReDir, file)));
    }

    // Shared headers and the private headers of the selected translation units.
    HashSet<string> headers = ["pino_rt.h", "pino_casefold.h"];
    foreach (string source in GetRuntimeSources(features)) {
      headers.Add(Path.ChangeExtension(source, ".h"));
    }
    if (platform == OSPlatform.Windows && Normalize(features).HasFlag(CBuildFeatures.Net)) {
      headers.Add("pino_winsock_tcc.h");
    }
    foreach (string header in headers.Order(StringComparer.Ordinal)) {
      string path = Path.Combine(runtimeReDir, header);
      if (File.Exists(path)) {
        AppendString(hasher, header);
        AppendBytes(hasher, File.ReadAllBytes(path));
      }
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
