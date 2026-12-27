using System.Buffers;
using System.Text;
using System.Text.Unicode;

using Pino.Compiler.IR;

namespace Pino.Vm;

public sealed partial class PinoVm {
  private const int HttpLineLimit = 8192;
  private const int HttpHeaderLimit = 32768;
  private const int HttpBodyLimit = 1048576;
  private const int HttpFieldLimit = 100;
  private const string HttpTimeout = "The connection timed out.";

  private sealed class HttpMessage {
    public string Method = "";
    public string Target = "";
    public int Status;
    public readonly List<(string Name, string Value)> Headers = [];
    public byte[] Body = [];
  }

  private PinoValue ExecHttp(CompiledFunc func, PinoValue[] regs, CallRuntime call, IrTypeId result) {
    if (call.Op is IrRuntimeOp.HttpAccept or IrRuntimeOp.HttpReadRequest or IrRuntimeOp.HttpWriteResponse) {
      return ExecHttpServer(func, regs, call, result);
    }
    PinoValue Error(VmFileError error) => MakeIoError(result, error, "");
    PinoValue Invalid() => Error(new(VmFileErrorKind.Other, "Invalid HTTP request."));
    var net = _host.Net;
    if (net is NullVmNet) return Error(new(VmFileErrorKind.PermissionDenied, "Network access is disabled."));

    ReadOnlySpan<byte> Arg(int index) => StrFrom(func, regs, call.Arguments[index]).Span;
    bool get = call.Op == IrRuntimeOp.HttpGet;
    var wire = new ArrayBufferWriter<byte>();
    if (!EncodeHttpRequest(get ? "GET"u8 : Arg(0), Arg(get ? 0 : 1),
        get ? null : VecFrom(func, regs, call.Arguments[2]), get ? [] : Arg(3), wire, out var address)) return Invalid();
    if (net.Connect(address, out var stream) is { } connectError) return Error(connectError);
    using (stream) {
      if (WriteHttp(net, stream!, wire.WrittenSpan) is { } writeError) return Error(writeError);
      var msg = new HttpMessage();
      if (ReadHttp(net, stream!, false, msg, out _) is { } readError) return Error(readError);
      return MakeUnion(result, "Success", HttpValue(msg, VariantFieldType(result, "Success", 0)));
    }
  }

  private PinoValue HttpValue(HttpMessage msg, IrTypeId type) {
    var record = (IrStructType) _types.GetType(type);
    bool request = msg.Status == 0;
    var headers = Alloc(new PinoVmVec(msg.Headers.Count), record.Fields[request ? 2 : 1].Type);
    foreach (var (name, value) in msg.Headers) {
      headers.Add(PinoValue.FromObject(new PinoValue[] { NewStringValue(name), NewStringValue(value) }));
    }
    var body = Alloc(new PinoVmString(msg.Body, 0, msg.Body.Length), _types.String);
    PinoValue[] fields = request
        ? [NewStringValue(msg.Method), NewStringValue(msg.Target), PinoValue.FromObject(headers), PinoValue.FromObject(body)]
        : [PinoValue.FromInt(msg.Status), PinoValue.FromObject(headers), PinoValue.FromObject(body)];
    return PinoValue.FromObject(fields);
  }

  private PinoValue ExecHttpServer(CompiledFunc func, PinoValue[] regs, CallRuntime call, IrTypeId result) {
    var socket = UseObject((PinoVmSocket) Val(func, regs, call.Arguments[0]).Obj!, "HTTP socket");
    if (call.Op == IrRuntimeOp.HttpAccept) {
      // Accept can block indefinitely. Check cancellation before entering the host
      // even between the VM's periodic backward-branch cancellation polls.
      _options.CancellationToken.ThrowIfCancellationRequested();
      var listener = (IVmTcpListener) socket.Handle!;
      if (listener.Accept(out var peer) is { } error) return MakeIoError(result, error, "");
      var option = VariantFieldType(result, "Success", 0);
      // A host can end service cleanly by returning neither a peer nor an error.
      if (peer is null) return MakeUnion(result, "Success", MakeNone(option));
      var resource = Alloc(new PinoVmSocket(peer), VariantFieldType(option, "Some", 0));
      (_openSockets ??= []).Add(resource);
      return MakeUnion(result, "Success", MakeSome(option, PinoValue.FromObject(resource)));
    }

    var stream = (IVmTcpStream) socket.Handle!;
    var net = _host.Net;
    if (call.Op == IrRuntimeOp.HttpReadRequest) {
      var msg = new HttpMessage();
      if (ReadHttp(net, stream, true, msg, out int rejection) is null) {
        return MakeSome(result, HttpValue(msg, VariantFieldType(result, "Some", 0)));
      }
      SendHttpError(net, stream, rejection);
      return MakeNone(result);
    }

    var fields = Fields(Val(func, regs, call.Arguments[1]));
    var headers = UseObject((PinoVmVec) fields[1].Obj!, "HTTP response headers");
    var body = UseObject((PinoVmString) fields[2].Obj!, "HTTP response body");
    var wire = new ArrayBufferWriter<byte>();
    if (EncodeHttpResponse(fields[0].Raw, headers, body.Span, wire)) {
      // A failed write can already have transmitted a prefix. Never retry it.
      WriteHttp(net, stream, wire.WrittenSpan);
    } else {
      SendHttpError(net, stream, 500);
    }
    return default;
  }

  private void SendHttpError(IVmNet net, IVmTcpStream stream, int status) {
    var wire = new ArrayBufferWriter<byte>();
    EncodeHttpResponse(status, null, [], wire);
    WriteHttp(net, stream, wire.WrittenSpan);
  }

  private static bool HttpAuthority(ReadOnlySpan<byte> host) {
    int colon = host.IndexOf((byte) ':');
    if (colon >= 0) {
      int port = 0;
      foreach (byte b in host[(colon + 1)..]) {
        if (!char.IsAsciiDigit((char) b)) return false;
        port = port * 10 + b - '0';
        if (port > 65535) return false;
      }
      if (port == 0) return false;
      host = host[..colon];
    }
    if (host.Length is 0 or > 254) return false;
    if (host[^1] == '.') host = host[..^1];
    foreach (var range in host.Split((byte) '.')) {
      var label = host[range];
      if (label.Length is 0 or > 63 || label[0] == '-' || label[^1] == '-') return false;
      foreach (byte b in label) {
        if (!char.IsAsciiLetterOrDigit((char) b) && b != '-') return false;
      }
    }
    return true;
  }

  private static bool HttpTarget(ReadOnlySpan<byte> path) {
    if (path.IsEmpty || path[0] != '/') return false;
    for (int i = 1; i < path.Length; i++) {
      byte b = path[i];
      if (b == '%') {
        if (i + 2 >= path.Length || !char.IsAsciiHexDigit((char) path[i + 1])
            || !char.IsAsciiHexDigit((char) path[i + 2])) return false;
        i += 2;
      } else if (!char.IsAsciiLetterOrDigit((char) b) && !"-._~!$&'()*+,;=:@/?"u8.Contains(b)) return false;
    }
    return true;
  }

  private static bool HttpToken(ReadOnlySpan<byte> name) {
    foreach (byte b in name) {
      if (!char.IsAsciiLetterOrDigit((char) b) && !"!#$%&'*+-.^_`|~"u8.Contains(b)) return false;
    }
    return !name.IsEmpty;
  }

  private static bool HttpText(ReadOnlySpan<byte> text) =>
      !text.ContainsAnyInRange((byte) 0, (byte) 31) && !text.Contains((byte) 127) && Utf8.IsValid(text);

  private bool EncodeHttpRequest(ReadOnlySpan<byte> method, ReadOnlySpan<byte> url, PinoVmVec? headers,
      ReadOnlySpan<byte> body, ArrayBufferWriter<byte> wire, out byte[] address) {
    address = [];
    if ((!method.SequenceEqual("GET"u8) && !method.SequenceEqual("POST"u8))
        || url.Length is < 8 or > HttpHeaderLimit + HttpLineLimit || !Ascii.EqualsIgnoreCase(url[..7], "http://"u8)) return false;
    var rest = url[7..];
    int split = rest.IndexOfAny((byte) '/', (byte) '?');
    var host = split < 0 ? rest : rest[..split];
    var path = split < 0 ? [] : rest[split..];
    if (!HttpAuthority(host) || path.Length > HttpLineLimit) return false;
    if (path.IsEmpty || path[0] == '?') path = (byte[]) [(byte) '/', .. path];
    if (!HttpTarget(path) || method.Length + path.Length + 10 > HttpLineLimit) return false;
    wire.Write(method);
    wire.Write(" "u8);
    wire.Write(path);
    wire.Write(" HTTP/1.1\r\n"u8);
    if (!EncodeHttpFields(wire, host, headers, body, false)) return false;
    address = host.Contains((byte) ':') ? host.ToArray() : [.. host, .. ":80"u8];
    return true;
  }

  private bool EncodeHttpResponse(long status, PinoVmVec? headers, ReadOnlySpan<byte> body, ArrayBufferWriter<byte> wire) {
    if (status is < 200 or > 599) return false;
    wire.Write("HTTP/1.1 "u8);
    WriteHttpNumber(wire, (int) status);
    ReadOnlySpan<byte> reason = status switch {
      200 => " OK\r\n"u8,
      204 => " No Content\r\n"u8,
      304 => " Not Modified\r\n"u8,
      400 => " Bad Request\r\n"u8,
      408 => " Request Timeout\r\n"u8,
      413 => " Payload Too Large\r\n"u8,
      431 => " Request Header Fields Too Large\r\n"u8,
      500 => " Internal Server Error\r\n"u8,
      501 => " Not Implemented\r\n"u8,
      _ => " \r\n"u8,
    };
    wire.Write(reason);
    return EncodeHttpFields(wire, [], headers, body, status is 204 or 304);
  }

  private bool EncodeHttpFields(ArrayBufferWriter<byte> wire, ReadOnlySpan<byte> host, PinoVmVec? headers,
      ReadOnlySpan<byte> body, bool omitLength) {
    int count = headers?.Count ?? 0;
    int reserved = 1 + (host.IsEmpty ? 0 : 1) + (omitLength ? 0 : 1);
    if (count > HttpFieldLimit - reserved || body.Length > HttpBodyLimit || (omitLength && !body.IsEmpty)
        || !Utf8.IsValid(body)) return false;
    int start = wire.WrittenCount;
    if (!host.IsEmpty) {
      if (host.Length > HttpHeaderLimit - 8) return false;
      wire.Write("Host: "u8);
      wire.Write(host);
      wire.Write("\r\n"u8);
    }
    wire.Write("Connection: close\r\n"u8);
    if (!omitLength) {
      wire.Write("Content-Length: "u8);
      WriteHttpNumber(wire, body.Length);
      wire.Write("\r\n"u8);
    }
    for (int i = 0; i < count; i++) {
      var fields = Fields(headers!.Items[i]);
      var name = UseObject((PinoVmString) fields[0].Obj!, "HTTP header name").Span;
      var value = UseObject((PinoVmString) fields[1].Obj!, "HTTP header value").Span;
      if (name.Length > HttpHeaderLimit || value.Length > HttpHeaderLimit
          || wire.WrittenCount - start + name.Length + value.Length + 4 > HttpHeaderLimit
          || !HttpToken(name) || !HttpText(value) || Ascii.EqualsIgnoreCase(name, "host"u8)
          || Ascii.EqualsIgnoreCase(name, "connection"u8) || Ascii.EqualsIgnoreCase(name, "content-length"u8)
          || Ascii.EqualsIgnoreCase(name, "transfer-encoding"u8)) return false;
      wire.Write(name);
      wire.Write(": "u8);
      wire.Write(value);
      wire.Write("\r\n"u8);
    }
    wire.Write("\r\n"u8);
    if (wire.WrittenCount - start > HttpHeaderLimit) return false;
    wire.Write(body);
    return true;
  }

  private static VmFileError? WriteHttp(IVmNet net, IVmTcpStream stream, ReadOnlySpan<byte> wire) {
    long deadline = net.MonotonicMs + 30000;
    while (!wire.IsEmpty) {
      if (net.MonotonicMs >= deadline) return new(VmFileErrorKind.Other, HttpTimeout);
      if (stream.Write(wire, deadline, out int n) is { } error) return error;
      if (n <= 0 || n > wire.Length) return new(VmFileErrorKind.Other, "Could not write to the connection.");
      wire = wire[n..];
    }
    return null;
  }

  private static void WriteHttpNumber(ArrayBufferWriter<byte> wire, int number) {
    System.Buffers.Text.Utf8Formatter.TryFormat(number, wire.GetSpan(11), out int written);
    wire.Advance(written);
  }

  private static bool HttpStartLine(ReadOnlySpan<byte> line, bool request, HttpMessage msg, ref int rejection) {
    if (!request) {
      if (line.Length < 13 || !line.StartsWith("HTTP/1.1 "u8) || line[9] < '2' || line[9] > '5'
          || !char.IsAsciiDigit((char) line[10]) || !char.IsAsciiDigit((char) line[11])
          || line[12] != ' ' || !HttpText(line[13..])) return false;
      msg.Status = (line[9] - '0') * 100 + (line[10] - '0') * 10 + line[11] - '0';
      return true;
    }
    int space = line.IndexOf((byte) ' ');
    if (space < 1 || space + 10 >= line.Length || !line.EndsWith(" HTTP/1.1"u8)
        || !HttpToken(line[..space]) || !HttpTarget(line[(space + 1)..^9])) return false;
    msg.Method = Encoding.ASCII.GetString(line[..space]);
    if (msg.Method is not ("GET" or "POST")) {
      rejection = 501;
      return false;
    }
    msg.Target = Encoding.ASCII.GetString(line[(space + 1)..^9]);
    return true;
  }

  private static bool HttpHeaderLine(ReadOnlySpan<byte> line, bool request, HttpMessage msg,
      ref bool host, ref int length, ref int rejection) {
    int colon = line.IndexOf((byte) ':');
    if (colon < 1 || !HttpToken(line[..colon])) return false;
    string name = Encoding.ASCII.GetString(line[..colon]).ToLowerInvariant();
    var value = line[(colon + 1)..].Trim((byte) ' ');
    if (!HttpText(value)) return false;
    switch (name) {
      case "transfer-encoding":
        rejection = 501;
        return false;
      case "host" when request:
        if (host || !HttpAuthority(value)) return false;
        host = true;
        break;
      case "content-length":
        if (length >= 0 || value.IsEmpty) return false;
        length = 0;
        foreach (byte b in value) {
          if (!char.IsAsciiDigit((char) b)) return false;
          length = length * 10 + b - '0';
          if (length > HttpBodyLimit) {
            rejection = 413;
            return false;
          }
        }
        break;
    }
    msg.Headers.Add((name, Encoding.UTF8.GetString(value)));
    return true;
  }

  // Scan each byte once across arbitrary read boundaries, including a split CRLF.
  // The deadline spans the start line, all fields and the entire body.
  private static VmFileError? ReadHttp(IVmNet net, IVmTcpStream stream, bool request, HttpMessage msg, out int rejection) {
    long deadline = net.MonotonicMs + 30000;
    var invalid = new VmFileError(VmFileErrorKind.Other, request ? "Invalid HTTP request." : "Invalid HTTP response.");
    rejection = 400;
    byte[] buffer = new byte[8192];
    var line = new ArrayBufferWriter<byte>();
    bool first = true, cr = false, host = false, readingBody = false;
    int length = -1, total = 0, used = 0;
    while (true) {
      if (net.MonotonicMs >= deadline) {
        rejection = 408;
        return new(VmFileErrorKind.Other, HttpTimeout);
      }
      if (stream.Read(buffer, deadline, out int count) is { } error) {
        if (error.Message == HttpTimeout) rejection = 408;
        return error;
      }
      if (count < 0 || count > buffer.Length) return new(VmFileErrorKind.Other, "Could not read from the connection.");
      if (count == 0) {
        if (!readingBody || length >= 0) return invalid;
        Array.Resize(ref msg.Body, used);
        break;
      }
      int pos = 0;
      while (!readingBody && pos < count) {
        byte b = buffer[pos++];
        if (!first && ++total > HttpHeaderLimit) {
          rejection = 431;
          return invalid;
        }
        if (!cr) {
          if (b == '\r') cr = true;
          else {
            if (b == '\n' || (first && line.WrittenCount == HttpLineLimit)) return invalid;
            line.GetSpan(1)[0] = b;
            line.Advance(1);
          }
          continue;
        }
        if (b != '\n') return invalid;
        if (first) {
          if (!HttpStartLine(line.WrittenSpan, request, msg, ref rejection)) return invalid;
          first = false;
        } else if (line.WrittenCount == 0) {
          if (request && !host) return invalid;
          if (length == 0 || (request && length < 0) || msg.Status is 204 or 304) return null;
          readingBody = true;
          msg.Body = new byte[length < 0 ? buffer.Length : length];
        } else if (msg.Headers.Count == HttpFieldLimit) {
          rejection = 431;
          return invalid;
        } else if (!HttpHeaderLine(line.WrittenSpan, request, msg, ref host, ref length, ref rejection)) return invalid;
        cr = false;
        line.ResetWrittenCount();
      }
      if (!readingBody) continue;
      int n = length < 0 ? count - pos : Math.Min(length - used, count - pos);
      if (used + n > HttpBodyLimit) return invalid;
      if (used + n > msg.Body.Length) Array.Resize(ref msg.Body, msg.Body.Length * 2);
      buffer.AsSpan(pos, n).CopyTo(msg.Body.AsSpan(used));
      used += n;
      if (used == length) break;
    }
    return Utf8.IsValid(msg.Body) ? null : invalid;
  }
}
