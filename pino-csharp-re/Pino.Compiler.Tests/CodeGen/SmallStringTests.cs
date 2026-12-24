using System.Diagnostics;
using System.Text.RegularExpressions;

using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.CodeGen;

public sealed class SmallStringTests : IDisposable {
  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-sso-" + Guid.NewGuid().ToString("N"));
  private readonly string _repoRoot = CCompilerDriver.FindRepositoryRoot();

  public SmallStringTests() {
    Directory.CreateDirectory(_work);
  }

  public void Dispose() {
    try {
      Directory.Delete(_work, recursive: true);
    } catch (IOException) {
    } catch (UnauthorizedAccessException) {
    }
  }

  private sealed record PinoStats(long Allocs, long Reallocs, long Frees, long RcInc, long RcDec);

  [Fact]
  public void ShortStrings_ZeroHeapAllocs_AndZeroRcOps() {
    const string Source = """
      fn work(n int) int {
        var total = 0
        var i = 0
        for i < n {
          val num = str(i)
          val joined = "id_" + num
          val trimmed = ("  " + joined + "  "):trim()
          val upper = trimmed:upper()
          val lower = upper:lower()
          val sub = lower:substring(0, 3)
          val rep = lower:replace("id_", "k:")
          var buf = ""
          buf += "a"
          buf += num
          buf += "!"
          total += num:len + joined:len + trimmed:len + upper:len + lower:len + sub:len + rep:len + buf:len
          i += 1
        }
        val imin = str(-9223372036854775808)
        val imax = str(9223372036854775807)
        return total + imin:len + imax:len
      }

      println(work(500))
      """;

    // Sentinel version triggers exactly 1 heap allocation (a 37-byte string) inside a local
    // function so -DPINO_STATS registers its atexit reporter and proves exact 0 allocs / 0 RC ops
    // across all 500 short-string iterations (identical counts for work(10) and work(500)).
    const string SourceWithSentinel = Source + """
      fn sentinel_len() int {
        val sentinel = "sentinel_string_longer_than_22_bytes" + "!"
        return sentinel:len
      }
      println(sentinel_len())
      """;

    string vmOut = RunVm(Source, "short_zero_alloc_vm.pino");
    // Pure short-string program performs literal zero allocations (atexit stats hook never fires).
    (string tccPureOut, PinoStats? tccPureStats) = RunCWithOptionalStats(Source, "short_zero_alloc_tcc", release: false);
    Assert.Equal(vmOut, tccPureOut);
    Assert.Null(tccPureStats);

    string vmSentOut = RunVm(SourceWithSentinel, "short_zero_alloc_sent_vm.pino");
    (string tccSentOut, PinoStats tccSentStats) = RunCWithStats(SourceWithSentinel, "short_zero_alloc_sent_tcc", release: false);
    Assert.Equal(vmSentOut, tccSentOut);
    Assert.Equal(1, tccSentStats.Allocs);
    Assert.Equal(0, tccSentStats.Reallocs);
    Assert.Equal(1, tccSentStats.Frees);
    Assert.Equal(0, tccSentStats.RcInc);
    Assert.Equal(1, tccSentStats.RcDec);

    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      (string gccPureOut, PinoStats? gccPureStats) = RunCWithOptionalStats(Source, "short_zero_alloc_gcc", release: true);
      Assert.Equal(vmOut, gccPureOut);
      Assert.Null(gccPureStats);

      (string gccSentOut, PinoStats gccSentStats) = RunCWithStats(SourceWithSentinel, "short_zero_alloc_sent_gcc", release: true);
      Assert.Equal(vmSentOut, gccSentOut);
      Assert.Equal(1, gccSentStats.Allocs);
      Assert.Equal(0, gccSentStats.Reallocs);
      Assert.Equal(1, gccSentStats.Frees);
      Assert.Equal(0, gccSentStats.RcInc);
      Assert.Equal(1, gccSentStats.RcDec);
    }
  }

  [Fact]
  public void ShortMapKeys_ZeroKeyHeapAllocs_AndZeroKeyRcOps() {
    static string MakeMapProgram(string prefix) => $$"""
      fn count_words() int {
        var counts = map[string, int]
        var round = 0
        for round < 5 {
          var i = 0
          for i < 200 {
            val key = "{{prefix}}" + str(i)
            if key in counts {
              counts[key] += 1
            } else {
              counts[key] = 1
            }
            i += 1
          }
          round += 1
        }
        var sum = 0
        var i = 0
        for i < 200 {
          val key = "{{prefix}}" + str(i)
          sum += counts[key]
          i += 1
        }
        val ks = counts:keys()
        return sum + ks:len
      }

      println(count_words())
      """;

    string shortSource = MakeMapProgram("word_"); // 6..8 bytes -> inline SSO
    string longSource = MakeMapProgram("very_long_map_key_prefix_"); // 26..28 bytes -> heap PinoStrBuf

    string vmOut = RunVm(shortSource, "short_map_keys_vm.pino");
    Assert.Equal("1200", vmOut);

    (string tccShortOut, PinoStats tccShortStats) = RunCWithStats(shortSource, "short_map_keys_tcc", release: false);
    (string tccLongOut, PinoStats tccLongStats) = RunCWithStats(longSource, "long_map_keys_tcc", release: false);

    Assert.Equal(vmOut, tccShortOut);
    Assert.Equal(vmOut, tccLongOut);
    Assert.Equal(tccShortStats.Allocs, tccShortStats.Frees);
    Assert.Equal(tccLongStats.Allocs, tccLongStats.Frees);

    // Only map struct + index/entry table allocations (< 20); all 1,200 short key concats are 0-alloc SSO.
    Assert.True(tccShortStats.Allocs < 20, $"Expected only map-table allocations (< 20), got {tccShortStats.Allocs}.");
    Assert.Equal(1200, tccLongStats.Allocs - tccShortStats.Allocs);

    // Zero string-key RC operations for short SSO keys compared to long heap keys.
    Assert.True(tccLongStats.RcInc - tccShortStats.RcInc >= 200,
        $"Expected >= 200 fewer rc_inc for SSO keys (long={tccLongStats.RcInc}, short={tccShortStats.RcInc}).");
    Assert.True(tccLongStats.RcDec - tccShortStats.RcDec >= 1400,
        $"Expected >= 1400 fewer rc_dec for SSO keys (long={tccLongStats.RcDec}, short={tccShortStats.RcDec}).");
  }

  [Fact]
  public void BoundaryLengths_AsciiAndUtf8_ZeroInitAndIfaceTypeOf_MatchVmAndHaveZeroLeaks() {
    const string Source = """
      interface Named {
        fn label() string
      }

      struct Item {
        name string
        tag string

        fn label() string {
          return self:name
        }
      }

      fn make_ascii(n int) string {
        var s = ""
        var i = 0
        for i < n {
          s += "a"
          i += 1
        }
        return s
      }

      fn check_str(label string, s string) {
        val cstr = s:to_cstring()
        val low = s:lower()
        val up = s:upper()
        val tr = (" " + s + " "):trim()
        val sub = if s:len > 0 then s:substring(0, 1) else ""
        val r0 = if s:len > 0 then str(s[0]) else ""
        val rlast = if s:len > 0 then str(s[s:len - 1]) else ""
        println(label, s:len, cstr == s, low:len, up:len, tr == s, sub == r0, rlast)
      }

      val lens = [0, 1, 21, 22, 23, 24, 100]
      for n in lens {
        val s = make_ascii(n)
        check_str("asc_" + str(n), s)
      }

      val u21 = "🌲🌲🌲🌲🌲a"
      val u22 = "🌲🌲🌲🌲🌲é"
      val u23 = "🌲🌲🌲🌲🌲€"
      val u24 = "🌲🌲🌲🌲🌲🌲"
      check_str("u21", "" + u21)
      check_str("u22", "" + u22)
      check_str("u23", "" + u23)
      check_str("u24", "" + u24)

      val item = Item { name: "", tag: "ok" }
      val n Named = item
      println("empty", item:name:len, item:name == "", type(n))

      var opt Option[string] = Option::None
      val unwrapped = opt or { yield "" }
      println("opt", unwrapped:len, unwrapped == "")
      """;

    string vmOut = RunVm(Source, "boundaries_vm.pino");
    string tccOut = RunCDebugRc(Source, "boundaries_tcc", release: false);
    Assert.Equal(vmOut, tccOut);

    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      string gccOut = RunCDebugRc(Source, "boundaries_gcc", release: true);
      Assert.Equal(vmOut, gccOut);
    }
  }

  [Fact]
  public void InlineToHeapPromotion_PreservesUtf8AndAliasingIsolation() {
    const string Source = """
      var a = "0123456789"
      a += "0123456789"
      val snap20 = a
      a += "ab"
      val snap22 = a
      a += "c"
      val snap23 = a
      a += "defghijklmnop"
      val snap36 = a
      a += "🌲é€"

      println("snap20", snap20:len, snap20)
      println("snap22", snap22:len, snap22)
      println("snap23", snap23:len, snap23)
      println("snap36", snap36:len, snap36)
      println("final", a:len, a[36], a[37], a[38], a)

      var u = "🌲🌲🌲🌲🌲"
      val u20 = u
      u += "é"
      val u22 = u
      u += "€"
      println("u20", u20:len, u20)
      println("u22", u22:len, u22)
      println("u25", u:len, u[5], u[6], u)
      """;

    string vmOut = RunVm(Source, "promotion_vm.pino");
    string tccOut = RunCDebugRc(Source, "promotion_tcc", release: false);
    Assert.Equal(vmOut, tccOut);

    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      string gccOut = RunCDebugRc(Source, "promotion_gcc", release: true);
      Assert.Equal(vmOut, gccOut);
    }
  }

  [Fact]
  public void Append200k_FromInlinePromotion_LinearTimeAndZeroLeaks() {
    const string Source = """
      fn build(n int) int {
        var s = ""
        var i = 0
        for i < n {
          s += "ab,"
          i += 1
        }
        return s:len
      }

      println(build(200000))
      """;

    TimeSpan limit = TestTimeScale.Apply(TimeSpan.FromSeconds(5));
    var sw = Stopwatch.StartNew();
    (string tccOut, PinoStats tccStats) = RunCWithStats(Source, "append_200k_sso_tcc", release: false, timeout: limit);
    sw.Stop();

    Assert.Equal("600000", tccOut);
    Assert.Equal(tccStats.Allocs, tccStats.Frees);
    // 1 initial promotion allocation at > 22 bytes + geometric reallocs only (no per-iteration allocs).
    Assert.Equal(1, tccStats.Allocs);
    Assert.True(tccStats.Reallocs > 0 && tccStats.Reallocs <= 25, $"Unexpected realloc count: {tccStats.Reallocs}");
    Assert.True(sw.Elapsed <= limit, $"TCC 200k append took {sw.Elapsed.TotalMilliseconds:F1} ms.");

    string debugOut = RunCDebugRc(Source, "append_200k_sso_debug", release: false, timeout: limit);
    Assert.Equal("600000", debugOut);
  }

  private (SourceText Source, Compilation Compilation, IrModule Ir) CompileToPostRcIr(string sourceText, string fileName) {
    string pinoPath = Path.Combine(_work, fileName);
    File.WriteAllText(pinoPath, sourceText, CEmitter.Utf8NoBom);
    var source = new SourceText(sourceText, pinoPath);

    var parsed = Parser.Parse(source);
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule ir = IrLowerer.Lower(compilation);
    RcInsertPass.Run(ir);
    IrVerificationResult verify = IrVerifier.VerifyAfterRc(ir);
    Assert.True(verify.IsValid, string.Join("\n", verify.Errors));
    return (source, compilation, ir);
  }

  private string RunVm(string sourceText, string fileName) {
    (SourceText source, _, IrModule ir) = CompileToPostRcIr(sourceText, fileName);
    var host = new BufferedVmHost();
    var vm = new PinoVm(ir, host, new PinoVmOptions {
      VerifyRc = true,
      RootSource = source,
    });
    PinoVmResult result = vm.Run();
    Assert.Equal(0, result.ExitCode);
    Assert.Null(result.RcError);
    Assert.True(result.LeakReport is null or { IsClean: true }, result.LeakReport?.Format());
    return Normalize(host.StdOut);
  }

  private string RunCDebugRc(string sourceText, string name, bool release, TimeSpan? timeout = null) {
    (_, Compilation compilation, IrModule ir) = CompileToPostRcIr(sourceText, $"{name}.pino");
    string cSource = CEmitter.Emit(ir, compilation);
    string exe = Path.Combine(_work, OperatingSystem.IsWindows() ? $"{name}.exe" : name);

    CBuildResult build = release
        ? RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.Build(new CBuildOptions(
            CSource: cSource,
            OutputExecutablePath: exe,
            Release: true,
            DebugRc: true,
            RepoRoot: _repoRoot,
            WorkingDirectory: _work)))
        : CCompilerDriver.Build(new CBuildOptions(
            CSource: cSource,
            OutputExecutablePath: exe,
            Release: false,
            DebugRc: true,
            RepoRoot: _repoRoot,
            WorkingDirectory: _work,
            PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(_repoRoot, debugRc: true)));

    Assert.True(build.Succeeded, $"C build failed ({name}):\n{build.Stderr}\n{build.Stdout}");

    CExecResult exec = CCompilerDriver.RunExecutable(exe, _work, failOnLeak: true, closeStdin: true, timeout: timeout);
    Assert.False(exec.TimedOut, $"Binary timed out ({name}).");
    Assert.Equal(0, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    return Normalize(exec.Stdout);
  }

  private (string Stdout, PinoStats Stats) RunCWithStats(string sourceText, string name, bool release, TimeSpan? timeout = null) {
    (string stdout, PinoStats? stats) = RunCWithOptionalStats(sourceText, name, release, timeout);
    Assert.NotNull(stats);
    return (stdout, stats);
  }

  private (string Stdout, PinoStats? Stats) RunCWithOptionalStats(string sourceText, string name, bool release, TimeSpan? timeout = null) {
    (_, Compilation compilation, IrModule ir) = CompileToPostRcIr(sourceText, $"{name}.pino");
    string cSource = CEmitter.Emit(ir, compilation);
    string exe = Path.Combine(_work, OperatingSystem.IsWindows() ? $"{name}.exe" : name);

    CBuildResult build = release
        ? RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.Build(new CBuildOptions(
            CSource: cSource,
            OutputExecutablePath: exe,
            Release: true,
            DebugRc: false,
            RepoRoot: _repoRoot,
            WorkingDirectory: _work,
            Stats: true)))
        : CCompilerDriver.Build(new CBuildOptions(
            CSource: cSource,
            OutputExecutablePath: exe,
            Release: false,
            DebugRc: false,
            RepoRoot: _repoRoot,
            WorkingDirectory: _work,
            Stats: true,
            PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(_repoRoot, debugRc: false, stats: true)));

    Assert.True(build.Succeeded, $"C stats build failed ({name}):\n{build.Stderr}\n{build.Stdout}");

    CExecResult exec = CCompilerDriver.RunExecutable(exe, _work, closeStdin: true, timeout: timeout);
    Assert.False(exec.TimedOut, $"Binary timed out ({name}).");
    Assert.Equal(0, exec.ExitCode);

    if (string.IsNullOrWhiteSpace(exec.Stderr)) {
      return (Normalize(exec.Stdout), null);
    }

    Match m = Regex.Match(
        exec.Stderr,
        @"PINO_STATS allocs=(\d+) reallocs=(\d+) frees=(\d+) alloc_bytes=\d+ peak_live_bytes=\d+ rc_inc=(\d+) rc_dec=(\d+)");
    Assert.True(m.Success, $"Missing PINO_STATS summary line in stderr:\n{exec.Stderr}");

    var stats = new PinoStats(
        Allocs: long.Parse(m.Groups[1].Value),
        Reallocs: long.Parse(m.Groups[2].Value),
        Frees: long.Parse(m.Groups[3].Value),
        RcInc: long.Parse(m.Groups[4].Value),
        RcDec: long.Parse(m.Groups[5].Value));
    return (Normalize(exec.Stdout), stats);
  }

  private static string Normalize(string text) => text.Replace("\r\n", "\n", StringComparison.Ordinal).TrimEnd();
}
