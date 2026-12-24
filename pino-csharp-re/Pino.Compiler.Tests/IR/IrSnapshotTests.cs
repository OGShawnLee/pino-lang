using Pino.Compiler.Checking;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.Parsing;
using Pino.Compiler.Text;

namespace Pino.Compiler.Tests.IR;

internal static class IrSnapshot {
  public static void AssertMatches(string snapshotName, string actualIr) {
    const string Hint = "Rerun with PINO_UPDATE_SNAPSHOTS=1 to update snapshots.";
    string directory = Path.Combine(ParserTestHelpers.FindRepositoryRoot(),
        "pino-csharp-re", "Pino.Compiler.Tests", "IR", "Snapshots");
    string path = Path.Combine(directory, snapshotName + ".ir.snap");
    string actual = actualIr.ReplaceLineEndings("\n");
    if (Environment.GetEnvironmentVariable("PINO_UPDATE_SNAPSHOTS") == "1") {
      Directory.CreateDirectory(directory);
      File.WriteAllText(path, actual);
      return;
    }

    Assert.True(File.Exists(path), $"Missing {path}. {Hint}");
    string[] expectedLines = File.ReadAllText(path).ReplaceLineEndings("\n").Split('\n');
    string[] actualLines = actual.Split('\n');
    for (int i = 0; i < Math.Max(expectedLines.Length, actualLines.Length); i++) {
      string? expectedLine = expectedLines.ElementAtOrDefault(i);
      string? actualLine = actualLines.ElementAtOrDefault(i);
      if (expectedLine != actualLine) {
        Assert.Fail($"{snapshotName}.ir.snap differs at line {i + 1}:\n" +
            $"- {expectedLine ?? "<EOF>"}\n+ {actualLine ?? "<EOF>"}\n{Hint}");
      }
    }
  }
}

public sealed class IrSnapshotTests {
  private static string Optimize(string source) {
    var parsed = Parser.Parse(new SourceText(source, "snapshot.pino"));
    Assert.DoesNotContain(parsed.Diagnostics, d => d.Severity == DiagnosticSeverity.Error);
    Compilation compilation = Compilation.Create(parsed);
    Assert.DoesNotContain(compilation.Diagnostics, d => d.Severity == DiagnosticSeverity.Error);
    IrModule module = IrPassPipeline.Run(IrLowerer.Lower(compilation));
    IrVerificationResult result = IrVerifier.VerifyAfterRc(module);
    Assert.True(result.IsValid, string.Join("\n", result.Errors));
    return IrPrinter.Print(module);
  }

  [Fact]
  public void PerceusBorrowAndMove() {
    IrSnapshot.AssertMatches("perceus-borrow-and-move", Optimize("""
        fn record(mut entries []string, xs []int, msg string) int {
          entries:push(msg)
          return xs:len
        }
        """));
  }

  [Fact]
  public void PerceusResetReuse() {
    IrSnapshot.AssertMatches("perceus-reset-reuse", Optimize("""
        union List {
          Nil
          Cons(head int, tail List)
        }

        fn map_double(xs List) List {
          return match xs {
            when List::Nil -> List::Nil
            when List::Cons(h, t) -> List::Cons(h * 2, map_double(t))
          }
        }
        """));
  }

  [Fact]
  public void BceCountingLoop() {
    IrSnapshot.AssertMatches("bce-counting-loop", Optimize("""
        fn sum(v []int) int {
          var total = 0
          var i = 0
          for i < v:len {
            total += v[i]
            i += 1
          }
          return total
        }
        """));
  }

  [Fact]
  public void InlineAndLoopBorrow() {
    IrSnapshot.AssertMatches("inline-and-loop-borrow", Optimize("""
        fn twice(n int) int {
          return n * 2
        }

        fn total_length(xs []string) int {
          var total = 0
          for s in xs {
            total += twice(s:len)
          }
          return total
        }
        """));
  }
}
