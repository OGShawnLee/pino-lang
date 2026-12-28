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
http_serve(addr string, handler fn (HTTPRequest) -> HTTPResponse) Result[void, IOError]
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

## Errors

- HTTP-E1: A host with networking disabled returns `IOError::PermissionDenied("Network access is disabled.")` before parsing or resolving the URL. Invalid requests return `IOError::Gremlin` on enabled hosts. Reject unsupported schemes, user information, fragments, invalid targets, NUL or CR/LF injection, invalid field names or values, and caller overrides of Host, Connection, Content-Length or Transfer-Encoding. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- HTTP-E2: Transport or framing errors return Failure. Malformed start lines, interim responses, missing CRLF, folded fields, control bytes in fields, Transfer-Encoding, repeated or invalid decimal lengths, limit violations, truncation and invalid UTF-8 return `IOError::Gremlin`. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a peer, covered by HttpClientTests]
- HTTP-E3: Invalid peer requests bypass the handler. The server answers malformed requests with 400, timeouts with 408, excessive body lengths with 413, excessive header blocks or field counts with 431 and unsupported methods or Transfer-Encoding with 501. Invalid handler output, including a status outside 200 through 599, invalid fields, reserved header overrides or a body on 204 or 304, produces 500. The server closes the peer and continues accepting connections after these errors or a failed peer write. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a listener, covered by HttpServerTests]
