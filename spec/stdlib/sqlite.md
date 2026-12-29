# Embedded SQLite

Import `STD::SQLite`. [D-209](../decisions/D-209-embedded-sqlite.md) defines engine packaging. In these signatures, `R[T]` stands for `Result[T, SQLiteError]`.

## Types

```text
enum Mode { ReadOnly ReadWrite Create Memory }
enum Journal { Keep WAL }
struct Options { mode Mode = Mode::Create, journal Journal = Journal::WAL,
                 busy_timeout_ms int = 5000, max_rows int = 10000, max_bytes int = 16777216 }
union Value { Null Integer(int) Real(float) Text(string) Blob([]byte) }
struct Row { values []Value }
struct Rows { columns []string, rows []Row }
struct Change { changes int, last_insert_rowid int }
struct SQLiteError { kind ErrorKind, code int, extended int, message string, cleanup string }
enum ErrorKind { Invalid Open Busy Locked Constraint ReadOnly Closed Scope Limit Encoding Engine }
```

## Signatures

| Member | Signature | Returns |
| --- | --- | --- |
| `SQLite` | `open(path string)`, `open_with(path string, options Options)` | `R[DB]` |
| `DB`, `Statement` | `close()` | `R[void]` |
| `DB`, `Tx` | `prepare(sql string)` | `R[Statement]` |
| `DB`, `Tx` | `exec(sql string, params []Value)` | `R[Change]` |
| `DB`, `Tx` | `query(sql string, params []Value)` | `R[Rows]` |
| `Statement` | `exec(params []Value)` | `R[Change]` |
| `Statement` | `query(params []Value)` | `R[Rows]` |
| `DB` | `transaction(body fn (Tx) -> R[void])` | `R[void]` |
| `Tx` | `savepoint(body fn (Tx) -> R[void])` | `R[void]` |

## Rules

- SQLITE-1: Only reachable use, including through a closure, enables `-DPINO_SQLITE`. An unused import adds zero bytes, imports or shipped files compared with a disabled build for the same revision and target. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-2: The kit pins the upstream source ID, hashes, options and target ABI for offline builds. Supported GCC and Clang targets link a matching static archive. Windows TCC verifies a versioned private DLL beside the executable and loads it by absolute path. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-3: `DB`, `Statement` and `Tx` stay on their creating worker. Copies share state, each statement pins its connection until finalized, and close is idempotent. Final release cleans up owned state once. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-4: `open` uses the displayed defaults to open or create a local writable file. `ReadWrite` requires an existing writable file. `ReadOnly` and `Memory` require `Keep`, which preserves the journal mode. `Memory` requires `:memory:`. Disk modes reject that path. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-5: Each connection enables foreign keys, disables trusted schema, applies a busy timeout of 0..60000 ms and verifies requested WAL before returning. The timeout bounds lock waits only. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-6: Prepare exactly one nonempty UTF-8 statement of at most 1 MiB with only whitespace or comments following it. Bind one value per anonymous `?` in order, up to 999, ignoring quoted text and comments. Preserve signed 64-bit integers, finite doubles, embedded NUL data and the distinction between null, empty text and empty blobs. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-7: `exec` requires zero result columns and reports direct DML changes, zero for DDL. `last_insert_rowid` records the connection's last successful rowid insertion and can survive rollback. `query` requires columns, supports `RETURNING` and reads through completion. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-8: Copy column names and storage-class values by position before advancing or resetting, preserving duplicate names. Enforce `max_rows` and `max_bytes` with checked accounting for columns, names, cells and payloads. Reset and clear bindings on every exit and finalize one-shot statements. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-9: After `BEGIN IMMEDIATE`, call the transaction body once. Commit on success and roll back on failure or failed commit if still active. Nested savepoints use private names to depth 32. Release on success and roll back to the savepoint before releasing on failure. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-10: Check the active scope and generation on each operation, including statement reuse. Finalize scoped statements and invalidate aliases on exit. A parent can recover from child failure only after successful cleanup. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-11: The connection authorizer reserves transaction and savepoint control for the wrapper and denies user `ATTACH`, `DETACH` and unsafe pragmas, including in prepared SQL. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-12: `pino sql pull` routes `sqlite://` directly to the kit's `pino-sqlite-pull` by absolute path without a shell. The stage-2 compiler stays engine-free. Resolve `sqlite://./data/app.db` from the invocation directory and `sqlite:///var/db/app.db` or `sqlite:///C:/data/app.db` as absolute paths. Decode once with literal plus. `--dir` selects output only. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-13: Read an existing database in one read-only snapshot without changing journals. Project main tables in binary name order, columns by ordinal and keys in declared order, skipping `sqlite_*` and `_pino_migrations`. Preserve INTEGER, REAL, TEXT and BLOB declarations, nullability, literal defaults and ordinary unique keys. Validate the bounded, versioned UTF-8 reply and marked schema before atomically replacing `db/schema/schema.sql`. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]

## Errors

- SQLITE-E1: Reject handle comparison, JSON serialization and cross-thread access or transfer, including through containers. Closing a DB with live statements returns `Busy` and leaves it usable. Operations on closed handles return `Closed` except repeated close. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-E2: Fail on missing or mismatched engine artifacts without system lookup. Reject empty paths, NUL, `file:` URIs and conflicting options. Fail if requested writability or WAL cannot be verified. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-E3: Reject NUL in SQL, extra statements, named or numbered parameters and count mismatches. Discard partial results on failure, including invalid UTF-8, nonfinite values and exceeded limits. Preserve the first error and report cleanup separately, with zero engine codes for wrapper errors. Omit SQL and parameters from diagnostics. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-E4: Return `Scope` for DB close during a transaction, bypassing the active scope via a captured handle or using an expired scope. Check for automatic rollback after errors. Only close is allowed after unresolved rollback. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-E5: Reject authorities, queries, fragments, invalid escapes or UTF-8, NUL, UNC, device and memory paths. Fail without replacing the schema on helper, protocol, validation or replacement errors, including duplicate tables and unsupported projections such as views, generated columns, expression indexes or nullable primary keys. [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
- SQLITE-E6: Reject SQLite migrations and reject `gen` or `check` on SQLite snapshots with `SQLite query generation is not available yet.` [src: spec/decisions/D-209-embedded-sqlite.md] [no-case: native SQLite kit outside the frozen engine suite]
