# REST

Pure-Pino HTTP/1.1 REST routing, middleware, query/path extraction, and pooled server wrapper built on Pino's `http_serve_pool`, `http_serve_pool_with`, typed `@@JSON`, URL, UUID, and ISO-8601 builtins.

## Layout

- `stdlib/REST/compiler.pino` builds the route matcher from registered patterns.
- `stdlib/REST/context.pino` — immutable-chaining `Context` (`status`, `header`, `send_text`, `empty`, `json[T]`, `send_json[T]`)
- `stdlib/REST/matcher.pino` — segment trie compiled at `freeze()` into a deterministic byte-transition DFA (65,536 states / 1,048,576 edges cap) with precomputed method slots and sorted `Allow` headers
- `stdlib/REST/query.pino` — zero-map on-demand `Params` and `Query`, plus streaming O(target bytes) percent-encoding / RFC 3629 UTF-8 / NUL target validation
- `stdlib/REST/router.pino` — `Router` (`new`, `use`, `group`, `get`, `post`, `put`, `patch`, `delete`, `head`, `options`, `freeze`) and `CompiledRouter`
- `stdlib/REST/server.pino` — `Server` (`new`, `with_options`, `listen`), `listen_with`, and opt-in structured JSON `access_log` middleware via `eprint_line_sync`
- `examples/rest/receipt_service.pino` — stateless receipt microservice (`POST /api/v1/receipts/:store`)
- `stdlib/REST/rest_test.pino` — socket-free and live 4-worker Keep-Alive loopback test suite
- `benchmarks/rest/main.pino` — static matcher `-DPINO_STATS` allocation gate and sequential vs 1-worker vs 4-worker HTTP loopback benchmark

## Usage

Use `import STD::REST` for qualified names such as `REST::Router`, or import selected public types as shown below. The compiler looks in `PINO_STDLIB` first, then in each `stdlib/` directory from the source file up through its ancestors, then in `stdlib/` beside the compiler. A local `modules/REST` belongs to a separate namespace.

```pino
from STD::REST import Context, Router, Server

struct Payment { amount_cents int }

@@JSON(rename_all = "camelCase")
struct Receipt {
  id string
  store string
  amount_cents int
  issued_at string
}

fn issue(c Context) HTTPResponse {
  val raw = c:params:raw("store") or { return c:status(400):send_text("Missing store.") }
  val store = url_decode(raw) or { return c:status(400):send_text("Invalid store.") }
  val p = c:json[Payment]() or { return c:status(400):send_text("Invalid payment.") }
  if p:amount_cents <= 0 { return c:status(422):send_text("Expected a positive amount.") }
  val id = uuid_v4()
  val issued_at = format_iso8601(now_unix_ms())
  val receipt = Receipt { id, store, amount_cents: p:amount_cents, issued_at }
  return c:status(201):header("cache-control", "no-store"):send_json(receipt)
}

fn routes() Result[fn (HTTPRequest) -> HTTPResponse, IOError] {
  val mut r = Router::new()
  r:group("/api/v1", fn (mut api Router) {
    api:post("/receipts/:store", issue)
  })
  return r:freeze()
}

fn main() Result[void, IOError] {
  val app = Server::new(routes)
  return app:listen(":8080")
}
```

`Server:listen(":8080")` expands leading `:` to `127.0.0.1:8080`; pass `0.0.0.0:8080` explicitly to bind publicly. `Server:with_options(HTTPServerOptions { ... })` configures workers, queue capacity, keep-alive cap, and timeouts.

## Routing and Validation

- Patterns require a leading `/`, nonempty `:param` names, unique capture names per pattern, and terminal nonempty `*wildcard` segments. Duplicate method + shape registrations fail at `freeze()` with `Duplicate route for this method and path.`.
- Overlap is resolved deterministically at `freeze()` (literal > `:param` > `*wildcard` at the first difference). For example, with `/a/new/log` and `/a/:id/edit`, `/a/new/edit` binds `id = "new"`.
- Path case, repeated slashes, and trailing slashes are preserved. Group boundaries join with a single slash.
- Before dispatch, request targets are validated for percent-escape syntax, decoded RFC 3629 UTF-8, and absence of raw or decoded NUL bytes (`400` on failure).
- Literal `+` is preserved in URL decoding (ENC-7). Query keys are split on raw `&` and the first `=`, skipping empty pairs and treating bare keys as empty values.
- Explicit `HEAD` and `OPTIONS` handlers win. Otherwise `HEAD` falls back to `GET` and `OPTIONS` returns `204` with a sorted `Allow` header. Unmatched methods return `405` with `Allow`; unmatched paths return `404`; unsupported verbs return `501`.

## Logging

Add `r:use(access_log)` (from `STD::REST`) to emit one JSON line per request (`method`, `route` template, `status`, `elapsedMs`) to stderr via `eprint_line_sync`. Raw URLs, headers, and bodies are excluded.

## Testing and Benchmarks

```powershell
pino check examples/rest/receipt_service.pino
pino build examples/rest/receipt_service.pino --cc gcc --opt high --unity -o receipt_service.exe
pino test stdlib/REST/rest_test.pino --strict --cc ftlc --unity --check-memory
pino fmt --check stdlib/REST examples/rest benchmarks/rest
pino run benchmarks/rest/main.pino --cc ftlc --unity -- matcher 100 10000 hit
```
