# Pino Language Specification

`spec/` is the **normative** definition of Pino. The [conformance suite](../conformance/) exercises rules on the IR virtual machine (ReVm) and C backend (ReC). See [current results](../conformance/STATUS.md) for coverage by engine. Rules without a case explain why in a `[no-case: ...]` marker.

## Source-of-truth rule

A rule may be written into the spec only if it is backed by at least one of:
- (a) `LANGUAGE_REFERENCE.md`
- (b) an assertion in an existing xUnit test
- (c) an implemented proposal in `proposals/`
- (d) an accepted [decision](decisions/README.md)

Draft and proposed documents may inform a decision. Cite the source on the rule line. If the sources are silent, contradict each other, or disagree with what the implementation does, **don't write a rule**. Open a decision file (`D-xxx`) instead. Never invent syntax or semantics.

Decisions live in [`decisions/`](decisions/README.md) and are made only by the project owner. Every feature file follows [`TEMPLATE.md`](TEMPLATE.md). The grammar is in [`grammar.ebnf`](grammar.ebnf).

## Features

Alongside signed 64-bit `int` and binary64 `float`, Daedalus adds three integer types (`i32`, `u32`, `u64`) and two floating-point types (`f32`, `f16`) with explicit conversions.

| Feature | File | Rule prefix | Owner ticket | State |
| :--- | :--- | :--- | :--- | :--- |
| Lexical structure (comments, identifiers, naming, literals, optional commas) | `features/lexical.md` | `LEX` | 005 | migrated |
| Variables and constants | `features/variables.md` | `VAR` | 005 | migrated |
| Primitive types and conversions | `features/types.md` | `TYPE` | 005 | migrated |
| [Fixed-width numbers](features/numeric.md) ([D-208](decisions/D-208-fixed-width-numbers.md)) | `features/numeric.md` | `NUM` | 224-1 | accepted |
| Runes | `features/runes.md` | `RUNE` | 005 | migrated |
| Strings and interpolation | `features/strings.md` | `STR` | 005 | migrated |
| Equality and identity | `features/equality.md` | `EQ` | 005 | migrated |
| Conditionals | `features/conditionals.md` | `IF` | 006 | migrated |
| Loops | `features/loops.md` | `LOOP` | 004 | migrated |
| Match | `features/match.md` | `MATCH` | 006 | migrated |
| Program entry point | `features/entry-point.md` | `MAIN` | 006 | migrated |
| Functions, lambdas, closures | `features/functions.md` | `FN` | 007 | migrated |
| Labeled tuples | `features/tuples.md` | `TUP` | 007 | migrated |
| Vectors | `features/vectors.md` | `VEC` | 007 | migrated |
| Maps | `features/maps.md` | `MAP` | 007 | migrated |
| Sets | `features/sets.md` | `SET` | 014 | migrated |
| Pools and handles | `features/pools.md` | `POOL` | 054 | migrated |
| Modules and imports | `features/modules.md` | `MOD` | 007 | migrated |
| [Pino workspaces](features/workspaces.md) ([D-207](decisions/D-207-pino-workspaces.md)) | `features/workspaces.md` | `WS` | 214 | migrated |
| Structs and embedding | `features/structs.md` | `STRUCT` | 008 | migrated |
| Interfaces | `features/interfaces.md` | `IFACE` | 008 | migrated |
| Enums | `features/enums.md` | `ENUM` | 008 | migrated |
| Unions and `is` | `features/unions.md` | `UNION` | 008 | migrated |
| Generics | `features/generics.md` | `GEN` | 008 | migrated |
| Error handling (`panic`, `Result`, `Option`, `?`, `or`/`yield`, `main` failure handler) | `features/errors.md` | `ERR` | 008 | migrated |
| Testing (`test` blocks, `assert` failure output, `pino test`) | `features/testing.md` | `TEST` | 080 | migrated |

## Standard library

Stdlib files have a `## Signatures` table (`Member | Signature | Returns`) followed by `## Rules`. Their conformance cases live in `conformance/stdlib-<stem>/`, for example `conformance/stdlib-string/`.

| File | Rule prefix | Owner ticket | State |
| :--- | :--- | :--- | :--- |
| `stdlib/string.md` | `STRLIB` | 005 | migrated |
| `stdlib/regex.md` | `RGX` | 005 | migrated |
| `stdlib/json.md` | `JSON` | 140 | migrated |
| `stdlib/net.md` | `NET` | 142 | migrated |
| [`stdlib/tls.md`](stdlib/tls.md) | `TLS` | 206c | native runtime |
| `stdlib/http.md` | `HTTP` | 143 | migrated |
| [`stdlib/io.md`](stdlib/io.md) | `IO`, `SB`, `PATH` | 173 | native runtime |
| [`stdlib/encoding.md`](stdlib/encoding.md) | `ENC` | 173 | native runtime |
| [`stdlib/concurrency.md`](stdlib/concurrency.md) | `CONC` | 170, 177 | native runtime |
| `stdlib/builtins.md` | `BUILTIN`, `TIME` | 006, 173 | migrated, native clocks |
| `stdlib/vector.md` | `VECLIB` | 007 | migrated |
| `stdlib/map.md` | `MAPLIB` | 007 | migrated |
| `stdlib/set.md` | `SETLIB` | 033 | migrated |
| `stdlib/pool.md` | `POOLLIB` | 054 | migrated |
| [`stdlib/sql.md`](stdlib/sql.md) | `SQL` | 200b, 203a | native stdlib |
| [`stdlib/sqlite.md`](stdlib/sqlite.md) | `SQLITE` | 224-2 | accepted |
| [`stdlib/desktop.md`](stdlib/desktop.md) | `DESK` | 224-2 | accepted |

## Memory

When the memory of a value is freed is not observable to a Pino program, and the spec defines no rule for it: the language has no destructors or finalizers. [src: owner decision of 2026-11-20, ticket 032; the memory model itself is architecture decision AD-002 and is not part of `spec/`] [no-case: freeing time is not observable]

Structs, vectors, maps, sets, pools, and unions have value semantics with copy-on-write (CoW), and `val` is deeply immutable; pure data graphs are acyclic, leaving closures capturing `var`s (`D-056`) as the only cycle-capable reference edges (`D-177`, `D-185`). [src: spec/decisions/D-177-value-semantics-cow-and-mut.md; spec/decisions/D-185-pool-and-handle.md; architecture decision AD-003]

## Conventions

- **Conformance directory:** a feature file `features/<stem>.md` has its cases in `conformance/<stem>/`.
- **Rule lines:** inside `## Rules` and `## Errors`, every rule starts with `- <PREFIX>-<n>: ` or `- <PREFIX>-E<n>: ` (regex `^- ([A-Z]+-E?\d+): `) and ends with a `[src: ...]` citation. Rule IDs are never renumbered or reused; one sentence per rule.
- **Untestable rules:** a rule that cannot be tested deterministically (for example `readline`, `clear`, `sleep`) appends `[no-case: <reason>]` after its `[src: ...]` citation and is exempt from the coverage lint.
- **Coverage:** every case starts with `# covers: <RULE-ID>, ...`; `SpecLintTests` fails when a rule has no case or a case names an unknown rule.
- **Not language spec:** §11 "Execution Engines" and §12 "Project Tooling and CLI" of the reference are **not** language spec and are not migrated.
