# Self-host stages 1–5

Run from the repository root with Pino 0.5.0 on PATH.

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
pino build --opt medium self-host/test/lexer_test.pino -o self-host/lexer-bench.exe
self-host/lexer-bench.exe
pino build --opt medium self-host/test/parser_test.pino -o self-host/parser-bench.exe
self-host/parser-bench.exe
pino build --opt medium self-host/test/checker_test.pino -o self-host/checker-bench.exe
self-host/checker-bench.exe
```

The lexer and parser benchmarks time 100 passes over preloaded conformance sources. Parser timing includes lexing. The checker times 20 passes over preloaded, parsed module graphs. Each entry starts with a fresh type table and prelude. The strict tests also read the self-host modules and check expected diagnostics for malformed fixtures. Type and runtime errors should pass the parser.

## Reading a tree

Pass `SourceFile::new(path, text)` to `lex` or `parse`. Tokens use zero-based byte offsets and one-based lines and byte columns.
Plain strings occupy one token. Interpolations use balanced delimiters, including zero-length recovery tokens.

```pino
from Source import SourceFile
from Parser import parse
from Ast import dump_program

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
from Ir import verify_module, print_module
from RcPasses import run_passes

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

## Building and using the Stage 5 CLI

Run the following from the repository root in PowerShell with Pino 0.5.0, TCC and GCC available.

```powershell
$stage = Join-Path $env:TEMP "pino-stage1.exe"
pino build --opt medium self-host/main.pino -o $stage
& $stage version
& $stage check self-host/main.pino
& $stage emit-c conformance/stdlib-json/slice.pino --unity -o "$env:TEMP/slice.c"
& $stage build conformance/stdlib-json/slice.pino --cc gcc --opt medium -o "$env:TEMP/slice.exe"
& $stage run conformance/stdlib-builtins/args.pino --cc tcc --check-memory -- "two words" 42
& $stage test conformance/testing/passing.pino --unity --check-memory
```

`compile` is an alias for `emit-c`. Both write C to stdout unless given `-o`. A build without `-o` writes the executable alongside the source. Only `run` forwards arguments after `--`. It captures the program's stdout and stderr through `exec_process`, which supplies closed stdin. Use `build` and launch the executable directly for interactive input.

`test` accepts a single source file or recursively discovers `*_test.pino` files under a directory. Each file compiles once. Each test runs in a separate process with fresh module state, and a failure leaves later tests runnable. The CLI exits 0 on success, 1 for source, compiler or program failure, and 2 for invalid arguments.

### Toolchain and generated C

The driver looks for `runtime-re/` and `tooling/tcc/tcc.exe` in the working directory, then under `~/.pino/`. Other compilers and the TCC fallback use `PATH`. Set `--cc tcc|gcc|clang|ftlc` to choose a compiler. Low optimization defaults to TCC. Medium and high default to GCC. GCC and Clang use strict C99 with warnings as errors, and use `-O0`, `-O2` or `-O3 -flto` according to `--opt low|medium|high`. The FTLC option selects unity mode and requires an `ftlc` executable accepting `-I`, `-D` and `-o`.

With `--unity` the emitted C includes the runtime sources and needs the runtime include directory. Otherwise the driver compiles them as separate translation units. JSON and TCP support are included on demand. `--check-memory` enables `PINO_DEBUG_RC` and fails the generated program on live allocations at normal exit. Set `$env:PINO_FAIL_ON_LEAK = "1"` to enable the runtime's own failure check as well.

`CEmitter.emit_c` consumes verified post-RC PIR. Each function becomes a C function with a switch over its block IDs. Type descriptors, fields, methods, prototypes and bodies follow PIR order. A common tagged value layout carries scalar values, runtime strings, handles and RC-managed objects. Closures use function IDs and captured values or cells. Interfaces retain the concrete type for dispatch. Collections use ordered arrays and copy on write. Map and set lookup currently costs linear time.
