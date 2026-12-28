# Log

Write compact JSON lines to standard error from native Pino code, including tasks and HTTP workers. Each enabled call formats one event and sends it through a single synchronized `eprint_line_sync` call.

```pino
from STD::Log import Logger, Level, format_entry

fn main {
  val base = Logger { service: "orders", min_level: Level::Info }
  val log = base:with_request_id("req-42"):with_field("route", "/orders")
  log:debug("filtered")
  log:info("accepted")
  println(format_entry(log, Level::Warn, "retrying", 0))
}
```

`Debug`, `Info`, `Warn` and `Error` are ordered from least to most severe. `min_level` defaults to `Info`. Methods `debug`, `info`, `warn` and `error` check the threshold before reading the clock or formatting. Use `enabled(level)` before expensive message construction.

`with_field(key, value)` and `with_request_id(id)` return child loggers. The last value for a custom key wins. Core fields `ts`, `level`, `service` and `msg` are protected. Values are JSON strings, including the UTC timestamp and lowercase level. Exclude credentials, tokens and private request data.

`format_entry(logger, level, msg, unix_ms)` always returns the formatted string without emitting it or checking the threshold. For the example above, the returned string is

```json
{"ts":"1970-01-01T00:00:00.000Z","level":"warn","service":"orders","msg":"retrying","request_id":"req-42","route":"/orders"}
```

Run `pino test stdlib/Log/log_test.pino --strict --cc ftlc --unity --check-memory` for silent tests. Run `pino run stdlib/Log/log_test.pino` to exercise two concurrent writers producing 200 lines on stderr.
