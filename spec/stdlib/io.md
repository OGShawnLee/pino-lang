# Streaming files, string builders and paths

These signatures describe the 0.6 native runtime contract for compiler integration.

## Signatures

```pino
file_open(path string, mode string) Result[File, IOError]
File:read(max_bytes int) Result[[]byte, IOError]
File:read_line() Result[Option[string], IOError]
File:write(data []byte) Result[void, IOError]
File:write_str(text string) Result[void, IOError]
File:flush() Result[void, IOError]
File:close() void
read_stdin_bytes(count int) string
write_stdout_raw(text string) void

string_builder(capacity int) StringBuilder
StringBuilder:write_str(text string) void
StringBuilder:write_line(text string) void
StringBuilder:write_byte(value byte) void
StringBuilder:write_int(value int) void
StringBuilder:reserve(capacity int) void
StringBuilder:clear() void
StringBuilder:len() int
StringBuilder:to_string() string

path_join(a string, b string) string
path_dir(path string) string
path_base(path string) string
path_ext(path string) string
```

## Rules

- IO-1: `file_open` opens a binary file for reading (`"r"`), writing with creation or truncation (`"w"`), appending with creation (`"a"`), or reading and writing an existing file from its beginning without truncation (`"rw"`). [src: ticket 173, runtime-re/tests/test_runtime.c test_file_stream] [no-case: requires a writable filesystem]
- IO-2: Copies of an opaque `File` share a cursor and close state, so closing any alias closes all of them, repeated close has no effect and the last release closes an open file. [src: ticket 173, D-195 resource model, runtime-re/tests/test_runtime.c test_file_stream] [no-case: requires an open file]
- IO-3: `read` accepts a byte limit from 1 through 1048576 and returns at most that many bytes, with an empty result at EOF. [src: ticket 173, runtime-re/tests/test_runtime.c test_file_stream] [no-case: requires an open file]
- IO-4: `read_line` streams one line, removes LF and any immediately preceding CR, preserves an unterminated final line, and returns `None` only when no line remains. [src: ticket 173, runtime-re/tests/test_runtime.c test_file_stream] [no-case: requires an open file]
- IO-5: `write` and `write_str` write the supplied bytes unchanged, including NUL, and `flush` sends buffered output to the host. [src: ticket 173, runtime-re/tests/test_runtime.c test_file_stream] [no-case: requires an open file]
- IO-6: `read_stdin_bytes` returns the requested bytes or the prefix read before EOF or failure, with an empty string for a nonpositive count. [src: ticket 166, runtime-re/tests/test_runtime.c child_raw_stdio] [no-case: requires redirected stdin]
- IO-7: `write_stdout_raw` writes the exact bytes without a newline and flushes stdout. [src: ticket 166, runtime-re/tests/test_runtime.c child_raw_stdio] [no-case: requires captured stdout]
- SB-1: `string_builder` creates an empty opaque builder with the requested initial byte capacity (zero for a negative request), and aliases share its contents. [src: ticket 173, runtime-re/pino_str.c pino_sb_new, runtime-re/tests/test_runtime.c test_string_builder] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- SB-2: `write_str` appends the supplied string, `write_line` also appends one LF, `write_byte` appends one byte and `write_int` appends signed decimal digits without a temporary string. [src: ticket 173, runtime-re/tests/test_runtime.c test_string_builder] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- SB-3: `reserve` ensures at least the requested total byte capacity without shrinking or changing the contents, `clear` keeps capacity and resets the byte count, and `len` returns that count. [src: ticket 173, runtime-re/tests/test_runtime.c test_string_builder] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- SB-4: `to_string` returns a snapshot that survives subsequent writes, clears and release of the builder. [src: ticket 173, runtime-re/tests/test_runtime.c test_string_builder] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- PATH-1: Path operations recognize both slash styles on every host and work lexically without filesystem access or resolution of `.` and `..`. [src: ticket 173, runtime-re/pino_io.c path_part] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- PATH-2: `path_join` returns the other operand for an empty operand, otherwise it joins with one boundary separator, keeping a trailing separator from the left or inserting `/`. [src: ticket 173, runtime-re/tests/test_runtime.c test_clocks_paths] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- PATH-3: `path_dir` and `path_base` ignore trailing separators and return the parent and final component respectively, preserving slash, drive and UNC share roots. [src: ticket 173, runtime-re/tests/test_runtime.c test_clocks_paths] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- PATH-4: A path without a parent has directory `.` and the empty path has an empty base. [src: ticket 173, runtime-re/pino_io.c path_part] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- PATH-5: `path_ext` returns the suffix starting at the last dot in the base, or an empty string if the dot is absent, initial or final. [src: ticket 173, runtime-re/tests/test_runtime.c test_clocks_paths] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]

## Errors

- IO-E1: An invalid mode or embedded NUL in the path returns `IOError::Gremlin`, and host open errors follow BUILTIN-17. [src: ticket 173, runtime-re/tests/test_runtime.c test_file_stream] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
- IO-E2: Operations other than close on a closed file return `IOError::Gremlin("This file is closed.")`. [src: ticket 173, runtime-re/tests/test_runtime.c test_file_stream] [no-case: requires a closed file]
- IO-E3: Invalid read limits, access in the wrong direction and streaming failures return `IOError::Gremlin`, and a failed write can leave a prefix written. [src: ticket 173, runtime-re/pino_io.c pino_file_read and pino_file_write] [no-case: requires an open file]
- SB-E1: A builder capacity or length beyond the runtime string limit panics with `The string is too long.` [src: ticket 173, runtime-re/pino_str.c sb_check_size] [no-case: native 0.6 stdlib contract verified by self-host/test/stdlib06_test.pino]
