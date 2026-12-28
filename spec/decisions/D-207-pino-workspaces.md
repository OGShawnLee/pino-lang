# D-207: Pino workspaces

Status: accepted
Raised by: 213
Owner approval: Approved and implemented in ticket 213 (commit `b2024827`)
Feature: spec/features/workspaces.md

## Question

How can several services share local packages while keeping existing imports predictable?

## Evidence

The [workspace tests](../../self-host/test/workspace_test.pino) build a billing service that imports a shared library both directly and through a directory module. A local module can have the same name as the library. The compiler and editor must agree on which source each import selects.

## Options

Searching every member for each bare import would make unrelated packages compete for the same module name. A package qualifier selects one member explicitly and leaves local lookup first for existing code.

## Decision

Adopt the [workspace rules](../features/workspaces.md). Discover the nearest ancestor `pino.toml` with `[workspace]`, starting in the requested directory or beside the source file. Expand `members` in declaration order, replacing each trailing `/*` with immediate child directories sorted by UTF-8 filename bytes. Require relative paths without `..` components and report manifest syntax errors with path, line and column.

A member's `pino.toml` declares `[package]` and `name`. Without that file, capitalize the first character of the directory basename. Resolve `modules` and `entry` from the member directory, defaulting to `modules` and `main.pino`. Libraries may omit the default entry.

Use `import Pkg::Mod` to bind `Mod` or `from Pkg::Mod import sym` to select an export. Bare `import Pkg` tries local roots first, then the module named `Pkg` in that package. Apply [D-200](D-200-directory-modules.md) under custom module roots and retain [D-203](D-203-stdlib-modules.md) isolation for `STD::`. Use normalized absolute module paths for sharing and cycle detection.

Run `pino check --workspace [dir]`, `pino test --workspace [dir]` and `pino fmt --workspace [--check] [dir]` across the discovered members. Use the same package roots in the language server for completions, auto-import edits, hover and go-to-definition, including unsaved sibling sources.
