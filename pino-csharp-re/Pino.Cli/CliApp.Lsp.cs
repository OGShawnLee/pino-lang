using System.Buffers;
using System.Collections.Immutable;
using System.Globalization;
using System.Text;
using System.Text.Json;

using Pino.Cli.Lsp;

namespace Pino.Cli;

public static partial class CliApp {
  private static readonly UTF8Encoding s_lspUtf8 = new(encoderShouldEmitUTF8Identifier: false);

  private static int RunLspFromCli(TextReader stdin, TextWriter stdout, TextWriter stderr, CliEnvironment environment) {
    if (ReferenceEquals(stdin, Console.In) && ReferenceEquals(stdout, Console.Out)) {
      using Stream inputStream = Console.OpenStandardInput();
      using Stream outputStream = Console.OpenStandardOutput();
      return RunLsp(inputStream, outputStream, stderr, environment);
    }

    // Fallback when invoked via TextReader/TextWriter in CLI tests.
    byte[] inputBytes = s_lspUtf8.GetBytes(stdin.ReadToEnd());
    using var memIn = new MemoryStream(inputBytes, writable: false);
    using var memOut = new MemoryStream();
    int exitCode = RunLsp(memIn, memOut, stderr, environment);
    if (memOut.Length > 0) {
      stdout.Write(s_lspUtf8.GetString(memOut.GetBuffer(), 0, (int) memOut.Length));
      stdout.Flush();
    }

    return exitCode;
  }

  internal static int RunLsp(Stream inputStream, Stream outputStream, TextWriter stderr, CliEnvironment environment) {
    ArgumentNullException.ThrowIfNull(inputStream);
    ArgumentNullException.ThrowIfNull(outputStream);
    ArgumentNullException.ThrowIfNull(stderr);
    ArgumentNullException.ThrowIfNull(environment);

    var session = new LspSession(environment, payloadWriter => WriteLspMessage(outputStream, payloadWriter));

    while (!session.ShouldExit) {
      byte[]? payload;
      try {
        payload = ReadLspMessage(inputStream);
      } catch (FormatException ex) {
        WriteError(stderr, "invalid LSP framing: " + ex.Message);
        WriteLspMessage(outputStream, writer => LspSession.WriteError(writer, default, -32700, "Parse error"));
        break;
      } catch (IOException) {
        break;
      }

      if (payload is null) {
        break;
      }

      try {
        using JsonDocument doc = JsonDocument.Parse(payload);
        session.HandleMessage(doc.RootElement);
      } catch (JsonException) {
        WriteLspMessage(outputStream, writer => LspSession.WriteError(writer, default, -32700, "Parse error"));
      } catch (Exception ex) {
        WriteError(stderr, ex.Message);
        WriteLspMessage(outputStream, writer => LspSession.WriteError(writer, default, -32603, "Internal error"));
      }
    }

    return session.ExitCode;
  }

  private static byte[]? ReadLspMessage(Stream stream) {
    var lineBuffer = new List<byte>(64);
    int contentLength = -1;
    bool sawAnyHeaderByte = false;

    while (true) {
      lineBuffer.Clear();
      while (true) {
        int b = stream.ReadByte();
        if (b < 0) {
          if (!sawAnyHeaderByte && lineBuffer.Count == 0) {
            return null;
          }

          return null;
        }

        sawAnyHeaderByte = true;
        if (b == '\n') {
          break;
        }

        if (b != '\r') {
          lineBuffer.Add((byte) b);
        }
      }

      if (lineBuffer.Count == 0) {
        if (contentLength < 0) {
          throw new FormatException("missing Content-Length header");
        }

        break;
      }

      string headerLine = Encoding.ASCII.GetString(lineBuffer.ToArray());
      int colon = headerLine.IndexOf(':');
      if (colon <= 0) {
        continue;
      }

      string headerName = headerLine[..colon].Trim();
      if (headerName.Equals("Content-Length", StringComparison.OrdinalIgnoreCase)) {
        string rawLength = headerLine[(colon + 1)..].Trim();
        if (!int.TryParse(rawLength, NumberStyles.Integer, CultureInfo.InvariantCulture, out int parsed) || parsed < 0) {
          throw new FormatException($"invalid Content-Length value '{rawLength}'");
        }

        contentLength = parsed;
      }
    }

    byte[] payload = new byte[contentLength];
    int totalRead = 0;
    while (totalRead < contentLength) {
      int read = stream.Read(payload, totalRead, contentLength - totalRead);
      if (read <= 0) {
        return null;
      }

      totalRead += read;
    }

    return payload;
  }

  private static void WriteLspMessage(Stream outputStream, Action<Utf8JsonWriter> writeBody) {
    var buffer = new ArrayBufferWriter<byte>(256);
    using (var writer = new Utf8JsonWriter(buffer)) {
      writer.WriteStartObject();
      writeBody(writer);
      writer.WriteEndObject();
    }

    ReadOnlySpan<byte> body = buffer.WrittenSpan;
    string header = string.Create(CultureInfo.InvariantCulture, $"Content-Length: {body.Length}\r\n\r\n");
    byte[] headerBytes = Encoding.ASCII.GetBytes(header);
    outputStream.Write(headerBytes, 0, headerBytes.Length);
    outputStream.Write(body);
    outputStream.Flush();
  }

  private sealed class LspSession(CliEnvironment environment, Action<Action<Utf8JsonWriter>> send) {
    private readonly LspWorkspace _workspace = new(environment.EffectiveWorkingDirectory);
    private bool _shutdownRequested;

    public bool ShouldExit { get; private set; }

    public int ExitCode { get; private set; }

    public void HandleMessage(JsonElement message) {
      if (message.ValueKind != JsonValueKind.Object) {
        send(w => WriteError(w, default, -32600, "Invalid Request"));
        return;
      }

      bool hasId = message.TryGetProperty("id", out JsonElement id);
      if (hasId && id.ValueKind is not (JsonValueKind.String or JsonValueKind.Number or JsonValueKind.Null)) {
        send(w => WriteError(w, default, -32600, "Invalid Request"));
        return;
      }

      if (!message.TryGetProperty("jsonrpc", out JsonElement version)
          || version.ValueKind != JsonValueKind.String
          || !version.ValueEquals("2.0")
          || !message.TryGetProperty("method", out JsonElement methodEl)
          || methodEl.ValueKind != JsonValueKind.String) {
        if (hasId) {
          send(w => WriteError(w, id, -32600, "Invalid Request"));
        }

        return;
      }

      string method = methodEl.GetString()!;
      bool hasParams = message.TryGetProperty("params", out JsonElement parameters);

      if (!hasId) {
        HandleNotification(method, hasParams ? parameters : default);
        return;
      }

      if (_shutdownRequested) {
        send(w => WriteError(w, id, -32600, "Invalid Request: server is shutting down"));
        return;
      }

      HandleRequest(id, method, hasParams ? parameters : default);
    }

    private void HandleRequest(JsonElement id, string method, JsonElement parameters) {
      switch (method) {
        case "initialize":
          HandleInitialize(id, parameters);
          break;

        case "shutdown":
          _shutdownRequested = true;
          send(w => WriteNullResult(w, id));
          break;

        case "textDocument/hover":
          HandleHover(id, parameters);
          break;

        case "textDocument/definition":
          HandleDefinition(id, parameters);
          break;

        case "textDocument/documentSymbol":
          HandleDocumentSymbol(id, parameters);
          break;

        case "textDocument/completion":
          HandleCompletion(id, parameters);
          break;

        case "textDocument/signatureHelp":
          HandleSignatureHelp(id, parameters);
          break;

        case "textDocument/inlayHint":
          HandleInlayHint(id, parameters);
          break;

        case "textDocument/formatting":
          HandleFormatting(id, parameters);
          break;

        default:
          send(w => WriteError(w, id, -32601, $"Method not found: {method}"));
          break;
      }
    }

    private void HandleNotification(string method, JsonElement parameters) {
      switch (method) {
        case "initialized":
          break;

        case "exit":
          ShouldExit = true;
          ExitCode = _shutdownRequested ? 0 : 1;
          break;

        case "textDocument/didOpen":
          HandleDidOpen(parameters);
          break;

        case "textDocument/didChange":
          HandleDidChange(parameters);
          break;

        case "textDocument/didSave":
          HandleDidSave(parameters);
          break;

        case "textDocument/didClose":
          HandleDidClose(parameters);
          break;

        default:
          // Ignore unknown notifications (e.g., $/cancelRequest, $/setTrace, workspace/didChangeConfiguration).
          break;
      }
    }

    private void HandleInitialize(JsonElement id, JsonElement parameters) {
      if (parameters.ValueKind == JsonValueKind.Object) {
        string? rootUri = null;
        if (parameters.TryGetProperty("rootUri", out JsonElement rootUriEl)
            && rootUriEl.ValueKind == JsonValueKind.String) {
          rootUri = rootUriEl.GetString();
        } else if (parameters.TryGetProperty("workspaceFolders", out JsonElement foldersEl)
            && foldersEl.ValueKind == JsonValueKind.Array) {
          foreach (JsonElement folder in foldersEl.EnumerateArray()) {
            if (folder.ValueKind == JsonValueKind.Object
                && folder.TryGetProperty("uri", out JsonElement folderUriEl)
                && folderUriEl.ValueKind == JsonValueKind.String) {
              rootUri = folderUriEl.GetString();
              break;
            }
          }
        }

        if (!string.IsNullOrWhiteSpace(rootUri)) {
          _workspace.WorkspaceRoot = LspUri.UriToFilePath(rootUri);
        }
      }

      send(w => WriteResultObject(w, id, result => {
        result.WriteStartObject("capabilities");
        result.WriteString("positionEncoding", "utf-16");
        result.WriteStartObject("textDocumentSync");
        result.WriteBoolean("openClose", true);
        result.WriteNumber("change", 2);
        result.WriteStartObject("save");
        result.WriteBoolean("includeText", false);
        result.WriteEndObject();
        result.WriteEndObject();
        result.WriteBoolean("hoverProvider", true);
        result.WriteBoolean("definitionProvider", true);
        result.WriteBoolean("documentSymbolProvider", true);
        result.WriteStartObject("completionProvider");
        result.WriteStartArray("triggerCharacters");
        result.WriteStringValue(":");
        result.WriteEndArray();
        result.WriteBoolean("resolveProvider", false);
        result.WriteEndObject();
        result.WriteStartObject("signatureHelpProvider");
        result.WriteStartArray("triggerCharacters");
        result.WriteStringValue("(");
        result.WriteStringValue(",");
        result.WriteEndArray();
        result.WriteEndObject();
        result.WriteBoolean("inlayHintProvider", true);
        result.WriteBoolean("documentFormattingProvider", true);
        result.WriteEndObject();

        result.WriteStartObject("serverInfo");
        result.WriteString("name", "pino-lsp");
        result.WriteString("version", GetVersion());
        result.WriteEndObject();
      }));
    }

    private void HandleDidOpen(JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String
          || !doc.TryGetProperty("text", out JsonElement textEl)
          || textEl.ValueKind != JsonValueKind.String) {
        return;
      }

      string uri = uriEl.GetString()!;
      int version = doc.TryGetProperty("version", out JsonElement verEl) && verEl.TryGetInt32(out int v) ? v : 0;
      string text = textEl.GetString()!;

      _workspace.OpenDocument(uri, version, text);
      PublishDiagnosticsForAllOpenDocuments(priorityUri: uri);
    }

    private void HandleDidChange(JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String
          || !parameters.TryGetProperty("contentChanges", out JsonElement changesEl)
          || changesEl.ValueKind != JsonValueKind.Array) {
        return;
      }

      string uri = uriEl.GetString()!;
      int? version = doc.TryGetProperty("version", out JsonElement verEl) && verEl.TryGetInt32(out int v)
          ? v
          : null;

      var edits = new List<LspTextEdit>();
      foreach (JsonElement change in changesEl.EnumerateArray()) {
        if (change.ValueKind != JsonValueKind.Object
            || !change.TryGetProperty("text", out JsonElement textEl)
            || textEl.ValueKind != JsonValueKind.String) {
          continue;
        }

        LspRange? range = null;
        if (change.TryGetProperty("range", out JsonElement rangeEl)
            && rangeEl.ValueKind == JsonValueKind.Object
            && TryReadRange(rangeEl, out LspRange parsedRange)) {
          range = parsedRange;
        }

        edits.Add(new LspTextEdit(range, textEl.GetString()!));
      }

      if (_workspace.UpdateDocument(uri, version, edits)) {
        PublishDiagnosticsForAllOpenDocuments(priorityUri: uri);
      }
    }

    private void HandleDidSave(JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String) {
        return;
      }

      string uri = uriEl.GetString()!;
      string? text = parameters.TryGetProperty("text", out JsonElement textEl) && textEl.ValueKind == JsonValueKind.String
          ? textEl.GetString()
          : null;

      if (_workspace.SaveDocument(uri, text)) {
        PublishDiagnosticsForAllOpenDocuments(priorityUri: uri);
      }
    }

    private void HandleDidClose(JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String) {
        return;
      }

      string uri = uriEl.GetString()!;
      _workspace.CloseDocument(uri);
      PublishDiagnostics(uri, []);
      PublishDiagnosticsForAllOpenDocuments(priorityUri: null);
    }

    private void HandleHover(JsonElement id, JsonElement parameters) {
      if (!TryReadTextDocumentPosition(parameters, out string? uri, out int line, out int character)) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      LspHover? hover = LspFeatures.GetHover(_workspace, uri!, line, character);
      if (hover is null) {
        send(w => WriteNullResult(w, id));
        return;
      }

      send(w => WriteResultObject(w, id, result => {
        result.WriteStartObject("contents");
        result.WriteString("kind", "markdown");
        result.WriteString("value", hover.Markdown);
        result.WriteEndObject();
        if (hover.Range is { } range) {
          result.WritePropertyName("range");
          WriteRange(result, range);
        }
      }));
    }

    private void HandleDefinition(JsonElement id, JsonElement parameters) {
      if (!TryReadTextDocumentPosition(parameters, out string? uri, out int line, out int character)) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      LspLocation? location = LspFeatures.GetDefinition(_workspace, uri!, line, character);
      if (location is not { } loc) {
        send(w => WriteNullResult(w, id));
        return;
      }

      send(w => WriteResultObject(w, id, result => {
        result.WriteString("uri", loc.Uri);
        result.WritePropertyName("range");
        WriteRange(result, loc.Range);
      }));
    }

    private void HandleDocumentSymbol(JsonElement id, JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      string uri = uriEl.GetString()!;
      ImmutableArray<LspDocumentSymbol> symbols = LspFeatures.GetDocumentSymbols(_workspace, uri);

      send(w => {
        WriteEnvelopeHeader(w, id);
        w.WriteStartArray("result");
        foreach (LspDocumentSymbol symbol in symbols) {
          WriteDocumentSymbol(w, symbol);
        }

        w.WriteEndArray();
      });
    }

    private void HandleCompletion(JsonElement id, JsonElement parameters) {
      if (!TryReadTextDocumentPosition(parameters, out string? uri, out int line, out int character)) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      ImmutableArray<LspCompletionItem> items = LspIntelliSense.GetCompletions(_workspace, uri!, line, character);
      send(w => {
        WriteEnvelopeHeader(w, id);
        w.WriteStartArray("result");
        foreach (LspCompletionItem item in items) {
          w.WriteStartObject();
          w.WriteString("label", item.Label);
          w.WriteNumber("kind", item.Kind);
          if (!string.IsNullOrEmpty(item.Detail)) {
            w.WriteString("detail", item.Detail);
          }

          if (!string.IsNullOrEmpty(item.Documentation)) {
            w.WriteString("documentation", item.Documentation);
          }

          if (!string.IsNullOrEmpty(item.SortText)) {
            w.WriteString("sortText", item.SortText);
          }

          w.WriteEndObject();
        }

        w.WriteEndArray();
      });
    }

    private void HandleSignatureHelp(JsonElement id, JsonElement parameters) {
      if (!TryReadTextDocumentPosition(parameters, out string? uri, out int line, out int character)) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      LspSignatureHelp? help = LspIntelliSense.GetSignatureHelp(_workspace, uri!, line, character);
      if (help is null) {
        send(w => WriteNullResult(w, id));
        return;
      }

      send(w => WriteResultObject(w, id, result => {
        result.WriteStartArray("signatures");
        foreach (LspSignatureInfo sig in help.Signatures) {
          result.WriteStartObject();
          result.WriteString("label", sig.Label);
          if (!string.IsNullOrEmpty(sig.Documentation)) {
            result.WriteString("documentation", sig.Documentation);
          }

          result.WriteStartArray("parameters");
          foreach (LspParameterInfo param in sig.Parameters) {
            result.WriteStartObject();
            result.WriteString("label", param.Label);
            result.WriteEndObject();
          }

          result.WriteEndArray();
          result.WriteEndObject();
        }

        result.WriteEndArray();
        result.WriteNumber("activeSignature", help.ActiveSignature);
        result.WriteNumber("activeParameter", help.ActiveParameter);
      }));
    }

    private void HandleInlayHint(JsonElement id, JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String
          || !parameters.TryGetProperty("range", out JsonElement rangeEl)
          || rangeEl.ValueKind != JsonValueKind.Object
          || !TryReadRange(rangeEl, out LspRange range)) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      string uri = uriEl.GetString()!;
      ImmutableArray<LspInlayHint> hints = LspIntelliSense.GetInlayHints(_workspace, uri, range);
      send(w => {
        WriteEnvelopeHeader(w, id);
        w.WriteStartArray("result");
        foreach (LspInlayHint hint in hints) {
          w.WriteStartObject();
          w.WriteStartObject("position");
          w.WriteNumber("line", hint.Position.Line);
          w.WriteNumber("character", hint.Position.Character);
          w.WriteEndObject();
          w.WriteString("label", hint.Label);
          w.WriteNumber("kind", hint.Kind);
          w.WriteBoolean("paddingLeft", hint.PaddingLeft);
          w.WriteBoolean("paddingRight", hint.PaddingRight);
          w.WriteEndObject();
        }

        w.WriteEndArray();
      });
    }

    private void HandleFormatting(JsonElement id, JsonElement parameters) {
      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String) {
        send(w => WriteError(w, id, -32602, "Invalid params"));
        return;
      }

      string uri = uriEl.GetString()!;
      LspTextEdit? edit = LspFeatures.GetFormattingEdit(_workspace, uri);

      send(w => {
        WriteEnvelopeHeader(w, id);
        w.WriteStartArray("result");
        if (edit is { Range: { } range } formattingEdit) {
          w.WriteStartObject();
          w.WritePropertyName("range");
          WriteRange(w, range);
          w.WriteString("newText", formattingEdit.Text);
          w.WriteEndObject();
        }

        w.WriteEndArray();
      });
    }

    private void PublishDiagnosticsForAllOpenDocuments(string? priorityUri) {
      if (priorityUri is not null && _workspace.GetSnapshot(priorityUri) is { } primary) {
        PublishDiagnostics(primary.Uri, LspFeatures.GetDiagnostics(primary));
      }

      foreach (string openUri in _workspace.OpenUris) {
        if (priorityUri is not null && string.Equals(openUri, priorityUri, StringComparison.Ordinal)) {
          continue;
        }

        if (_workspace.GetSnapshot(openUri) is { } snapshot) {
          PublishDiagnostics(snapshot.Uri, LspFeatures.GetDiagnostics(snapshot));
        }
      }
    }

    private void PublishDiagnostics(string uri, ImmutableArray<LspDiagnostic> diagnostics) {
      send(w => {
        w.WriteString("jsonrpc", "2.0");
        w.WriteString("method", "textDocument/publishDiagnostics");
        w.WriteStartObject("params");
        w.WriteString("uri", uri);
        w.WriteStartArray("diagnostics");
        foreach (LspDiagnostic diag in diagnostics) {
          w.WriteStartObject();
          w.WritePropertyName("range");
          WriteRange(w, diag.Range);
          w.WriteNumber("severity", diag.Severity);
          w.WriteString("code", diag.Code);
          w.WriteString("source", diag.Source);
          w.WriteString("message", diag.Message);
          w.WriteEndObject();
        }

        w.WriteEndArray();
        w.WriteEndObject();
      });
    }

    private static bool TryReadTextDocumentPosition(
        JsonElement parameters,
        out string? uri,
        out int line,
        out int character) {
      uri = null;
      line = 0;
      character = 0;

      if (parameters.ValueKind != JsonValueKind.Object
          || !parameters.TryGetProperty("textDocument", out JsonElement doc)
          || doc.ValueKind != JsonValueKind.Object
          || !doc.TryGetProperty("uri", out JsonElement uriEl)
          || uriEl.ValueKind != JsonValueKind.String
          || !parameters.TryGetProperty("position", out JsonElement pos)
          || pos.ValueKind != JsonValueKind.Object
          || !TryReadPosition(pos, out LspPosition parsed)) {
        return false;
      }

      uri = uriEl.GetString();
      line = parsed.Line;
      character = parsed.Character;
      return uri is not null;
    }

    private static bool TryReadRange(JsonElement element, out LspRange range) {
      range = default;
      if (!element.TryGetProperty("start", out JsonElement startEl)
          || startEl.ValueKind != JsonValueKind.Object
          || !element.TryGetProperty("end", out JsonElement endEl)
          || endEl.ValueKind != JsonValueKind.Object
          || !TryReadPosition(startEl, out LspPosition start)
          || !TryReadPosition(endEl, out LspPosition end)) {
        return false;
      }

      range = new LspRange(start, end);
      return true;
    }

    private static bool TryReadPosition(JsonElement element, out LspPosition position) {
      position = default;
      if (!element.TryGetProperty("line", out JsonElement lineEl)
          || !lineEl.TryGetInt32(out int line)
          || !element.TryGetProperty("character", out JsonElement charEl)
          || !charEl.TryGetInt32(out int character)) {
        return false;
      }

      position = new LspPosition(line, character);
      return true;
    }

    private static void WriteEnvelopeHeader(Utf8JsonWriter writer, JsonElement id) {
      writer.WriteString("jsonrpc", "2.0");
      writer.WritePropertyName("id");
      if (id.ValueKind == JsonValueKind.Undefined) {
        writer.WriteNullValue();
      } else {
        id.WriteTo(writer);
      }
    }

    private static void WriteNullResult(Utf8JsonWriter writer, JsonElement id) {
      WriteEnvelopeHeader(writer, id);
      writer.WriteNull("result");
    }

    private static void WriteResultObject(Utf8JsonWriter writer, JsonElement id, Action<Utf8JsonWriter> writeResult) {
      WriteEnvelopeHeader(writer, id);
      writer.WriteStartObject("result");
      writeResult(writer);
      writer.WriteEndObject();
    }

    public static void WriteError(Utf8JsonWriter writer, JsonElement id, int code, string message) {
      WriteEnvelopeHeader(writer, id);
      writer.WriteStartObject("error");
      writer.WriteNumber("code", code);
      writer.WriteString("message", message);
      writer.WriteEndObject();
    }

    private static void WriteRange(Utf8JsonWriter writer, LspRange range) {
      writer.WriteStartObject();
      writer.WriteStartObject("start");
      writer.WriteNumber("line", range.Start.Line);
      writer.WriteNumber("character", range.Start.Character);
      writer.WriteEndObject();
      writer.WriteStartObject("end");
      writer.WriteNumber("line", range.End.Line);
      writer.WriteNumber("character", range.End.Character);
      writer.WriteEndObject();
      writer.WriteEndObject();
    }

    private static void WriteDocumentSymbol(Utf8JsonWriter writer, LspDocumentSymbol symbol) {
      writer.WriteStartObject();
      writer.WriteString("name", symbol.Name);
      if (!string.IsNullOrEmpty(symbol.Detail)) {
        writer.WriteString("detail", symbol.Detail);
      }

      writer.WriteNumber("kind", symbol.Kind);
      writer.WritePropertyName("range");
      WriteRange(writer, symbol.Range);
      writer.WritePropertyName("selectionRange");
      WriteRange(writer, symbol.SelectionRange);
      if (!symbol.Children.IsDefaultOrEmpty) {
        writer.WriteStartArray("children");
        foreach (LspDocumentSymbol child in symbol.Children) {
          WriteDocumentSymbol(writer, child);
        }

        writer.WriteEndArray();
      }

      writer.WriteEndObject();
    }
  }
}
