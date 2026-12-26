using Pino.Compiler.IR;

namespace Pino.Vm;

public sealed partial class PinoVm {
  // Track open resources independently of shadow RC verification. Panic and
  // immediate exit abandon frames without running their ordinary drops.
  private HashSet<PinoVmSocket>? _openSockets;

  private void CloseSocket(PinoVmSocket socket) {
    _openSockets?.Remove(socket);
    socket.Close();
  }

  private void CloseSockets() {
    if (_openSockets is null) return;
    foreach (var socket in _openSockets) socket.Close();
    _openSockets.Clear();
  }

  private PinoValue ExecTcp(CompiledFunc func, PinoValue[] regs, CallRuntime call, IrTypeId result) {
    PinoValue Error(VmFileError error) => MakeIoError(result, error, string.Empty);
    PinoValue Failure(string message) => Error(new(VmFileErrorKind.Other, message));
    PinoValue Open(IDisposable handle) {
      var socket = Alloc(new PinoVmSocket(handle), VariantFieldType(result, "Success", 0));
      (_openSockets ??= []).Add(socket);
      return MakeUnion(result, "Success", PinoValue.FromObject(socket));
    }

    IVmNet net = _host.Net;
    var first = call.Arguments[0];
    if (call.Op == IrRuntimeOp.TcpListen) {
      return net.Listen(StrFrom(func, regs, first).Span, out var listener) is { } error
          ? Error(error) : Open(listener!);
    }
    if (call.Op == IrRuntimeOp.TcpConnect) {
      return net.Connect(StrFrom(func, regs, first).Span, out var stream) is { } error
          ? Error(error) : Open(stream!);
    }

    var resource = UseObject((PinoVmSocket) Val(func, regs, first).Obj!, "socket access");
    if (call.Op is IrRuntimeOp.TcpListenerClose or IrRuntimeOp.TcpStreamClose) {
      CloseSocket(resource);
      return default;
    }
    if (resource.Handle is not { } handle) return Failure("This socket is closed.");

    switch (call.Op) {
      case IrRuntimeOp.TcpLocalAddr:
        return ((IVmTcpListener) handle).LocalAddress(out string address) is { } addrError
            ? Error(addrError) : MakeUnion(result, "Success", NewStringValue(address));
      case IrRuntimeOp.TcpAccept:
        return ((IVmTcpListener) handle).Accept(out var peer) is { } acceptError
            ? Error(acceptError) : Open(peer!);
      case IrRuntimeOp.TcpRead: {
          long max = Val(func, regs, call.Arguments[1]).Raw;
          if (max is < 1 or > 1048576) return Failure("The read size must be between 1 and 1048576 bytes.");
          long deadline = net.MonotonicMs + 30000;
          var buffer = new byte[max];
          if (((IVmTcpStream) handle).Read(buffer, deadline, out int count) is { } error) return Error(error);
          if (count < 0 || count > max) return Failure("Could not read from the connection.");
          var vec = Alloc(new PinoVmVec(buffer.AsSpan(0, count)), VariantFieldType(result, "Success", 0));
          return MakeUnion(result, "Success", PinoValue.FromObject(vec));
        }
      case IrRuntimeOp.TcpWrite: {
          var vec = VecFrom(func, regs, call.Arguments[1]);
          long deadline = net.MonotonicMs + 30000;
          var buffer = new byte[Math.Min(vec.Count, 65536)];
          for (int offset = 0; offset < vec.Count;) {
            int length = Math.Min(buffer.Length, vec.Count - offset);
            for (int i = 0; i < length; i++) buffer[i] = (byte) vec.Items[offset + i].Raw;
            int sent = 0;
            while (sent < length) {
              if (net.MonotonicMs >= deadline) return Failure("The connection timed out.");
              if (((IVmTcpStream) handle).Write(buffer.AsSpan(sent, length - sent), deadline, out int n) is { } error) {
                return Error(error);
              }
              if (n <= 0 || n > length - sent) return Failure("Could not write to the connection.");
              sent += n;
            }
            offset += length;
          }
          return MakeUnion(result, "Success");
        }
      default:
        throw new PinoVmInternalException($"Unknown TCP operation {call.Op}.");
    }
  }
}
