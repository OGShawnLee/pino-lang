using System.Net;
using System.Net.Sockets;
using System.Text;

using Pino.Compiler.IR;
using Pino.Vm;

namespace Pino.Cli;

public static partial class CliApp {
  private static bool NeedsRestrictedVm(IrModule module, bool denyProcess) =>
      module.Types.Types.Any(t => t is IrResourceType)
      || module.Functions.Any(fn => fn.Blocks.Any(block => block.Instructions.Any(i =>
          i is CallRuntime call && (call.Op.IsTcp() || call.Op.IsHttp() || (denyProcess && call.Op == IrRuntimeOp.ExecProcess)))));

  internal sealed class DesktopNet : IVmNet {
    public static DesktopNet Instance { get; } = new();
    public long MonotonicMs => Environment.TickCount64;

    private static VmFileError Invalid => new(VmFileErrorKind.Other, "Invalid network address.");
    private static VmFileError Timeout => new(VmFileErrorKind.Other, "The connection timed out.");

    private static VmFileError Failure(SocketError code, string fallback) => code switch {
      SocketError.AccessDenied => new(VmFileErrorKind.PermissionDenied, "Network access was denied."),
      SocketError.TimedOut => Timeout,
      SocketError.ConnectionRefused => new(VmFileErrorKind.Other, "The connection was refused."),
      SocketError.ConnectionReset => new(VmFileErrorKind.Other, "The connection was reset."),
      SocketError.AddressAlreadyInUse => new(VmFileErrorKind.Other, "This address is already in use."),
      _ => new(VmFileErrorKind.Other, fallback),
    };

    private static bool Split(ReadOnlySpan<byte> address, out string host, out ushort port) {
      host = string.Empty;
      port = 0;
      int colon = address.IndexOf((byte) ':');
      if (colon <= 0 || colon == address.Length - 1) return false;
      foreach (byte b in address[..colon]) {
        if (b <= ' ' || b == 127) return false;
      }
      foreach (byte b in address[(colon + 1)..]) {
        if (b < '0' || b > '9') return false;
        int value = port * 10 + b - '0';
        if (value > ushort.MaxValue) return false;
        port = (ushort) value;
      }
      host = Encoding.UTF8.GetString(address[..colon]);
      return true;
    }

    public VmFileError? Listen(ReadOnlySpan<byte> address, out IVmTcpListener? listener) {
      listener = null;
      if (!Split(address, out string host, out ushort port)
          || !IPAddress.TryParse(host, out var ip) || ip.AddressFamily != AddressFamily.InterNetwork
          || ip.ToString() != host) return Invalid;

      Socket? socket = null;
      try {
        socket = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
        if (OperatingSystem.IsWindows()) socket.ExclusiveAddressUse = true;
        else socket.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
        socket.Bind(new IPEndPoint(ip, port));
        socket.Listen();
        listener = new Listener(socket);
        socket = null;
        return null;
      } catch (SocketException e) {
        return Failure(e.SocketErrorCode, "Could not listen on this address.");
      } finally {
        socket?.Dispose();
      }
    }

    public VmFileError? Connect(ReadOnlySpan<byte> address, out IVmTcpStream? stream) {
      stream = null;
      if (!Split(address, out string host, out ushort port) || port == 0) return Invalid;
      IPAddress[] addresses;
      try {
        addresses = Dns.GetHostAddresses(host, AddressFamily.InterNetwork);
      } catch (SocketException e) {
        return Failure(e.SocketErrorCode, "Could not resolve the host name.");
      } catch (ArgumentException) {
        return new(VmFileErrorKind.Other, "Could not resolve the host name.");
      }

      // The resolver may block. All IPv4 candidates share the subsequent deadline.
      using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(30));
      VmFileError failure = new(VmFileErrorKind.Other, "Could not resolve the host name.");
      foreach (var ip in addresses) {
        Socket? socket = null;
        try {
          socket = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
          socket.ConnectAsync(new IPEndPoint(ip, port), timeout.Token).AsTask().GetAwaiter().GetResult();
          stream = new TcpStream(socket);
          socket = null;
          return null;
        } catch (OperationCanceledException) {
          return Timeout;
        } catch (SocketException e) {
          failure = Failure(e.SocketErrorCode, "Could not connect to the host.");
        } finally {
          socket?.Dispose();
        }
      }
      return failure;
    }

    private sealed class Listener(Socket socket) : IVmTcpListener {
      public void Dispose() => socket.Dispose();

      public VmFileError? LocalAddress(out string address) {
        try {
          address = socket.LocalEndPoint!.ToString()!;
          return null;
        } catch (SocketException e) {
          address = string.Empty;
          return Failure(e.SocketErrorCode, "Could not get the local address.");
        }
      }

      public VmFileError? Accept(out IVmTcpStream? stream) {
        Socket? peer = null;
        try {
          peer = socket.Accept();
          stream = new TcpStream(peer);
          peer = null;
          return null;
        } catch (SocketException e) {
          stream = null;
          return Failure(e.SocketErrorCode, "Could not accept a connection.");
        } finally {
          peer?.Dispose();
        }
      }
    }

    private sealed class TcpStream : IVmTcpStream {
      private readonly Socket _socket;
      public TcpStream(Socket socket) {
        socket.Blocking = false;
        _socket = socket;
      }

      public void Dispose() => _socket.Dispose();

      public VmFileError? Read(Span<byte> buffer, long deadlineMs, out int count) =>
          Transfer(buffer, default, deadlineMs, out count);

      public VmFileError? Write(ReadOnlySpan<byte> buffer, long deadlineMs, out int count) =>
          Transfer(default, buffer, deadlineMs, out count);

      private VmFileError? Transfer(Span<byte> input, ReadOnlySpan<byte> output, long deadline, out int count) {
        bool reading = !input.IsEmpty;
        count = 0;
        while (true) {
          long remaining = deadline - Environment.TickCount64;
          if (remaining <= 0) return Timeout;
          try {
            if (!_socket.Poll(TimeSpan.FromMilliseconds(remaining), reading ? SelectMode.SelectRead : SelectMode.SelectWrite)) {
              return Timeout;
            }
            count = reading ? _socket.Receive(input) : _socket.Send(output);
            return null;
          } catch (SocketException e) when (e.SocketErrorCode is SocketError.WouldBlock or SocketError.Interrupted) {
            // Readiness may have changed. Retry against the same deadline.
          } catch (SocketException e) {
            return Failure(e.SocketErrorCode, reading ? "Could not read from the connection." : "Could not write to the connection.");
          }
        }
      }
    }
  }
}
