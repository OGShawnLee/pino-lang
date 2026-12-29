/* Borrow the runtime layout to simulate the pins owned by future statement
 * and transaction code. The public API deliberately keeps the handle opaque. */
#define PINO_SQLITE_DB_LAYOUT_ONLY
#include "../sqlite/connection.inc"
#undef PINO_SQLITE_DB_LAYOUT_ONLY

enum {
  SQL_CALL_OPEN = 1, SQL_CALL_EXTENDED, SQL_CALL_TIMEOUT, SQL_CALL_FOREIGN,
  SQL_CALL_SCHEMA, SQL_CALL_WAL, SQL_CALL_SYNC
};

static struct {
  int calls, fail_at, closes, flags, timeout;
  bool null_handle, reject_close;
  const char* path;
  const char* journal;
  int rows;
  char message[64];
} sql_open_fake;

static struct sqlite3* sql_raw(void) { return (struct sqlite3*)&sql_open_fake; }

static void sql_open_reset(const char* path) {
  memset(&sql_open_fake, 0, sizeof sql_open_fake);
  sql_open_fake.path = path;
  sql_open_fake.journal = "WaL";
  sql_open_fake.rows = 1;
  strcpy(sql_open_fake.message, "Simulated database engine failure.");
}

static int sql_open_call(int step) {
  sql_open_fake.calls++;
  CHECK(step == sql_open_fake.calls);
  return step == sql_open_fake.fail_at ? 14 : 0;
}

static int sql_open_raw(const char* path, struct sqlite3** raw, int flags, const char* vfs) {
  CHECK(vfs == NULL);
  CHECK(!strcmp(path, sql_open_fake.path));
  sql_open_fake.flags = flags;
  *raw = sql_open_fake.null_handle ? NULL : sql_raw();
  return sql_open_call(SQL_CALL_OPEN);
}

static int sql_open_close(struct sqlite3* raw) {
  CHECK(raw == sql_raw());
  sql_open_fake.closes++;
  if (sql_open_fake.reject_close) return 14;
  strcpy(sql_open_fake.message, "closed");
  return 0;
}

static int sql_open_extended(struct sqlite3* raw, int enabled) {
  CHECK(raw == sql_raw() && enabled == 1);
  return sql_open_call(SQL_CALL_EXTENDED);
}

static int sql_open_timeout(struct sqlite3* raw, int ms) {
  CHECK(raw == sql_raw());
  sql_open_fake.timeout = ms;
  return sql_open_call(SQL_CALL_TIMEOUT);
}

static int sql_open_exec(struct sqlite3* raw, const char* sql, PinoSQLiteCallback cb, void* ctx, char** msg) {
  CHECK(raw == sql_raw());
  CHECK(msg == NULL);
  if (!strcmp(sql, "PRAGMA journal_mode = WAL;")) {
    int rc = sql_open_call(SQL_CALL_WAL);
    CHECK(cb && ctx);
    if (!rc && cb && ctx) {
      char* row[] = {(char*)sql_open_fake.journal};
      for (int i = 0; i < sql_open_fake.rows; i++) cb(ctx, 1, row, NULL);
    }
    return rc;
  }
  CHECK(!cb && !ctx);
  if (!strcmp(sql, "PRAGMA foreign_keys = ON;")) return sql_open_call(SQL_CALL_FOREIGN);
  if (!strcmp(sql, "PRAGMA trusted_schema = OFF;")) return sql_open_call(SQL_CALL_SCHEMA);
  CHECK(!strcmp(sql, "PRAGMA synchronous = FULL;"));
  return sql_open_call(SQL_CALL_SYNC);
}

static int sql_open_code(struct sqlite3* raw) { CHECK(raw == sql_raw()); return 14; }
static int sql_open_xcode(struct sqlite3* raw) { CHECK(raw == sql_raw()); return 526; }
static const char* sql_open_message(struct sqlite3* raw) {
  CHECK(raw == sql_raw());
  return sql_open_fake.message;
}

static void sql_invalid_open(PinoString path, PinoSQLiteOptions opts) {
  PinoSQLiteDB sentinel;
  PinoSQLiteDB* db = &sentinel;
  PinoSQLiteStatus s = pino_sqlite_open(path, opts, &db);
  CHECK(s.kind == PINO_SQLITE_ERR_INVALID && s.code == 0 && s.extended == 0);
  CHECK(!db && !sql_open_fake.calls && !sql_open_fake.closes);
  pino_sqlite_status_drop(&s);
}

static void sql_invalid_options(void) {
  static const struct {
    PinoSQLiteMode mode;
    PinoSQLiteJournal journal;
    const char* path;
  } bad[] = {
    {PINO_SQLITE_MODE_CREATE, PINO_SQLITE_JOURNAL_KEEP, ""},
    {PINO_SQLITE_MODE_CREATE, PINO_SQLITE_JOURNAL_WAL, "file:a.db"},
    {PINO_SQLITE_MODE_READ_ONLY, PINO_SQLITE_JOURNAL_KEEP, "FILE:a.db"},
    {PINO_SQLITE_MODE_READ_WRITE, PINO_SQLITE_JOURNAL_KEEP, "FiLe:"},
    {PINO_SQLITE_MODE_CREATE, PINO_SQLITE_JOURNAL_WAL, ":memory:"},
    {PINO_SQLITE_MODE_READ_ONLY, PINO_SQLITE_JOURNAL_WAL, "disk.db"},
    {PINO_SQLITE_MODE_MEMORY, PINO_SQLITE_JOURNAL_WAL, ":memory:"},
    {PINO_SQLITE_MODE_MEMORY, PINO_SQLITE_JOURNAL_KEEP, "disk.db"},
    {PINO_SQLITE_MODE_MEMORY, PINO_SQLITE_JOURNAL_KEEP, ":memory:x"},
    {(PinoSQLiteMode)99, PINO_SQLITE_JOURNAL_KEEP, "disk.db"},
    {PINO_SQLITE_MODE_CREATE, (PinoSQLiteJournal)99, "disk.db"}
  };
  sql_open_reset("disk.db");
  PinoSQLiteOptions opts = pino_sqlite_default_options();
  sql_invalid_open(LIT("dir\0hidden"), opts);
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    opts.mode = bad[i].mode;
    opts.journal = bad[i].journal;
    sql_invalid_open(PINO_STR_STATIC(bad[i].path, (int64_t)strlen(bad[i].path)), opts);
  }
  static const int64_t bounds[][3] = {
    {-1,1,1024}, {60001,1,1024}, {0,0,1024}, {0,1000001,1024},
    {0,1,1023}, {0,1,268435457}, {INT64_MAX,1,1024}, {0,1,INT64_MIN}
  };
  for (size_t i = 0; i < sizeof bounds / sizeof *bounds; i++) {
    opts = pino_sqlite_default_options();
    opts.busy_timeout_ms = bounds[i][0];
    opts.max_rows = bounds[i][1];
    opts.max_bytes = bounds[i][2];
    sql_invalid_open(LIT("disk.db"), opts);
  }
}

static void sql_open_modes(void) {
  static const int flags[] = {0x40001, 0x40002, 0x40006, 0x40086};
  for (int i = 0; i < 4; i++) {
    PinoSQLiteOptions opts = pino_sqlite_default_options();
    opts.mode = (PinoSQLiteMode)i;
    if (i != PINO_SQLITE_MODE_CREATE) opts.journal = PINO_SQLITE_JOURNAL_KEEP;
    if (i == PINO_SQLITE_MODE_READ_ONLY) {
      opts.busy_timeout_ms = 0;
      opts.max_rows = 1;
      opts.max_bytes = 1024;
    } else if (i == PINO_SQLITE_MODE_READ_WRITE) {
      opts.busy_timeout_ms = 60000;
      opts.max_rows = 1000000;
      opts.max_bytes = 268435456;
    }
    const char* path = i == PINO_SQLITE_MODE_MEMORY ? ":memory:" : "long_utf8_\xc3\xb1_database_path.db";
    sql_open_reset(path);
    PinoString name = pino_str_from_bytes(path, (int64_t)strlen(path));
    PinoSQLiteDB* db = NULL;
    PinoSQLiteStatus s = pino_sqlite_open(name, opts, &db);
    CHECK(s.kind == PINO_SQLITE_OK && !pino_sqlite_db_is_closed(db));
    pino_sqlite_status_drop(&s);
    pino_str_release(name);
    CHECK(sql_open_fake.flags == flags[i] && sql_open_fake.timeout == opts.busy_timeout_ms);
    CHECK(sql_open_fake.calls == (opts.journal == PINO_SQLITE_JOURNAL_WAL ? SQL_CALL_SYNC : SQL_CALL_SCHEMA));
    CHECK(db && db->opts.max_rows == opts.max_rows && db->opts.max_bytes == opts.max_bytes);
    pino_sqlite_db_retain(db);
    pino_sqlite_db_release(db);
    CHECK(!sql_open_fake.closes);
    pino_sqlite_db_release(db);
    CHECK(sql_open_fake.closes == 1);
  }
}

static void sql_open_failures(void) {
  PinoSQLiteOptions opts = pino_sqlite_default_options();
  PinoSQLiteDB* db = NULL;
  for (int i = SQL_CALL_OPEN; i <= SQL_CALL_SYNC; i++) {
    sql_open_reset("disk.db");
    sql_open_fake.fail_at = i;
    PinoSQLiteStatus s = pino_sqlite_open(LIT("disk.db"), opts, &db);
    CHECK(!db && sql_open_fake.closes == 1 && sql_open_fake.calls == i);
    CHECK(s.kind == PINO_SQLITE_ERR_OPEN && s.code == 14 && s.extended == 526);
    CHECK(str_is(s.message, "Simulated database engine failure.") && str_is(s.cleanup, ""));
    pino_sqlite_status_drop(&s);
  }
  sql_open_reset("disk.db");
  sql_open_fake.fail_at = SQL_CALL_OPEN;
  sql_open_fake.null_handle = true;
  PinoSQLiteStatus s = pino_sqlite_open(LIT("disk.db"), opts, &db);
  CHECK(!db && !sql_open_fake.closes && s.kind == PINO_SQLITE_ERR_OPEN);
  CHECK(s.code == 14 && s.extended == 14);
  pino_sqlite_status_drop(&s);

  sql_open_reset("disk.db");
  sql_open_fake.fail_at = SQL_CALL_SCHEMA;
  sql_open_fake.reject_close = true;
  s = pino_sqlite_open(LIT("disk.db"), opts, &db);
  CHECK(!db && sql_open_fake.closes == 1 && s.kind == PINO_SQLITE_ERR_OPEN);
  CHECK(str_is(s.message, "Simulated database engine failure."));
  CHECK(str_is(s.cleanup, "Could not close the database."));
  pino_sqlite_status_drop(&s);

  const char* modes[] = {"delete", "memory", "walx", "", NULL, "wal", "wal"};
  for (int i = 0; i < 7; i++) {
    sql_open_reset("disk.db");
    sql_open_fake.journal = modes[i];
    if (i == 5) sql_open_fake.rows = 0;
    if (i == 6) sql_open_fake.rows = 2;
    s = pino_sqlite_open(LIT("disk.db"), opts, &db);
    CHECK(!db && sql_open_fake.closes == 1 && sql_open_fake.calls == SQL_CALL_WAL);
    sql_check_error(&s, PINO_SQLITE_ERR_OPEN, "Could not enable WAL journal mode.");
  }
}

static void sql_open_lifetime(void) {
  PinoSQLiteDB* db = NULL;
  sql_open_reset("disk.db");
  PinoSQLiteStatus s = pino_sqlite_open(LIT("disk.db"), pino_sqlite_default_options(), &db);
  CHECK(db && s.kind == PINO_SQLITE_OK);
  pino_sqlite_status_drop(&s);
  if (!db) return;
  CHECK(db->rc == 1 && !db->live_stmts && !db->scope_depth);
  PinoSQLiteDB* alias = db;
  pino_sqlite_db_retain(alias);
  db->live_stmts = 1;
  s = pino_sqlite_close(alias);
  CHECK(s.kind == PINO_SQLITE_ERR_BUSY && !pino_sqlite_db_is_closed(db));
  pino_sqlite_status_drop(&s);
  db->live_stmts = 0;
  db->scope_depth = 1;
  s = pino_sqlite_close(db);
  CHECK(s.kind == PINO_SQLITE_ERR_SCOPE && !pino_sqlite_db_is_closed(alias));
  pino_sqlite_status_drop(&s);
  CHECK(!sql_open_fake.closes);
  db->scope_depth = 0;
  sql_open_fake.reject_close = true;
  s = pino_sqlite_close(alias);
  CHECK(s.kind == PINO_SQLITE_ERR_ENGINE && !pino_sqlite_db_is_closed(db));
  pino_sqlite_status_drop(&s);
  sql_open_fake.reject_close = false;
  s = pino_sqlite_close(db);
  CHECK(s.kind == PINO_SQLITE_OK && pino_sqlite_db_is_closed(alias));
  pino_sqlite_status_drop(&s);
  pino_sqlite_db_release(db);
  s = pino_sqlite_close(alias);
  CHECK(s.kind == PINO_SQLITE_OK && pino_sqlite_db_is_closed(alias));
  pino_sqlite_status_drop(&s);
  pino_sqlite_db_release(alias);
  CHECK(sql_open_fake.closes == 2);
}

static void test_sqlite_open(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoSQLiteOptions opts = pino_sqlite_default_options();
  CHECK(opts.mode == PINO_SQLITE_MODE_CREATE && opts.journal == PINO_SQLITE_JOURNAL_WAL);
  CHECK(opts.busy_timeout_ms == 5000 && opts.max_rows == 10000 && opts.max_bytes == 16777216);
  PinoSQLiteApi api = sql_fake_api;
  api.open_v2 = sql_open_raw;
  api.close_v2 = sql_open_close;
  api.extended_result_codes = sql_open_extended;
  api.busy_timeout = sql_open_timeout;
  api.exec = sql_open_exec;
  api.errcode = sql_open_code;
  api.extended_errcode = sql_open_xcode;
  api.errmsg = sql_open_message;
  pino_sqlite_provider_set_test_override(&api);
  sql_invalid_options();
  sql_open_modes();
  sql_open_failures();
  sql_open_lifetime();
  pino_sqlite_provider_set_test_override(NULL);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
