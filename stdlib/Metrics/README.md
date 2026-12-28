# Metrics (Amrita)

Collect counters, gauges and cumulative histograms. Serve the registry as Prometheus text format 0.0.4 through a REST route.

```pino
from STD::Metrics import MetricsRegistry, Counter, http_response
from STD::REST import Router, Context

fn main {
  var reg = MetricsRegistry {}
  val labels = map[string, string] { "route" -> "/health" }
  assert reg:counter(Counter { name: "requests_total", help: "Completed requests" })
  assert reg:inc("requests_total", labels, 1.0)
  assert reg:set("active", map[string, string], 2.0)
  assert reg:observe("latency_seconds", labels, 0.015)
  var router = Router::new()
  router:get("/metrics", fn (c Context) HTTPResponse { return http_response(reg) })
  val handler = router:freeze():unwrap()
  println(reg:render())
}
```

Register a family with `counter(Counter { ... })`, `gauge(Gauge { ... })` or `histogram(Histogram { ... })` to supply help text or custom strictly increasing `buckets`. Otherwise the first `inc` creates a counter, `set` or `dec` creates a gauge and `observe` creates a histogram. Register a gauge before incrementing it from zero.

Updates return false for invalid names, reserved labels, nonfinite values, type conflicts or negative counter changes. Each label set has independent totals. Use bounded label values such as route templates. The registry has value semantics. A captured snapshot reflects its state at capture time. For live data, call `http_response` with the latest registry from its owner.

Default histogram bounds in seconds are 0.005, 0.01, 0.025, 0.05, 0.1, 0.25, 0.5, 1, 2.5, 5 and 10. Every histogram also exports a +Inf bucket, sum and count. `render()` sorts families and series. `http_response` sets the header returned by `content_type()`.
