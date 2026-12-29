# Global built-in functions

Status: [Conformance results](../../conformance/STATUS.md)

Global built-ins are available in every Pino source file without an import. They use ordinary function calls. See [NUM-2 through NUM-5 and NUM-20](../features/numeric.md) for fixed-width constructors and conversions.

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
| `byte` | `byte(x int)`, `byte(x rune)`, `byte(x i32)`, `byte(x u32)`, `byte(x u64)` | `byte` |
| `int` | `int(val)` | `int` for numeric or `byte` arguments, `Result[int, string]` for `string` arguments |
| `float` | `float(val)` | `float` for numeric arguments, `Result[float, string]` for `string` arguments |
| `rand` | `rand(limit int?)` | `float` without `limit`, `int` with `limit` |
| `rand_seed` | `rand_seed(seed int)` | `void` |
| `time` | `time()` | `float` |
| `sleep` | `sleep(ms int)` | `void` |
| `now_unix_ms` | `now_unix_ms()` | `int` |
| `monotonic_ms` | `monotonic_ms()` | `int` |
| `sleep_ms` | `sleep_ms(ms int)` | `void` |
| `type` | `type(val)` | `string` |
| `rune` | `rune(val)` | `rune` |
| `str` | `str(val)` | `string` |
| `clear` | `clear()` | `void` |
| `regex` | `regex(pattern string)` | `regex` |
| `read_file` | `read_file(path string)` | `Result[string, IOError]` |
| `write_file` | `write_file(path string, content string)` | `Result[string, IOError]` |
| `file_exists` | `file_exists(path string)` | `bool` |
| `args` | `args()` | `[]string` |
| `env` | `env(key string)` | `Option[string]` |
| `exit` | `exit(code int)` | `never` |
| `eprintln` | `eprintln(args...)` | `void` |
| `eprint_line_sync` | `eprint_line_sync(line string)` | `void` |
| `exec_process` | `exec_process(cmd string, argv []string)` | `Result[ProcessResult, IOError]` |
| `temp_dir` | `temp_dir()` | `string` |
| `cwd` | `cwd()` | `Result[string, IOError]` |
| `list_dir` | `list_dir(path string)` | `Result[[]string, IOError]` |
| `make_dir` | `make_dir(path string)` | `Result[string, IOError]` |
| `remove_file` | `remove_file(path string)` | `Result[string, IOError]` |
| `is_dir` | `is_dir(path string)` | `bool` |
| `append_file` | `append_file(path string, content string)` | `Result[string, IOError]` |
| `bytes_to_string` | `bytes_to_string(b []byte)` | `Result[string, string]` |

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
- BUILTIN-23: `args()` returns the program arguments in order, excluding the executable or script path. With `pino run file.pino -- arg1 arg2` and `./prog arg1 arg2`, the first element is `"arg1"`. [src: spec/decisions/D-193-os-and-fs-builtins.md]
- BUILTIN-24: `env(key)` returns `Option::Some(value)` if the environment variable is set (including an empty value) and `Option::None` otherwise. [src: spec/decisions/D-193-os-and-fs-builtins.md] [no-case: depends on the host environment]
- BUILTIN-25: `exit(code)` flushes standard output and standard error, then immediately stops the program with status `code`. It never returns and emits no panic. [src: spec/decisions/D-193-os-and-fs-builtins.md] [no-case: terminates the process hosting a batch of cases]
- BUILTIN-26: `cwd()` returns the current working directory path on success or an `IOError` on failure. [src: spec/decisions/D-193-os-and-fs-builtins.md] [no-case: the working directory depends on the host and is unavailable in the sandbox]
- BUILTIN-27: `list_dir(path)` returns the immediate entry names of a directory, excluding `.` and `..`, sorted lexicographically by UTF-8 bytes. It returns an `IOError` on failure. [src: spec/decisions/D-193-os-and-fs-builtins.md]
- BUILTIN-28: `make_dir(path)` creates one directory without creating missing parents. An existing entry gives `IOError::AlreadyExists(path)`. It returns `Result::Success(path)` on success or `Result::Failure(err)` as in BUILTIN-17 on failure. [src: spec/decisions/D-193-os-and-fs-builtins.md] [no-case: creates a directory]
- BUILTIN-29: `remove_file(path)` removes a file. It fails for directories and returns `IOError::NotFound(path)` for a missing file. It returns `Result::Success(path)` on success or `Result::Failure(err)` as in BUILTIN-17 on failure. [src: spec/decisions/D-193-os-and-fs-builtins.md] [no-case: removes a file]
- BUILTIN-30: `is_dir(path)` returns `true` if the path exists and names a directory and `false` otherwise. [src: spec/decisions/D-193-os-and-fs-builtins.md]
- BUILTIN-31: `append_file(path, content)` appends the text to the file, creating the file if absent. It returns `Result::Success(path)` on success or `Result::Failure(err)` as in BUILTIN-17 on failure. [src: spec/decisions/D-193-os-and-fs-builtins.md] [no-case: writes to the file system]
- BUILTIN-32: `rand_seed(seed)` returns `void` and resets the shared sequence for `rand()` and `rand(limit)`. The same integer seed and sequence of calls produce identical results on both engines using SplitMix64 and xoshiro256** as specified in D-194. [src: spec/decisions/D-194-collection-clear-reserve-and-rand-seed.md]

- BUILTIN-33: `eprintln(args...)` returns void and writes the same space-separated text and final newline as `println` to standard error, then flushes it. [src: spec/decisions/D-199-selfhost-process-and-stderr.md]
- BUILTIN-34: `exec_process(cmd, argv)` runs an executable directly with the exact argument list and closed stdin. It waits and returns `Result::Success` containing a public `ProcessResult` with public fields `exit_code int`, `stdout string` and `stderr string`, including for nonzero exits. Output streams are captured separately as UTF-8. Launch failures return `IOError::NotFound`, `PermissionDenied` or `Gremlin`, including Gremlin for embedded NUL. Sandboxed hosts return `IOError::PermissionDenied("Process execution is disabled.")` without launching. [src: spec/decisions/D-199-selfhost-process-and-stderr.md] [no-case: depends on host executables and process permissions]
- BUILTIN-35: `temp_dir()` returns the host temporary directory without redundant trailing separators, preserving roots. A sandbox may return a virtual directory or an empty string. [src: spec/decisions/D-199-selfhost-process-and-stderr.md]
- BUILTIN-36: `eprint_line_sync(line)` borrows `line`, atomically writes `line` followed by a newline to standard error and flushes it under an OS mutex, and returns `void`. [src: spec/decisions/D-202-http-rest-verbs-and-keepalive.md] [no-case: native 0.6 synchronized logging contract verified by self-host/test/http_pool_test.pino and runtime-re/tests/test_runtime.c]
- BUILTIN-37: `bytes_to_string(b)` validates `b` as UTF-8 bytes and returns `Result::Success(s)` containing the resulting `string`, or `Result::Failure(msg)` if `b` contains invalid UTF-8. [src: ticket 202e] [no-case: native 0.6 builtin outside the frozen C# suite]

- TIME-1: `now_unix_ms()` returns whole milliseconds since 1970-01-01 00:00:00 UTC using the host wall clock. [src: ticket 173, runtime-re/tests/test_runtime.c test_clocks_paths] [no-case: depends on the system clock]
- TIME-2: `monotonic_ms()` returns nondecreasing whole milliseconds from a host-defined origin for measuring elapsed time. [src: ticket 173, runtime-re/tests/test_runtime.c test_clocks_paths] [no-case: depends on the monotonic clock]
- TIME-3: `sleep_ms(ms)` pauses the calling thread for the requested milliseconds and returns immediately for zero or negative input. [src: ticket 173, runtime-re/tests/test_runtime.c test_clocks_paths] [no-case: elapsed time depends on host scheduling]

## Errors
None documented.

## Examples
Conformance cases: `conformance/stdlib-builtins/`.

## Open questions
None.
