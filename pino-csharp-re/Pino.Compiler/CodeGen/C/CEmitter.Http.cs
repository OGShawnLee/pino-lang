using Pino.Compiler.IR;

namespace Pino.Compiler.CodeGen.C;

public sealed partial class CEmitter {
  private void EmitHttpCall(IrFunction fn, CallRuntime call) {
    string Arg(int index) => OperandExpr(fn, call.Arguments[index]);
    var dest = call.Dest!.Value;
    var result = (IrUnionType) _types.GetType(fn.Temps[dest.Index].Type);
    var response = (IrStructType) _types.GetType(result.TypeArguments[0]);
    var headers = response.Fields[1].Type;

    _sb.Append("  {\n    PinoHttpMessage _msg;\n");
    if (call.Op == IrRuntimeOp.HttpGet) {
      _sb.Append($"    PinoNetResult _http = pino_http_get({Arg(0)}, &_msg);\n");
    } else {
      // Borrow each field explicitly. Generated structs and PinoHttpHeader
      // are distinct C types, even when their layouts happen to match.
      _sb.Append($$"""
              {{CType(headers)}} _headers = {{Arg(2)}};
              PinoHttpHeader _input[PINO_HTTP_MAX_HEADERS];
              for (int64_t i = 0; i < _headers->len && i < PINO_HTTP_MAX_HEADERS; i++) {
                _input[i].name = _headers->data[i].pfld_0_name;
                _input[i].value = _headers->data[i].pfld_1_value;
              }
              PinoNetResult _http = pino_http_request({{Arg(0)}}, {{Arg(1)}}, _input, _headers->len, {{Arg(3)}}, &_msg);

          """);
    }

    // Move every owned output string directly into the generated types.
    _sb.Append($$"""
            {{CType(result.Id)}} _res = {0};
            if (_http.err_kind) {
              _res.tag = 1;
              _res.u.v1.f0.tag = _http.err_kind;
              if (_http.err_kind == PINO_IOERR_PERMISSION_DENIED) _res.u.v1.f0.u.v1.f0 = _http.err_msg;
              else _res.u.v1.f0.u.v3.f0 = _http.err_msg;
            } else {
              {{CType(headers)}} _out = {{VecNewFnName(headers)}}(_msg.count);
              _out->len = _msg.count;
              for (int i = 0; i < _msg.count; i++) {
                _out->data[i].pfld_0_name = _msg.headers[i].name;
                _out->data[i].pfld_1_value = _msg.headers[i].value;
              }
              _res.u.v0.f0.pfld_0_status = _msg.status;
              _res.u.v0.f0.pfld_1_headers = _out;
              _res.u.v0.f0.pfld_2_body = _msg.body;
            }
            {{TempCName(dest)}} = _res;
          }

        """);
  }
}
