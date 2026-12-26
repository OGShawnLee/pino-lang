# D-195: Opaque resource types and ALL-CAPS acronym naming for Pino 0.6

Status: accepted
Raised by: 134
Owner approval: 2026-12-25
Feature: spec/stdlib/builtins.md

## Question

How should Pino 0.6 expose JSON, networking, HTTP, and concurrency APIs, what casing convention applies to acronyms in type and function names, and how do stateful resource handles fit within Pino's local copy-on-write data model?

## Decision

### Global prelude surface and naming rule

Pino 0.6 exposes its `JSON`, TCP, HTTP, and concurrency APIs directly in the global prelude, matching existing builtins such as `regex` and `read_file` (`BUILTIN-1`). No `global` import keyword is added; built-in modules are deferred until precedence and distribution rules exist independent of `MOD-2`/`MOD-3`/`MOD-7` directory-tree resolution.

- **Type names use ALL-CAPS acronyms** (matching existing `IOError`): `JSON`, `HTTPHeader`, `HTTPRequest`, `HTTPResponse`, `TCPListener`, `TCPStream`, plus generic `Channel[T]` and `Task[T]`.
- **Functions and methods stay standard `snake_case`**: `json_parse`, `json_stringify`, `tcp_listen`, `tcp_connect`, `http_serve`, `http_get`, `http_request`, `local_addr`, `accept`, `read`, `write`, `channel`, `send`, `recv`, `close`, `join`.

### Opaque resource semantics (`AD-002`/`AD-003` exception)

Ordinary Pino data remains local and copy-on-write. As an explicit exception, `TCPListener`, `TCPStream`, `Channel[T]`, and `Task[T]` are nominal opaque resource types:

- **Distinct nominal types** in both the checker and PIR, with private constructors and no default construction.
- **No equality (`==`/`!=`), hashing, map-key, set-element, or field access**, and no public exposure of OS socket descriptors, handles, or internal identifiers.
- **Identity and effects through immutable `val` bindings:** unlike plain CoW data, opaque resource methods may perform I/O or synchronization through a `val` receiver.
- **Local RC with deterministic final-drop cleanup:** each local wrapper uses normal local reference counting with a final-drop hook in both C and the VM. Calling `close` invalidates all local aliases and is idempotent; final drop cleans up once.
- **Excluded from aliasing optimizations:** opaque resources are excluded from FBIP `reset`/`reuse` and collection uniqueness optimizations.
- **Effect barriers:** runtime calls follow `AD-001` (borrowed arguments, owned result references, no motion/elimination across effectful calls).

## Rationale

Global prelude symbols avoid breaking module lookup while preserving consistent ergonomics across JSON, networking, HTTP, and concurrency. Separating ALL-CAPS acronym type names from `snake_case` functions aligns new types with `IOError` and keeps call sites uniform. Restricting identity and `val`-bound effects strictly to explicit opaque resource types preserves the local CoW and Perceus uniqueness guarantees for all ordinary data.
