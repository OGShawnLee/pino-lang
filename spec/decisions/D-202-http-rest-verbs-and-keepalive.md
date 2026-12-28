# D-202: Native REST methods, HEAD framing and opt-in HTTP persistence

Status: accepted
Raised by: 185
Owner approval: 2026-12-27
Feature: spec/stdlib/http.md

## Question

How can REST handlers use the native HTTP/1.1 codec while existing sequential handlers keep their connection and ownership semantics?

## Decision

### Methods and framing

Extend [D-197](D-197-tcp-and-http-stdlib.md) on native hosts. Both `http_request` and `http_serve` accept exactly `GET`, `POST`, `PUT`, `PATCH`, `DELETE`, `HEAD` and `OPTIONS`. Methods are case-sensitive. Every request uses an origin-form target, including `OPTIONS`. The client rejects unsupported methods before connecting. The server rejects unsupported methods with 501 before dispatch. A handler may return 405 and an `Allow` header when a particular resource disallows a supported method.

The client requires an empty request body for `HEAD`. It validates the response headers and returns an empty body at the end of the header block, even with a positive or absent `Content-Length`. The length describes the equivalent GET representation. It requires no body allocation, read or wait for EOF.

For `HEAD`, the server validates the handler's response as for GET and advertises its UTF-8 byte length without sending the body. Status 204 and 304 still require an empty handler body and omit the generated length. Invalid output still produces 500. All other D-197 limits, header checks, transport errors and host restrictions remain in force.

### Response status lines

The native writer uses the following reason phrases. Other valid final statuses use an empty phrase. Clients use the numeric status and never follow redirects automatically.

| Class | Status and reason |
| --- | --- |
| Success | 200 OK, 201 Created, 202 Accepted, 204 No Content |
| Redirection | 301 Moved Permanently, 302 Found, 304 Not Modified, 307 Temporary Redirect, 308 Permanent Redirect |
| Client error | 400 Bad Request, 401 Unauthorized, 403 Forbidden, 404 Not Found, 405 Method Not Allowed, 408 Request Timeout, 409 Conflict, 413 Payload Too Large, 415 Unsupported Media Type, 422 Unprocessable Entity, 429 Too Many Requests, 431 Request Header Fields Too Large |
| Server error | 500 Internal Server Error, 501 Not Implemented, 502 Bad Gateway, 503 Service Unavailable, 504 Gateway Timeout |

### Opt-in pool and Keep-Alive (follow-up)

The two-argument `http_serve` remains sequential, evaluates its handler once and closes each connection after one exchange. Clients also retain one exchange per connection. Persistence belongs to a separate future entry point.

```text
http_serve_pool(addr string, options HTTPServerOptions,
  make fn () -> Result[fn (HTTPRequest) -> HTTPResponse, IOError]) Result[void, IOError]
```

One listener hands native sockets through a bounded FIFO to a fixed worker pool. Each worker runs a checked, capture-free factory once and owns its handler, heap and streams. No local RC value crosses workers. Ordinary task restrictions from D-198 remain in force.

Each worker retains unread bytes between requests and processes exchanges in order. Reuse ends on a case-insensitive `close` connection token, idle timeout, request cap, queue pressure, shutdown or error. Preserve absolute phase deadlines and framing limits. Close after a failed write without retrying. On shutdown, stop admission, close queued and idle peers, drain in-flight work within the I/O budget and join workers after local cleanup.
