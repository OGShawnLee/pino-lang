# TLS

Opt-in native TLS 1.2/1.3 client over `TCPStream`. See [D-206](../decisions/D-206-optin-tls-and-https.md).

## Signatures

```pino
tls_connect(addr string, host string) Result[TLSStream, IOError]
tls_upgrade(stream TCPStream, host string) Result[TLSStream, IOError]
TLSStream:read(max_bytes int) Result[[]byte, IOError]
TLSStream:read_bytes(max_bytes int) Result[[]byte, IOError]
TLSStream:write(data []byte) Result[void, IOError]
TLSStream:write_bytes(data []byte) Result[void, IOError]
TLSStream:close() void
```

## Rules

- TLS-1: The native runtime gates TLS behind `-DPINO_TLS`, contributing zero runtime bytes or TLS library dependencies when a program does not use `TLSStream`, `tls_connect`, `tls_upgrade`, or `https://` HTTP calls; Windows uses dynamic SChannel (`secur32.dll`) with zero OpenSSL dependency, and POSIX uses OpenSSL memory BIOs over `PinoTcpStream*`. [src: spec/decisions/D-206-optin-tls-and-https.md, runtime-re/pino_tls.h] [no-case: native 0.6 opt-in TLS engine outside the frozen C# suite]
- TLS-2: `tls_connect(addr, host)` connects TCP to `addr` and performs a TLS 1.2/1.3 handshake verifying `host` against SNI, hostname matching, and the OS CA store, closing and releasing TCP on failure. [src: spec/decisions/D-206-optin-tls-and-https.md, runtime-re/pino_tls.h] [no-case: native 0.6 opt-in TLS engine outside the frozen C# suite]
- TLS-3: `tls_upgrade(stream, host)` performs a StartTLS upgrade over an existing `TCPStream` verifying `host`, retaining `stream` on success and leaving the caller's reference open for cleanup on failure. [src: spec/decisions/D-206-optin-tls-and-https.md, runtime-re/pino_tls.h] [no-case: native 0.6 opt-in TLS engine outside the frozen C# suite]
- TLS-4: `TLSStream:read` and `read_bytes` read up to `max_bytes` (1 through 1048576, returning empty `[]byte` only at orderly EOF), `write` and `write_bytes` send all bytes including NUL under a 30-second phase deadline, and `close()` sends a best-effort `close_notify`, frees TLS state, and closes TCP idempotently. [src: spec/decisions/D-206-optin-tls-and-https.md, runtime-re/pino_tls.h] [no-case: native 0.6 opt-in TLS engine outside the frozen C# suite]
- TLS-5: On Windows, `--cc ftlc` automatically falls back to TCC/GCC when `uses_tls` is true so the native SChannel runtime compiles and links cleanly. [src: spec/decisions/D-206-optin-tls-and-https.md] [no-case: native toolchain fallback outside the frozen C# suite]

## Errors

- TLS-E1: `TLSStream` is an opaque nominal resource that forbids direct construction, field access, equality, inequality, hashing, map-key or set-element use, and crossing task boundaries (`PN3606` non-transferable), while worker-local `TLSStream` values are allowed. [src: spec/decisions/D-206-optin-tls-and-https.md, spec/decisions/D-195-opaque-resource-types-and-all-caps-acronyms.md] [no-case: native 0.6 opt-in TLS engine outside the frozen C# suite]
- TLS-E2: Hosts without network access return `IOError::PermissionDenied("Network access is disabled.")` before parsing or resolving addresses, while invalid addresses, failed handshakes, certificate or hostname mismatches, timeouts, and operations on closed streams return `IOError::Gremlin`. [src: spec/decisions/D-206-optin-tls-and-https.md, runtime-re/pino_tls.h] [no-case: native 0.6 opt-in TLS engine outside the frozen C# suite]
