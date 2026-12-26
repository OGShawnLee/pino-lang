# Self-host stages 1 and 2

Run from the repository root with Pino 0.5.0 on PATH.

```powershell
pino fmt --check self-host
pino test --vm --strict self-host/test/lexer_test.pino
pino test --c --strict self-host/test/lexer_test.pino
pino test --vm --strict self-host/test/parser_test.pino
pino test --c --strict self-host/test/parser_test.pino
pino build --opt medium self-host/test/lexer_test.pino -o self-host/lexer-bench.exe
self-host/lexer-bench.exe
pino build --opt medium self-host/test/parser_test.pino -o self-host/parser-bench.exe
self-host/parser-bench.exe
```

Each benchmark times 100 passes over preloaded conformance sources. The parser timing includes lexing. The strict tests also read the self-host modules and check expected diagnostics for malformed fixtures. Type and runtime errors should pass the parser.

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
