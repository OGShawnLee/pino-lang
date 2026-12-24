# Global built-in functions

Status: [Conformance results](../../conformance/STATUS.md)

Global built-ins are available in every Pino source file without an import. There is no grammar section for them: they are ordinary function calls.

## Signatures

| Member | Signature | Returns |
| :--- | :--- | :--- |
| `sqrt` | `sqrt(x float)` | `float` |
| `floor` | `floor(x float)` | `float` |
| `ceil` | `ceil(x float)` | `float` |
| `round` | `round(x float)` | `float` |
| `sin` | `sin(x float)` | `float` |
| `cos` | `cos(x float)` | `float` |
| `log` | `log(x float)` | `float` |
| `pow` | `pow(x float, y float)` | `float` |
| `abs` | `abs(x)` | same numeric type as `x` |
| `min` | `min(a, b)` | common numeric type |
| `max` | `max(a, b)` | common numeric type |
| `panic` | `panic(message string)` | `any` |
| `println` | `println(args...)` | `void` |
| `readline` | `readline(prompt string?)` | `Result[string, string]` |
| `byte` | `byte(x int)`, `byte(x rune)` | `byte` |
| `int` | `int(val)` | `int` for numeric or `byte` arguments, `Result[int, string]` for `string` arguments |
| `float` | `float(val)` | `float` for numeric arguments, `Result[float, string]` for `string` arguments |
| `rand` | `rand(limit int?)` | `float` without `limit`, `int` with `limit` |
| `time` | `time()` | `float` |
| `sleep` | `sleep(ms int)` | `void` |
| `type` | `type(val)` | `string` |
| `rune` | `rune(val)` | `rune` |
| `str` | `str(val)` | `string` |
| `clear` | `clear()` | `void` |
| `regex` | `regex(pattern string)` | `regex` |
| `read_file` | `read_file(path string)` | `Result[string, IOError]` |
| `write_file` | `write_file(path string, content string)` | `Result[string, IOError]` |
| `file_exists` | `file_exists(path string)` | `bool` |

Semantics of `panic` are in [`features/errors.md`](../features/errors.md). Semantics of the conversions and inspectors `int`, `float`, `rune`, `str` and `type` are in [`features/types.md`](../features/types.md). See BUILTIN-22 for byte conversions.

## Rules
- BUILTIN-1: Every built-in function is globally available in any Pino source file without an import. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"]
- BUILTIN-2: `println(args...)` prints its arguments separated by single spaces and followed by a newline. `println()` with no arguments prints only a newline. `println` returns no value (`void`). [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; spec/decisions/D-013-null-primitive-versus-option.md]
- BUILTIN-5: `rand()` with no argument returns a `float` in the range `[0.0, 1.0)`. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; StdlibTests.TestRandFunction]
- BUILTIN-6: `rand(limit)` with an integer `limit` returns an `int` in the range `[0, limit)`. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; StdlibTests.TestRandFunction]
- BUILTIN-7: `time()` returns a `float`: the number of milliseconds since the Unix epoch, 1970-01-01 00:00:00 UTC, on every platform (including Windows; it is wall-clock time, not a monotonic boot timer). [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; StdlibTests.TestTimeFunction; spec/decisions/D-186-print-forms-and-ir-prereqs.md]
- BUILTIN-9: `readline(prompt)` optionally prints `prompt`, then blocks reading one line from standard input and returns `Result[string, string]`, yielding `Result::Failure("There is no more input to read.")` at end of input or on read errors. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; spec/decisions/D-030-readline-end-of-input.md; spec/decisions/D-189-runtime-texts.md] [no-case: reads standard input, which the conformance runner leaves empty]
- BUILTIN-10: `sleep(ms)` pauses the current thread for `ms` milliseconds and returns no value (`void`). [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; StdlibTests.TestSleepFunction; spec/decisions/D-013-null-primitive-versus-option.md] [no-case: the observable effect is elapsed wall-clock time, which is not deterministic]
- BUILTIN-11: `clear()` clears the terminal and returns no value (`void`). [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; spec/decisions/D-013-null-primitive-versus-option.md] [no-case: the effect is on the terminal, not on captured standard output]
- BUILTIN-12: `read_file(path)` returns the whole text content of the file at `path` as a `Result[string, IOError]`. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"] [no-case: depends on file-system state outside the case]
- BUILTIN-13: `write_file(path, content)` writes `content` to the file at `path` and returns `Result[string, IOError]`, yielding `Result::Success(path)` on success. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"; spec/decisions/D-189-runtime-texts.md] [no-case: writes to the file system]
- BUILTIN-14: `file_exists(path)` returns `true` when a file or directory exists at `path` and `false` otherwise. [src: LANGUAGE_REFERENCE.md §9 "Global Built-in Functions"] [no-case: depends on file-system state outside the case]
- BUILTIN-17: On failure, `read_file(path)` and `write_file(path, content)` return `Result::Failure(err)` where `err` is `IOError::NotFound(path)`, `IOError::PermissionDenied(path)` (or a host-supplied message when file access is disabled by the host), `IOError::AlreadyExists(path)`, or `IOError::Gremlin(message)` carrying the host's OS error message. [src: spec/decisions/D-189-runtime-texts.md]
- BUILTIN-18: `sqrt` computes the square root, `floor` and `ceil` round down and up, `pow(x, y)` raises x to y, `sin` and `cos` take radians and `log` is the natural logarithm. Each accepts float operands with int widening and returns float. These pure operations use platform floating-point math without panicking. [src: spec/decisions/D-191-math-builtins.md]
- BUILTIN-19: `round(x)` accepts float with int widening and returns the nearest integral float, rounding halfway cases away from zero. [src: spec/decisions/D-191-math-builtins.md]
- BUILTIN-20: `abs(x)` preserves the numeric type and returns the magnitude. The minimum signed int wraps to itself. [src: spec/decisions/D-191-math-builtins.md]
- BUILTIN-21: `min(a, b)` and `max(a, b)` return the lesser and greater numeric value respectively. Two ints produce int. Otherwise int operands widen to float and the result is float. [src: spec/decisions/D-191-math-builtins.md]
- BUILTIN-22: `byte(x)` keeps the low eight bits of an `int` or `rune`, and for a byte `b`, `int(b)` and `rune(b)` preserve its unsigned value, `str(b)` formats it in decimal and `type(b)` is `"byte"`. [src: spec/decisions/D-192-byte-type.md]

## Errors
None documented.

## Examples
Conformance cases: `conformance/stdlib-builtins/`.

## Open questions
None.
