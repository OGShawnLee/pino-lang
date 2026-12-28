# STD::WS

A blocking RFC 6455 WebSocket client and server in pure Pino. Both endpoints
use plain TCP. For encrypted traffic, terminate TLS at a trusted proxy or
use a protected tunnel. The module does not negotiate extensions, compression
or subprotocols.

## Client

```pino
from STD::WS import connect, Message

val ws = connect("127.0.0.1:8080", "/chat"):unwrap()
ws:send_text("hello"):unwrap()
val message = ws:recv():unwrap()
if message is Message::Text(text) { println(text) }
ws:close(1000, "bye"):unwrap()
```

Pass a host and port and a path beginning with `/`. The path can include a
query string. The client generates a fresh 16-byte nonce for each handshake
and a fresh four-byte mask for every frame.

## Server

```pino
from STD::WS import accept, Message

val listener = tcp_listen("127.0.0.1:8080"):unwrap()
val ws = accept(listener:accept():unwrap()):unwrap()
listener:close()
for {
  val message = ws:recv():unwrap()
  if message is Message::Text(text) { ws:send_text(text):unwrap() }
  if message is Message::Binary(data) { ws:send_binary(data):unwrap() }
  if message is Message::Close(code, reason) { break }
}
```

Give `accept` a fresh TCP stream before reading any HTTP bytes. It owns the
stream, validates the upgrade, writes the 101 response and retains any
pipelined frame bytes. Upgrade headers are limited to 16 KiB. The server
accepts any path and origin. Enforce routing, authentication and origin
policy upstream when exposing it to browsers.

## Messages and limits

- `connect_with(addr, path, cfg)` and `accept_with(stream, cfg)` take a
  `Config`. Defaults are `max_frame_bytes = 1048576` and
  `max_message_bytes = 4194304`. Both limits count payload bytes.
- `send_text` and `send_binary` each write one complete frame. A send must fit
  both limits. Receivers reassemble fragments and validate UTF-8 after the
  last fragment, so a character can span multiple frames.
- `recv()` returns a `Message` and answers each Ping with a matching Pong
  before returning the Ping. `recv_raw()` leaves that reply to the caller.
  Both return Pong and preserve partial data across control frames.
  `send_ping` and `send_pong` take up to 125 bytes.
- `close(code, reason)` sends a Close and closes TCP immediately without
  waiting for a reply. The UTF-8 reason may occupy up to 123 bytes. Receiving
  Close echoes it, closes TCP and returns `Message::Close(code, reason)`.
  An empty Close is reported as code 1005, which cannot be sent explicitly.
- Handle `WSError` in production. Failed upgrades, malformed incoming frames,
  oversized incoming messages and transport failures close the stream.
  Later operations report `Closed` with the close status or 1006 for an
  abnormal shutdown. Repeated valid calls to `close` succeed.

Run `pino test stdlib/WS/ws_test.pino --unity --check-memory --strict`
for the loopback suite. No external server is required.
