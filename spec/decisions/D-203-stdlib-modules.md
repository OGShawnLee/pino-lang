# D-203: Standard library modules

Status: accepted
Raised by: 197
Owner approval: 2026-12-27
Feature: spec/features/modules.md

## Question

How can a program select a standard library package even when a local module has the same name?

## Evidence

MOD-7 searches project directories. D-200 lets one package share private declarations across sibling files.

## Options

A shared search path lets a local package shadow a standard package. An explicit root makes the choice visible at each import.

## Decision

Use `import STD::Name` for qualified access as `Name::member`, or `from STD::Name import a, b` for direct access. The prefix is case-sensitive. Reject `std::` in either form.

Search for the first matching package in this order:

1. The directory named by `PINO_STDLIB`, if set.
2. `stdlib/` beside the importing file, then in each parent directory, nearest first.
3. `<exe_dir>/stdlib/` beside the compiler executable (for example, `~/.pino/stdlib/`).

A missing standard module is an error. Never consult local `modules/` for a standard import. Unprefixed imports keep their local search.

Each root accepts `<Name>.pino` or a D-200 directory `<Name>/`. A single file may omit its header. In a directory, load direct `*.pino` children in UTF-8 filename order, excluding `*_test.pino`. Each source declares `module Name`. Siblings share private declarations and keep imports file-local. Reject an empty package or a file and directory of the same name in one root.

Keep repository packages flat under `stdlib/<Name>/`, with sibling `*_test.pino` files and a package `README.md`. Put runnable examples in `examples/` and benchmarks in `benchmarks/` at the repository root. User projects follow the same one-directory-per-package convention under `modules/<Name>/`. Subdirectories never contribute sources to a parent package.
