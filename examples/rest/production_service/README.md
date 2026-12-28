# Receipt service

This example combines the native Pino REST, JWT, Env, Log, Cache, MySQL and Redis modules. A receipt belongs to the authenticated JWT subject. The API never accepts an owner from the payment body.

## Quickstart

Run from this directory with the native Pino CLI. The tests use ephemeral loopback ports and need no database or broker.

```powershell
$env:PINO_FAIL_ON_LEAK = '1'
pino test service_test.pino --cc ftlc --unity --check-memory --strict
pino build main.pino --cc ftlc --unity -o receipts.exe
```

For live requests, create the following table in the MySQL database used by the application. Grant the application user SELECT and INSERT. The Redis user needs RPUSH and PUBLISH.

```sql
CREATE TABLE receipts (
  owner CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
  id CHAR(36) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
  store VARCHAR(100) NOT NULL,
  amount_cents BIGINT NOT NULL,
  issued_at VARCHAR(32) NOT NULL,
  PRIMARY KEY (owner, id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
```

Provide JWT_SECRET through your environment or secret manager. Use an independently generated secret of at least 32 random bytes, encoded as text. Set MYSQL_PASSWORD and REDIS_PASSWORD as appropriate. Both drivers use plaintext TCP. Keep them on a trusted network or use protected tunnels.

```powershell
$env:APP_PORT = '8080'
$env:MYSQL_HOST = '127.0.0.1'
$env:MYSQL_PORT = '3306'
$env:MYSQL_USER = 'app'
$env:MYSQL_DATABASE = 'shop'
$env:REDIS_HOST = '127.0.0.1'
$env:REDIS_PORT = '6379'
$env:RATE_LIMIT_PER_MIN = '60'
pino run main.pino
```

The three ports and JWT_SECRET are required in direct mode. The other values shown are defaults. Passwords default to empty strings. Invalid ports, a short secret or a nonpositive quota stop startup.

## Concurrent HTTP

For concurrent connections, start the two roles below in separate terminals on the same trusted host. Start the core first with the settings above. The edge only needs APP_PORT and APP_MODE.

```powershell
# Terminal 1
$env:APP_MODE = 'core'
.\receipts.exe

# Terminal 2
$env:APP_MODE = 'edge'
$env:APP_PORT = '8080'
.\receipts.exe
```

The edge uses REST Server::new with the default four HTTP workers and keep-alive. Pooled workers cannot read the environment or receive on channels, which both drivers use internally. Each worker sends one JSON request over a fresh TCP connection to the core at 127.0.0.1:18081. The core owns the frozen router and serializes application work, including database calls. This keeps quotas, replay decisions and cache entries consistent across connections. A slow dependency can block other requests.

The internal link carries bearer tokens. Reserve that port for the core, isolate the processes from untrusted local users, and stop the edge before stopping the core. Use a TLS reverse proxy for remote clients. The default APP_MODE=direct runs the same router through a single-connection HTTP listener on loopback without the internal link.

## API

GET /healthz returns a public JSON liveness response. It does not probe dependencies. Both receipt routes require an HS256 bearer token with a nonempty sub and a future exp in Unix seconds. Use a secret dedicated to this service. With a token from your issuer in TOKEN, run the following in PowerShell.

```powershell
$base = 'http://127.0.0.1:8080'
Invoke-RestMethod "$base/healthz"
$headers = @{ Authorization = "Bearer $env:TOKEN"; 'Idempotency-Key' = [guid]::NewGuid().ToString() }
$payload = '{"store":"north","amountCents":125}'
$r = Invoke-RestMethod "$base/api/v1/receipts" -Method Post -Headers $headers -Body $payload -ContentType 'application/json'
Invoke-RestMethod "$base/api/v1/receipts/$($r.id)" -Headers $headers
```

POST accepts a nonblank store of up to 100 UTF-8 bytes and a positive integer amount. The body limit is 8 KiB. Send one Idempotency-Key of 1 to 128 bytes. Reuse that key with the exact same bytes to replay the 201 status, JSON body and content type. Each exchange gets a fresh X-Request-Id. A changed payload returns 422 and an active reservation returns 409. All authenticated POST attempts count toward the subject's fixed one-minute window. A 429 includes Retry-After in whole seconds.

GET looks up the subject and UUID in a 512-entry LRU with a 30-second TTL. A miss runs a prepared SELECT. A committed insert invalidates the matching store tag, queues the receipt JSON on receipts:created, and publishes the store tag on receipts:invalidate. The cache also tags each entry with receipts for collection-wide invalidation.

## Failure boundaries

- The scoped transaction rolls back a failed insert. Failed requests release their reservation. A lost COMMIT response can leave the outcome unknown. Reconcile uncertain writes before retrying.
- Replay protection is in memory for up to 15 minutes and 1,024 keys. Eviction or restart can allow a duplicate. For durable guarantees, persist a unique subject and key with the receipt in the transaction.
- Redis delivery is best effort after commit. A failure is logged and the service retains the successful 201. Use a transactional outbox when every event must be delivered.
- Request logs contain route templates, status and generated IDs. They exclude tokens, raw targets and bodies.

## Code map

- `main.pino` selects the listener and logs startup.
- `modules/App/models.pino` defines typed settings, DTOs and bounded state.
- `modules/App/middleware.pino` builds the DFA router and applies logging, authentication, quotas and replay protection.
- `modules/App/handlers.pino` owns the prepared queries, cache and post-commit notifications.
- `modules/App/edge.pino` connects HTTP workers to the core.
- `service_test.pino` drives the edge exchange and router with protocol peers. It checks binary binds, rollback, commit, Redis frames, cache hits, invalidation and replay. A nested request exercises the in-flight decision.
