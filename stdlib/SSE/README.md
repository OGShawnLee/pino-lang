# STD::SSE

Parse Server-Sent Events incrementally and build finite event-stream responses for Pino HTTP and REST handlers.

```pino
from STD::SSE import SSEEvent, SSEParser, http_response

fn main {
  var parser = SSEParser {}
  parser:feed("id: 42\r\nevent: update\r\ndata: hel")
  val events = parser:feed("lo\r\ndata: world\r\n\r\n")
  println(events[0]:data)
  val reply = http_response([SSEEvent { event: "ready", data: "ok" }])
  println(reply:body)
}
```

Pass decoded string chunks to `feed`. Each call returns all events completed by a blank line. The parser accepts LF, CRLF and CR, including CRLF split between calls. It ignores a leading byte order mark, comments and unknown fields. Multiple data lines join with LF. An empty data field still emits an event. Calling `flush()` explicitly delivers a final unterminated block. Skip that call to discard incomplete data at EOF.

`last_id` and `retry_ms` persist across events. An empty ID resets the cursor, IDs containing NUL are ignored and delays must be nonnegative ASCII decimal integers. An unset retry delay is -1. An unnamed event has an empty `event` string.

`format_event` and `format_stream` normalize data line endings and omit unsafe multiline names and IDs. `http_response` returns status 200 with `Content-Type: text/event-stream` and `Cache-Control: no-cache`. It buffers the supplied events in the response body.

Run `pino test stdlib/SSE/sse_test.pino --check-memory --strict`.
