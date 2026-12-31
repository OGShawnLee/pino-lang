# Pino

*Small, fast, and human. A language that feels good to write.*

[Website](https://pino-lang.vercel.app/) · [Install](https://pino-lang.vercel.app/install/) · [Learn (EN)](./docs/guide/README.md) · [Guía (ES)](./docs/guide/es/README.md) · [Standard Library](https://pino-lang.vercel.app/stdlib/) · [Benchmarks](https://pino-lang.vercel.app/performance/) · [About](https://pino-lang.vercel.app/about/)

Pino is a clean, statically typed programming language with batteries included. Inspired by the simplicity of Go and V, it compiles straight to fast, standalone native executables without a tracing garbage collector, heavy runtimes, or multi-gigabyte IDEs.

In a world where AI writes more code every day, clarity for human readers matters more than ever. Pino keeps syntax compact, explicit, and easy to follow at a glance, even on a modest 4 GB laptop.

## See how Pino reads

Model distinct states with `union` and handle every branch with `match` instead of building heavy object-oriented class hierarchies. The compiler checks that no case is forgotten, and string interpolation keeps output clear.

```pino
union Delivery {
  Preparing
  OnTheWay(int)
  Delivered(string)
}

fn describe(status Delivery) string {
  return match status {
    when Delivery::Preparing -> "Packing your order."
    when Delivery::OnTheWay(mins) -> "Arriving in $mins minutes."
    when Delivery::Delivered(who) -> "Left with $who."
  }
}

println(describe(Delivery::OnTheWay(12)))
println(describe(Delivery::Delivered("Sofia")))
```

Pino has no `null` and no exception hierarchies. Missing values and failures are ordinary unions (`Option` and `Result`) that stay visible right where you read the code, without exception unwinding overhead. Propagate errors cleanly with `?`, or recover on the spot with `or`.

```pino
fn read_minutes(text string) Result[int, string] {
  val mins = int(text:trim())?
  if mins <= 0 { return Result::Failure("must be positive") }
  return Result::Success(mins)
}

val brew = read_minutes("4") or { yield 3 }
val fallback = read_minutes("soon") or {
  println("Using default ($err).")
  yield 3
}
println("Brewing for $brew min, fallback $fallback min.")
```

Aggressive type inference removes boilerplate without hiding intent. Write a full block with explicit types, a short arrow lambda with inferred parameters, or a direct expression using implicit `it`.

```pino
val scores = [12, 7, 24, 9, 18, 5]

val evens = scores:filter(fn (n int) { return n % 2 == 0 })
val boosted = scores:map(fn (n) -> n + 5)
val top = scores:filter(it >= 15)

println(evens)
println(boosted)
println(top)
```

Values stay independent when copied, so editing a new list never mutates the original behind your back. Whenever a function modifies an argument, both the function and the call mark it with `mut`.

## Get started in one command

Pino is designed to be portable and self-contained. One small download gives you the compiler, formatter, test runner, language server, and optional MCP server, with no heavy IDE or runtime chain to configure first.

Windows x64 (PowerShell):

```powershell
irm https://raw.githubusercontent.com/OGShawnLee/pino-lang/main/install.ps1 | iex
```

Linux x64 and macOS (Intel and Apple silicon):

```bash
curl -fsSL https://raw.githubusercontent.com/OGShawnLee/pino-lang/main/install.sh | bash
```

Both installers ([install.ps1](./install.ps1) and [install.sh](./install.sh)) fetch the latest release, verify the archive against `SHA256SUMS`, and install cleanly into `~/.pino/`. Open a new terminal and create a small project.

```sh
pino version
pino init hello
cd hello
pino run main.pino
pino test
```

Run `pino fmt` to format files, `pino watch` to rerun on save, `pino repl` for quick experiments, and `pino update` whenever you want the newest release. Editor extensions live in [vscode-pino](./vscode-pino/) and [zed-pino](./zed-pino/).

## Learn Pino at a calm pace

The ten-chapter guide is written natively in both [English](./docs/guide/README.md) and [Spanish](./docs/guide/es/README.md). The first five chapters start completely from zero, even if you have never programmed before. The next five walk through real projects, modules, testing, JSON web services, and concurrency.

| Part | Chapters |
| --- | --- |
| Starting from zero | [First program](./docs/guide/first-program.md), [Values and types](./docs/guide/values-and-types.md), [Decisions](./docs/guide/decisions.md), [Loops and lists](./docs/guide/loops-and-lists.md), [Functions](./docs/guide/functions.md) |
| Building real projects | [Structs and match](./docs/guide/structs-and-match.md), [Missing values and errors](./docs/guide/missing-values-and-errors.md), [Values and mutation](./docs/guide/values-and-mutation.md), [Projects and testing](./docs/guide/projects-and-testing.md), [Services and concurrency](./docs/guide/services-and-concurrency.md) |

## Batteries included for v0.6.0

You should not spend an afternoon hunting for packages just to parse CSV, start a web server, or query a database. On the road to v0.6.0, Pino ships with 35 standard library modules under [stdlib/](./stdlib/), and anything your program does not import adds zero bytes to your executable.

| Area | Built-in modules |
| --- | --- |
| Web and APIs | `REST`, `WS`, `SSE`, `URL`, `Webhook`, `Template`, `AI` |
| Databases and storage | `SQLite` (opt-in embedded), `Postgres`, `MySQL`, `Redis`, `S3` |
| Data and science | `Math`, `Stats`, `DataFrame`, `Tensor`, `Plot` |
| Files, text, and formats | `CSV`, `TOML`, `YAML`, `GZIP`, `Search`, `Diff`, `Validate` |
| Security and operations | `Crypto`, `JWT`, `Cache`, `Jobs`, `Log`, `Metrics`, `Env`, `Time` |
| Desktop and terminal | `CLI`, `TUI`, `Desktop` (opt-in Windows WebView2) |

Browse the searchable catalog at [pino-lang.vercel.app/stdlib/](https://pino-lang.vercel.app/stdlib/).

## Performance and footprint

Fast native executables keep software responsive on modest hardware and avoid burning electricity in slow interpreted runtimes like Python.

On the [December 30, 2026 nine-language compute suite](./benchmarks/results/2026-12-30-windows-x64.md) (unreleased v0.6.0 self-hosted compiler on Windows x64, Intel Core i3-N305), Pino high (`-O3 -flto`) reached a geometric mean 1.77x faster than Rust 1.92 across the 10 compute workloads, beating Rust on 8 of 10 (`regex`, `binary-trees`, `string-build`, `mandelbrot`, `lexer`, `word-count`, `fib`, and `spectral-norm`) while Rust led on `nbody` and `sort`. Pino medium (`-O2`) was 1.74x faster than Rust geomean, and Pino FTLC was 1.53x faster while compiling benchmarks in 262 to 533 ms. Standalone binaries stayed between 279.7 and 409.3 KB, and peak memory stayed between 3.70 and 5.96 MB.

On our [concurrent REST microservice benchmark](./benchmarks/rest-vs-go/README.md) (`STD::REST` + `@@JSON` vs Go 1.27.1 `net/http` + `encoding/json`, 360,000 timed local loopback requests, zero errors), Pino with FTLC served 57,541 GET requests/sec and 52,413 POST requests/sec (1.95x GET and 1.61x POST faster than Go) using 6.52 MB RAM (8.0x less than Go's 52.09 MB) with a 1.08 s build (8.7x faster than Go's 9.37 s). Stripped Pino GCC builds weighed 579 KB (11.5x smaller than Go's 6.66 MB).

On our [data science benchmark](./benchmarks/data-science-vs-python/README.md) comparing Pino's built-in standard library against pure Python 3.14 standard library (identical verified checksums, no pip packages), Pino ran 40.4x faster on 128x128 matrix multiplication (5.17 ms vs 208.97 ms), up to 15.2x faster on regression and k-means (7.20 ms vs 109.60 ms), up to 8.8x faster on small neural network training (64.00 ms vs 560.74 ms), and up to 2.8x faster on CSV and DataFrame ETL (6.00 ms vs 16.84 ms).

Explore all tables and reproduction steps at [pino-lang.vercel.app/performance/](https://pino-lang.vercel.app/performance/) or in [benchmarks/README.md](./benchmarks/README.md).

## Terminal games

Three complete, single-file terminal games live in [games/](./games/): [StarPino Odyssey](./games/star_pino.pino), [Jade Temple](./games/jade_temple.pino), and the Spanish-language strategy game [Sable: Protocolo Semilla](./games/sable.pino).

```sh
pino play update
pino play star_pino
```

## Story and craft

Pino began between late 2023 and early 2024 during university, after watching someone close struggle through an introductory C++ course on a modest 4 GB laptop: heavy IDEs that barely opened, brittle libraries to install, and a missing semicolon that cost an entire semester. That experience planted the desire to create a calm, fast language with batteries included that works gently on modest hardware. Later in 2024, that same wish inspired adding built-in data science tools as well.

The name is short and friendly in the terminal, tied to pine trees, minimalism, and caring for the earth. It also honors Pino from *Ergo Proxy*, the AutoReiv who awakened a soul through the Cogito virus and carried playfulness and warmth even through dark times, reminding us that software is crafted with soul and heart rather than cold logic alone.

Today Pino compiles itself in pure Pino under [self-host/](./self-host/). Compared to the earlier C# compiler, the self-hosted implementation needed roughly 3 to 4 times fewer lines of code and cut typical development cycles from 25 to 40 minutes down to 7 to 13 minutes.

Pino is an independent open-source project under the [MIT license](./LICENSE). Its creator makes the [language decisions](./spec/decisions/), while AI tools have helped accelerate compiler engineering, testing, standard library modules, games, and documentation, with contributing models credited openly in the commit history.
