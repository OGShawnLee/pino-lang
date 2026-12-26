using System.Text.RegularExpressions;

using Pino.Cli;
using Pino.Compiler.Checking;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Text;

namespace Pino.Compiler.Tests.IR.Passes;

public sealed class CollectionClearReserveAndRandSeedTests {
  [Fact]
  public void ClearDropsUniqueRcElementsAndDetachesSharedStorage() {
    CheckBoth("""
        fn main {
          val key = "a long dynamically allocated key " + str(42)
          var v = [key, key]
          var m = map[string, []int] { key -> [1, 2], "other" -> [3] }
          var s = set[string] { key, "other" }
          val originalV = v
          val originalM = m
          val originalS = s
          v:clear()
          m:clear()
          s:clear()
          println(v:len, m:len, s:len)
          v:push(key)
          m[key] = [5]
          s:add(key)
          println(v:len, m[key], s:len)
          println(originalV:len, originalM[key], originalS:len)
          m["other"] = [9]
          val _ = m:remove("other")
          s:add("other")
          s:remove("other")
          v:clear()
          m:clear()
          s:clear()
          v:clear()
          m:clear()
          s:clear()
          println(v:len, m:len, s:len, key in s)
        }
        """, "0 0 0\n1 [5] 1\n2 [1, 2] 2\n0 0 0 false\n");
  }

  [Fact]
  public void ReservePreservesAliasesOrderAndContentsAcrossTombstones() {
    CheckBoth("""
        fn main {
          var v = []string { cap: 20 }
          v:push("a")
          var m = map[string, []int] { "a" -> [1], "b" -> [2], "c" -> [3] }
          var s = set[string] { "a", "b", "c" }
          val _ = m:remove("b")
          s:remove("b")
          val oldV = v
          val oldM = m
          val oldS = s
          v:reserve(0)
          v:reserve(-1)
          println(v:cap, oldV:cap)
          v:reserve(64)
          m:reserve(64)
          s:reserve(64)
          v:reserve(2)
          m:reserve(-1)
          s:reserve(0)
          println(v:cap >= 64, oldV:cap, v, m:values())
          v:push("b")
          m["d"] = [4]
          s:add("d")
          println(oldV, oldM:keys(), "d" in oldS)
          println(v, m:keys(), "d" in s)
          for item in s { println(item) }
        }
        """, """
        20 20
        true 20 ["a"] [[1], [3]]
        ["a"] ["a", "c"] false
        ["a", "b"] ["a", "c", "d"] true
        a
        c
        d
        """ + "\n");
  }

  [Fact]
  public void NestedMutationsDetachTheParent() {
    CheckBoth("""
        var rows = [[1, 2], [3]]
        val copy = rows
        rows[0]:reserve(16)
        rows[1]:clear()
        rows[0]:push(4)
        println(rows, copy)
        """, "[[1, 2, 4], []] [[1, 2], [3]]\n");
  }

  [Theory]
  [InlineData("v:clear()")]
  [InlineData("wipe(mut v)")]
  public void ClearInvalidatesLengthFactsEvenAcrossCalls(string mutation) {
    string source = $$"""
        fn wipe(mut v []int) { v:clear() }
        fn access(mut v []int) {
          if v:len > 0 {
            println(v[0])
            {{mutation}}
            println(v[0])
          }
        }
        var data = [7, 8]
        access(mut data)
        """;
    var compilation = Compilation.Create(Parser.Parse(new SourceText(source, "clear.pino")));
    IrModule module = IrLowerer.Lower(compilation);
    IrPassPipeline.Run(module, new IrPassOptions(EnableInlining: false));
    IrFunction access = Assert.Single(module.Functions, static fn => fn.Name == "access");
    VecGet[] reads = [.. access.Blocks.SelectMany(static b => b.Instructions).OfType<VecGet>()];
    Assert.Equal(2, reads.Length);
    Assert.True(reads[0].Unchecked);
    Assert.False(reads[1].Unchecked);
    foreach (string engine in new[] { "--vm", "--c" }) {
      var result = Run(source, engine);
      Assert.Equal(101, result.Status);
      Assert.Equal("7\n", result.Output);
      Assert.Contains("Index 0 is out of range for a vector of length 0.", result.Error, StringComparison.Ordinal);
    }
  }

  [Theory]
  [InlineData("var x = []int", "x:push(i)")]
  [InlineData("var x = map[int, int]", "x[i] = i")]
  [InlineData("var x = set[int]", "x:add(i)")]
  public void RepeatedClearAndRefillDoesNotAllocate(string declaration, string insert) {
    string Program(int rounds) => $$"""
        fn main {
          {{declaration}}
          x:reserve(96)
          for round in {{rounds}} {
            x:clear()
            for i in 96 { {{insert}} }
          }
          println(x:len)
        }
        """;

    // 96 would trigger a growth at the 75% threshold of a 128-bucket table.
    string Stats(int rounds) {
      var result = Run(Program(rounds), "--c", stats: true);
      Assert.True(result.Status == 0, result.Error);
      Assert.Equal(rounds == 0 ? "0\n" : "96\n", result.Output);
      Match counts = Regex.Match(result.Error, @"PINO_STATS allocs=(\d+) reallocs=(\d+) frees=(\d+)");
      Assert.True(counts.Success, result.Error);
      Assert.Equal(counts.Groups[1].Value, counts.Groups[3].Value);
      return counts.Value;
    }

    Assert.Equal(Stats(0), Stats(100));
    CheckBoth(Program(3), "96\n");
  }

  [Fact]
  public void SeedRestartsMixedDrawsWithIdenticalFloatBitsAndRejectionSampling() {
    CheckBoth("""
        rand_seed(42)
        println(rand(), rand(100), rand(), rand(100))
        rand_seed(42)
        println(int(rand() * 9007199254740992.0), rand(100))
        rand_seed(42)
        println(rand(0), rand(-1), rand(4611686018427387905))
        rand_seed(-1)
        println(rand(100))
        rand_seed(0)
        println(rand(100))
        """, """
        0.08386297105988216 2 0.6800434110281394 93
        755370490430936 2
        0 0 2379265674537155197
        92
        20
        """ + "\n");
  }

  [Theory]
  [InlineData("val v = [1] v:clear()")]
  [InlineData("val m = map[int, int] m:reserve(5)")]
  [InlineData("val s = set[int] s:clear()")]
  [InlineData("var v = [1] v:reserve(true)")]
  [InlineData("rand_seed(1.5)")]
  public void CheckerRejectsInvalidCalls(string program) {
    var result = Run(program, "--vm");
    Assert.Equal(1, result.Status);
    Assert.Contains("error[", result.Error, StringComparison.Ordinal);
  }

  private static void CheckBoth(string program, string expected) {
    foreach (string engine in new[] { "--vm", "--c" }) {
      var result = Run(program, engine);
      Assert.True(result.Status == 0, $"{engine} exited with {result.Status}.\n{result.Error}\n{result.Output}");
      Assert.Equal(string.Empty, result.Error);
      Assert.Equal(expected, result.Output);
    }
  }

  private static (int Status, string Output, string Error) Run(string program, string engine, bool stats = false) {
    var environment = new CliEnvironment(Environment.GetEnvironmentVariable, true, false);
    var output = new StringWriter();
    var error = new StringWriter();
    int status = CliApp.Run(["run", engine, stats ? "--stats" : "--check-memory", "-e", program],
        TextReader.Null, output, error, environment);
    return (status, output.ToString().ReplaceLineEndings("\n"), error.ToString());
  }
}
