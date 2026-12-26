# TCP

## Signatures

```pino
tcp_listen(addr string) Result[TCPListener, IOError]
tcp_connect(addr string) Result[TCPStream, IOError]
TCPListener:local_addr() Result[string, IOError]
TCPListener:accept() Result[TCPStream, IOError]
TCPListener:close() void
TCPStream:read(max_bytes int) Result[[]byte, IOError]
TCPStream:write(data []byte) Result[void, IOError]
TCPStream:close() void
```

## Rules

- NET-1: The prelude provides `tcp_listen` and `tcp_connect` for IPv4 `host:port` addresses. Ports are decimal from 1 through 65535. A listener requires a numeric address, accepts port 0 for an ephemeral port and requires explicit `0.0.0.0` for a wildcard bind. Connect resolves host names to IPv4 before its 30-second deadline starts. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- NET-2: A listener's `local_addr()` returns its bound IPv4 address and port. Its `accept()` waits for a peer or listener error and returns a new stream on success. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires an enabled loopback host, covered by TcpStdlibTests]
- NET-3: A stream's `read(max_bytes)` accepts 1 through 1048576 and returns one to that many bytes, or empty bytes at orderly EOF. Its `write(data)` sends all bytes, including NUL, and succeeds immediately on empty input. Each call has one 30-second deadline. A failed write may have sent a prefix. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a connected stream, covered by TcpStdlibTests]
- NET-4: `TCPListener` and `TCPStream` are opaque nominal resources. Methods may perform I/O through a `val`. Copies refer to the same resource. Closing any alias closes all aliases, repeated close has no effect and the last release closes an open socket. [src: spec/decisions/D-195-opaque-resource-types-and-all-caps-acronyms.md] [no-case: requires an open socket, covered by TcpStdlibTests]

## Errors

- NET-E1: Neither resource type permits direct construction, field access, equality, inequality, hashing, use as a map key or use as a set element. [src: spec/decisions/D-195-opaque-resource-types-and-all-caps-acronyms.md]
- NET-E2: Hosts without network access return `IOError::PermissionDenied("Network access is disabled.")` before parsing or resolving an address. Embedded NUL and invalid ports fail on enabled hosts with `IOError::Gremlin("Invalid network address.")`. Timeouts and operations on closed sockets return `Gremlin` with `The connection timed out.` and `This socket is closed.` respectively. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
