# Self-host Stage 1

Run from the repository root with Pino 0.5.0 on PATH.

```powershell
pino fmt --check self-host
pino test --vm --strict self-host/test/lexer_test.pino
pino test --c --strict self-host/test/lexer_test.pino
pino build --opt medium self-host/test/lexer_test.pino -o self-host/lexer-bench.exe
self-host/lexer-bench.exe
```

The benchmark times 100 passes over preloaded conformance sources.
Pass `SourceFile::new(path, text)` to `lex`. Tokens use zero-based byte offsets and one-based lines and byte columns.
Plain strings occupy one token. Interpolations use balanced delimiters, including zero-length recovery tokens.
