using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Tests.Conformance;
using Pino.Compiler.Text;
using Pino.Vm;

namespace Pino.Compiler.Tests.IR;

public sealed class ByteTypeTests {
  private static Compilation Check(string source) =>
      Compilation.Create(Parser.Parse(new SourceText(source, "bytes.pino")));

  private static IrModule Compile(string source, bool bce = true) {
    Compilation compilation = Check(source);
    Assert.Empty(compilation.Diagnostics.Where(d => d.Severity == DiagnosticSeverity.Error));
    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module, new IrPassOptions(EnableInlining: false, EnableBce: bce));
    IrVerificationResult result = IrVerifier.VerifyAfterRc(module);
    Assert.True(result.IsValid, string.Join("\n", result.Errors));
    return module;
  }

  private static IEnumerable<IrInstruction> Instructions(IrModule module, string name) =>
      module.Functions.Single(f => f.Name == name).Blocks.SelectMany(b => b.Instructions);

  [Fact]
  public void ByteScanUsesOneByteElementsAndUncheckedLoads() {
    const string Source = """
      fn scan(s string) int {
        var i = 0
        var n = 0
        for i < s:byte_len {
          val b = s:byte_at(i)
          if b >= byte('a') and b <= byte('z') {
            n += 1
          }
          i += 1
        }
        return n
      }
      fn sum(bs []byte) int {
        var n = 0
        for i in bs:len { n += int(bs[i]) }
        return n
      }
      fn main {
        val s = "azé"
        println(scan(s), sum(s:bytes()))
      }
      """;
    IrModule module = Compile(Source);
    IrType type = module.Types.GetType(module.Types.Byte);
    Assert.Equal(IrTypeKind.Byte, type.Kind);
    Assert.Equal(1, type.SizeBytes);
    Assert.Equal(1, type.AlignBytes);
    Assert.True(type.IsPointerFree);
    Assert.False(type.IsRcManaged);
    Assert.Null(PinoValue.FromByte(255).Obj);

    IrInstruction[] scan = [.. Instructions(module, "scan")];
    Assert.Single(scan.OfType<StrByteLen>());
    Assert.True(Assert.Single(scan.OfType<StrByteAt>()).Unchecked);
    Assert.DoesNotContain(scan, i => i is CastToByte or StrDecodeRune or RcInc or RcDec);
    Assert.Equal(new byte[] { 97, 122 }, scan.OfType<ConstByte>().Select(c => c.Value));
    Assert.True(Assert.Single(Instructions(module, "sum").OfType<VecGet>()).Unchecked);
    Assert.False(Assert.Single(Instructions(Compile(Source, bce: false), "scan").OfType<StrByteAt>()).Unchecked);

    string c = CEmitter.Emit(module);
    Assert.Contains("uint8_t* data;", c, StringComparison.Ordinal);
    Assert.Contains("const uint8_t* _str_data_0 = (const uint8_t*)pino_str_data(&", c, StringComparison.Ordinal);
    Assert.Contains("_str_data_0[", c, StringComparison.Ordinal);
    Assert.DoesNotContain("Byte index", c, StringComparison.Ordinal);
    Assert.Contains(" >= 97)", c, StringComparison.Ordinal);
    Assert.Contains(" <= 122)", c, StringComparison.Ordinal);
    Assert.Contains("->data, pino_str_data(&", c, StringComparison.Ordinal);
    VerifyNative(c, "2 583");
  }

  [Fact]
  public void LargeByteCopiesHaveExactCapacityAndIndependentStorage() {
    VerifyBoth("""
      fn main {
        var s = "é"
        for i in 10 { s += s }
        var bs = s:bytes()
        val copy = bs
        bs[0] = byte(1)
        println(bs:len, bs:cap, bs[0], copy[0], s:byte_at(0), bs[2047])
      }
      """, "2048 2048 1 195 195 169");
  }

  [Fact]
  public void CachedLengthIsInvalidAfterStringReassignment() {
    const string Source = """
      fn main {
        var s = "abc"
        val limit = s:byte_len
        for i in limit {
          if i == 1 { s = "" }
          println(s:byte_at(i))
        }
      }
      """;
    Assert.False(Assert.Single(Instructions(Compile(Source), "main").OfType<StrByteAt>()).Unchecked);
    VerifyBoth(Source, "Byte index 1 is out of range for a string of byte length 0.", panic: true);
  }

  [Fact]
  public void ByteBoundsRequireBothLimitsAndTheSameUnchangedString() {
    IrModule module = Compile("""
      fn replace(mut s string) { s = "" }
      fn read(mut s string, other string, i int) {
        if i < s:byte_len { println(s:byte_at(i)) }
        if i >= 0 and i < s:byte_len {
          println(other:byte_at(i))
          replace(mut s)
          println(s:byte_at(i))
        }
      }
      fn main {
        var s = "abc"
        read(mut s, "x", 0)
      }
      """);
    StrByteAt[] reads = [.. Instructions(module, "read").OfType<StrByteAt>()];
    Assert.Equal(3, reads.Length);
    Assert.All(reads, read => Assert.False(read.Unchecked));
  }

  [Fact]
  public void ConversionsArithmeticCollectionsAndUtf8SlicesAgree() {
    const string Source = """
      fn narrow(n int, r rune) byte { return byte(n) + byte(r) }
      fn main {
        val b = narrow(-2, 'ā')
        var bs = [b, byte(1), byte(2)]
        val original = bs
        bs:swap(0, 1)
        bs[0] -= byte(2)
        bs:push(byte(3))
        println(original, bs, bs:map(int(it)), bs:filter(it == b))
        val m = map[byte, byte] { b -> byte(9) }
        val seen = set[byte] { b }
        var pool = Pool[byte]
        val h = pool:add(b)
        pool[h] += byte(3)
        println(m[b], b in seen, pool[h], byte(200) * byte(200), byte(240) + byte(30))
        val part = "préabcdefghijklmnopqrstuvwxyz🌲!":substring(3, 27)
        println(part:byte_len, part:byte_at(0), part:byte_at(29), part:bytes()[29])
      }
      """;
    VerifyBoth(Source, """
      [255, 1, 2] [255, 255, 2, 3] [255, 255, 2, 3] [255, 255]
      9 true 2 64 14
      30 97 178 178
      """);
  }

  [Theory]
  [InlineData("byte(1) + 1")]
  [InlineData("1 < byte(2)")]
  [InlineData("byte(2) == 2")]
  [InlineData("byte(4) / byte(2)")]
  [InlineData("byte(3.5)")]
  [InlineData("byte(true)")]
  [InlineData("float(byte(1))")]
  [InlineData("\"abc\":byte_at(byte(0))")]
  public void RejectsUnsupportedConversionsAndMixedOperands(string expression) {
    Assert.Contains(Check($"println({expression})").Diagnostics, d => d.Severity == DiagnosticSeverity.Error);
  }

  [Theory]
  [InlineData("\"é\":byte_at(-1)", "Byte index -1 is out of range for a string of byte length 2.")]
  [InlineData("\"é\":byte_at(2)", "Byte index 2 is out of range for a string of byte length 2.")]
  [InlineData("\"\":byte_at(0)", "Byte index 0 is out of range for a string of byte length 0.")]
  [InlineData("byte(1) // byte(256)", "divide by zero")]
  [InlineData("byte(1) % byte(0)", "divide by zero")]
  public void RuntimeErrorsMatch(string expression, string message) =>
      VerifyBoth($"println({expression})", message, panic: true);

  private static void VerifyBoth(string source, string expected, bool panic = false) {
    IrModule module = Compile(source);
    var host = new BufferedVmHost();
    var vm = new PinoVm(module, host, new PinoVmOptions { VerifyRc = true });
    PinoVmResult result = vm.Run();
    Assert.Null(result.RcError);
    EngineRun native = ConformanceRunner.RunSingleCSource(CEmitter.Emit(module));
    Assert.Equal(panic ? 101 : 0, result.ExitCode);
    Assert.Equal(result.ExitCode, native.ExitCode);
    if (panic) {
      Assert.Contains(expected, host.StdErr, StringComparison.Ordinal);
      Assert.Contains(expected, native.Stderr, StringComparison.Ordinal);
    } else {
      Assert.False(result.LeakReport is { IsClean: false });
      Assert.Empty(native.Stderr);
      Assert.Equal(expected.ReplaceLineEndings(), host.StdOut.TrimEnd().ReplaceLineEndings());
      Assert.Equal(host.StdOut.ReplaceLineEndings(), native.Stdout.ReplaceLineEndings());
    }
  }

  private static void VerifyNative(string source, string expected) {
    string root = ConformanceRunner.RepoRoot;
    string work = Directory.CreateTempSubdirectory("pino-byte-").FullName;
    try {
      string exe = Path.Combine(work, OperatingSystem.IsWindows() ? "bytes.exe" : "bytes");
      CBuildResult build = CCompilerDriver.Build(new CBuildOptions(source, exe, DebugRc: true, RepoRoot: root,
          PrecompiledRuntimeObjects: CCompilerDriver.FindBundledTcc(root) is null
              ? null : RuntimeObjectCache.GetOrBuildTccObjects(root, debugRc: true)));
      Assert.True(build.Succeeded, build.Stderr);
      Assert.Empty(build.Stderr);
      CheckOutput();

      if (CCompilerDriver.FindReleaseCompiler() is { } gcc) {
        string file = Path.Combine(work, "bytes.c");
        File.WriteAllText(file, source, CEmitter.Utf8NoBom);
        var objects = RuntimeObjectCache.GetOrBuildGccObjects(root, gcc, "-O2", debugRc: true);
        string[] args = ["-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
          "-O2", "-DPINO_DEBUG_RC", "-I" + Path.Combine(root, "runtime-re"), file, .. objects, "-lm", "-o", exe];
        CExecResult gccBuild = RuntimeObjectCache.RunWithGccGate(() =>
            CCompilerDriver.RunProcess(gcc, args, work, closeStdin: true, timeout: TimeSpan.FromMinutes(2)));
        Assert.True(gccBuild.ExitCode == 0, gccBuild.Stderr);
        Assert.Empty(gccBuild.Stderr);
        CheckOutput();
      }

      void CheckOutput() {
        CExecResult run = CCompilerDriver.RunExecutable(exe, work, failOnLeak: true, closeStdin: true);
        Assert.Equal(0, run.ExitCode);
        Assert.Empty(run.Stderr);
        Assert.Equal(expected, run.Stdout.TrimEnd());
      }
    } finally {
      Directory.Delete(work, recursive: true);
    }
  }
}
