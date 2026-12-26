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

public sealed class MapAndHashFastPathTests : IDisposable {
  private readonly string _work = Path.Combine(Path.GetTempPath(), "pino-map-fast-" + Guid.NewGuid().ToString("N"));
  private readonly string _repoRoot = CCompilerDriver.FindRepositoryRoot();

  public MapAndHashFastPathTests() {
    Directory.CreateDirectory(_work);
  }

  public void Dispose() {
    try {
      Directory.Delete(_work, recursive: true);
    } catch (IOException) {
    } catch (UnauthorizedAccessException) {
    }
  }

  [Fact]
  public void WordCountCounterPattern_EmitsSingleLookupPerWord() {
    const string Source = """
      fn count_words(words []string) int {
        var counts = map[string, int]
        for w in words {
          if w in counts {
            counts[w] += 1
          } else {
            counts[w] = 1
          }
        }
        return counts["alpha"] * 100 + counts["beta"] * 10 + counts:len
      }

      val words1 = ["alpha", "beta", "alpha", "gamma", "alpha", "beta"]
      println(count_words(words1))
      """;

    (_, Compilation compilation, IrModule ir) = CompileOptimizedIr(Source, "word_count_single_lookup.pino");
    string cSource = CEmitter.Emit(ir, compilation);

    string fnBody = ExtractCFunctionBody(cSource, "count_words");
    Assert.Single(Regex.Matches(fnBody, @"pino_map_t\d+_probe\("));
    Assert.Single(Regex.Matches(fnBody, @"pino_map_t\d+_insert_absent\("));
    Assert.Contains("->entries[_ms_0].value", fnBody, StringComparison.Ordinal);
    Assert.DoesNotContain("_contains(", fnBody, StringComparison.Ordinal);
    Assert.DoesNotContain("_elem_addr(", fnBody, StringComparison.Ordinal);
    Assert.DoesNotContain("_set(", fnBody, StringComparison.Ordinal);

    string vmOut = RunVm(Source, "word_count_single_lookup_vm.pino");
    Assert.Equal("323", vmOut);
    Assert.Equal(vmOut, RunCDebugRc(Source, "word_count_single_lookup_tcc", release: false));
    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      Assert.Equal(vmOut, RunCDebugRc(Source, "word_count_single_lookup_gcc", release: true));
    }
  }

  [Fact]
  public void SharedMapCoWCounterUpdates_PreserveAliasingIsolation_AndZeroLeaks() {
    const string Source = """
      fn test_cow() {
        var m = map[string, int] { "a" -> 1, "b" -> 2, "c" -> 3, "d" -> 4 }
        m:remove("b")
        m:remove("c")

        val snap1 = m
        val keys1 = ["a", "d", "new_one", "a", "new_two", "new_one"]
        for k in keys1 {
          if k in m {
            m[k] += 10
          } else {
            m[k] = 5
          }
        }

        val snap2 = m
        val keys2 = ["a", "new_one", "third_key"]
        for k in keys2 {
          if k in m {
            m[k] = m[k] + 100
          } else {
            m[k] = 7
          }
        }

        println("snap1", snap1:len, snap1["a"], snap1["d"], "new_one" in snap1)
        println("snap2", snap2:len, snap2["a"], snap2["d"], snap2["new_one"], snap2["new_two"], "third_key" in snap2)
        println("final", m:len, m["a"], m["d"], m["new_one"], m["new_two"], m["third_key"])
      }

      test_cow()
      """;

    string vmOut = RunVm(Source, "cow_map_vm.pino");
    Assert.Equal(vmOut, RunCDebugRc(Source, "cow_map_tcc", release: false));
    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      Assert.Equal(vmOut, RunCDebugRc(Source, "cow_map_gcc", release: true));
    }
  }

  [Fact]
  public void RcTypedKeysAndValues_StringAndVector_UpsertAndOverwrite_ZeroLeaks() {
    const string Source = """
      fn test_rc_maps() {
        var labels = map[string, string]
        var buckets = map[string, []int]
        var i = 0
        for i < 80 {
          val short_k = "k_" + str(i % 20)
          val long_k = "very_long_heap_map_key_prefix_" + str(i % 20)
          val long_v = "heap_value_payload_exceeding_22_bytes_" + str(i)

          if short_k in labels {
            labels[short_k] = labels[short_k] + "+" + str(i)
          } else {
            labels[short_k] = long_v
          }

          if long_k in labels {
            labels[long_k] += "!"
          } else {
            labels[long_k] = "init_" + long_v
          }

          if long_k in buckets {
            buckets[long_k]:push(i)
          } else {
            buckets[long_k] = [i]
          }

          i += 1
        }

        val labels_snap = labels
        val buckets_snap = buckets
        val hot_long = "very_long_heap_map_key_prefix_3"
        if hot_long in labels {
          labels[hot_long] = "replaced_long_value_over_22_bytes_here"
        } else {
          labels[hot_long] = "unexpected"
        }
        if hot_long in buckets {
          buckets[hot_long]:push(999)
        } else {
          buckets[hot_long] = [999]
        }

        val fresh_long = "brand_new_long_heap_key_beyond_22_bytes"
        if fresh_long in labels {
          labels[fresh_long] += "x"
        } else {
          labels[fresh_long] = "fresh_heap_value_over_twenty_two_bytes"
        }

        println("lens", labels_snap:len, labels:len, buckets_snap:len, buckets:len)
        println("hot", labels_snap[hot_long], labels[hot_long])
        println("fresh", labels[fresh_long], fresh_long in labels_snap)
        println("bucket", buckets_snap[hot_long]:len, buckets[hot_long]:len, buckets[hot_long][4])
        println("short0", labels["k_0"])
      }

      test_rc_maps()
      """;

    string vmOut = RunVm(Source, "rc_maps_vm.pino");
    Assert.Equal(vmOut, RunCDebugRc(Source, "rc_maps_tcc", release: false));
    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      Assert.Equal(vmOut, RunCDebugRc(Source, "rc_maps_gcc", release: true));
    }
  }

  [Fact]
  public void MissingKeyCompoundAssign_PreservesMapE1Panic() {
    const string DirectMissing = """
      var m = map[string, int] { "a" -> 1 }
      m["missing"] += 1
      """;

    const string MutatedKeyAfterContains = """
      var m = map[string, int] { "a" -> 1 }
      var k = "a"
      if k in m {
        k = "missing"
        m[k] += 1
      }
      """;

    foreach ((string name, string source) in new[] {
      ("direct_missing", DirectMissing),
      ("mutated_key_missing", MutatedKeyAfterContains),
    }) {
      string vmErr = RunVmExpectPanic(source, $"{name}_vm.pino");
      Assert.Contains("Key \"missing\" was not found in map.", vmErr, StringComparison.Ordinal);

      string tccErr = RunCExpectPanic(source, $"{name}_tcc", release: false);
      Assert.Contains("Key \"missing\" was not found in map.", tccErr, StringComparison.Ordinal);

      if (CCompilerDriver.FindReleaseCompiler() is not null) {
        string gccErr = RunCExpectPanic(source, $"{name}_gcc", release: true);
        Assert.Contains("Key \"missing\" was not found in map.", gccErr, StringComparison.Ordinal);
      }
    }
  }

  [Fact]
  public void NegatedBranch_ReadAfterContains_MutParam_AndMutatingHelperFallback() {
    const string Source = """
      fn bump(mut m map[string, int], k string, delta int) {
        if not (k in m) {
          m[k] = delta
        } else {
          m[k] += delta
        }
      }

      fn lookup_marker(markers map[byte, int], ch byte) int {
        if ch in markers {
          return markers[ch]
        }
        return -1
      }

      fn disturb(mut m map[string, int]) {
        m:remove("a")
        var i = 0
        for i < 20 {
          m["pad_" + str(i)] = i
          i += 1
        }
      }

      fn test_all() {
        var m = map[string, int]
        bump(mut m, "a", 3)
        bump(mut m, "a", 4)
        val snap = m
        bump(mut m, "a", 5)
        bump(mut m, "b", 9)

        if "a" in m {
          disturb(mut m)
          m["a"] = 77
        } else {
          m["a"] = 0
        }

        val markers = map[byte, int] {
          byte('(') -> 1
          byte(')') -> 2
          byte('{') -> 3
        }
        val m1 = lookup_marker(markers, byte('('))
        val m2 = lookup_marker(markers, byte('{'))
        val m3 = lookup_marker(markers, byte('x'))

        println(snap["a"], "b" in snap, m["a"], m["b"], m:len, m1, m2, m3)
      }

      test_all()
      """;

    (_, Compilation compilation, IrModule ir) = CompileOptimizedIr(Source, "mixed_branches_check.pino");
    string cSource = CEmitter.Emit(ir, compilation);

    // Check whichever function holds the marker lookup and bump (whether inlined or standalone).
    string lookupBody = TryExtractCFunctionBody(cSource, "lookup_marker")
        ?? ExtractCFunctionBody(cSource, "test_all");
    Assert.Contains("->entries[_ms_", lookupBody, StringComparison.Ordinal);
    Assert.Contains("_probe(", lookupBody, StringComparison.Ordinal);

    string bumpBody = TryExtractCFunctionBody(cSource, "bump")
        ?? ExtractCFunctionBody(cSource, "test_all");
    Assert.Contains("_insert_absent(", bumpBody, StringComparison.Ordinal);

    string vmOut = RunVm(Source, "mixed_branches_vm.pino");
    Assert.Equal(vmOut, RunCDebugRc(Source, "mixed_branches_tcc", release: false));
    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      Assert.Equal(vmOut, RunCDebugRc(Source, "mixed_branches_gcc", release: true));
    }
  }

  [Fact]
  public void StringHashing_BoundaryLengths_SsoVsHeapAndStaticLiterals_MatchVm() {
    const string Source = """
      fn make_str(n int, ch string) string {
        var s = ""
        var i = 0
        for i < n {
          s += ch
          i += 1
        }
        return s
      }

      fn test_hash_keys() {
        val literals = [
          "", "a", "ab", "abc", "abcd", "abcdefg", "abcdefgh",
          "abcdefghi", "0123456789abcde", "0123456789abcdef",
          "0123456789abcdefg", "0123456789012345678901",
          "01234567890123456789012", "012345678901234567890123",
          "0123456789012345678901234",
          "0123456789012345678901234567890123456789012345678901234567890123",
          "🌲", "🌲🌲🌲🌲🌲a", "🌲🌲🌲🌲🌲é", "🌲🌲🌲🌲🌲€"
        ]

        var m = map[string, int]
        var s = set[string]
        var idx = 0
        for lit in literals {
          m[lit] = idx + 1
          s:add(lit)
          idx += 1
        }

        var hits = 0
        idx = 0
        for lit in literals {
          val dyn = (lit + "_tail"):substring(0, lit:len)
          if dyn in m and dyn in s and m[dyn] == idx + 1 {
            hits += 1
          }
          idx += 1
        }

        val dyn8 = make_str(8, "x")
        val lit8 = "xxxxxxxx"
        var m2 = map[string, int]
        m2[lit8] = 42
        if dyn8 in m2 {
          m2[dyn8] += 8
        } else {
          m2[dyn8] = 1
        }

        println(hits, literals:len, m2[lit8], m2[dyn8])
      }

      test_hash_keys()
      """;

    string vmOut = RunVm(Source, "hash_keys_vm.pino");
    Assert.Equal("20 20 50 50", vmOut);
    Assert.Equal(vmOut, RunCDebugRc(Source, "hash_keys_tcc", release: false));
    if (CCompilerDriver.FindReleaseCompiler() is not null) {
      Assert.Equal(vmOut, RunCDebugRc(Source, "hash_keys_gcc", release: true));
    }
  }

  private (SourceText Source, Compilation Compilation, IrModule Ir) CompileOptimizedIr(string sourceText, string fileName) {
    string pinoPath = Path.Combine(_work, fileName);
    File.WriteAllText(pinoPath, sourceText, CEmitter.Utf8NoBom);
    var source = new SourceText(sourceText, pinoPath);

    var parsed = Parser.Parse(source);
    Assert.Empty(parsed.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    Compilation compilation = Compilation.Create(parsed, FileSystemModuleSource.Instance);
    Assert.Empty(compilation.Diagnostics.Where(static d => d.Severity == DiagnosticSeverity.Error));

    IrModule ir = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(ir);
    IrVerificationResult verify = IrVerifier.VerifyAfterRc(ir);
    Assert.True(verify.IsValid, string.Join("\n", verify.Errors));
    return (source, compilation, ir);
  }

  private string RunVm(string sourceText, string fileName) {
    (SourceText source, _, IrModule ir) = CompileOptimizedIr(sourceText, fileName);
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

  private string RunVmExpectPanic(string sourceText, string fileName) {
    (SourceText source, _, IrModule ir) = CompileOptimizedIr(sourceText, fileName);
    var host = new BufferedVmHost();
    var vm = new PinoVm(ir, host, new PinoVmOptions {
      VerifyRc = true,
      RootSource = source,
    });
    PinoVmResult result = vm.Run();
    Assert.Equal(101, result.ExitCode);
    return Normalize(host.StdErr);
  }

  private string RunCDebugRc(string sourceText, string name, bool release) {
    (_, Compilation compilation, IrModule ir) = CompileOptimizedIr(sourceText, $"{name}.pino");
    string cSource = CEmitter.Emit(ir, compilation);
    string exe = BuildC(cSource, name, release, debugRc: true);

    CExecResult exec = CCompilerDriver.RunExecutable(exe, _work, failOnLeak: true, closeStdin: true);
    Assert.False(exec.TimedOut, $"Binary timed out ({name}).");
    Assert.Equal(0, exec.ExitCode);
    Assert.Equal(string.Empty, exec.Stderr.Trim());
    return Normalize(exec.Stdout);
  }

  private string RunCExpectPanic(string sourceText, string name, bool release) {
    (_, Compilation compilation, IrModule ir) = CompileOptimizedIr(sourceText, $"{name}.pino");
    string cSource = CEmitter.Emit(ir, compilation);
    string exe = BuildC(cSource, name, release, debugRc: true);

    CExecResult exec = CCompilerDriver.RunExecutable(exe, _work, failOnLeak: false, closeStdin: true);
    Assert.False(exec.TimedOut, $"Binary timed out ({name}).");
    Assert.Equal(101, exec.ExitCode);
    return Normalize(exec.Stderr);
  }

  private string BuildC(string cSource, string name, bool release, bool debugRc) {
    string exe = Path.Combine(_work, OperatingSystem.IsWindows() ? $"{name}.exe" : name);
    CBuildResult build = release
        ? RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.Build(new CBuildOptions(
            CSource: cSource,
            OutputExecutablePath: exe,
            Release: true,
            DebugRc: debugRc,
            RepoRoot: _repoRoot,
            WorkingDirectory: _work)))
        : CCompilerDriver.Build(new CBuildOptions(
            CSource: cSource,
            OutputExecutablePath: exe,
            Release: false,
            DebugRc: debugRc,
            RepoRoot: _repoRoot,
            WorkingDirectory: _work,
            PrecompiledRuntimeObjects: RuntimeObjectCache.GetOrBuildTccObjects(_repoRoot, debugRc: debugRc)));

    Assert.True(build.Succeeded, $"C build failed ({name}):\n{build.Stderr}\n{build.Stdout}");
    return exe;
  }

  private static string ExtractCFunctionBody(string cSource, string pinoName) =>
      TryExtractCFunctionBody(cSource, pinoName)
      ?? throw new InvalidOperationException($"Could not locate emitted C function for '{pinoName}'.");

  private static string? TryExtractCFunctionBody(string cSource, string pinoName) {
    Match match = Regex.Match(cSource, $@"static\s+(?:inline\s+)?[^\n]*pf_\d+_{Regex.Escape(pinoName)}\([^\n]*\)\s*\{{");
    if (!match.Success) {
      return null;
    }

    int start = match.Index;
    int braceIdx = cSource.IndexOf('{', start);
    int depth = 0;
    for (int i = braceIdx; i < cSource.Length; i++) {
      if (cSource[i] == '{') {
        depth++;
      } else if (cSource[i] == '}') {
        depth--;
        if (depth == 0) {
          return cSource[start..(i + 1)];
        }
      }
    }

    throw new InvalidOperationException($"Unclosed C function body for '{pinoName}'.");
  }

  private static string Normalize(string text) => text.Replace("\r\n", "\n", StringComparison.Ordinal).TrimEnd();
}
