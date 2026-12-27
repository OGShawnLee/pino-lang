# D-200: Directory modules

Status: accepted
Raised by: 177
Owner approval: 2026-12-27
Feature: spec/features/modules.md

## Question

How should large Pino modules be split across multiple `<= 500–800` LOC source files without exposing internal struct fields as `pub` or fragmenting type definitions?

## Decision

Pino 0.6 adopts **directory modules** (Go/Zig package style) alongside existing single-file modules:

- **Resolution:** `import Foo` and `from Foo import ...` resolve either to a single file `modules/Foo.pino` (existing behavior, 100% preserved) or to a directory `modules/Foo/` containing one or more `*.pino` files (excluding `*_test.pino` and nested subdirectories unless explicitly imported).
- **Ambiguity and empty-directory errors:** If both `modules/Foo.pino` and `modules/Foo/` exist, compilation fails with `cannot resolve ambiguous module 'Foo': both file and directory exist`. An empty directory `modules/Foo/` containing zero qualifying `.pino` files is also a compile error.
- **Explicit `module` header:** Every `.pino` file inside a directory module `modules/Foo/` must declare `module Foo` matching the directory name (ALL-CAPS acronym naming applies, such as `modules/CEmitter/` or `modules/IR/`). Single-file modules keep `module Foo` optional and consistent with existing `MOD` rules.
- **Shared private module visibility:** All files in `modules/Foo/*.pino` belong to one logical module `Foo`:
  - Every file in `Foo` sees all private and `pub` declarations, structs, fields, functions, and methods declared in sibling files of `Foo`, eliminating the need to expose internal fields as `pub` just to split helper functions (such as `fn helper(mut st State)`) across files.
  - External callers still see only `pub` declarations exported by `Foo` (with `@@Testable` test-file visibility continuing to follow `MOD-8`).
  - Duplicate top-level symbol names across sibling files in the same directory module are a compile error, matching duplicate declarations within a single file.
- **No `extend` and no `partial` structs:** Structs, enums, unions, and interfaces remain declared completely in one file and are never split across partial definitions or external method extensions. Multi-file decomposition uses sibling functions (with `mut` parameters where needed) sharing private module visibility.
- **Deterministic ordering:** Files within a directory module are loaded in lexicographical UTF-8 filename order so compilation, diagnostics, PIR, and emitted C are deterministic across operating systems.
- **Per-file imports:** Each `.pino` file in a directory module declares its own `import`/`from` statements, local to that file to avoid hidden cross-file import coupling, while module-level dependency cycles are still checked at the logical module (`Foo`) granularity.

## Rationale

Directory modules let large modules such as compiler passes stay organized in small, readable files while preserving strict encapsulation at module boundaries and avoiding language complexity from `partial` types or `extend` blocks.
