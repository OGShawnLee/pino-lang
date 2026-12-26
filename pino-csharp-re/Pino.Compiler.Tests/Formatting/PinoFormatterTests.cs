using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.Formatting;
using Pino.Compiler.Parsing;
using Pino.Compiler.Syntax;
using Pino.Compiler.Text;

namespace Pino.Compiler.Tests.Formatting;

public sealed class PinoFormatterTests {
  [Fact]
  public void EmptyAndWhitespaceOnlyInputReturnsEmptyString() {
    Assert.Equal(string.Empty, PinoFormatter.Format(string.Empty));
    Assert.Equal(string.Empty, PinoFormatter.Format("   \t\r\n\n  \r\n"));
  }

  [Fact]
  public void NormalizesIndentationOperatorsKeywordsAndSpacing() {
    const string Messy =
        "struct   Point{\r\n" +
        "mut   x   int\r\n" +
        "    mut y int\r\n" +
        "}\r\n" +
        "\r\n\r\n\r\n" +
        "fn   add( a   int ,b  int )  int{\r\n" +
        "val   sum=a+b*-1\r\n" +
        "if   not(sum==0){\r\n" +
        "return   sum\r\n" +
        "}else{\r\n" +
        "return 0\r\n" +
        "}\r\n" +
        "}\r\n";

    const string Expected =
        "struct Point {\n" +
        "  mut x int\n" +
        "  mut y int\n" +
        "}\n" +
        "\n" +
        "fn add(a int, b int) int {\n" +
        "  val sum = a + b * -1\n" +
        "  if not (sum == 0) {\n" +
        "    return sum\n" +
        "  } else {\n" +
        "    return 0\n" +
        "  }\n" +
        "}\n";

    string formatted = PinoFormatter.Format(Messy);
    Assert.Equal(Expected, formatted);
    Assert.Equal(formatted, PinoFormatter.Format(formatted));
  }

  [Fact]
  public void PreservesCommentsAndCollapsesExcessBlankLines() {
    const string Input =
        "\n\n# File header comment   \n" +
        "\n\n\n" +
        "fn main {   # open block\n" +
        "  # leading comment\n" +
        "  val x=1   # inline note  \n" +
        "\n\n\n" +
        "  println(x)\n" +
        "  # trailing block comment\n" +
        "}\n" +
        "# eof comment\n\n\n";

    const string Expected =
        "# File header comment\n" +
        "\n" +
        "fn main { # open block\n" +
        "  # leading comment\n" +
        "  val x = 1 # inline note\n" +
        "\n" +
        "  println(x)\n" +
        "  # trailing block comment\n" +
        "}\n" +
        "# eof comment\n";

    string formatted = PinoFormatter.Format(Input);
    Assert.Equal(Expected, formatted);
    Assert.Equal(formatted, PinoFormatter.Format(formatted));
  }

  [Fact]
  public void PreservesStringsInterpolationMultilineStringsRunesAndRegexCallsVerbatim() {
    const string Input =
        "fn demo(name string, n int) {\n" +
        "  val a=\"hello   $name, $( n + 1 )!\\n\\t\"\n" +
        "  val ch='\\n'\n" +
        "  val re=regex(\"[a-z]+\\\\d+   \")\n" +
        "  val num=1_000_000+3.14_15\n" +
        "  val ml=\"\"\"\n" +
        "    keep   exact   spacing\n" +
        "      and $(n*2) here\n" +
        "    \"\"\"\n" +
        "  println(a, ch, re, num, ml)\n" +
        "}\n";

    const string Expected =
        "fn demo(name string, n int) {\n" +
        "  val a = \"hello   $name, $(n + 1)!\\n\\t\"\n" +
        "  val ch = '\\n'\n" +
        "  val re = regex(\"[a-z]+\\\\d+   \")\n" +
        "  val num = 1_000_000 + 3.14_15\n" +
        "  val ml = \"\"\"\n" +
        "    keep   exact   spacing\n" +
        "      and $(n * 2) here\n" +
        "    \"\"\"\n" +
        "  println(a, ch, re, num, ml)\n" +
        "}\n";

    string formatted = PinoFormatter.Format(Input);
    Assert.Equal(Expected, formatted);
    Assert.Equal(formatted, PinoFormatter.Format(formatted));
  }

  [Fact]
  public void FormatsStructsEnumsUnionsInterfacesMatchLambdasGenericsAndAttributes() {
    const string Input =
        "enum Kind{A,B}\n" +
        "@@Generic[ T   is   Printable ]\n" +
        "struct Box{\n" +
        "item T\n" +
        "}\n" +
        "union Atom{\n" +
        "Num( n int )\n" +
        "EOF\n" +
        "}\n" +
        "interface Named{\n" +
        "label string\n" +
        "fn greet(prefix string) string\n" +
        "}\n" +
        "@@Testable\n" +
        "fn work(xs []int, f fn(int)->int) map[string,int] {\n" +
        "val m=map[string,int]{\"a\"->1, \"b\"->2}\n" +
        "val t=@(x:1, y:2)\n" +
        "val p=Box{item:xs[0]}\n" +
        "val doubled=fn(n int)->f(n)*2\n" +
        "val a=Atom::Num(42)\n" +
        "val picked=match a{\n" +
        "when Atom::Num(@n:v)->v\n" +
        "else->0\n" +
        "}\n" +
        "match a{\n" +
        "when Atom::Num(@n:v){println(v, p:item, t:x, doubled(picked))}\n" +
        "when Atom::EOF{}\n" +
        "}\n" +
        "return m\n" +
        "}\n" +
        "pub fn one() int{return 1}\n";

    const string Expected =
        "enum Kind { A, B }\n" +
        "@@Generic[T is Printable]\n" +
        "struct Box {\n" +
        "  item T\n" +
        "}\n" +
        "union Atom {\n" +
        "  Num(n int)\n" +
        "  EOF\n" +
        "}\n" +
        "interface Named {\n" +
        "  label string\n" +
        "  fn greet(prefix string) string\n" +
        "}\n" +
        "@@Testable\n" +
        "fn work(xs []int, f fn (int) -> int) map[string, int] {\n" +
        "  val m = map[string, int] { \"a\" -> 1, \"b\" -> 2 }\n" +
        "  val t = @(x: 1, y: 2)\n" +
        "  val p = Box { item: xs[0] }\n" +
        "  val doubled = fn (n int) -> f(n) * 2\n" +
        "  val a = Atom::Num(42)\n" +
        "  val picked = match a {\n" +
        "    when Atom::Num(@n: v) -> v\n" +
        "    else -> 0\n" +
        "  }\n" +
        "  match a {\n" +
        "    when Atom::Num(@n: v) { println(v, p:item, t:x, doubled(picked)) }\n" +
        "    when Atom::EOF {}\n" +
        "  }\n" +
        "  return m\n" +
        "}\n" +
        "pub fn one() int { return 1 }\n";

    string formatted = PinoFormatter.Format(Input);
    Assert.Equal(Expected, formatted);
    Assert.Equal(formatted, PinoFormatter.Format(formatted));
  }

  [Fact]
  public void HandlesMultiOpenerLinesAndContinuationExpressions() {
    const string Input =
        "fn build(mut xs []Particle, sub string) {\n" +
        "val atom = if sub == \"a\" then 1\n" +
        "else if sub == \"b\" then 2\n" +
        "else 3\n" +
        "xs:push(Particle {\n" +
        "line:1,\n" +
        "val_num:atom\n" +
        "})\n" +
        "val sum = 1 +\n" +
        "2 +\n" +
        "3\n" +
        "val negs = [\n" +
        "-1,\n" +
        "-2\n" +
        "]\n" +
        "println(sum, negs)\n" +
        "}\n";

    const string Expected =
        "fn build(mut xs []Particle, sub string) {\n" +
        "  val atom = if sub == \"a\" then 1\n" +
        "    else if sub == \"b\" then 2\n" +
        "    else 3\n" +
        "  xs:push(Particle {\n" +
        "    line: 1,\n" +
        "    val_num: atom\n" +
        "  })\n" +
        "  val sum = 1 +\n" +
        "    2 +\n" +
        "    3\n" +
        "  val negs = [\n" +
        "    -1,\n" +
        "    -2\n" +
        "  ]\n" +
        "  println(sum, negs)\n" +
        "}\n";

    string formatted = PinoFormatter.Format(Input);
    Assert.Equal(Expected, formatted);
    Assert.Equal(formatted, PinoFormatter.Format(formatted));
  }

  [Fact]
  public void SyntaxErrorsReturnOriginalSourceUnchanged() {
    const string BrokenParse = "fn   broken(a int{\r\n  val   x=1\r\n";
    const string BrokenLex = "val   s=\"bad\\qescape\"\r\n";

    Assert.Equal(BrokenParse, PinoFormatter.Format(BrokenParse));
    Assert.Equal(BrokenLex, PinoFormatter.Format(BrokenLex));
  }

  [Fact]
  public void CorpusSweep_AllValidBenchmarkAndConformanceFilesAreIdempotentAndParseCleanly() {
    string repoRoot = CCompilerDriver.FindRepositoryRoot();
    string[] roots = [
      Path.Combine(repoRoot, "benchmarks"),
      Path.Combine(repoRoot, "conformance"),
    ];

    int validFileCount = 0;
    int benchmarkCheckedCount = 0;
    var failures = new List<string>();

    foreach (string root in roots) {
      if (!Directory.Exists(root)) {
        continue;
      }

      foreach (string file in Directory.EnumerateFiles(root, "*.pino", SearchOption.AllDirectories)
          .OrderBy(static p => p, StringComparer.Ordinal)) {
        string raw = File.ReadAllText(file);
        var originalSource = new SourceText(raw, file);
        ParseResult originalParse = Parser.Parse(originalSource);
        if (HasErrors(originalParse.Diagnostics)) {
          // Verify error files are returned strictly unchanged.
          string unchanged = PinoFormatter.Format(originalSource);
          if (!string.Equals(unchanged, raw, StringComparison.Ordinal)) {
            failures.Add($"[SyntaxErrorMutated] {Path.GetRelativePath(repoRoot, file)}");
          }

          continue;
        }

        validFileCount++;
        string formattedOnce = PinoFormatter.Format(originalSource);
        string formattedTwice = PinoFormatter.Format(new SourceText(formattedOnce, file));

        if (!string.Equals(formattedOnce, formattedTwice, StringComparison.Ordinal)) {
          failures.Add($"[NotIdempotent] {Path.GetRelativePath(repoRoot, file)}");
          continue;
        }

        if (formattedOnce.Contains('\r', StringComparison.Ordinal)) {
          failures.Add($"[ContainsCR] {Path.GetRelativePath(repoRoot, file)}");
          continue;
        }

        if (formattedOnce.Length > 0 && !formattedOnce.EndsWith('\n')) {
          failures.Add($"[MissingTrailingLF] {Path.GetRelativePath(repoRoot, file)}");
          continue;
        }

        ParseResult reparsed = Parser.Parse(new SourceText(formattedOnce, file));
        if (HasErrors(reparsed.Diagnostics)) {
          failures.Add($"[ReparseError] {Path.GetRelativePath(repoRoot, file)}: {reparsed.Diagnostics[0].Message}");
          continue;
        }

        // Verify semantic equivalence (identical error-free checking) for all benchmark files.
        if (root.EndsWith("benchmarks", StringComparison.Ordinal)) {
          Compilation origComp = Compilation.Create(originalParse, FileSystemModuleSource.Instance);
          Compilation fmtComp = Compilation.Create(reparsed, FileSystemModuleSource.Instance);
          int origErrors = origComp.Diagnostics.Count(static d => d.Severity == DiagnosticSeverity.Error);
          int fmtErrors = fmtComp.Diagnostics.Count(static d => d.Severity == DiagnosticSeverity.Error);
          if (origErrors != fmtErrors) {
            failures.Add($"[SemanticMismatch] {Path.GetRelativePath(repoRoot, file)}: orig={origErrors}, fmt={fmtErrors}");
          } else {
            benchmarkCheckedCount++;
          }
        }
      }
    }

    Assert.True(validFileCount >= 400, $"Expected >= 400 valid corpus files, got {validFileCount}.");
    Assert.True(benchmarkCheckedCount >= 10, $"Expected >= 10 benchmark files checked, got {benchmarkCheckedCount}.");
    Assert.True(failures.Count == 0, $"Formatter corpus failures ({failures.Count}):\n{string.Join("\n", failures.Take(20))}");
  }

  private static bool HasErrors(IEnumerable<Diagnostic> diagnostics) {
    foreach (Diagnostic diag in diagnostics) {
      if (diag.Severity == DiagnosticSeverity.Error) {
        return true;
      }
    }

    return false;
  }
}
