# D-206: Opt-in native TLS, HTTPS client and chunked response decoding

Status: accepted
Raised by: 206a, 206a2, 206b
Owner approval: 2026-12-28
Feature: spec/stdlib/tls.md, spec/stdlib/http.md

## Question

How should native Pino programs establish verified TLS 1.2/1.3 client connections, support `https://` and chunked responses in the HTTP/1.1 client, and keep binaries that do not use TLS free of TLS runtime and toolchain dependencies?

## Evidence

- `runtime-re/pino_tls.h` defines the opt-in C interface (`PINO_TLS`) over `PinoTcpStream*`, using Win32 dynamic SChannel (`secur32.dll`) on Windows and OpenSSL memory BIOs on POSIX. Under `!PINO_TLS`, the header exposes no symbols and `pino_tls.c` is empty.
- [D-197](D-197-tcp-and-http-stdlib.md) defines blocking IPv4 TCP (`TCPStream`) and sequential plain HTTP/1.1 with 30-second phase deadlines and bounded framing limits.
- [D-198](D-198-snapshot-tasks-and-bounded-channels.md) defines snapshot-isolated OS-thread tasks and the `CONC-6` transfer whitelist.
- [D-202](D-202-http-rest-verbs-and-keepalive.md) defines native REST verbs, `HEAD` framing, and pooled Keep-Alive servers.

## Options

Linking OpenSSL unconditionally would add external dependencies and binary size to every Pino program, including CLI tools and plain TCP services. Keeping TLS out of the prelude would force every HTTPS or StartTLS client (such as database drivers and REST clients) to ship bindings or shell out. An opt-in `PINO_TLS` runtime gate backed by OS-native SChannel on Windows and OpenSSL memory BIOs on POSIX provides verified TLS 1.2/1.3 with zero overhead when unused.

## Decision

### Opt-in `PINO_TLS` engine

Gate the native TLS client runtime behind `-DPINO_TLS`. Programs that do not reference `TLSStream`, `tls_connect`, `tls_upgrade`, or `https://` HTTP calls compile without `PINO_TLS`, contributing 0 bytes of TLS runtime code or linked libraries. On Windows, use dynamic SChannel (`secur32.dll`) with zero OpenSSL dependency. On POSIX, use OpenSSL memory BIOs layered over `PinoTcpStream*`.

On Windows, when compiling with `--cc ftlc` and `uses_tls` is true, automatically fall back to TCC/GCC so the native SChannel TLS runtime builds cleanly.

### Prelude `TLSStream` resource

Add the opaque nominal resource `TLSStream` and two prelude functions:

```pino
tls_connect(addr string, host string) Result[TLSStream, IOError]
tls_upgrade(stream TCPStream, host string) Result[TLSStream, IOError]
TLSStream:read(max_bytes int) Result[[]byte, IOError]
TLSStream:read_bytes(max_bytes int) Result[[]byte, IOError]
TLSStream:write(data []byte) Result[void, IOError]
TLSStream:write_bytes(data []byte) Result[void, IOError]
TLSStream:close() void
```

`tls_connect` opens a TCP connection to `addr` and performs a TLS 1.2/1.3 handshake verifying `host` (SNI, hostname, and OS CA store), closing and releasing TCP on failure. `tls_upgrade` performs a StartTLS upgrade over an existing `TCPStream`, retaining the stream on success and leaving the caller's reference open for cleanup on failure. `TLSStream:close()` sends a best-effort `close_notify`, frees TLS state and buffers, and closes the underlying TCP stream idempotently.

`TLSStream` follows the opaque resource rules of [D-195](D-195-opaque-resource-types-and-all-caps-acronyms.md) and cannot cross task boundaries (`PN3606` non-transferable), while worker-local `TLSStream` values are allowed.

### Native `https://` client and bounded chunked decoding

Extend native `http_get` and `http_request` to accept `https://` URLs with default port `443`, using `PINO_TLS` with SNI and OS CA store verification. Preserve all D-197 and D-202 framing limits, deadlines, and error checks.

In the native HTTP/1.1 client, decode RFC 9112 `Transfer-Encoding: chunked` responses within the existing HTTP-3 body size limit (1 MiB) and 30-second phase deadline. Reject any response that combines `Content-Length` with `Transfer-Encoding` (smuggling prevention) as `IOError::Gremlin`. Server `HTTPRequest` handling continues to reject `Transfer-Encoding` with `501 Not Implemented`.
