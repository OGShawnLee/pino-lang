# D-197: Blocking IPv4 TCP and sequential plain HTTP/1.1 stdlib

Status: accepted
Raised by: 134
Owner approval: 2026-12-25
Feature: spec/stdlib/builtins.md

## Question

What subset of TCP and HTTP/1.1 networking should Pino 0.6 provide across C and VM hosts, and how should framing, limits, errors, and sandbox denial work?

## Decision

### Prelude API

Using the ALL-CAPS acronym type names and opaque resource semantics from `D-195`:

```text
tcp_listen(addr string) -> Result[TCPListener, IOError]
tcp_connect(addr string) -> Result[TCPStream, IOError]
TCPListener:local_addr() -> Result[string, IOError]
TCPListener:accept() -> Result[TCPStream, IOError]
TCPListener:close() -> void
TCPStream:read(max_bytes int) -> Result[[]byte, IOError]
TCPStream:write(data []byte) -> Result[void, IOError]
TCPStream:close() -> void
```

```pino
pub struct HTTPHeader {
  pub name string
  pub value string
}
pub struct HTTPRequest {
  pub method string
  pub target string
  pub headers []HTTPHeader
  pub body string
}
pub struct HTTPResponse {
  pub status int
  pub headers []HTTPHeader
  pub body string
}
```

```text
http_serve(addr string, handler fn (HTTPRequest) -> HTTPResponse) -> Result[void, IOError]
http_get(url string) -> Result[HTTPResponse, IOError]
http_request(method string, url string, headers []HTTPHeader, body string) -> Result[HTTPResponse, IOError]
```

### Blocking IPv4 TCP contract

- **Addressing:** IPv4 `host:port` with decimal port `1`–`65535`; bind accepts numeric addresses including port `0` for ephemeral listeners and requires explicit `0.0.0.0` for wildcard binding. Embedded NUL bytes are rejected before C conversion.
- **Resolution and blocking:** outbound DNS uses `getaddrinfo(AF_INET, SOCK_STREAM)`, freeing all results and closing failed candidates. `accept` blocks until a peer arrives or the listener fails.
- **Reads and writes:** `read(max_bytes)` returns `1` to `max_bytes` bytes (capped at **1 MiB**), returning empty bytes only at orderly EOF. `write(data)` loops to completion (empty write succeeds); a failed write may have already transmitted a prefix.
- **Lifetime:** `close` invalidates all local aliases, is idempotent, and final drop closes the underlying socket once without retrying on a potentially recycled descriptor.
- **Timeouts:** connect (after DNS) and each TCP read/write phase are bounded to **30 s** using nonblocking descriptors internally.

### Sequential plain HTTP/1.1 contract

- **Scope:** plain `http://host[:port]/path?query` (default port `80`, default target `/`), methods `GET` and `POST`, one exchange per connection with `Connection: close`, UTF-8 bodies, and sequential handler execution inside `http_serve`.
- **Excluded in 0.6 MVP:** TLS, redirects, proxies, upgrades, compression, keep-alive/persistent connections, and chunked transfer encoding.
- **Headers and framing:** duplicate headers are preserved in order with lowercase ASCII names. Requests require CRLF and exactly one valid `Host` header. Generated messages own `Host`, `Connection`, and framing headers (rejecting caller overrides) and compute `Content-Length` in bytes. Reject userinfo, fragments, unsupported schemes, invalid targets, injected CR/LF, invalid header names, obs-fold, control bytes, malformed start lines, all `Transfer-Encoding`, conflicting/repeated `Content-Length`, invalid decimal/overflow lengths, truncated bodies, invalid UTF-8, and unsupported interim responses. Responses with `204`/`304` carry no body.
- **Limits:** start line **8 KiB**, header block **32 KiB** / **100** fields, body **1 MiB**, and **30 s** total per read/write phase (including fragmented input). Limits apply to generated messages as well.
- **Status handling:** HTTP error statuses are returned as `Result::Success(HTTPResponse)` for clients. `http_serve` responds with `400`/`408`/`413`/`431`/`501` for invalid peer requests and `500` for invalid handler output without invoking the handler on malformed input, then closes and continues. A clean host stop closes the listener and returns bare `Result::Success`; listener failure ends `http_serve` with `Result::Failure`.
- **Lowering:** `http_serve` lowers once to a synthetic PIR function with accept/decode/ordinary `CallClosure`/encode/cleanup blocks so VM step and cancellation checks stay visible on backedges without reentering `PinoVm.Run`.

### Errors and host policy

- Playground, WASM, MCP, and default sandboxed VM hosts (`NullVmNet.Instance`) reject networking before resolution or allocation with `IOError::PermissionDenied("Network access is disabled.")`.
- Other transport and framing failures return `IOError::Gremlin` with stable English messages (such as `"The connection timed out."` and `"This socket is closed."`), keeping native OS error codes internal (`BUILTIN-17`).
- Bundled win64 TCC 0.9.27 ships private `runtime-re/pino_winsock_tcc.h` and `runtime-re/ws2_32.def` alongside `runtime-re/pino_net.c/.h` without modifying ignored tooling.

## Rationale

A strict IPv4, sequential plain HTTP/1.1 subset enables real JSON services and loopback testing with bounded complexity and identical codecs on C (`pino_http.c`) and VM (`PinoVm.Http.cs`). Keeping `HttpClient` out of the VM avoids hidden header normalization, redirects, and framing differences.
