/* Optional SQLite runtime boundary. No vendor headers or link dependency by default. */
#ifndef PINO_SQLITE_H
#define PINO_SQLITE_H

#ifdef PINO_SQLITE
#include "pino_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PinoSQLiteDB PinoSQLiteDB;
typedef struct PinoSQLiteStmt PinoSQLiteStmt;

typedef enum PinoSQLiteMode {
  PINO_SQLITE_MODE_READ_ONLY, PINO_SQLITE_MODE_READ_WRITE,
  PINO_SQLITE_MODE_CREATE, PINO_SQLITE_MODE_MEMORY
} PinoSQLiteMode;

typedef enum PinoSQLiteJournal {
  PINO_SQLITE_JOURNAL_KEEP, PINO_SQLITE_JOURNAL_WAL
} PinoSQLiteJournal;

typedef enum PinoSQLiteErrorKind {
  PINO_SQLITE_OK, PINO_SQLITE_ERR_INVALID, PINO_SQLITE_ERR_OPEN, PINO_SQLITE_ERR_BUSY,
  PINO_SQLITE_ERR_LOCKED, PINO_SQLITE_ERR_CONSTRAINT, PINO_SQLITE_ERR_READ_ONLY,
  PINO_SQLITE_ERR_CLOSED, PINO_SQLITE_ERR_SCOPE, PINO_SQLITE_ERR_LIMIT,
  PINO_SQLITE_ERR_ENCODING, PINO_SQLITE_ERR_ENGINE
} PinoSQLiteErrorKind;

typedef enum PinoSQLiteValKind {
  PINO_SQLITE_VAL_NULL, PINO_SQLITE_VAL_INTEGER, PINO_SQLITE_VAL_REAL,
  PINO_SQLITE_VAL_TEXT, PINO_SQLITE_VAL_BLOB
} PinoSQLiteValKind;

typedef struct PinoSQLiteOptions {
  PinoSQLiteMode mode;
  PinoSQLiteJournal journal;
  int64_t busy_timeout_ms, max_rows, max_bytes;
} PinoSQLiteOptions;

#define PINO_SQLITE_DEFAULTS { PINO_SQLITE_MODE_CREATE, PINO_SQLITE_JOURNAL_WAL, 5000, 10000, 16777216 }

typedef struct PinoSQLiteStatus {
  PinoSQLiteErrorKind kind;
  int32_t code, extended;
  PinoString message, cleanup;
} PinoSQLiteStatus;

PinoSQLiteStatus pino_sqlite_status_ok(void);
void pino_sqlite_status_drop(PinoSQLiteStatus* s);

/* Handles stay on their creating worker. Open borrows path and returns one
 * reference on success. Close affects every alias but consumes no references.
 * Drop the returned status after inspecting it, including on errors. */
PinoSQLiteOptions pino_sqlite_default_options(void);
PinoSQLiteStatus pino_sqlite_open(PinoString path, PinoSQLiteOptions opts, PinoSQLiteDB** out_db);
void pino_sqlite_db_retain(PinoSQLiteDB* db);
void pino_sqlite_db_release(PinoSQLiteDB* db);
PinoSQLiteStatus pino_sqlite_close(PinoSQLiteDB* db);
bool pino_sqlite_db_is_closed(const PinoSQLiteDB* db);

/* Raw engine types are distinct from the owner-local Pino wrappers. SQLite's
 * default sqlite3_int64 is long long, including on LP64 platforms. */
struct sqlite3;
struct sqlite3_stmt;
typedef void (*PinoSQLiteDestructor)(void*);
typedef int (*PinoSQLiteCallback)(void*, int, char**, char**);
typedef int (*PinoSQLiteAuthorizer)(void*, int, const char*, const char*, const char*, const char*);

/* One signature list drives the table, archive declarations, DLL lookups and
 * completeness checks. Each field maps directly to sqlite3_<field>. */
#define PINO_SQLITE_EXPORTS(X) \
  X(int, libversion_number, (void)) \
  X(const char*, sourceid, (void)) \
  X(int, threadsafe, (void)) \
  X(int, compileoption_used, (const char*)) \
  X(int, open_v2, (const char*, struct sqlite3**, int, const char*)) \
  X(int, close_v2, (struct sqlite3*)) \
  X(int, extended_result_codes, (struct sqlite3*, int)) \
  X(int, errcode, (struct sqlite3*)) \
  X(int, extended_errcode, (struct sqlite3*)) \
  X(const char*, errmsg, (struct sqlite3*)) \
  X(int, busy_timeout, (struct sqlite3*, int)) \
  X(int, exec, (struct sqlite3*, const char*, PinoSQLiteCallback, void*, char**)) \
  X(void, free, (void*)) \
  X(int, prepare_v3, (struct sqlite3*, const char*, int, unsigned int, struct sqlite3_stmt**, const char**)) \
  X(int, finalize, (struct sqlite3_stmt*)) \
  X(int, reset, (struct sqlite3_stmt*)) \
  X(int, clear_bindings, (struct sqlite3_stmt*)) \
  X(int, bind_parameter_count, (struct sqlite3_stmt*)) \
  X(int, bind_null, (struct sqlite3_stmt*, int)) \
  X(int, bind_int64, (struct sqlite3_stmt*, int, long long)) \
  X(int, bind_double, (struct sqlite3_stmt*, int, double)) \
  X(int, bind_text, (struct sqlite3_stmt*, int, const char*, int, PinoSQLiteDestructor)) \
  X(int, bind_blob, (struct sqlite3_stmt*, int, const void*, int, PinoSQLiteDestructor)) \
  X(int, step, (struct sqlite3_stmt*)) \
  X(int, column_count, (struct sqlite3_stmt*)) \
  X(int, column_type, (struct sqlite3_stmt*, int)) \
  X(const char*, column_name, (struct sqlite3_stmt*, int)) \
  X(long long, column_int64, (struct sqlite3_stmt*, int)) \
  X(double, column_double, (struct sqlite3_stmt*, int)) \
  X(const unsigned char*, column_text, (struct sqlite3_stmt*, int)) \
  X(const void*, column_blob, (struct sqlite3_stmt*, int)) \
  X(int, column_bytes, (struct sqlite3_stmt*, int)) \
  X(long long, changes64, (struct sqlite3*)) \
  X(long long, last_insert_rowid, (struct sqlite3*)) \
  X(int, get_autocommit, (struct sqlite3*)) \
  X(int, set_authorizer, (struct sqlite3*, PinoSQLiteAuthorizer, void*)) \
  X(int, limit, (struct sqlite3*, int, int))

typedef struct PinoSQLiteApi {
#define PINO_SQLITE_FIELD(result, name, args) result (*name) args;
  PINO_SQLITE_EXPORTS(PINO_SQLITE_FIELD)
#undef PINO_SQLITE_FIELD
} PinoSQLiteApi;

/* First successful engine stays resident. NULL selects the kit default.
 * Only pass a trusted absolute UTF-8 DLL path. Use init_n for byte spans
 * (length excludes terminator) so embedded NULs can be rejected.
 * Optional err_out receives a fresh owned status. Drop it before reuse. */
bool pino_sqlite_provider_init(const char* dll_path_opt, PinoSQLiteStatus* err_out);
bool pino_sqlite_provider_init_n(const char* path, size_t len, PinoSQLiteStatus* err_out);
bool pino_sqlite_provider_get(const PinoSQLiteApi** api_out, PinoSQLiteStatus* err_out);
/* Tests only. Borrowed table must outlive all users. NULL restores the kit. */
void pino_sqlite_provider_set_test_override(const PinoSQLiteApi* fake_api);

#ifdef __cplusplus
}
#endif
#endif /* PINO_SQLITE */
#endif /* PINO_SQLITE_H */
