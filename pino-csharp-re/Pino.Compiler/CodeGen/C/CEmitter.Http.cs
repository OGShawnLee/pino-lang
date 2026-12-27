using Pino.Compiler.IR;

namespace Pino.Compiler.CodeGen.C;

public sealed partial class CEmitter {
  // Borrow each field explicitly. Generated structs and PinoHttpHeader
  // are distinct C types, even when their layouts happen to match.
  private void EmitHttpInput(IrTypeId headers, string value) {
    _sb.Append($$"""
            {{CType(headers)}} _headers = {{value}};
            PinoHttpHeader _input[PINO_HTTP_MAX_HEADERS];
            for (int64_t i = 0; i < _headers->len && i < PINO_HTTP_MAX_HEADERS; i++) {
              _input[i].name = _headers->data[i].pfld_0_name;
              _input[i].value = _headers->data[i].pfld_1_value;
            }

        """);
  }

  private void EmitHttpCall(IrFunction fn, CallRuntime call) {
    string Arg(int index) => OperandExpr(fn, call.Arguments[index]);
    _sb.Append("  {\n");
    if (call.Op == IrRuntimeOp.HttpWriteResponse) {
      var response = (IrStructType) _types.GetType(GetOperandType(fn, call.Arguments[1]));
      string value = $"({Arg(1)})";
      EmitHttpInput(response.Fields[1].Type, $"{value}.pfld_1_headers");
      _sb.Append($"    pino_http_write_response({Arg(0)}, {value}.pfld_0_status, _input, _headers->len, {value}.pfld_2_body);\n  }}\n");
      return;
    }

    var dest = call.Dest!.Value;
    var result = (IrUnionType) _types.GetType(fn.Temps[dest.Index].Type);
    _sb.Append($"    {CType(result.Id)} _res = {{0}};\n");
    if (call.Op == IrRuntimeOp.HttpAccept) {
      // Result[Option[TCPStream], IOError]. A successful null peer signals
      // an orderly host stop, distinct from a listener error.
      _sb.Append($"    PinoTcpStreamResult _http = pino_tcp_listener_accept({Arg(0)});\n");
      EmitHttpFailure();
      _sb.Append("      if (_http.value) _res.u.v0.f0.u.v0.f0 = _http.value;\n")
          .Append("      else _res.u.v0.f0.tag = 1;\n");
    } else {
      bool request = call.Op == IrRuntimeOp.HttpReadRequest;
      var message = (IrStructType) _types.GetType(result.TypeArguments[0]);
      var headers = message.Fields[request ? 2 : 1].Type;
      _sb.Append("    PinoHttpMessage _msg;\n");
      if (request) {
        _sb.Append($"    if (!pino_http_receive_request({Arg(0)}, &_msg)) _res.tag = 1;\n    else {{\n")
            .Append("      _res.u.v0.f0.pfld_0_method = _msg.method;\n")
            .Append("      _res.u.v0.f0.pfld_1_target = _msg.target;\n");
      } else {
        if (call.Op == IrRuntimeOp.HttpGet) {
          _sb.Append($"    PinoNetResult _http = pino_http_get({Arg(0)}, &_msg);\n");
        } else {
          EmitHttpInput(headers, Arg(2));
          _sb.Append($"    PinoNetResult _http = pino_http_request({Arg(0)}, {Arg(1)}, _input, _headers->len, {Arg(3)}, &_msg);\n");
        }
        EmitHttpFailure();
        _sb.Append("      _res.u.v0.f0.pfld_0_status = _msg.status;\n");
      }

      // Move each owned string directly into the generated record.
      _sb.Append($$"""
                {{CType(headers)}} _out = {{VecNewFnName(headers)}}(_msg.count);
                _out->len = _msg.count;
                for (int i = 0; i < _msg.count; i++) {
                  _out->data[i].pfld_0_name = _msg.headers[i].name;
                  _out->data[i].pfld_1_value = _msg.headers[i].value;
                }
                _res.u.v0.f0.pfld_{{(request ? 2 : 1)}}_headers = _out;
                _res.u.v0.f0.pfld_{{(request ? 3 : 2)}}_body = _msg.body;

          """);
    }
    _sb.Append($"    }}\n    {TempCName(dest)} = _res;\n  }}\n");
  }

  private void EmitHttpFailure() {
    _sb.Append("""
            if (_http.err_kind) {
              _res.tag = 1;
              _res.u.v1.f0.tag = _http.err_kind;
              if (_http.err_kind == PINO_IOERR_PERMISSION_DENIED) _res.u.v1.f0.u.v1.f0 = _http.err_msg;
              else _res.u.v1.f0.u.v3.f0 = _http.err_msg;
            } else {

        """);
  }
}
