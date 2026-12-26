# Pino

*A small, fast language for people and for AI.*

[Install](https://pino-lang.vercel.app/install/) · [Learn](https://pino-lang.vercel.app/learn/) · [Benchmarks](https://pino-lang.vercel.app/performance/) · [Status](https://pino-lang.vercel.app/status/) · [About](https://pino-lang.vercel.app/about/) · [v0.5.0 release](https://github.com/OGShawnLee/pino-lang/releases/tag/v0.5.0)

Pino is a statically typed language for scripts, command-line tools, terminal games and compilers. Run a single file on the built-in VM or compile it to a native executable through C99. The same CLI checks your code, runs tests and answers questions from your editor or AI agent.

You can tell which value a function may change by reading the call.

```pino
fn award(mut scores []int, points int) {
  scores:push(points)
}

val first_round = [8, 13]
var scores = first_round
award(mut scores, 21)

println(first_round)  # [8, 13]
println(scores)       # [8, 13, 21]
```

`val` keeps the original scores fixed. `var` lets you change or replace the new value. Both the parameter and the argument say `mut`, so a reviewer can spot the update without opening `award`.

## Get started

The [v0.5.0 release](https://github.com/OGShawnLee/pino-lang/releases/tag/v0.5.0) includes a self-contained NativeAOT CLI for Windows x64, Linux x64 and macOS on Intel and Apple silicon. The VM needs neither a C compiler nor a .NET installation.

**Windows · PowerShell**

```powershell
irm https://raw.githubusercontent.com/OGShawnLee/pino-lang/main/install.ps1 | iex
```

**Linux and macOS**

```bash
curl -fsSL https://raw.githubusercontent.com/OGShawnLee/pino-lang/main/install.sh | bash
```

The installers ([PowerShell](./install.ps1), [Bash](./install.sh)) fetch the latest release, verify the archive against `SHA256SUMS` and install it in `~/.pino/`. Open a new terminal and try a project.

```sh
pino version
pino init scoreboard
cd scoreboard
pino run main.pino
pino test
```

Replace `main.pino` with the example above and run `pino watch` to see the output change as you save. Use `pino repl` for a single expression. To upgrade from 0.4 or later, run `pino update`. From 0.3, rerun the installer to replace the old `~/.pino/bin` path.

### Learn Pino in five chapters

1. [Getting started](./docs/guide/getting-started.md) builds a scorekeeper from a one-line script.
2. [Values and mutation](./docs/guide/values-and-mutation.md) explains `val`, `val mut`, `var` and copy-on-write.
3. [Things that surprise newcomers](./docs/guide/surprises.md) covers division, indexing, loops and other differences you may notice.
4. [Testing](./docs/guide/testing.md) shows how assertions report values and how each test gets fresh state.
5. [Idiomatic patterns](./docs/guide/patterns.md) covers modules, error handling, reusable buffers and links between records.

## Write and test a function

Use `Option[T]` for a value that might be missing. Pino has no `null`. When the reason for a failure matters, return `Result[T, E]`. The caller can pass a failure up with `?` or handle it locally with `or`.

```pino
fn per_player(points int, players int) Result[int, string] {
  if players == 0 { return Result::Failure("no players yet") }
  return Result::Success(points // players)
}

val share = per_player(24, 0) or {
  println(err)  # no players yet
  yield 0
}
println(share)  # 0

test "shares whole points" {
  val each = per_player(25, 4) or { yield -1 }
  assert(each == 6)
}
```

Save this as `main.pino`. `pino run` executes the script and skips the test. `pino test main.pino` runs the test. The `//` operator uses floor division, while `/` returns a float.

## Tools in v0.5.0

### Editors and formatting

The [VS Code extension](./vscode-pino/) and [Zed extension](./zed-pino/) launch `pino lsp`. Both use the compiler for diagnostics, completions, hover information, go-to-definition, document symbols, signature help, type hints and formatting. VS Code ships the 0.5 TextMate grammar. Zed uses Tree-sitter.

Run `pino fmt` to format files in place, `pino fmt --check` to check formatting in CI, or `pino fmt --stdin` to format a buffer. `pino check --json --stdin` and `pino test --json` return machine-readable results.

### AI agents and MCP

The CLI includes a Model Context Protocol server. Configure your AI client to run `pino mcp` over standard input and output, with `pino` as the command and `["mcp"]` as its arguments.

| Tool | What you can ask it to do |
| --- | --- |
| `pino_check` | Check a snippet and return diagnostics with source locations. |
| `pino_run` | Run trusted code on the VM or through C. Programs can access local files. |
| `pino_ir` | Show the intermediate code for a function after a compiler pass. |
| `pino_explain` | Look up an explanation for a diagnostic code. |
| `pino_spec_lookup` | Find rules by ID or text. Launch the server inside this repository so it can find [`spec/rules.json`](./spec/rules.json). |

In the project's [Windows x64 NativeAOT measurements](https://github.com/OGShawnLee/pino-lang/blob/v0.5.0/.routing/PROGRESS.md?plain=1#L58), median round trips for the five sample requests ranged from **0.06 to 0.34 ms**. Larger programs, native compilation and program execution can take longer.

### Standard library

- [Bytes](./spec/decisions/D-192-byte-type.md) give you `byte`, `[]byte` and access to UTF-8 through `s:byte_len`, `s:byte_at(i)` and `s:bytes()`.
- [Math](./spec/decisions/D-191-math-builtins.md) adds `sqrt`, `abs`, `floor`, `ceil`, `round`, `min`, `max`, `pow`, `sin`, `cos` and `log`.
- [OS and file operations](./spec/decisions/D-193-os-and-fs-builtins.md) include `args`, `env`, `exit`, `cwd`, `list_dir`, `make_dir`, `is_dir`, `append_file` and `remove_file`.
- [Vectors, maps and sets](./spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md) support `:reserve(n)` and `:clear()`. Clearing a collection with a single owner preserves its capacity. Use `rand_seed(seed)` to replay a random sequence.

### Games

The three [terminal games](./games/) were refactored for 0.5. Trade and mine in [StarPino Odyssey](./games/star_pino.pino), choose a martial arts path in [Jade Temple](./games/jade_temple.pino), or manage a seven-cycle evacuation in the Spanish-language [Sable: Protocolo Semilla](./games/sable.pino).

```sh
pino play update
pino play star_pino
pino play --headless --seed 42 jade_temple
```

`--headless` skips delays and screen clears. Use the same seed and the same input to replay a session.

## Run or compile

The compiler checks your program once and lowers it to a typed intermediate representation (PIR). The VM executes PIR directly. The native backend translates it to C99 and links it with [Pino's runtime](./runtime-re/).

| Command | How it runs |
| --- | --- |
| `pino run --vm` | The default for `pino run`. Uses the built-in VM. |
| `pino build --opt low` | The default native build. Only the Windows release bundles TinyCC. Linux and macOS use the system C compiler with `-O0`. |
| `pino build --opt medium` | GCC or Clang with `-O2`. Caches compiled runtime objects for subsequent builds. |
| `pino build --opt high` | GCC or Clang with `-O3 -flto`. Equivalent to `pino build --release`. |

`pino build` writes an executable. To compile and run in one step, use `pino run --c --opt medium`. The same three levels work with `pino watch --c`. For system compiler setup, see [Install](https://pino-lang.vercel.app/install/).

### Memory and latency

Two copies of a collection can share storage until a write requires them to diverge. The compiler uses Perceus reference counting to infer borrows, move values and reuse storage when it can prove the old value is no longer needed. For graphs or game entities, use `Pool[T]` and generation-checked `Handle[T]` IDs.

The native runtime stores strings up to 22 bytes inline on 64-bit systems. Its slab allocator reuses small allocations and releases excess empty slabs. There is no tracing garbage collector in the native runtime. Allocating, copying and releasing data still take time, especially when the last reference to a large structure goes away.

- Use `--check-memory` with `run`, `watch`, `build` or `repl` to diagnose leaks. `pino test --strict` treats leaks as failures.
- Run `pino run --c --stats` to see allocation and reference-counting counters. Inspect a compiler pass with `pino ir main.pino --pass rc`.

## Performance

On **2026-12-25**, Pino took less time than Rust on **7 of 10** in-process workloads at both medium (`pino-medium`) and high (`pino-gcc`) optimization. Rust took less time on `sort`, `regex` and `lexer`. These results cover small, single-threaded programs on one Intel Core i3-N305 running Windows 11 x64 with GCC 16.1.0 for both Pino builds.

**In-process time in milliseconds** excludes startup and file I/O. Each cell is the median of five timed runs after one warm-up, with identical inputs and checked output. Lower is faster.

| Workload | Pino medium (`-O2`) | Pino high (`-O3 -flto`) | Go | Rust |
| --- | ---: | ---: | ---: | ---: |
| fib | 1.938 | 2.318 | 3.588 | 2.425 |
| binary-trees | 8.082 | 9.501 | 24.290 | 44.734 |
| nbody | 1.669 | 1.624 | 1.651 | 1.975 |
| spectral-norm | 5.553 | 5.481 | 5.204 | 6.087 |
| mandelbrot | 11.314 | 12.338 | 16.294 | 18.985 |
| sort | 6.400 | 6.071 | 5.054 | 2.779 |
| word-count | 5.237 | 5.580 | 5.201 | 5.894 |
| string-build | 1.340 | 1.368 | 35.257 | 3.210 |
| regex | 8.433 | 8.473 | 43.260 | 4.741 |
| lexer | 1.595 | 1.726 | 2.098 | 0.766 |

**Wall-clock time** includes process startup and I/O. Build time is measured separately. For example, `fib` with `pino-medium` took **1.938 ms** in process and **11.811 ms** end to end. The separate `hello` startup benchmark took 10.1 ms with TinyCC and 25.4 ms on the VM.

**Memory and executable size.** Across all 11 programs, including `hello`, `pino-gcc` used **4.15–6.61 MB** of peak resident memory (RSS) and produced **140.3–224.4 KB** executables. Both figures were lower than Go's in each case.

**Reference counting.** Separate `pino-gcc` runs with `-DPINO_STATS` showed **0 observed RC leaks** across the 11 programs (`allocs == frees` in each). Seven of the ten compute programs recorded zero reference-count increments.

The v0.5.0 suite ran at `56c41af`, before the version string changed at `6ae5b53`. The raw file therefore reports `pino 0.4.0`. The compiler and runtime code used for the measurements match the release.

[Method and reproduction steps](./benchmarks/README.md) · [Full tables for all six languages](./benchmarks/results/2026-12-25-windows-x64.md) · [Raw JSON](./benchmarks/results/2026-12-25-windows-x64.json)

## Status and roadmap

**Released in v0.5.0.** Both engines pass all 717 [conformance cases](./conformance/STATUS.md). The [specification](./spec/SPEC.md) has 618 [indexed rules](./spec/rules.json). Pino still has a small standard library and no package ecosystem. The release runs single-threaded programs.

**Planned for 0.6.** The design covers JSON parsing and serialization, blocking TCP streams and listeners, sequential HTTP/1.1, and isolated tasks with `spawn`, `Task[T]` and bounded FIFO `Channel[T]` queues. These APIs are unavailable in v0.5.0. The [FTLC experiment on Linux x64](./.github/workflows/ftlc-experiment.yml) evaluates a possible additional C compiler. It is separate from the shipping build modes.

## About Pino

Pino began in 2024 as a hand-written C++ prototype. The goal was to make programming accessible, enjoyable and efficient even on a modest laptop. The name comes from Pino, the AutoReiv in *Ergo Proxy*.

The compiler moved to C#. Version 0.4 introduced the replacement compiler with a shared intermediate representation for the VM and C backend. Version 0.5.0 pairs the NativeAOT CLI with Perceus optimizations and built-in tools for editors and agents.

Pino is an independent project. The maintainer makes the [language decisions](./spec/decisions/) and writes the [self-hosted compiler](./projects/pino-compiler/) by hand. That compiler is still in progress. AI tools have contributed to the C# migration, compiler, specification, tests, games and documentation. The commit history credits the models involved.

### Build from source

To work on the [current compiler](./pino-csharp-re/), install the .NET 11 SDK and run these commands from the repository root.

```sh
dotnet build pino-csharp-re/Pino.sln
dotnet run --project pino-csharp-re/Pino.Cli -- run games/star_pino.pino
```

[Design proposals](./proposals/) · [Archived language reference](./docs/archive/LANGUAGE_REFERENCE.md) · [Archived architecture notes](./docs/archive/ARCHITECTURE.md) · [MIT license](./LICENSE)
