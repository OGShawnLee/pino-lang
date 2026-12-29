# D-209: Opt-in embedded SQLite

Status: accepted
Raised by: 224-design
Feature: spec/stdlib/sql.md, spec/stdlib/sqlite.md

## Question

Should Pino ship a pinned SQLite engine for applications using `STD::SQLite` and a separate schema reader for `pino sql pull`?

## Evidence

- SQL-9 anticipates SQLite metadata alongside MySQL (`spec/stdlib/sql.md:28`). The pull test checks ordered schema output and composite keys (`self-host/test/sql_cli_test.pino:258`).
- The CLI connects before selecting introspection or migrations (`self-host/modules/SQL/cli.pino:11`). A local database needs a separate path before that connection.
- The MySQL library already scopes transactions around callbacks (`stdlib/MySQL/tx.pino:27`).

## Options

Compiling the amalgamation on every application build adds compilation time and exposes vendor code to each toolchain. Loading a system library reduces kit size but leaves the version and build options to the host.

**Recommended default** — Prebuild the official SQLite amalgamation once per target. Pin the source ID, hashes, compile options and target ABI in the release kit. This supports offline builds and requires kit updates for engine fixes.

- Link a matching static archive on supported GCC and Clang targets. For Windows TCC, ship a versioned private DLL beside the executable, verify it and load it by absolute path. Report missing artifacts without searching the system.
- Enable `-DPINO_SQLITE` only for reachable use. Require zero added bytes for unused imports. Compare loadable sections, imports and shipped files against a disabled build of the same revision and target. Include closure-only use in the positive tests.
- Default writable local databases to verified WAL mode, foreign keys and a 5,000 ms busy timeout. Keep the journal mode for read-only and in-memory connections. Return a failure if requested WAL is unavailable. Test contention between two processes.
- Keep handles local to one worker. Bind parameters to one prepared statement and copy bounded results before stepping again. Use scoped `Tx` callbacks with `BEGIN IMMEDIATE`, commit on success and roll back on failure. Nest via savepoints and invalidate escaped handles on scope exit.
- Use a connection authorizer to deny user transaction control, savepoint commands, database attachment or detachment and unsafe pragmas. Reserve scope changes for the wrapper.
- Route SQLite pulls to a kit-local `pino-sqlite-pull` companion by absolute path. Only the companion needs the engine for introspection. Keep SQLite out of the stage-2 compiler. Validate the versioned reply from a read-only snapshot before atomically replacing the schema. Reject unsupported projections, query generation and migrations.

## Decision

Adopt the recommended default. The [SQLite rules](../stdlib/sqlite.md) define the opt-in engine, worker-local connections, bounded statements and scoped transactions. Ship the pinned engine with the target kit and isolate read-only schema pulls in the kit companion. SQLite query generation and migrations remain out of scope.
