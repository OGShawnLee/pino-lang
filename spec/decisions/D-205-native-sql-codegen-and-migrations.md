# D-205: Native SQL code generation and migrations

Status: accepted
Raised by: 203a
Owner approval: 2026-12-28
Feature: spec/stdlib/sql.md

## Question

How can a project generate typed queries without a running database and detect changes to generated code or applied migrations?

## Evidence

D-200 lets sibling files share declarations in one directory module. D-201 supports typed JSON without reflection. The native MySQL client already binds values separately from SQL (`stdlib/MySQL/conn.pino:102`, `stdlib/MySQL/mysql_test.pino:514`) and exposes typed rows (`stdlib/MySQL/types.pino:60`).

## Options

A runtime ORM discovers mappings through reflection and defers mapping errors until execution. SQLC-style generation uses checked-in DDL as the single source of truth. The compiler and language server can check calls and expose result fields without runtime reflection or database access. Splitting output by domain keeps changes small enough for developers and agents to review.

## Decision

### Generate offline

Use Mode A, a D-200 directory module. `pino sql gen` reads `db/schema/*.sql` and type-checks named queries in `db/queries/<domain>.sql` against that schema. For example, a project can put this query in `db/queries/receipts.sql`.

```sql
-- name: GetReceipt :one
SELECT id, total FROM receipts WHERE id = ?;
```

Use `:one` for one row, `:many` for a collection, `:exec` for a command without a returned payload and `:execresult` for execution metadata. Generate typed functions and `@@JSON`-compatible structs. Bind values through `STD::MySQL` parameters at `?` placeholders. Never interpolate caller values into SQL or use placeholders for identifiers.

Emit one `modules/DB/<domain>.pino` per query file and shared table and enum declarations in `modules/DB/types.pino`. Every file declares `module DB` and contains at most 750 lines. Identical inputs produce byte-identical files. Neither generation nor compilation requires a live database.

### Pull a schema

`pino sql pull <url>` reads a live database and writes canonical DDL to `db/schema/schema.sql`. For `mysql://`, read `information_schema.tables`, `information_schema.columns` and `information_schema.key_column_usage`. For `sqlite://`, read `sqlite_master` once SQLite support lands. Sort tables by name and columns by ordinal position so unchanged schemas produce stable diffs.

### Manage migrations

`pino sql migrate create <name>` creates `db/migrations/<timestamp>_<slug>.sql` with Goose-style `-- +pino Up` and `-- +pino Down` sections. Optional `-- +pino StatementBegin` and `-- +pino StatementEnd` delimit a single statement containing internal semicolons.

`pino sql migrate up` applies pending versions in order. `pino sql migrate down` reverses the latest applied version. `pino sql migrate status` reports applied and pending versions. Track successful applications in this table.

```sql
CREATE TABLE _pino_migrations (
  version VARCHAR(64) PRIMARY KEY,
  name VARCHAR(255) NOT NULL,
  checksum CHAR(64) NOT NULL,
  applied_at_ms BIGINT NOT NULL
);
```

Store the SHA-256 checksum of the migration file. Compare applied versions with their files before changing the database and reject drift. Run each migration and its ledger insert or removal in one transaction where supported. Roll back on failure. MySQL statements that implicitly commit can leave schema changes in place after failure, so record success only after the section completes.

### Check for drift

`pino sql check` type-checks queries against the checked-in DDL, compares the complete set of generated files with fresh output byte for byte and validates migration filenames and checksums. Report drift with a nonzero exit status so CI can reject the change without rewriting files.
