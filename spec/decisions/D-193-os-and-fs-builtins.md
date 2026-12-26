# D-193: Operating system and filesystem builtins

Status: accepted
Owner approval: 2026-12-25
Feature: spec/stdlib/builtins.md

## Decision

Expose nine global functions (BUILTIN-23 through BUILTIN-31). With the zero-parameter entry point in D-036, `args()` gives any function the user arguments. For both `pino run app.pino -- one two` and `./app one two`, the vector is `["one", "two"]`. Everything after the separator belongs to the program, including option-like strings.

`env(key)` distinguishes a missing variable from a variable set to an empty string. `exit(code)` has type `never`. It flushes both output streams and stops the program immediately. Embedded VMs return the status to their host.

`cwd()` returns the working directory. `list_dir(path)` sorts immediate entry names by UTF-8 bytes for deterministic iteration. `is_dir(path)` tests whether a path names a directory. `make_dir` creates one directory, `remove_file` deletes one file, and `append_file` creates or extends a file. These three mutations follow `write_file` and return `Result[string, IOError]` with `Result::Success(path)` so callers can reuse the path. File errors follow BUILTIN-17.

The playground exposes no arguments, environment or filesystem. It returns an empty argument vector, `Option::None` for environment lookups, `false` for filesystem predicates and permission errors for filesystem results.
