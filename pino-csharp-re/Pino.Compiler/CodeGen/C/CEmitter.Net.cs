using Pino.Compiler.Checking;
using Pino.Compiler.IR;

namespace Pino.Compiler.CodeGen.C;

public sealed partial class CEmitter {
  private static bool TcpIsListener(IrResourceType type) => type.Resource == ResourceType.TCPListener;

  private static string TcpPrefix(IrResourceType type) =>
      TcpIsListener(type) ? "pino_tcp_listener" : "pino_tcp_stream";

  private void EmitTcpCall(IrFunction fn, CallRuntime call) {
    string Arg(int i) => OperandExpr(fn, call.Arguments[i]);
    string first = Arg(0);
    if (call.Op is IrRuntimeOp.TcpListenerClose or IrRuntimeOp.TcpStreamClose) {
      var type = (IrResourceType) _types.GetType(GetOperandType(fn, call.Arguments[0]));
      _sb.Append("  ").Append(TcpPrefix(type)).Append("_close(").Append(first).Append(");\n");
      return;
    }

    string invoke = call.Op switch {
      IrRuntimeOp.TcpListen => $"PinoTcpListenerResult _net = pino_net_listen({first})",
      IrRuntimeOp.TcpConnect => $"PinoTcpStreamResult _net = pino_net_connect({first})",
      IrRuntimeOp.TcpLocalAddr => $"PinoNetAddrResult _net = pino_tcp_listener_local_addr({first})",
      IrRuntimeOp.TcpAccept => $"PinoTcpStreamResult _net = pino_tcp_listener_accept({first})",
      IrRuntimeOp.TcpRead => $"PinoNetReadResult _net = pino_tcp_stream_read({first}, {Arg(1)})",
      IrRuntimeOp.TcpWrite => $"PinoNetResult _net = pino_tcp_stream_write({first}, {Arg(1)}->data, {Arg(1)}->len)",
      _ => throw new InvalidOperationException($"Unknown TCP operation {call.Op}."),
    };

    IrTempId dest = call.Dest!.Value;
    var result = (IrUnionType) _types.GetType(fn.Temps[dest.Index].Type);
    _sb.Append("  {\n    ").Append(invoke).Append(";\n")
        .Append("    ").Append(CType(result.Id)).Append(" _res = {0};\n")
        .Append("    if (_net.err_kind) {\n")
        .Append("      _res.tag = 1;\n")
        .Append("      _res.u.v1.f0.tag = _net.err_kind;\n")
        .Append("      if (_net.err_kind == PINO_IOERR_PERMISSION_DENIED) _res.u.v1.f0.u.v1.f0 = _net.err_msg;\n")
        .Append("      else _res.u.v1.f0.u.v3.f0 = _net.err_msg;\n");
    if (call.Op == IrRuntimeOp.TcpRead) {
      // The runtime returns an exact-size allocation. Transfer it directly into []byte.
      _sb.Append("    } else {\n")
          .Append("      _res.u.v0.f0 = ").Append(VecNewFnName(result.TypeArguments[0])).Append("(0);\n")
          .Append("      _res.u.v0.f0->data = _net.data;\n")
          .Append("      _res.u.v0.f0->len = _res.u.v0.f0->cap = _net.len;\n");
    } else if (call.Op != IrRuntimeOp.TcpWrite) {
      _sb.Append("    } else {\n      _res.u.v0.f0 = _net.value;\n");
    }
    _sb.Append("    }\n    ").Append(TempCName(dest)).Append(" = _res;\n  }\n");
  }
}
