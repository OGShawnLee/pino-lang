# Decision files

A decision file records a question the spec cannot answer from its allowed sources (see the source-of-truth rule in [`../SPEC.md`](../SPEC.md)): the reference is silent, the sources contradict each other, or they disagree with what the implementation does.

## Who decides

**Decisions are made only by the project owner.** Workers open a decision with `Status: open` and fill in `Question`, `Evidence` and `Options`. They never mark a decision `accepted` or `rejected`, never fill in `## Decision`, and never write a spec rule for the disputed behavior until the owner has decided.

Allowed `Status:` values: `open`, `accepted`, `rejected`.

## File naming and format

- File name: `D-<nnn>-<kebab-case-title>.md`, for example `D-001-loop-header-commas.md`.
- Copy [`TEMPLATE.md`](TEMPLATE.md). Each file has `Status:`, `Raised by:` and `Feature:` fields and the sections `## Question`, `## Evidence`, `## Options` and `## Decision`.
- Evidence cites `file:line` for the reference, the tests and the implementation, and includes a minimal `.pino` snippet with its actual output on each engine when relevant.
- IDs are never renumbered or reused.

## Reserved ID ranges

| Ticket | IDs |
| :--- | :--- |
| `004` | D-001 to D-009 |
| `005` | D-010 to D-029 |
| `006` | D-030 to D-049 |
| `007` | D-050 to D-069 |
| `008` | D-070 to D-089 |

## Open decisions (pending owner sign-off)

| Decision | Status | Summary |
| :--- | :--- | :--- |
| [`D-209`](D-209-embedded-sqlite.md) | `accepted` | Opt-in `STD::SQLite`, engine packaging and isolated schema pulls. |
| [`D-210`](D-210-desktop.md) | `accepted` | Romdeau desktop webviews, embedded assets, typed IPC and cost targets. |

## Accepted decisions since Pino 0.6

| Decision | Status | Summary |
| :--- | :--- | :--- |
| [`D-208`](D-208-fixed-width-numbers.md) | `accepted` | Daedalus fixed-width numbers, conversions and NaN keys. |

## Pino 0.6 accepted decisions

| Decision | Status | Summary |
| :--- | :--- | :--- |
| [`D-195`](D-195-opaque-resource-types-and-all-caps-acronyms.md) | `accepted` | Global prelude surface, ALL-CAPS acronym type names (`JSON`, `HTTPHeader`, `HTTPRequest`, `HTTPResponse`, `TCPListener`, `TCPStream`), `snake_case` functions/methods, and opaque resource semantics (`AD-002`/`AD-003`). |
| [`D-196`](D-196-json-stdlib.md) | `accepted` | Prelude `JSON` union, `json_parse`, and `json_stringify` codec contract (depth 64, binary64, last duplicate wins, normalized errors, panic on invalid stringify). |
| [`D-197`](D-197-tcp-and-http-stdlib.md) | `accepted` | Blocking IPv4 TCP (`TCPListener`, `TCPStream`) and sequential plain HTTP/1.1 (`HTTPHeader`, `HTTPRequest`, `HTTPResponse`), limits, errors, and sandbox denial. |
| [`D-198`](D-198-snapshot-tasks-and-bounded-channels.md) | `accepted` | Option A snapshot-isolated OS-thread tasks (`spawn fn { ... }`, `Task[T]:join()`), bounded FIFO channels (`Channel[T]`), transfer whitelist, and zero-overhead `PINO_THREADS` gating. |
| [`D-199`](D-199-selfhost-process-and-stderr.md) | `accepted` | Standard error, temporary directories and opt-in process execution with captured output. |
| [`D-200`](D-200-directory-modules.md) | `accepted` | Directory modules (`modules/Foo/*.pino`) with explicit `module Foo` headers, shared private module visibility, deterministic lexicographical loading, per-file imports, and no `extend`/`partial` structs. |
| [`D-201`](D-201-typed-json-serde.md) | `accepted` | Compile-time typed JSON (`json_decode[T]`, `json_encode(value)`) with automatic struct eligibility, zero reflection, streaming `pino_json.h` codegen, and single optional ALL-CAPS `@@JSON(...)` attribute. |
| [`D-202`](D-202-http-rest-verbs-and-keepalive.md) | `accepted` | Native REST methods, HEAD framing, HTTP reason phrases and a separate opt-in pool for future persistent connections. |
| [`D-203`](D-203-stdlib-modules.md) | `accepted` | Isolated `STD::` imports, standard library search order and package layout. |
| [`D-204`](D-204-bitwise-and-binary-tcp.md) | `accepted` | Fixed-width bitwise operators, checked shifts and binary TCP stream methods. |
| [`D-205`](D-205-native-sql-codegen-and-migrations.md) | `accepted` | Offline SQL code generation, schema introspection, migrations and drift checks. |
| [`D-206`](D-206-optin-tls-and-https.md) | `accepted` | Opt-in native `PINO_TLS` client (`TLSStream`), `https://` client support, RFC 9112 bounded chunked decoding, and Windows `--cc ftlc` fallback. |
| [`D-207`](D-207-pino-workspaces.md) | `accepted` | Pino workspaces, `pino.toml` manifests, cross-package imports, workspace commands and editor support. |
