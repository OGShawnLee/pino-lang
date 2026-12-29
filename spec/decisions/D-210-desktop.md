# D-210: Desktop applications (Romdeau)

Status: accepted
Raised by: 224-design
Feature: spec/stdlib/desktop.md

## Question

Should `STD::Desktop` host one local window in a platform webview with embedded assets and typed JSON bindings, and what costs should gate release?

## Evidence

- [D-207](D-207-pino-workspaces.md) defines package roots for resolving local sources (`spec/decisions/D-207-pino-workspaces.md:20`).
- JSON-12 defines eligible payloads (`spec/stdlib/json.md:37`). The compiler generates codecs (`self-host/modules/CEmitter/json_serde.pino:131`) and the typed JSON tests round-trip a record (`self-host/test/json_serde_test.pino:41`).

## Options

Bundling a browser would give applications control over engine versions at the cost of distribution size and updates. A localhost server would require a listener and access controls for local requests.

**Recommended default** — Use installed engines behind a strict C99 `pino_webview.h` boundary. Keep SDK types in separate adapters. Require no adapter, assets or initialization when unused.

- Ship Windows WebView2 first with an app-local loader and an installed Evergreen runtime. Gate macOS WKWebView and Linux WebKitGTK 4.1 separately. Report missing prerequisites without downloading an engine.
- Run one event loop on the main UI thread. Dispatch handlers serially after browser callbacks return. Pin the app until callbacks drain, cancel pending requests on close and discard late replies.
- Resolve literal `embed_dir("web/")` at build time relative to the source file inside its package. Reject traversal, links and case collisions. Require `index.html`. Sort normalized paths by byte order and embed a static table of paths, MIME types and bytes without timestamps or host paths.
- Serve only table entries under `https://pino.invalid/` on Windows or `pino://app/` on WebKit. Enforce a strict CSP with `default-src 'none'`, self-only scripts, styles, images and fonts, and no connections, frames, forms or base overrides. Block remote navigation and disk or network fallback.
- Specialize `app:bind("name", handler)` for a named, noncapturing function of type `fn (Req) -> Result[Res, string]`. Generate typed JSON readers and writers for a closed set of methods. Verify native origin, top frame and session on receipt and reply. Disable IPC if isolation cannot be proven. Cap messages at 1 MiB and pending calls at 32.

**Release gates** — Measure a 960×640 release fixture with 16 KiB of assets, one echo binding and a pinned engine version against a matched headless build. These targets await measurement.

| Metric | Target |
| :--- | :--- |
| Windows size | Stripped host ≤700 KiB, bridge growth ≤128 KiB, total shipped ≤1.5 MiB including loader and adapter, excluding the installed engine. Report GCC and TCC separately. |
| Startup | Warm median ≤40 ms to a native window and ≤250 ms to paint plus echo over at least 30 runs. Cold interactive p95 ≤1,500 ms over at least 20 fresh profiles. |
| Memory | After 10 seconds idle, host private memory ≤20 MiB. Investigate incremental process-tree memory above 200 MiB, including browser, renderer, utility and GPU processes. |
| Teardown | Require zero live Pino handles after 100 cycles and investigate retained host growth above 2 MiB. |

## Decision

Adopt the recommended default and the release gates above. The [desktop rules](../stdlib/desktop.md) define the single UI loop, embedded assets and typed bridge. Ship WebView2 first and qualify each WebKit adapter separately. Measure the fixture against the matched headless build before claiming the targets. Report host and process-tree costs separately.
