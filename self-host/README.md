# Self-host stages 1–3

Run from the repository root with Pino 0.5.0 on PATH.

```powershell
pino fmt --check self-host
pino test --vm --strict self-host/test/lexer_test.pino
pino test --c --strict self-host/test/lexer_test.pino
pino test --vm --strict self-host/test/parser_test.pino
pino test --c --strict self-host/test/parser_test.pino
pino test --vm --strict self-host/test/checker_test.pino
pino test --c --strict self-host/test/checker_test.pino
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
