# Self-host stages 1–6

Run from the repository root with Pino 0.5.0 on PATH.

## Compiler module map

The compiler imports each [directory module](../spec/decisions/D-200-directory-modules.md) by name. Siblings declare the same module and share private declarations. Imports are local to each file. The loader reads sibling files in UTF-8 filename order, which also determines top-level initializer order.

| Module | Where to start |
| --- | --- |
| [Parser](modules/Parser/) | [reader.pino](modules/Parser/reader.pino) owns the token cursor and arena. Declarations, statements and expressions each have a parser file. |
| [Checker](modules/Checker/) | [state.pino](modules/Checker/state.pino) owns scopes and symbols. [modules.pino](modules/Checker/modules.pino) coordinates per-file imports, signatures, initializers and bodies. |
| [Lowerer](modules/Lowerer/) | [functions.pino](modules/Lowerer/functions.pino) schedules functions. [builder.pino](modules/Lowerer/builder.pino) constructs PIR for expressions and control flow. |
| [CEmitter](modules/CEmitter/) | [emitter.pino](modules/CEmitter/emitter.pino) assembles the translation unit. [body.pino](modules/CEmitter/body.pino) plans blocks and [instructions.pino](modules/CEmitter/instructions.pino) dispatches individual instructions. |
| [LSP](modules/LSP/) | [protocol.pino](modules/LSP/protocol.pino) handles framing and positions. [server.pino](modules/LSP/server.pino) tracks documents and routes requests to symbol, completion and import helpers. |

The remaining modules are single files. Source, Tokens, Lexer and AST represent source text and syntax. Workspace reads `pino.toml`, Modules resolves imports, Types interns types, and IR and RCPasses implement PIR and ownership. Driver, Formatter and MCP provide CLI and tooling support.

## Workspaces

Put a `pino.toml` at the repository root. Each trailing `/*` expands to the immediate child directories in UTF-8 filename order.

```toml
[workspace]
members = ["libs/shared", "services/*"]
```

A member can declare its own `pino.toml`. For example, `libs/shared/pino.toml` can choose a custom module directory.

```toml
[package]
name = "Shared"
modules = "src"
```

The default module directory is `modules`. A runnable member can set `entry = "app.pino"` to override `main.pino`. Without a member manifest, the directory name supplies the package name with its first letter capitalized. Use relative paths without `..` components.

In a service, `import Shared::Money` binds `Money` from `libs/shared/src/Money.pino` or the directory module `libs/shared/src/Money/`. Use `from Shared::Money import cents` to select an export. A bare `import Shared` looks for a local module first, then the package's `Shared` module.

From any member, the following commands use the nearest ancestor workspace. Supply a directory after `--workspace` to choose another starting point.

```powershell
pino check --workspace
pino test --workspace --strict --cc tcc --filter bill
pino fmt --workspace --check
```

## Stage 6 bootstrap gate

Use Windows PowerShell 5.1 with TCC and GCC available. The native code generation tests exercise both compilers even when the gate uses a different compiler for the bootstrap.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap-selfhost.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap-selfhost.ps1 -Cc ftlc
powershell -NoProfile -ExecutionPolicy Bypass -File tools\bootstrap-selfhost.ps1 -RunConformance
```

The installed compiler (Stage 0) builds Stage 1 with low optimization. Stage 1 builds Stage 2 and Stage 2 builds Stage 3 from the same entry point. The gate hashes the actual unity C inputs saved by `build --emit-c <path>` and fails on a SHA-256 mismatch. It checks the Stage 3 version and exercises Stage 2 with a sample program, help, formatting, both IR modes, diagnostic explanations, JSON checking and an MCP ping. Stage 2 runs 36 strict suites covering the compiler, workspaces, tooling, concurrency and all 15 standard library modules, including Postgres. It also exercises live LSP stdio and `http_serve` requests. All stages use debug RC and inherit `PINO_FAIL_ON_LEAK=1`. The script restores the previous setting, removes its private temporary directory unless `-KeepTemp` is set, and reports elapsed milliseconds and binary sizes.

The default is `-Cc tcc`. Select `-Cc gcc` or `-Cc ftlc` for optimized Stages 2 and 3. This choice also selects the compiler for the smoke test, suites and optional conformance run.

### Native conformance

With `-RunConformance`, Stage 2 builds [the runner](test/conformance_runner.pino). To run it independently with the installed compiler, use the following command.

```powershell
pino run --c --check-memory self-host/test/conformance_runner.pino -- --cc tcc
```

The runner calls the self-host driver's `file` entry point and visits all 749 sources. The 469 ordinary programs must exit successfully and match stdout. The 10 testing fixtures control run mode, filtering, strictness and expected exit status through their headers. The comparison preserves spaces and blank lines, allowing CRLF, a final newline and a measured test duration in place of `<time>`. Two fixtures deliberately create closure cycles. Their exact warning or strict failure and list of live objects must match before the runner counts them as passes.

For the 221 compile errors, the runner shares [the reference diagnostic codes](test/modules/Conformance.pino) with the checker suite. The 37 runtime errors require a failed main (1) or a panic (101) and the corresponding error text or explicit exit expectation. The other 12 files are helper modules without standalone expectations. The runner checks them individually in addition to their use in import cases. Missing or conflicting case expectations fail the run.

## Individual suites

Use the rebuilt compiler for formatting and running the concurrency suite. An older Stage 0 can build the compiler but cannot parse the suite's new [task and channel syntax](../spec/stdlib/concurrency.md).

```powershell
pino fmt --check self-host
pino test --vm --strict self-host/test/lexer_test.pino
pino test --c --strict self-host/test/lexer_test.pino
pino test --vm --strict self-host/test/parser_test.pino
pino test --c --strict self-host/test/parser_test.pino
pino test --vm --strict self-host/test/checker_test.pino
pino test --c --strict self-host/test/checker_test.pino
pino test --vm --strict self-host/test/ir_test.pino
pino test --c --strict self-host/test/ir_test.pino
pino run --c --check-memory self-host/test/ir_test.pino
pino test --c --strict self-host/test/codegen_test.pino
pino test --c --strict self-host/test/dirmod_test.pino
pino test --c --strict self-host/test/formatter_test.pino
pino test --c --strict self-host/test/mcp_test.pino
pino test --c --strict self-host/test/lsp_test.pino
pino test --c --strict self-host/test/stdlib06_test.pino
pino test --c --strict self-host/test/concurrency_test.pino
pino build --opt medium self-host/test/lexer_test.pino -o self-host/lexer-bench.exe
self-host/lexer-bench.exe
pino build --opt medium self-host/test/parser_test.pino -o self-host/parser-bench.exe
self-host/parser-bench.exe
pino build --opt medium self-host/test/checker_test.pino -o self-host/checker-bench.exe
self-host/checker-bench.exe
```

The lexer and parser benchmarks time 100 passes over preloaded conformance sources. Parser timing includes lexing. The checker times 20 passes over preloaded, parsed module graphs. The checker builds an immutable prelude once per process. Each unit starts from that seed and isolates its symbols, scopes and type table through copy on write. Type interning checks ordered argument IDs, names and labels without formatting a string key. The strict tests also read the self-host modules and check expected diagnostics for malformed fixtures. Type and runtime errors should pass the parser.

## Reading a tree

Pass `SourceFile::new(path, text)` to `lex` or `parse`. Tokens use zero-based byte offsets and one-based lines and byte columns.
Plain strings occupy one token. Interpolations use balanced delimiters, including zero-length recovery tokens.

```pino
from Source import SourceFile
from Parser import parse
from AST import dump_program

val result = parse(SourceFile::new("example", "val x = 1 + 2 * 3"))
println(dump_program(result:arena, result:program))
# (program (val x (+ 1 (* 2 3))))
```

The arena owns the source, tokens (excluding newlines), nodes and child lists. IDs index the corresponding vector, with `-1` for an absent child. A `Slice` holds a start and count. For example, `program:items` selects statement IDs in `arena:int_lists`, and a call's `items` selects records in `arena:args`. Use `arena:span(node:first, node:end)` for a source range and `arena:spelling(id)` for a token's original text.

Check `result:diagnostics` before using a recovered tree. To stay within the native debug stack, the parser reports `PN2020` and stops at 24 simultaneously active statement, expression, type and pattern parses.

## Checking a program

```pino
from Source import SourceFile
from Modules import load
from Checker import check_unit
from Types import type_name

val unit = load(SourceFile::new("app/main.pino", "val n = 1 + 2"))
val result = check_unit(unit)
for i, diagnostic in result:diagnostics {
  val source = unit:files[result:diagnostic_files[i]]:tree:arena:source
  println(source:format_diagnostic(diagnostic))
}
println(type_name(result:types, result:expr_types[2])) # int
```

`check(source)` loads imports and checks the entire graph. Use `load_with(entry, sources)` for in-memory module files. Imports search each ancestor's `modules/` directory, trying the original name before the lowercase spelling. The entry is file zero. `unit:order` visits dependencies first.

Type and symbol IDs are local to the result. For each file, `result:files[id]` holds the global scope and two vectors indexed by that file's expression IDs. `expr_types` stores interned type IDs and `resolved_syms` stores symbol IDs, with `-1` for expressions without a symbol. The two vectors on the result itself refer to file zero. Type zero represents an unknown or unresolved type.

The checker test reads every conformance source and the self-host modules. It requires a reference diagnostic code for each compile-time failure. Programs that fail only at runtime must pass checking. The test never executes the programs it checks.

## Lowering checked programs

```pino
from Source import SourceFile
from Modules import load
from Checker import check_unit
from Lowerer import lower
from IR import verify_module, print_module
from RCPasses import run_passes

val unit = load(SourceFile::new("example.pino", "fn main { println(42) }"))
val checked = check_unit(unit)
assert checked:diagnostics:len == 0
var pir = lower(unit, checked)
assert verify_module(pir):len == 0
run_passes(mut pir)
assert verify_module(pir):len == 0
println(print_module(pir))
```

Pass the same unit and check result to `lower` after checking for errors. The IR is self-contained. The module owns the interned types, layout descriptors, globals, file paths and functions. Function IDs index `funcs`. Run `initializers` in order, then the optional `entry` or selected `tests`. At normal exit, release initialized globals in `shutdown` order.

Each function starts at block zero. Walk the instruction IDs in `block:code`, then follow `block:exit`. Each ID also names its SSA result in `insts`. Slot, instruction and block IDs are local to the function. The printer shows operands as `%n` and auxiliary IDs as `#n`. A missing ID is `-1`.

- `Literal` keeps the source spelling. An auxiliary value of 1 marks interpolation text. Aggregate labels follow operand order. Variant signatures in `defs` give payload names and types, with the union type last.
- `Call` and `Closure` use the auxiliary function ID. Capture slots come first, followed by parameters and locals. Bound receivers precede ordinary arguments. A cell slot holds shared mutable capture storage. `Invoke` takes the closure first. `Box` converts an implementation to an interface, whose methods use `Dispatch`. Concrete method descriptors link to function IDs.
- `Intrinsic` and `Method` preserve the runtime operation name in `text`. The first method operand is its receiver. Resolve address paths at the consuming call or write, after evaluating arguments. `Keep` extends the lifetime of a key through that access. `HasNext` checks an immutable iteration snapshot and ordinal. Map and set iteration follows insertion order, and pool iteration follows live slot order.
- After `run_passes`, managed results own one reference except for address paths and `Borrow`. Loads and projections copy, `Move` empties a slot, `Inc` produces an owned copy and `Dec` releases one. Calls borrow operands. Owned parameters retain on entry. Constructors retain the values they embed. Stores and writes consume their last operand and release any previously initialized contents. `DropSlot` checks and clears the initialization flag. Return transfers its operand to the caller. Only `unique` and `unchecked` authorize eliding the corresponding CoW or bounds check.

The IR tests lower every accepted conformance input and a single import graph containing all self-host modules. Both pre-RC and optimized IR must verify. The native benchmark times five rounds of lowering and ownership passes separately, excluding reading, parsing, checking and verification.

## Building and using the self-hosted CLI

Run the following from the repository root in PowerShell with Pino 0.5.0, TCC and GCC available.

```powershell
$stage = Join-Path $env:TEMP "pino-stage1.exe"
pino build --opt medium self-host/main.pino -o $stage
& $stage help
& $stage version
& $stage check self-host/main.pino
& $stage check --json self-host/main.pino
& $stage explain PN3102
& $stage fmt --check self-host
& $stage ir conformance/tuples/order-literal.pino --pass pre-rc
& $stage ir conformance/tuples/order-literal.pino --pass all
'{"jsonrpc":"2.0","id":"probe","method":"ping"}' | & $stage mcp
& $stage emit-c conformance/stdlib-json/slice.pino --unity -o "$env:TEMP/slice.c"
& $stage build conformance/stdlib-json/slice.pino --cc gcc --opt medium -o "$env:TEMP/slice.exe"
& $stage run conformance/stdlib-builtins/args.pino --cc tcc --check-memory -- "two words" 42
& $stage test conformance/testing/passing.pino --unity --check-memory
```

`help` and `--help` list the commands. `check --json` writes the same payload as the MCP `pino_check` tool, including `ok`, `errorCount` and `diagnostics`. Each diagnostic includes a code, severity, message, file, one-based line and one-based byte column. An unreadable file produces an error payload. `explain` looks up diagnostic codes in the MCP catalog and accepts lowercase codes.

`fmt [--check] [path...]` accepts files and recursively searches directories for `*.pino`. Without a path it starts in the current directory. Use `--check` to list files that need formatting and exit 1 without writing them. Omit the flag to update changed files in place. Files with syntax errors stay untouched and cause exit 1.

`ir <file>` prints verified PIR after ownership passes. Use `--pass pre-rc` to inspect the initial lowering or `--pass all` for the default result.

`mcp` reads one JSON-RPC message per line until EOF. It serves `pino_check`, `pino_fmt`, `pino_ir`, `pino_explain` and `pino_spec_lookup`. The LSP engine remains available through the [LSP module](modules/LSP/) and its framed API.

`compile` is an alias for `emit-c`. Both write C to stdout unless given `-o`. A build without `-o` writes the executable alongside the source. Only `run` forwards arguments after `--`. It captures the program's stdout and stderr through `exec_process`, which supplies closed stdin. Use `build` and launch the executable directly for interactive input.

`test` accepts a single source file or recursively discovers `*_test.pino` files under a directory. Each file compiles once. Each test runs in a separate process with fresh module state, and a failure leaves later tests runnable. Use `--filter text` for a case-insensitive name filter and `--strict` to treat leak warnings as failures. The CLI exits 0 on success, 1 for source, compiler or program failure, and 2 for invalid arguments.

### Toolchain and generated C

The driver looks for `runtime-re/` and `tooling/tcc/tcc.exe` in the working directory, then under `~/.pino/`. FTLC discovery searches `tooling/ftlc/ftlc.exe` and `tooling/ftlc.exe` under the same two roots, then `ftlc-x64-windows.exe`, `ftlc.exe` and `ftlc` on `PATH`. Worktree setup copies either local layout when available. Other compilers and the TCC fallback use `PATH`. Set `--cc tcc|gcc|clang|ftlc` to choose a compiler. Low optimization defaults to TCC. Medium and high default to GCC. GCC and Clang use strict C99 with warnings as errors, and use `-O0`, `-O2` or `-O3 -flto` according to `--opt low|medium|high`. FTLC uses unity mode and selects `-O0` for low optimization or `-O3` otherwise. Generated programs use `posix_spawnp` on experimental FTLC 0.4.26 for Windows. The driver caches compiler paths for the lifetime of the process.

With `--unity` the emitted C includes the runtime sources and needs the runtime include directory. Otherwise the driver compiles them as separate translation units. JSON and TCP support are included on demand. Calls and references to `http_get` or `http_request` also include the HTTP codec and TCP runtime. The checker recognizes the `http_serve` signature, but server execution is still pending. `--check-memory` enables `PINO_DEBUG_RC` and fails the generated program on live allocations at normal exit. Set `$env:PINO_FAIL_ON_LEAK = "1"` to enable the runtime's own failure check as well.

`CEmitter.emit_c` consumes verified post-RC PIR. Direct calls use C99 scalars, `PinoString`, integer enum tags, generated nominal records and vector pointers. Large borrowed records travel by const pointer. Mutable parameters take pointers to their storage. A record stores its fields inline, and its generated retain and release functions visit only managed fields. The emitter orders layouts by their by-value dependencies. Closures, interfaces, mutable capture cells, tuples, unions and map entries use tagged values at dynamic boundaries. Call adapters convert arguments and results and write mutable values back to their original storage. Tuple access still follows runtime labels.

Vectors share an RC header and store elements contiguously with the stride of their C type. An empty literal shares an immortal header until its first mutation. Copy on write copies the data and retains managed elements. Indexed writes resolve the address after evaluating the other operands, so `xs:push(xs[0])` reads a snapshot. Each index key stays live through its final consuming operation. Only values crossing a block boundary require stable storage across blocks.

The emitter maps PIR blocks to C labels. Chains of at least three literal or enum tests on one SSA value become a `switch` when the intervening blocks have no other effects or incoming edges. Other branches retain their original control flow. Arithmetic preserves integer wrapping and checked division. Small frames use automatic variables. Large frames keep scalars in local variables and group larger values in one allocation. The emitter reuses temporaries of the same type after their final read and borrows projections while their source remains live and unchanged.

Fixed-size boxed objects store their fields with the RC header in one allocation. Capture-free closures forward the argument array directly. Interfaces retain the concrete type for dispatch. Maps and sets keep insertion order in the entries vector. At eight entries, lookup builds an open-addressed index of offsets and incorporates later appends lazily. Copy on write, removal and clearing leave the next lookup to rebuild the index. Lookup and insertion take constant time on average. Removal still shifts the remaining entries.
