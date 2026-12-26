using System.Globalization;
using System.Text;
using System.Text.Json;

using Pino.Compiler.Checking;
using Pino.Compiler.CodeGen.C;
using Pino.Compiler.Diagnostics;
using Pino.Compiler.IR;
using Pino.Compiler.IR.Passes;
using Pino.Compiler.Text;

namespace Pino.Cli;

public static partial class CliApp {
  internal static int RunMcp(TextReader input, TextWriter output, TextWriter stderr, CliEnvironment environment) {
    // MCP pipes carry UTF-8 even when the Windows console uses a legacy input code page.
    using var pipe = Console.IsInputRedirected && ReferenceEquals(input, Console.In)
        ? new StreamReader(Console.OpenStandardInput(), Encoding.UTF8)
        : null;
    input = pipe ?? input;
    var session = new McpSession(environment);
    while (input.ReadLine() is string line) {
      string? response;
      try {
        using var document = JsonDocument.Parse(line);
        response = session.Handle(document.RootElement);
      } catch (JsonException) {
        response = McpSession.Error(default, -32700, "Parse error");
      } catch (Exception ex) {
        WriteError(stderr, ex.Message);
        response = McpSession.Error(default, -32603, "Internal error");
      }

      if (response is not null) {
        output.Write(response);
        output.Write('\n');
        output.Flush();
      }
    }

    return 0;
  }

  private sealed class McpSession(CliEnvironment environment) {
    private static readonly Dictionary<string, IrPassStop> s_passes = new() {
      ["pre-rc"] = IrPassStop.PreRc,
      ["inline"] = IrPassStop.Inline,
      ["rc"] = IrPassStop.Rc,
      ["moves"] = IrPassStop.Moves,
      ["reuse"] = IrPassStop.Reuse,
      ["borrows"] = IrPassStop.Borrows,
      ["fusion"] = IrPassStop.Fusion,
      ["drop-spec"] = IrPassStop.DropSpec,
      ["uniqueness"] = IrPassStop.Uniqueness,
      ["bce"] = IrPassStop.Bce,
      ["all"] = IrPassStop.All,
    };

    // Each tool takes one required string. Its optional fields drive both discovery and validation.
    private sealed record Field(string Name, string Type, string[]? Choices = null);
    private sealed record Tool(string Name, string Description, string Required, Field[] Options);

    private static readonly Tool[] s_tools = [
      new("pino_check", "Check Pino source and return diagnostics with source locations.", "code", [
        new("filename", "string"),
      ]),
      new("pino_run", "Run trusted Pino source with local file access. The VM defaults to 5,000,000 steps. Use opt and stats with the C engine.", "code", [
        new("engine", "string", ["vm", "c"]),
        new("opt", "string", ["low", "medium", "high"]),
        new("check_memory", "boolean"),
        new("stats", "boolean"),
        new("max_steps", "integer"),
      ]),
      new("pino_ir", "Print Pino intermediate code after a selected pass, optionally for a single function.", "code", [
        new("pass", "string", [.. s_passes.Keys]),
        new("fn", "string"),
      ]),
      new("pino_explain", "Explain a Pino diagnostic code such as PN1018.", "code", []),
      new("pino_spec_lookup", "Find Pino rules by ID, file or summary. Returns 20 by default and at most 100.", "query", [
        new("limit", "integer"),
      ]),
    ];

    private sealed record Rule(string Id, string File, int Line, string Section, string Summary);
    private Rule[]? _rules;

    public string? Handle(JsonElement request) {
      if (request.ValueKind != JsonValueKind.Object) {
        return Error(default, -32600, "Invalid Request");
      }

      bool hasId = request.TryGetProperty("id", out var id);
      if (hasId && id.ValueKind is not (JsonValueKind.String or JsonValueKind.Number or JsonValueKind.Null)) {
        return Error(default, -32600, "Invalid Request");
      }

      if (!request.TryGetProperty("jsonrpc", out var version) || version.ValueKind != JsonValueKind.String ||
          !version.ValueEquals("2.0") || !request.TryGetProperty("method", out var method) || method.ValueKind != JsonValueKind.String) {
        return Error(id, -32600, "Invalid Request");
      }

      if (!hasId) {
        return null;
      }

      return method.GetString() switch {
        "initialize" => Reply(id, Initialize),
        "ping" => Reply(id, _ => { }),
        "tools/list" => Reply(id, ListTools),
        "tools/call" => Call(id, request),
        _ => Error(id, -32601, "Method not found"),
      };
    }

    private static string Reply(JsonElement id, Action<Utf8JsonWriter> write, bool error = false) =>
        JsonObject(writer => {
          writer.WriteString("jsonrpc", "2.0");
          writer.WritePropertyName("id");
          if (id.ValueKind == JsonValueKind.Undefined) {
            writer.WriteNullValue();
          } else {
            id.WriteTo(writer);
          }

          writer.WriteStartObject(error ? "error" : "result");
          write(writer);
          writer.WriteEndObject();
        });

    public static string Error(JsonElement id, int code, string message) =>
        Reply(id, writer => {
          writer.WriteNumber("code", code);
          writer.WriteString("message", message);
        }, error: true);

    private static void Initialize(Utf8JsonWriter writer) {
      writer.WriteString("protocolVersion", "2024-11-05");
      writer.WriteStartObject("capabilities");
      writer.WriteStartObject("tools");
      writer.WriteEndObject();
      writer.WriteEndObject();
      writer.WriteStartObject("serverInfo");
      writer.WriteString("name", "pino");
      writer.WriteString("version", GetVersion());
      writer.WriteEndObject();
    }

    private static void ListTools(Utf8JsonWriter writer) {
      writer.WriteStartArray("tools");
      foreach (Tool tool in s_tools) {
        writer.WriteStartObject();
        writer.WriteString("name", tool.Name);
        writer.WriteString("description", tool.Description);
        writer.WriteStartObject("inputSchema");
        writer.WriteString("type", "object");
        writer.WriteStartArray("required");
        writer.WriteStringValue(tool.Required);
        writer.WriteEndArray();
        writer.WriteStartObject("properties");
        writer.WriteStartObject(tool.Required);
        writer.WriteString("type", "string");
        writer.WriteEndObject();
        foreach (Field field in tool.Options) {
          writer.WriteStartObject(field.Name);
          writer.WriteString("type", field.Type);
          if (field.Choices is { } choices) {
            writer.WriteStartArray("enum");
            foreach (string choice in choices) {
              writer.WriteStringValue(choice);
            }

            writer.WriteEndArray();
          } else if (field.Type == "integer") {
            writer.WriteNumber("minimum", 1);
          }

          writer.WriteEndObject();
        }

        writer.WriteEndObject();
        writer.WriteEndObject();
        writer.WriteEndObject();
      }

      writer.WriteEndArray();
    }

    private static bool ValidArguments(Tool tool, JsonElement args) {
      if (args.ValueKind != JsonValueKind.Object || !args.TryGetProperty(tool.Required, out var required) ||
          required.ValueKind != JsonValueKind.String) {
        return false;
      }

      foreach (Field field in tool.Options) {
        if (!args.TryGetProperty(field.Name, out var value)) {
          continue;
        }

        bool valid = field.Type switch {
          "boolean" => value.ValueKind is JsonValueKind.True or JsonValueKind.False,
          "integer" => value.ValueKind == JsonValueKind.Number && value.TryGetInt32(out int n) && n > 0,
          "string" => value.ValueKind == JsonValueKind.String && (field.Choices is null || field.Choices.Contains(value.GetString())),
          _ => false,
        };
        if (!valid) {
          return false;
        }
      }

      return true;
    }

    private string Call(JsonElement id, JsonElement request) {
      if (!request.TryGetProperty("params", out var parameters) || parameters.ValueKind != JsonValueKind.Object ||
          !parameters.TryGetProperty("name", out var name) || name.ValueKind != JsonValueKind.String ||
          Array.Find(s_tools, tool => name.ValueEquals(tool.Name)) is not { } tool ||
          !parameters.TryGetProperty("arguments", out var args) || !ValidArguments(tool, args)) {
        return Error(id, -32602, "Invalid params");
      }

      bool ok = false;
      string payload;
      try {
        payload = JsonObject(writer => {
          string value = args.GetProperty(tool.Required).GetString()!;
          ok = tool.Name switch {
            "pino_explain" => Explain(writer, value),
            "pino_spec_lookup" => Lookup(writer, value, args),
            _ => Compile(writer, tool.Name, value, args),
          };
          writer.WriteBoolean("ok", ok);
        });
      } catch (Exception ex) {
        ok = false;
        payload = JsonObject(writer => {
          writer.WriteBoolean("ok", false);
          writer.WriteString("error", $"Pino could not complete this request. {OneLine(ex.Message)}");
        });
      }

      return Reply(id, writer => {
        writer.WriteStartArray("content");
        writer.WriteStartObject();
        writer.WriteString("type", "text");
        writer.WriteString("text", payload);
        writer.WriteEndObject();
        writer.WriteEndArray();
        writer.WriteBoolean("isError", !ok);
      });
    }

    private bool Compile(Utf8JsonWriter writer, string tool, string code, JsonElement args) {
      string file = tool == "pino_check" && args.TryGetProperty("filename", out var filename) ? filename.GetString()! : "<mcp>";
      Compilation compilation = CompileSource(new SourceText(code, file), environment);
      var (errors, warnings) = Count(compilation.Diagnostics);
      if (tool == "pino_check") {
        writer.WriteNumber("errorCount", errors);
        writer.WriteNumber("warningCount", warnings);
      }

      if (tool == "pino_check" || !compilation.Diagnostics.IsEmpty) {
        var models = compilation.SemanticModels.OrderByDescending(m => m == compilation.RootModel)
            .ThenBy(m => m.Tree.Source.FilePath, StringComparer.Ordinal);
        WriteDiagnostics(writer, models.SelectMany(m => m.Diagnostics.Select(d => (m.Tree.Source, d))));
      }

      return tool switch {
        "pino_run" => RunProgram(writer, args, compilation),
        "pino_ir" => errors == 0 && PrintIr(writer, args, compilation),
        _ => errors == 0,
      };
    }

    private static bool PrintIr(Utf8JsonWriter writer, JsonElement args, Compilation compilation) {
      IrModule module = IrLowerer.Lower(compilation);
      IrPassStop stop = args.TryGetProperty("pass", out var pass) ? s_passes[pass.GetString()!] : IrPassStop.All;
      IrPassPipeline.RunUpTo(module, stop, new IrPassOptions(OptimizeRc: !s_noRcOpt.Value));
      if (!args.TryGetProperty("fn", out var filter)) {
        writer.WriteString("ir", IrPrinter.Print(module));
        return true;
      }

      string name = filter.GetString()!;
      string ir = string.Concat(module.Functions
          .Where(fn => fn.Name == name || fn.Name.EndsWith("::" + name, StringComparison.Ordinal))
          .Select(fn => IrPrinter.PrintFunction(module, fn)));
      if (ir.Length == 0) {
        writer.WriteString("error", $"No function named '{name}' was found.");
        return false;
      }

      writer.WriteString("ir", ir);
      return true;
    }

    private bool RunProgram(Utf8JsonWriter writer, JsonElement args, Compilation compilation) {
      using var stdout = new StringWriter(CultureInfo.InvariantCulture);
      using var stderr = new StringWriter(CultureInfo.InvariantCulture);
      var options = new DiagnosticRenderOptions { Voice = DiagnosticVoice.Plain };
      bool checkMemory = args.TryGetProperty("check_memory", out var check) && check.GetBoolean();
      bool native = args.TryGetProperty("engine", out var engine) && engine.ValueEquals("c");
      // Enforce the capability before invoking a compiler or native executable.
      // Run restricted programs in the VM so Pino can handle PermissionDenied.
      if (native && !compilation.Diagnostics.Any(d => d.Severity == DiagnosticSeverity.Error)
          && IrLowerer.Lower(compilation).Functions.Any(fn => fn.Blocks.Any(block =>
              block.Instructions.Any(i => i is CallRuntime { Op: IrRuntimeOp.ExecProcess })))) {
        native = false;
      }
      bool stats = native && args.TryGetProperty("stats", out var report) && report.GetBoolean();
      int exitCode;
      if (native) {
        string? levelName = args.TryGetProperty("opt", out var opt) ? opt.GetString() : null;
        COptLevel level = levelName switch {
          "medium" => COptLevel.Medium,
          "high" => COptLevel.High,
          _ => COptLevel.Low,
        };
        exitCode = RunWithCEngine("<mcp>", "<mcp>", level, checkMemory, options, stdout, stderr, environment,
            CancellationToken.None, compilation, stats, closeStdin: true, timeout: TimeSpan.FromSeconds(30));
      } else {
        int maxSteps = args.TryGetProperty("max_steps", out var steps) ? steps.GetInt32() : 5_000_000;
        exitCode = RunOnVm("<mcp>", "<mcp>", checkMemory, options, TextReader.Null, stdout, stderr,
            CancellationToken.None, compilation, maxSteps, allowProcesses: false);
      }

      string errorOutput = stderr.ToString();
      writer.WriteNumber("exitCode", exitCode);
      writer.WriteString("stdout", stdout.ToString());
      writer.WriteString("stderr", errorOutput);
      int start = stats ? errorOutput.LastIndexOf("PINO_STATS allocs=", StringComparison.Ordinal) : -1;
      if (start >= 0) {
        string line = errorOutput[start..].Split('\n', 2)[0];
        writer.WriteStartObject("stats");
        foreach (string pair in line.Split(' ').Skip(1)) {
          int separator = pair.IndexOf('=');
          if (separator > 0 && ulong.TryParse(pair.AsSpan(separator + 1), CultureInfo.InvariantCulture, out ulong count)) {
            writer.WriteNumber(pair[..separator], count);
          }
        }

        writer.WriteEndObject();
      }

      return exitCode == 0;
    }

    private static bool Explain(Utf8JsonWriter writer, string code) {
      writer.WriteString("code", code);
      if (!DiagnosticExplanations.TryGet(code, out string? explanation)) {
        writer.WriteString("error", $"There's no explanation for '{code.ToUpperInvariant()}' yet.");
        return false;
      }

      writer.WriteString("explanation", explanation);
      return true;
    }

    private Rule[]? LoadRules() {
      foreach (string start in new[] { environment.EffectiveWorkingDirectory, environment.EffectiveExecutableDirectory }) {
        for (DirectoryInfo? dir = new(start); dir is not null; dir = dir.Parent) {
          string file = Path.Combine(dir.FullName, "spec", "rules.json");
          if (!File.Exists(file)) {
            continue;
          }

          using var document = JsonDocument.Parse(File.ReadAllBytes(file));
          return document.RootElement.GetProperty("rules").EnumerateArray()
              .Select(r => new Rule(r.GetProperty("id").GetString()!, r.GetProperty("file").GetString()!,
                  r.GetProperty("line").GetInt32(), r.GetProperty("section").GetString()!, r.GetProperty("summary").GetString()!))
              .ToArray();
        }
      }

      return null;
    }

    private bool Lookup(Utf8JsonWriter writer, string query, JsonElement args) {
      _rules ??= LoadRules();
      if (_rules is null) {
        writer.WriteString("error", "Pino could not find spec/rules.json. Start the server in a Pino repository.");
        return false;
      }

      int limit = args.TryGetProperty("limit", out var value) ? Math.Min(value.GetInt32(), 100) : 20;
      const StringComparison comparison = StringComparison.OrdinalIgnoreCase;
      var matches = _rules.Where(r => r.Id.Contains(query, comparison) || r.File.Contains(query, comparison)
          || r.Summary.Contains(query, comparison)).ToList();
      writer.WriteString("query", query);
      writer.WriteNumber("totalMatches", matches.Count);
      writer.WriteStartArray("rules");
      foreach (Rule rule in matches.OrderByDescending(r => r.Id.Equals(query, comparison)).Take(limit)) {
        writer.WriteStartObject();
        writer.WriteString("id", rule.Id);
        writer.WriteString("file", rule.File);
        writer.WriteNumber("line", rule.Line);
        writer.WriteString("section", rule.Section);
        writer.WriteString("summary", rule.Summary);
        writer.WriteEndObject();
      }

      writer.WriteEndArray();
      return true;
    }
  }
}
