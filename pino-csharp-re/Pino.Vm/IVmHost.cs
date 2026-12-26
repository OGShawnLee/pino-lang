using System.Text;

namespace Pino.Vm;

/// <summary>The failure of a host file operation, mapped by the VM to the prelude <c>IOError</c> union.</summary>
public enum VmFileErrorKind {
  NotFound,
  PermissionDenied,
  AlreadyExists,
  Other,
}

public readonly record struct VmFileError(VmFileErrorKind Kind, string Message);

/// <summary>Host file access. Additional operations default to denied for sandboxed hosts.</summary>
public interface IVmFileSystem {
  bool TryReadAllText(string path, out string content, out VmFileError error);

  bool TryWriteAllText(string path, string content, out VmFileError error);

  bool Exists(string path);

  string TempDirectory => "/tmp";

  bool IsDirectory(string path) => false;

  VmFileError AccessDenied(string path) => new(VmFileErrorKind.PermissionDenied, path);

  VmFileError? GetWorkingDirectory(out string path) {
    path = string.Empty;
    return AccessDenied(".");
  }

  VmFileError? ListDirectory(string path, out string[] entries) {
    entries = [];
    return AccessDenied(path);
  }

  VmFileError? MakeDirectory(string path) => AccessDenied(path);

  VmFileError? RemoveFile(string path) => AccessDenied(path);

  VmFileError? AppendFile(string path, string content) => AccessDenied(path);
}

/// <summary>
/// Host capability for direct process execution. Embedded hosts deny it by default.
/// </summary>
public interface IVmProcess {
  VmFileError? Run(string command, string[] arguments, out VmProcessResult result);
}

public readonly record struct VmProcessResult(int ExitCode, string Stdout, string Stderr);

/// <summary>TCP capability. The host sees the borrowed UTF-8 address before parsing or resolution.</summary>
public interface IVmNet {
  long MonotonicMs { get; }
  VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener);
  VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream);
}

public interface IVmTcpListener : IDisposable {
  VmFileError? LocalAddress(out string address);
  VmFileError? Accept(out IVmTcpStream? stream);
}

/// <summary>One transfer per call. Zero bytes read means EOF. Deadlines use IVmNet.MonotonicMs.</summary>
public interface IVmTcpStream : IDisposable {
  VmFileError? Read(Span<byte> buffer, long deadlineMs, out int count);
  VmFileError? Write(ReadOnlySpan<byte> buffer, long deadlineMs, out int count);
}

public sealed class NullVmNet : IVmNet {
  public static NullVmNet Instance { get; } = new();
  private NullVmNet() { }
  public long MonotonicMs => 0;

  public VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener) {
    listener = null;
    return new(VmFileErrorKind.PermissionDenied, "Network access is disabled.");
  }

  public VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream) {
    stream = null;
    return new(VmFileErrorKind.PermissionDenied, "Network access is disabled.");
  }
}

public sealed class NullVmProcess : IVmProcess {
  public static NullVmProcess Instance { get; } = new();

  public VmFileError? Run(string command, string[] arguments, out VmProcessResult result) {
    result = default;
    return new(VmFileErrorKind.PermissionDenied, "Process execution is disabled.");
  }
}

/// <summary>
/// Everything the VM needs from the outside world. The VM core never touches <see cref="Console"/>,
/// <see cref="File"/> or the clock directly, so the same VM runs under the CLI, tests and a WASM host.
/// </summary>
public interface IVmHost {
  TextWriter Out { get; }

  TextWriter Err { get; }

  TextReader In { get; }

  IVmFileSystem Fs { get; }

  IVmProcess Process => NullVmProcess.Instance;

  IVmNet Net => NullVmNet.Instance;

  IReadOnlyList<string> Arguments => [];

  string? GetEnvironmentVariable(string key) => null;

  /// <summary>Milliseconds since the Unix epoch on every platform (<c>BUILTIN-7</c>).</summary>
  double ClockMs();

  /// <summary>Returns current UTC time as fractional milliseconds since the Unix epoch (<c>BUILTIN-7</c>).</summary>
  public static double UtcNowMs() =>
      (DateTimeOffset.UtcNow.Ticks - DateTimeOffset.UnixEpoch.Ticks) / (double) TimeSpan.TicksPerMillisecond;

  Random Random { get; }

  void Sleep(int milliseconds);

  void Clear();
}

/// <summary>A file system that has no files and refuses every write.</summary>
public sealed class NullVmFileSystem : IVmFileSystem {
  public static readonly NullVmFileSystem Instance = new();

  public bool TryReadAllText(string path, out string content, out VmFileError error) {
    content = string.Empty;
    error = new VmFileError(VmFileErrorKind.NotFound, path);
    return false;
  }

  public bool TryWriteAllText(string path, string content, out VmFileError error) {
    error = new VmFileError(VmFileErrorKind.PermissionDenied, path);
    return false;
  }

  public VmFileError? ListDirectory(string path, out string[] entries) {
    entries = [];
    return new VmFileError(VmFileErrorKind.NotFound, path);
  }

  public bool Exists(string path) => false;
}

/// <summary>An in-memory file system, used by tests.</summary>
public sealed class InMemoryVmFileSystem : IVmFileSystem {
  public Dictionary<string, string> Files { get; } = new(StringComparer.Ordinal);

  public bool TryReadAllText(string path, out string content, out VmFileError error) {
    if (Files.TryGetValue(path, out string? text)) {
      content = text;
      error = default;
      return true;
    }

    content = string.Empty;
    error = new VmFileError(VmFileErrorKind.NotFound, path);
    return false;
  }

  public bool TryWriteAllText(string path, string content, out VmFileError error) {
    Files[path] = content;
    error = default;
    return true;
  }

  public bool Exists(string path) => Files.ContainsKey(path);
}

/// <summary>
/// A host that captures output in memory and reads from a fixed input string; the clock, random numbers and sleep are
/// deterministic. Used by tests and by embedders that want to collect output.
/// </summary>
public sealed class BufferedVmHost : IVmHost {
  private readonly StringBuilder _out = new();
  private readonly StringBuilder _err = new();

  public BufferedVmHost(string input = "", IVmFileSystem? fs = null, int seed = 12345) {
    Out = new StringWriter(_out) { NewLine = "\n" };
    Err = new StringWriter(_err) { NewLine = "\n" };
    In = new StringReader(input);
    Fs = fs ?? NullVmFileSystem.Instance;
    Random = new Random(seed);
  }

  public TextWriter Out { get; }

  public TextWriter Err { get; }

  public TextReader In { get; }

  public IVmFileSystem Fs { get; }

  public IVmNet Net { get; init; } = NullVmNet.Instance;

  public Func<string, string?>? EnvironmentLookup { get; init; }

  public string? GetEnvironmentVariable(string key) => EnvironmentLookup?.Invoke(key);

  public Random Random { get; }

  public double FixedClockMs { get; set; } = 1_700_000_000_000.0;

  public int SleepCalls { get; private set; }

  public int ClearCalls { get; private set; }

  public string StdOut => _out.ToString();

  public string StdErr => _err.ToString();

  public double ClockMs() => FixedClockMs;

  public void Sleep(int milliseconds) => SleepCalls++;

  public void Clear() => ClearCalls++;
}
