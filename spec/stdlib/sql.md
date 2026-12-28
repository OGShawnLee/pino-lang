# Native SQL

Import `STD::MySQL` for the native MySQL client. [D-205](../decisions/D-205-native-sql-codegen-and-migrations.md) defines the SQL commands.

## Signatures

| Member | Signature | Returns |
| --- | --- | --- |
| `MySQL` | `connect(cfg Config)` | `Result[Conn, MySQLError]` |
| `Conn`, `Tx`, `LocalPool`, `SharedPool` | `query(sql string)` | `Result[QueryResult, MySQLError]` |
| `Conn`, `Tx`, `LocalPool`, `SharedPool` | `query_params(sql string, params []Param)` | `Result[QueryResult, MySQLError]` |
| `Conn`, `Tx`, `LocalPool`, `SharedPool` | `exec(sql string, params []Param)` | `Result[QueryResult, MySQLError]` |
| `Conn` | `begin_with(level IsolationLevel)` | `Result[Tx, MySQLError]` |
| `LocalPool` | `new(cfg PoolConfig)` | `LocalPool` |
| `SharedPool` | `run(cfg PoolConfig, body fn (SharedPool))` | `Result[void, MySQLError]` |
| `SharedPool` | `exec_tx(batch []Statement)` | `Result[QueryResult, MySQLError]` |

## Rules

- SQL-1: `connect` uses the address, user, password and database in `Config` to open a thread-local `Conn` whose copies share one session. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/conn.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-2: `query_params` binds each `?` value separately as a `Param` variant (`Null`, `Int`, `Float`, `Bool`, `Text` or `Bytes`). [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/types.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-3: `QueryResult` exposes `columns`, `rows`, `affected_rows` and `last_insert_id`, and each `Row` exposes its `Value` entries by zero-based index or first exact column label. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/types.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-4: `transaction` uses server isolation and `transaction_with` selects an `IsolationLevel` (`ReadCommitted`, `RepeatableRead` or `Serializable`), with callback success committing the `Tx` and failure rolling it back. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/conn.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-5: `PoolConfig` bounds open and idle connections for a single-owner `LocalPool` or a `SharedPool` whose workers own their sockets and execute each `exec_tx` batch on one worker. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/pool.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-6: `pino sql gen` type-checks `db/queries/<domain>.sql` offline against `db/schema/*.sql` and generates typed, `@@JSON`-compatible records and `STD::MySQL` calls that bind values without interpolation. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]
- SQL-7: A query annotation such as `-- name: GetReceipt :one` selects one row (`:one`), a row collection (`:many`), no payload (`:exec`) or execution metadata (`:execresult`). [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]
- SQL-8: Mode A deterministically emits one `modules/DB/<domain>.pino` per query file and shared table and enum types in `modules/DB/types.pino`, each declaring `module DB` and containing at most 750 lines. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]
- SQL-9: `pino sql pull <url>` writes live MySQL metadata (or SQLite metadata once supported) to `db/schema/schema.sql` in table name and column ordinal order. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]
- SQL-10: `pino sql migrate create <name>` writes `db/migrations/<timestamp>_<slug>.sql` with `-- +pino Up` and `-- +pino Down` sections for transactional application by `up` and reversal by `down`, while `status` compares files with `_pino_migrations`. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]

## Errors

- SQL-E1: An unknown column, invalid index or incompatible typed getter returns `MySQLError::TypeMismatch`. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/types.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-E2: An exhausted `LocalPool` returns `MySQLError::PoolTimeout` immediately, while a `SharedPool` returns it if admission exceeds `acquire_timeout_ms`. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md, stdlib/MySQL/pool.pino] [no-case: native driver tested in stdlib/MySQL/mysql_test.pino]
- SQL-E3: Migration commands reject changes to applied files whose SHA-256 checksums differ from those in `_pino_migrations`. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]
- SQL-E4: `pino sql check` exits nonzero on query type errors, missing, extra or byte-different generated files, invalid migration filenames or checksum drift. [src: spec/decisions/D-205-native-sql-codegen-and-migrations.md] [no-case: native CLI requires a project filesystem outside the engine harness]
