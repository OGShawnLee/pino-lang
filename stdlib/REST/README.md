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

## Production middleware

The helpers are opt-in. No layer, timer, cache, registry or compression step runs on a plain router. The compiler includes imported modules in generated C even when their helpers are unused.

### CORS and request tracing

Wrap the frozen handler to answer browser preflight requests before authentication. This also applies CORS to router errors. Register `r:use(REST::trace_access)` before the routes you want to trace.

```pino
import STD::REST

fn browser_api(dispatch fn (HTTPRequest) -> HTTPResponse) fn (HTTPRequest) -> HTTPResponse {
  val cfg = REST::CORSConfig {
    allow_origins: ["https://shop.example"],
    allow_methods: ["GET", "POST"],
    allow_headers: ["Authorization", "Content-Type", "Idempotency-Key"],
    allow_credentials: true,
    max_age: 600
  }
  return fn (req HTTPRequest) HTTPResponse {
    if REST::cors_preflight(req, cfg) is Option::Some(resp) { return resp }
    return REST::apply_cors(req, dispatch(req), cfg)
  }
}
```

Preflights return 204 on success or 403 on denial. Ordinary OPTIONS requests still reach the router. Origins default to an empty allowlist. A wildcard only grants access without credentials. Actual responses vary by Origin. CORS controls browser access to responses, so keep authorization checks in your application.

`trace_access` attaches one `X-Request-Id` and sends a JSON line to stderr through `STD::Log` formatting. `request_id_or_new(req)` accepts one ASCII identifier of 1–128 letters, digits, dots, hyphens or underscores. Otherwise it generates a UUIDv4. For a custom sink, call `with_request_id(resp, id)` and pass that response to `access_log_json(logger, c, resp, elapsed_ms)`. The log includes the route template and excludes the raw URL and body.

### Authenticated writes

Use a trusted subject for quota and replay isolation. The following helper assumes one owner has exclusive access to both stores during a short, synchronous write.

```pino
import STD::REST
from STD::Cache import IdempotencyStore, RateLimiter
from STD::JWT import VerifyOptions

fn submit(c REST::Context, opts VerifyOptions, mut rates RateLimiter, mut keys IdempotencyStore, write fn (REST::Context) -> HTTPResponse) HTTPResponse {
  val claims = REST::require_bearer_jwt(c:req, opts) or { return err }
  if claims:sub == "" { return c:status(403):empty() }
  val left = REST::check_rate_limit(mut rates, claims:sub, monotonic_ms()) or { return err }
  val key = REST::check_idempotency(mut keys, c:req, claims:sub, monotonic_ms()) or { return err }
  val resp = write(c:header("X-RateLimit-Remaining", str(left)))
  if resp:status >= 200 and resp:status < 300 {
    REST::store_idempotency(mut keys, key, resp, monotonic_ms())
  } else {
    keys:abort(key)
  }
  return resp
}
```

- Set `VerifyOptions.secret`, `expected_iss` and `expected_aud` from trusted configuration. The guard requires an expiring HS256 token and checks `nbf` when present. Failure returns 401 with a Bearer challenge.
- Create `RateLimiter::new(max_keys, limit, window_ms)` and `IdempotencyStore::new(max_entries, ttl_ms)` once. A denied request returns 429 with the remaining quota and a retry delay in whole seconds.
- A missing, duplicate or invalid `Idempotency-Key` returns 400. Keys use 1–128 visible ASCII bytes and are scoped to the principal, method and exact target. An active reservation, full pending store or changed body returns 409. A replay restores status, content type and body. Apply per-request headers after replay.
- For pooled workers, coordinate shared state through a channel. Release the state before slow I/O, then reacquire it to complete or abort. Keep the reservation TTL longer than the maximum operation time. These bounded caches are process-local.

### Metrics and GZIP

Initialize a registry with `REST::http_metrics()`. Around `next(c)`, measure elapsed milliseconds with `monotonic_ms()` and call `REST::record_http_metrics(mut reg, c, resp, elapsed_ms)`. Return `REST::metrics_response(reg)` from a protected `GET /metrics` handler for Prometheus text format 0.0.4. The counters `http_requests_total` and `http_errors_total` (status 400 and above) and histogram `http_request_duration_ms` use method and route template labels. See [the composed service test](middleware_test.pino) for a shared registry and scrape handler.

For a binary transport, use `val wire = REST::gzip_wire_body(req, resp, REST::GZIPOptions {})`. Send `wire:headers` and the raw `wire:body` bytes together, using the byte count for framing. The helper negotiates `Accept-Encoding` with `accepts_gzip(req)`, varies eligible responses by that field and only compresses when the result is smaller. Set `min_bytes` to change the 256-byte threshold. It skips existing encodings, partial responses and `no-transform`, and omits bodies for HEAD and bodyless statuses.

The built-in server accepts UTF-8 `HTTPResponse:body` strings. Keep its response unchanged. Never put compressed bytes into a string or label the original text as gzip.

## Testing and Benchmarks

```powershell
pino check examples/rest/receipt_service.pino
pino build examples/rest/receipt_service.pino --cc gcc --opt high --unity -o receipt_service.exe
pino test stdlib/REST/rest_test.pino --strict --cc ftlc --unity --check-memory
pino test stdlib/REST/middleware_test.pino --strict --cc ftlc --unity --check-memory
pino fmt --check stdlib/REST examples/rest benchmarks/rest
pino run benchmarks/rest/main.pino --cc ftlc --unity -- matcher 100 10000 hit
```
