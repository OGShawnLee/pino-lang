using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.Parsing;
using Pino.Compiler.Tests.CodeGen;
using Pino.Compiler.Tests.Conformance;
using Pino.Compiler.Text;

namespace Pino.Compiler.Tests.Stdlib;

public sealed class JsonStdlibTests {
  [Fact]
  public void PreludeCollectionsHaveCanonicalTypesAndBreakInlineRecursion() {
    var types = new TypeInterner();
    var prelude = PreludeSymbols.Instance;
    UnionType json = types.GetUnion(prelude.JSONUnion);
    Assert.Same(types.GetVector(json), json.Definition.Variants[4].Fields[0].Type);
    Assert.Same(types.GetMap(types.String, json), json.Definition.Variants[5].Fields[0].Type);
    Assert.Same(json, prelude.GlobalFunctions["json_stringify"].Parameters[0].Type);
    Assert.Same(types.GetUnion(prelude.ResultUnion, [json, types.String]), prelude.GlobalFunctions["json_parse"].ReturnType);

    var table = new IrTypeTable();
    var id = table.Intern(json);
    table.RecomputeMetadata();
    var union = Assert.IsType<IrUnionType>(table.GetType(id));
    Assert.False(union.IsRecursiveUnion);
    Assert.True(union.IsRcManaged);
    Assert.Equal(["Null", "Bool", "Number", "String", "Array", "Object"], union.Variants.Select(v => v.Name));
    Assert.Equal(Enumerable.Range(0, 6), union.Variants.Select(v => v.TagOrdinal));
    Assert.Empty(union.Variants[0].Fields);
    Assert.Equal([table.Bool, table.Float, table.String, table.GetVector(id), table.GetMap(table.String, id)],
        union.Variants.Skip(1).Select(v => Assert.Single(v.Fields).Type));
  }

  [Theory]
  [InlineData("println(42)", false, false)]
  [InlineData("println(JSON::Null)", false, false)]
  [InlineData("println(json_parse(\"true\"))", true, false)]
  [InlineData("println(json_stringify(JSON::Bool(true)))", false, true)]
  public void OnlyEmittedCodecOperationsSelectTheJsonRuntime(string source, bool parse, bool stringify) {
    var compilation = Compilation.Create(Parser.Parse(new SourceText(source, "main.pino")), FileSystemModuleSource.Instance);
    string c = CEmitter.Emit(IrLowerer.Lower(compilation), compilation);
    Assert.Equal(parse || stringify, c.StartsWith("/* pino-features: v1 json */\n", StringComparison.Ordinal));
    Assert.Equal(parse || stringify, c.Contains("#include \"pino_json.h\"", StringComparison.Ordinal));
    Assert.Equal(parse, c.Contains("pino_json_parse_str(", StringComparison.Ordinal));
    Assert.Equal(stringify, c.Contains("pino_json_writer_init(", StringComparison.Ordinal));
    if (!parse && !stringify) {
      Assert.DoesNotContain("pino-features:", c);
    }
  }

  [Theory]
  [InlineData("println([1]:map(json_stringify))")]
  [InlineData("println([JSON::Null]:map(json_parse))")]
  public void CallbackTypeMismatchIsCaughtBeforeLowering(string source) {
    var compilation = Compilation.Create(Parser.Parse(new SourceText(source, "main.pino")), FileSystemModuleSource.Instance);
    Assert.Contains(compilation.Diagnostics, d => d.Code == DiagnosticCodes.TypeMismatch);
  }

  [Fact]
  public void MixedBatchLinksTheCodecAndKeepsBothCasesLeakFree() {
    string[] paths = ["stdlib-regex/constructor-type.pino", "stdlib-json/round-trip.pino"];
    var batch = ConformanceRunner.PrepareAndRunShardBatch(paths).BatchResult;
    Assert.True(batch.BuiltAndExecuted, batch.FailureDetail);
    foreach (string path in paths) {
      Assert.True(batch.Outcomes[path].IsClean);
    }
  }

  public static TheoryData<string> JsonCases() {
    var data = new TheoryData<string>();
    foreach (string path in ConformanceRunner.DiscoverCases()) {
      if (path.StartsWith("stdlib-json/", StringComparison.Ordinal)) {
        data.Add(path);
      }
    }
    return data;
  }

  [Theory]
  [MemberData(nameof(JsonCases))]
  public void JsonCasesMatchWithShadowRcDebugRcAndStrictC99(string path) {
    PreparedCase prepared = ConformanceRunner.PrepareCase(path);
    Assert.True(prepared.CompileTimeOutcome is null, prepared.CompileTimeOutcome?.Message);
    EngineRun vm = ConformanceRunner.Run(ConformanceEngine.ReVm, prepared);
    EngineRun native = ConformanceRunner.Run(ConformanceEngine.ReC, prepared);
    foreach (EngineRun run in new[] { vm, native }) {
      CaseVerdict verdict = ConformanceRunner.Judge(path, run);
      Assert.True(verdict.Passed, verdict.Detail);
    }
    Assert.Equal(vm.ExitCode, native.ExitCode);
    Assert.Equal(vm.Stdout.Replace("\r\n", "\n", StringComparison.Ordinal),
        native.Stdout.Replace("\r\n", "\n", StringComparison.Ordinal));

    if (CCompilerDriver.FindReleaseCompiler() is not { } cc) return;
    string root = ConformanceRunner.RepoRoot;
    var objects = RuntimeObjectCache.GetOrBuildGccObjects(root, cc, "-O2", debugRc: true, features: CBuildFeatures.Json);
    string dir = Directory.CreateTempSubdirectory("pino-json-").FullName;
    try {
      string program = Path.Combine(dir, "program.c");
      string exe = Path.Combine(dir, "program.exe");
      File.WriteAllText(program, CEmitter.Emit(prepared.Ir!, prepared.Compilation), CEmitter.Utf8NoBom);
      var build = RuntimeObjectCache.RunWithGccGate(() => CCompilerDriver.RunProcess(cc,
          ["-O2", "-std=c99", "-pedantic-errors", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
           "-DPINO_DEBUG_RC",
           "-Iruntime-re", program, .. objects, "-lm", "-o", exe], root, closeStdin: true));
      Assert.True(build.ExitCode == 0, build.Stderr);
      var run = CCompilerDriver.RunExecutable(exe, failOnLeak: true, closeStdin: true);
      Assert.Equal(vm.ExitCode, run.ExitCode);
      Assert.Equal(vm.Stdout.Replace("\r\n", "\n", StringComparison.Ordinal),
          run.Stdout.Replace("\r\n", "\n", StringComparison.Ordinal));
      if (vm.ExitCode == 101) Assert.Contains("This value cannot be written as JSON.", run.Stderr);
    } finally {
      Directory.Delete(dir, recursive: true);
    }
  }
}
