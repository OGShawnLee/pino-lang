# Pino guide

Short, friendly pages for people learning Pino, whether you're coming from Python, JavaScript, Go or Java, or starting out.

- [Values, not objects](values-and-mutation.md): why assigning copies, the four ways to declare and pass data (`val`, `val mut`, `var`, `mut`), linked data, module state, and where Pino is a good fit.
- [Things that surprise newcomers](surprises.md): the places where Pino does something different from mainstream languages, with what you'd expect, what Pino does, and why.
- [Testing](testing.md): `test` blocks, `assert`, and running them with `pino test`, including the memory-leak check and the options for choosing an engine.
- [Idiomatic patterns](patterns.md): protecting invariants, in-place mutation without hidden copies, `Result`/`Option`/`or`/`?`, `Pool[T]`/`Handle[T]`, byte-level scanning, `@@Testable`, and 0.5 tooling.
