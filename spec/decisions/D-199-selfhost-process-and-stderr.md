# D-199: Process execution, temporary directories and standard error

Status: accepted
Feature: spec/stdlib/builtins.md

## Decision

A compiler needs to report diagnostics separately from its output, stage files and invoke tools with exact arguments. Add three global functions and a public prelude value.

```pino
pub struct ProcessResult {
  pub exit_code int
  pub stdout string
  pub stderr string
}
```

`eprintln(args...)` formats like `println` and flushes standard error. `temp_dir()` returns the host temporary directory, preserving a filesystem root and removing redundant trailing separators. Sandboxed hosts may return an empty string or a virtual directory.

`exec_process(cmd string, argv []string)` starts the executable directly with the supplied argument list. The child receives EOF on standard input. The host drains both output streams concurrently and waits for termination. Success contains the exit code and separate UTF-8 output strings, even for nonzero exit codes. A POSIX signal yields 128 plus the signal number.

Launch errors use `IOError::NotFound(cmd)`, `IOError::PermissionDenied(cmd)` or `IOError::Gremlin(message)`. Embedded NUL bytes in the command or arguments yield a Gremlin error. Hosts must opt into execution. Buffered hosts, the playground and MCP return `IOError::PermissionDenied("Process execution is disabled.")` before launching a process, including when MCP requests the C engine.
