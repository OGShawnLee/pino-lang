# HTTP/1.1 client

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
http_get(url string) Result[HTTPResponse, IOError]
http_request(method string, url string, headers []HTTPHeader, body string) Result[HTTPResponse, IOError]
```

## Rules

- HTTP-1: The global prelude provides the three ordinary value structs and both functions above. `http_get(url)` is equivalent to `http_request("GET", url, []HTTPHeader, "")`. Only GET and POST to plain `http://host[:port]/path?query` are supported. The default port is 80 and the default path is `/`. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- HTTP-2: The client uses one connection per exchange and generates Host, Connection (close), and Content-Length (UTF-8 bytes). It does not follow redirects. A valid final response, including a 4xx or 5xx, returns Success. Headers retain order and duplicates with lowercase ASCII names. The body is UTF-8, framed by Content-Length or connection close. Status 204 and 304 return an empty body without waiting for EOF. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a peer, covered by HttpClientTests]
- HTTP-3: Sent and received messages allow up to 8 KiB for the start line, 32 KiB for headers, 100 fields including generated fields and 1 MiB of body. Each read or write phase has a single 30-second deadline across all fragments. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a scripted host, covered by HttpClientTests]

## Errors

- HTTP-E1: A host with networking disabled returns `IOError::PermissionDenied("Network access is disabled.")` before parsing or resolving the URL. Invalid requests return `IOError::Gremlin` on enabled hosts. Reject unsupported schemes, user information, fragments, invalid targets, NUL or CR/LF injection, invalid field names or values, and caller overrides of Host, Connection, Content-Length or Transfer-Encoding. [src: spec/decisions/D-197-tcp-and-http-stdlib.md]
- HTTP-E2: Transport or framing errors return Failure. Malformed start lines, interim responses, missing CRLF, folded fields, control bytes in fields, Transfer-Encoding, repeated or invalid decimal lengths, limit violations, truncation and invalid UTF-8 return `IOError::Gremlin`. [src: spec/decisions/D-197-tcp-and-http-stdlib.md] [no-case: requires a peer, covered by HttpClientTests]
