# HTTP/1.1

## Signatures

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
pub struct HTTPServerOptions {
  pub workers int = 4
  pub queue_capacity int = 64
  pub max_keepalive_requests int = 100
  pub idle_timeout_ms int = 5000
  pub read_timeout_ms int = 30000
  pub write_timeout_ms int = 30000
  pub drain_timeout_ms int = 30000
}
http_serve(addr string, handler fn (HTTPRequest) -> HTTPResponse) Result[void, IOError]
http_serve_pool(addr string, options HTTPServerOptions, make fn () -> Result[fn (HTTPRequest) -> HTTPResponse, IOError]) Result[void, IOError]
http_serve_pool_with[T](addr string, options HTTPServerOptions, events Channel[T], make fn (Channel[T]) -> Result[fn (HTTPRequest) -> HTTPResponse, IOError]) Result[void, IOError]
http_get(url string) Result[HTTPResponse, IOError]
http_request(method string, url string, headers []HTTPHeader, body string) Result[HTTPResponse, IOError]
```

## Rules

- HTTP-1: The global prelude provides the three ordinary value structs and the client functions `http_get` and `http_request`. `http_get(url)` is equivalent to `http_request("GET", url, []HTTPHeader, "")`. The client supports GET and POST to plain `http://host[:port]/path?query` URLs, with additional native methods in HTTP-6. The default port is 80 and the default path is `/`. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- HTTP-2: The client uses one connection per exchange and generates Host, Connection (close), and Content-Length (UTF-8 bytes). It does not follow redirects. A valid final response, including a 4xx or 5xx, returns Success. Headers retain order and duplicates with lowercase ASCII names. The body is UTF-8, framed by Content-Length or connection close. Status 204 and 304 return an empty body without waiting for EOF. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a peer, covered by HttpClientTests]
- HTTP-3: Sent and received messages allow up to 8 KiB for the start line, 32 KiB for headers, 100 fields including generated fields and 1 MiB of body. Each read or write phase has a single 30-second deadline across all fragments. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a scripted host, covered by HttpClientTests]
- HTTP-4: The prelude function `http_serve` listens on a TCP address and handles one connection at a time. It evaluates the handler once and calls it once per valid request. The handler receives the method, origin-form target including any query, ordered headers with lowercase names and a UTF-8 body. Each response closes the connection. A clean host stop closes the listener and returns bare `Result::Success`. Listen or accept failure returns `Result::Failure` with the listener error. Hosts without network access return the same denial as for the client. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- HTTP-5: Requests require CRLF, exactly one valid Host and a valid start line with GET, POST or a native method from HTTP-6. A missing Content-Length means an empty request body. The server generates Connection (close) and the byte Content-Length for responses with bodies. Status 204 and 304 carry no body. The limits in HTTP-3 apply in both directions. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a listener, covered by HttpServerTests]
- HTTP-6: The native client and server accept exactly GET, POST, PUT, PATCH, DELETE, HEAD and OPTIONS, with case-sensitive names and origin-form targets. Unsupported methods fail client validation or receive 501 before server dispatch. The server uses the reason phrases in D-202 and an empty phrase for other valid statuses. [src: spec/decisions/D-202-http-rest-verbs-and-keepalive.md] [no-case: native 0.6 HTTP REST extension verified by test_runtime.c]
- HTTP-7: The native client rejects nonempty HEAD request bodies. It returns an empty body immediately after validating the response headers, regardless of Content-Length, without waiting for EOF. For HEAD the server validates the equivalent GET response and sends its UTF-8 byte Content-Length without body bytes. Status 204 and 304 still require an empty body and omit the generated length. [src: spec/decisions/D-202-http-rest-verbs-and-keepalive.md] [no-case: native 0.6 HTTP REST extension verified by test_runtime.c]
- HTTP-8: `http_serve_pool` and `http_serve_pool_with` run a native pooled HTTP/1.1 Keep-Alive server configured by `HTTPServerOptions` (defaulting to 4 workers, queue capacity 64, 100 keep-alive requests, 5000 ms idle timeout, and 30000 ms read, write, and drain timeouts). One listener hands accepted sockets through a bounded FIFO queue to a fixed worker pool. Each worker retains unread bytes between requests and serves exchanges in order while preserving absolute phase deadlines and HTTP-3 framing limits. Connection reuse ends on a case-insensitive `close` connection token, idle timeout, request cap, queue pressure, shutdown, or error, and failed writes close without retrying. On shutdown, admission stops, queued and idle peers are closed, in-flight work drains within `drain_timeout_ms`, and workers are joined after local cleanup. [src: spec/decisions/D-202-http-rest-verbs-and-keepalive.md] [no-case: native 0.6 pooled HTTP contract verified by self-host/test/http_pool_test.pino]
- HTTP-9: `http_serve_pool` and `http_serve_pool_with[T]` require a compile-time named, capture-free factory function (`PN3605`: `"Use a named HTTP factory without captures."`). Each worker invokes the factory once and owns its handler, heap, and streams with no local RC value crossing workers. Ordinary task restrictions from D-198 remain in force, and `http_serve_pool_with[T]` restricts the shared `Channel[T]` element type `T` to the `CONC-6` snapshot transfer whitelist. [src: spec/decisions/D-202-http-rest-verbs-and-keepalive.md] [no-case: native 0.6 pooled HTTP contract verified by self-host/test/http_pool_test.pino]
- HTTP-10: The native HTTP/1.1 client supports `https://` URLs (default port `443`) using opt-in `PINO_TLS` with SNI and OS CA verification, and decodes RFC 9112 `Transfer-Encoding: chunked` responses within HTTP-3 body size and deadline limits while rejecting responses that combine `Content-Length` with `Transfer-Encoding` as `IOError::Gremlin`; server `HTTPRequest` handling continues to reject `Transfer-Encoding` with `501`. [src: spec/decisions/D-206-optin-tls-and-https.md] [no-case: native 0.6 opt-in TLS/HTTPS client outside the frozen C# suite]

## Errors

- HTTP-E1: A host with networking disabled returns `IOError::PermissionDenied("Network access is disabled.")` before parsing or resolving the URL. Invalid requests return `IOError::Gremlin` on enabled hosts. Reject unsupported schemes, user information, fragments, invalid targets, NUL or CR/LF injection, invalid field names or values, and caller overrides of Host, Connection, Content-Length or Transfer-Encoding. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- HTTP-E2: Transport or framing errors return Failure. Malformed start lines, interim responses, missing CRLF, folded fields, control bytes in fields, Transfer-Encoding, repeated or invalid decimal lengths, limit violations, truncation and invalid UTF-8 return `IOError::Gremlin`. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a peer, covered by HttpClientTests]
- HTTP-E3: Invalid peer requests bypass the handler. The server answers malformed requests with 400, timeouts with 408, excessive body lengths with 413, excessive header blocks or field counts with 431 and unsupported methods or Transfer-Encoding with 501. Invalid handler output, including a status outside 200 through 599, invalid fields, reserved header overrides or a body on 204 or 304, produces 500. The server closes the peer and continues accepting connections after these errors or a failed peer write. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a listener, covered by HttpServerTests]
- HTTP-E4: Invalid `HTTPServerOptions` values (non-positive `workers`, `queue_capacity`, or `max_keepalive_requests`, invalid timeout phases, or overflowing allocations) return `Result::Failure(IOError::Gremlin("Invalid HTTP pool options."))` before binding. Running a second pool concurrently returns `IOError::Gremlin("An HTTP pool is already running.")`. If any worker factory returns `Result::Failure`, the pool stops admission, closes queued and idle peers, drains and joins started workers after local cleanup, and returns the factory error. [src: spec/decisions/D-202-http-rest-verbs-and-keepalive.md] [no-case: native 0.6 pooled HTTP contract verified by self-host/test/http_pool_test.pino]
