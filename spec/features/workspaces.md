# Pino workspaces

Status: [Accepted in D-207](../decisions/D-207-pino-workspaces.md)

## Syntax

A workspace uses a subset of TOML in `pino.toml`. The root table `[workspace]` takes `members`, an array of quoted paths. A member's optional manifest uses `[package]` with a required string `name` and optional string paths `entry` and `modules`.

```text
import Pkg::Mod
from Pkg::Mod import sym
import Pkg

pino check --workspace [dir]
pino test --workspace [dir]
pino fmt --workspace [--check] [dir]
```

## Rules
- WS-1: Discover the nearest `[workspace]` by parsing each existing `pino.toml` from the starting directory (or the source file's directory) upward, continuing past package-only manifests. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-2: Read one table header or assignment per line, allowing blank lines, horizontal spacing, `#` comments outside strings, and newlines and a trailing comma inside the `members` array. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-3: Accept nonempty single-line strings in literal single quotes or in double quotes with only `\\` and `\"` escapes. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-4: Resolve member paths from the workspace root and package paths from the member directory, treating backslashes as separators after string decoding. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-5: Expand `members` in array order, replacing each final `/*` with the base directory's immediate child directories in ascending UTF-8 filename byte order. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-6: Use the member manifest's `[package]` name when the file exists, otherwise uppercase the first character of the member directory basename and preserve the rest. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-7: Default `modules` to `modules` and `entry` to `main.pino` independently. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-8: Assign each source to the member with the longest matching directory prefix at a path component boundary. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-9: Resolve `import Pkg::Mod` and `from Pkg::Mod import sym` only in package `Pkg`'s module root, binding `Mod` and the selected export `sym` respectively under the usual visibility rules. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-10: For a bare module name, search local `modules/` roots nearest first (MOD-7), then the owning member's configured module root if still unsearched, then the identically named package's root for a module of that same name. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-11: Within each root, look for `Mod.pino` or `Mod/` before trying the lowercase file `mod.pino`. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-12: Apply D-200 to directory modules directly under a configured module root, loading direct non-test Pino siblings in UTF-8 filename order with shared private declarations and file-local imports. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-13: Resolve `STD::` exclusively through the standard library search in MOD-9, regardless of workspace names. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-14: Within a workspace load, identify a module by its absolute file or directory path after normalizing separators and collapsing empty, `.` and `..` components, sharing completed modules across import spellings. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-15: Start each `--workspace` command at the supplied directory or `.` and traverse members in expansion order, recursively visiting entries in UTF-8 filename order and skipping subtrees owned by nested members. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-16: For `check`, select every `*_test.pino` and every Pino source under the module root, grouping each directory module as one check target. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-17: Add an explicitly configured entry to the check targets even if missing, or the default entry only if it exists, without repeating an already selected path. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-18: For `test`, run only `*_test.pino` suites with the supplied test options, including `--filter` and `--strict`. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-19: For `fmt`, format every member `.pino` file, with `--check` reporting formatting differences without writing changes. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-20: Continue after individual member failures, report package, file or test suite, and failed package counts, and exit with 0 if all members succeed or 1 otherwise. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-21: Offer package qualifiers and their modules in import completions, and offer visible exports for selective imports and auto-import edits such as `from Shared::Money import cents`. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-22: Resolve hover and go-to-definition across packages using open source text in preference to disk contents, including unsaved directory siblings in module analysis and completion. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]

## Errors
- WS-E1: Stop discovery on a manifest parse error and report `path:line:column` followed by the problem. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E2: Reject unknown or repeated tables, duplicate keys, keys outside their declared table, malformed strings or arrays, and trailing text after an item. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E3: Require a nonempty `members` array in `[workspace]` and a `name` matching `^[A-Za-z_][A-Za-z0-9_]*$` other than any case variant of `std` in `[package]`. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E4: Reject a path with a `..` component, a leading slash, a colon, a question mark or an asterisk except for a single trailing `/*` on a member path with a nonempty base. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E5: Fail discovery for a missing member directory or glob base, an unreadable manifest, an unlistable glob base or an empty combined expansion. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E6: Reject a member manifest without a named `[package]` and reject duplicate package names even when a member directory was selected twice. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E7: Report `PN3004` during source loading for discovery failure, an unresolved import, an empty module directory or simultaneous exact file and directory matches in one root. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E8: Report `PN3005` for an import that revisits an active module, including cycles through another package. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]
- WS-E9: Exit with 1 when a workspace command cannot discover a workspace, when a selected file cannot be read or when `fmt --check` finds differences. [src: spec/decisions/D-207-pino-workspaces.md] [no-case: native workspace fixtures in self-host/test/workspace_test.pino]

## Examples

At the repository root, `pino.toml` lists one library and all services.

```toml
[workspace]
members = ["libs/shared", "services/*"]
```

In `libs/shared/pino.toml`, the library chooses a custom module root.

```toml
[package]
name = "Shared"
modules = "src"
```

With service directories `jobs` and `billing` and no service manifests, the package order is `Shared`, `Billing`, `Jobs`. In `services/billing/main.pino`, `import Shared::Money` binds `Money` from `libs/shared/src/Money.pino` or the directory module `libs/shared/src/Money/`. A local `services/billing/modules/Shared.pino` wins for `import Shared` and leaves the qualified import unchanged.

## Open questions

None.
