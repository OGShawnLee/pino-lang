# Pino REST versus Go

Run `python benchmarks/rest-vs-go/run_bench.py` from the repository root on
Windows. Put `pino`, GCC, FTLC, GNU strip, Go and Python on PATH. The harness
uses only standard libraries. It picks ephemeral IPv4 loopback ports, runs
one server at a time and removes the temporary executables on exit.

## Workload

- `GET /text` returns 200 and the two bytes `ok` as UTF-8 plain text.
- `POST /api/v1/receipts/shop` sends `{"amountCents":1250}`. Both handlers
  decode the payment, extract the store from the path, compute 8% tax
  rounded down to whole cents and return 201 with
  `{"store":"shop","amountCents":1250,"taxCents":100,"totalCents":1350}`.
  Go suppresses the automatic Date header and explicitly advertises keep-alive
  to match Pino.
- Before timing each server, the harness checks both bodies, status codes,
  content types and persistence. It also tests a second amount and escaped
  store, invalid payments (400) and nonpositive amounts (422).

## Measurement

Pino uses four workers with a queue of 64 and a 100,000-request limit per
connection. Go uses `net/http` with `GOMAXPROCS=4`. The separate Go driver
uses its default scheduler and four TCP connections, each with one outstanding
HTTP/1.1 request. Each goroutine writes a prebuilt request and checks the
status, Content-Length and exact response bytes on every exchange.

Each round starts fresh servers in rotating order (GCC, FTLC, Go, then
FTLC, Go, GCC, then Go, GCC, FTLC). Each server runs GET then POST. For
each endpoint, each connection warms up with 250 requests and waits at a
barrier before measuring 5,000 more. That gives 1,000 warmups and 20,000
measured requests per endpoint per server per round. RPS uses wall time
from barrier release until all four finish. Latencies span write through
response validation using Windows QueryPerformanceCounter. The table reports the median of three RPS values and
the median of each round's nearest-rank p50 and p99. These are closed-loop
local measurements. Client work, OS scheduling and loopback costs are included,
so the results do not establish maximum server capacity.

## Reference run

Windows 11 Home Single Language 10.0.26300 x64, Intel Core i3-N305
(8 cores, 8 logical processors), 8 GiB RAM. Python 3.14.5, Pino unreleased
v0.6.0 (`main` @ `68ea0417`, `pino 0.5.0 (self-host)`), GCC 16.1.0 (MSYS2
UCRT64 Rev5), FTLC 0.4.26 (experimental Windows x64), GNU binutils 2.46 and
Go 1.27.1 windows/amd64.

The machine was idle during measurement with unrestricted CPU affinity.
Build time includes one invocation per server with existing caches.
The driver is built first, outside the measurements. Pino uses
`pino build pino/main.pino --cc gcc --opt high --unity` or
`--cc ftlc --opt medium --unity`, followed by GNU strip within the timer.
Go uses `go build -ldflags="-s -w"`. KB counts 1,024 bytes of stripped
executable. Peak MB is the largest Windows PeakWorkingSetSize across the
three server lifetimes, including startup, in units of 1,048,576 bytes.

All 360,000 timed requests and 18,000 warmups passed with zero HTTP errors.

| Server | Build ms | KB | Peak MB | GET RPS | p50 ms | p99 ms | POST RPS | p50 ms | p99 ms |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Pino-FTLC | 1080 | 731.5 | 6.52 | 57,541 | 0.0649 | 0.1312 | 52,413 | 0.0702 | 0.1526 |
| Pino-GCC | 40570 | 579.0 | 6.12 | 47,543 | 0.0660 | 0.1910 | 47,744 | 0.0706 | 0.2120 |
| Go | 9373 | 6661.0 | 52.09 | 29,521 | 0.0968 | 0.3504 | 32,558 | 0.1050 | 0.4423 |
