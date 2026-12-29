/* Private layout shared with white-box tests for statement and scope pins. */
struct PinoSQLiteDB {
  int32_t rc;
  int32_t live_stmts;
  int32_t scope_depth;
  uint64_t next_gen, scope_gens[34]; /* root, transaction, 32 savepoints */
  PinoSQLiteStmt* scoped_stmts; /* non-owning, newest first */
  bool tainted, in_wrapper_sql;
  bool saw_action, direct_write; /* classification for the current prepare */
  PinoAlloc* alloc;
  const PinoSQLiteApi* api;
  struct sqlite3* raw;
  PinoSQLiteOptions opts;
};

#ifndef PINO_SQLITE_DB_LAYOUT_ONLY

static int sqlite_authorize(void*, int, const char*, const char*, const char*, const char*);
static PinoSQLiteStatus sqlite_scope_check(PinoSQLiteDB* db, uint64_t gen);

enum {
  PINO_SQL_OPEN_READONLY = 0x00000001,
  PINO_SQL_OPEN_READWRITE = 0x00000002,
  PINO_SQL_OPEN_CREATE = 0x00000004,
  PINO_SQL_OPEN_MEMORY = 0x00000080,
  PINO_SQL_OPEN_PRIVATECACHE = 0x00040000
};

PinoSQLiteOptions pino_sqlite_default_options(void) {
  return (PinoSQLiteOptions)PINO_SQLITE_DEFAULTS;
}

static PinoSQLiteStatus sqlite_error(PinoSQLiteErrorKind kind, const char* msg) {
  PinoSQLiteStatus s = pino_sqlite_status_ok();
  s.kind = kind;
  s.message = pino_str_from_bytes(msg, (int64_t)strlen(msg));
  return s;
}

/* Copy the last error while raw is valid, before any cleanup can replace it.
 * With extended result codes enabled even errcode() may include high bits. */
static PinoSQLiteStatus sqlite_raw_error(const PinoSQLiteApi* api, struct sqlite3* raw,
                                         PinoSQLiteErrorKind kind, int rc, const char* fallback) {
  int code = raw ? api->errcode(raw) : 0;
  int extended = raw ? api->extended_errcode(raw) : 0;
  const char* msg = raw ? api->errmsg(raw) : NULL;
  PinoSQLiteStatus s = sqlite_error(kind, msg && *msg ? msg : fallback);
  s.code = (code ? code : rc) & 255;
  s.extended = extended ? extended : rc;
  return s;
}

static bool sqlite_valid_path(PinoString path, PinoSQLiteMode mode) {
  int64_t n = pino_str_len(&path);
  const char* p = pino_str_data(&path);
  if (n <= 0 || (uint64_t)n > SIZE_MAX - 1 || memchr(p, 0, (size_t)n)) return false;
  if (n >= 5 && (p[0] == 'f' || p[0] == 'F') && (p[1] == 'i' || p[1] == 'I') &&
      (p[2] == 'l' || p[2] == 'L') && (p[3] == 'e' || p[3] == 'E') && p[4] == ':') return false;
  bool memory = n == 8 && memcmp(p, ":memory:", 8) == 0;
  return memory == (mode == PINO_SQLITE_MODE_MEMORY);
}

static int sqlite_open_flags(PinoSQLiteOptions opts) {
  if (opts.busy_timeout_ms < 0 || opts.busy_timeout_ms > 60000 ||
      opts.max_rows < 1 || opts.max_rows > 1000000 ||
      opts.max_bytes < 1024 || opts.max_bytes > 268435456) return 0;
  if (opts.journal != PINO_SQLITE_JOURNAL_KEEP && opts.journal != PINO_SQLITE_JOURNAL_WAL) return 0;
  if (opts.journal == PINO_SQLITE_JOURNAL_WAL &&
      (opts.mode == PINO_SQLITE_MODE_MEMORY || opts.mode == PINO_SQLITE_MODE_READ_ONLY)) return 0;

  int flags = PINO_SQL_OPEN_PRIVATECACHE;
  switch (opts.mode) {
    case PINO_SQLITE_MODE_READ_ONLY: return flags | PINO_SQL_OPEN_READONLY;
    case PINO_SQLITE_MODE_READ_WRITE: return flags | PINO_SQL_OPEN_READWRITE;
    case PINO_SQLITE_MODE_CREATE: return flags | PINO_SQL_OPEN_READWRITE | PINO_SQL_OPEN_CREATE;
    case PINO_SQLITE_MODE_MEMORY:
      return flags | PINO_SQL_OPEN_READWRITE | PINO_SQL_OPEN_CREATE | PINO_SQL_OPEN_MEMORY;
    default: return 0;
  }
}

/* SQLite can silently fall back to a read-only file. db_readonly is outside
 * the original provider ABI. Resolve it only in the resident kit module,
 * never by filename. The offline test provider has no underlying file. */
static bool sqlite_disk_writable(const PinoSQLiteApi* api, struct sqlite3* raw) {
  sqlite_provider_lock();
  bool kit = api == sqlite_kit_api;
  sqlite_provider_unlock();
  if (!kit) return true;
#ifdef PINO_SQLITE_STATIC
  extern int sqlite3_db_readonly(struct sqlite3*, const char*);
  return sqlite3_db_readonly(raw, "main") == 0;
#elif defined(_WIN32)
  HMODULE mod;
  LPCWSTR address;
  memcpy(&address, &api->open_v2, sizeof address);
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                          GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, address, &mod)) return false;
  FARPROC proc = GetProcAddress(mod, "sqlite3_db_readonly");
  if (!proc) return false;
  int (*readonly)(struct sqlite3*, const char*);
  memcpy(&readonly, &proc, sizeof readonly);
  return readonly(raw, "main") == 0;
#else
  (void)raw;
  return false;
#endif
}

/* Accept exactly one row with one non-NULL value equal to WAL. */
static int sqlite_wal_row(void* ctx, int count, char** values, char** names) {
  (void)names;
  int* result = (int*)ctx;
  const char* v = count == 1 && values ? values[0] : NULL;
  bool wal = v && (v[0] == 'w' || v[0] == 'W') && (v[1] == 'a' || v[1] == 'A') &&
             (v[2] == 'l' || v[2] == 'L') && !v[3];
  *result = *result == 0 && wal ? 1 : -1;
  return 0;
}

static PinoSQLiteStatus sqlite_configure(const PinoSQLiteApi* api, struct sqlite3* raw,
                                         PinoSQLiteOptions opts) {
  int rc = api->extended_result_codes(raw, 1);
  if (!rc && (opts.mode == PINO_SQLITE_MODE_READ_WRITE || opts.mode == PINO_SQLITE_MODE_CREATE) &&
      !sqlite_disk_writable(api, raw))
    return sqlite_error(PINO_SQLITE_ERR_OPEN, "Could not verify that the database is writable.");
  if (!rc) rc = api->busy_timeout(raw, (int)opts.busy_timeout_ms);
  /* Use the connection's errmsg rather than requesting a second allocation
   * from sqlite3_exec. Each failure stops the sequence immediately. */
  if (!rc) rc = api->exec(raw, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);
  if (!rc) rc = api->exec(raw, "PRAGMA trusted_schema = OFF;", NULL, NULL, NULL);
  if (!rc && opts.journal == PINO_SQLITE_JOURNAL_WAL) {
    int result = 0;
    rc = api->exec(raw, "PRAGMA journal_mode = WAL;", sqlite_wal_row, &result, NULL);
    if (!rc && result != 1)
      return sqlite_error(PINO_SQLITE_ERR_OPEN, "Could not enable WAL journal mode.");
    if (!rc) rc = api->exec(raw, "PRAGMA synchronous = FULL;", NULL, NULL, NULL);
  }
  if (rc) return sqlite_raw_error(api, raw, PINO_SQLITE_ERR_OPEN, rc, "Could not configure the database.");
  return pino_sqlite_status_ok();
}

PinoSQLiteStatus pino_sqlite_open(PinoString path, PinoSQLiteOptions opts, PinoSQLiteDB** out_db) {
  if (!out_db) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected a database output.");
  *out_db = NULL;
  int flags = sqlite_open_flags(opts);
  if (!flags) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Invalid database options.");
  if (!sqlite_valid_path(path, opts.mode))
    return sqlite_error(PINO_SQLITE_ERR_INVALID, "Invalid database path.");

  const PinoSQLiteApi* api;
  PinoSQLiteStatus s;
  if (!pino_sqlite_provider_get(&api, &s)) return s;
  struct sqlite3* raw = NULL;
  PinoString cpath = pino_str_to_owned(path);
  int rc = api->open_v2(pino_str_data(&cpath), &raw, flags, NULL);
  pino_str_release(cpath);
  if (rc || !raw)
    s = sqlite_raw_error(api, raw, PINO_SQLITE_ERR_OPEN, rc, "Could not open the database.");
  else
    s = sqlite_configure(api, raw, opts);
  if (s.kind != PINO_SQLITE_OK) {
    if (raw && api->close_v2(raw) != 0)
      s.cleanup = PINO_STR_LIT("Could not close the database.");
    return s;
  }

  /* The authorizer needs a stable context for the entire connection lifetime.
   * Install it after the configuration PRAGMAs and before publishing db. */
  PinoAlloc* alloc = pino_cur_alloc;
  PinoSQLiteDB* db = (PinoSQLiteDB*)PINO_ALLOC(alloc, sizeof *db, "SQLite database");
  *db = (PinoSQLiteDB){.rc = 1, .next_gen = 1, .alloc = alloc, .api = api, .raw = raw, .opts = opts};
  rc = api->set_authorizer(raw, sqlite_authorize, db);
  if (rc) {
    s = sqlite_raw_error(api, raw, PINO_SQLITE_ERR_OPEN, rc, "Could not install the database authorizer.");
    if (api->close_v2(raw)) s.cleanup = PINO_STR_LIT("Could not close the database.");
    pino_dealloc(alloc, db, sizeof *db);
    return s;
  }
  *out_db = db;
  return s;
}

bool pino_sqlite_db_is_closed(const PinoSQLiteDB* db) {
  return !db || !db->raw;
}

PinoSQLiteStatus pino_sqlite_close(PinoSQLiteDB* db) {
  if (pino_sqlite_db_is_closed(db)) return pino_sqlite_status_ok();
  if (db->scope_depth)
    return sqlite_error(PINO_SQLITE_ERR_SCOPE, "Cannot close the database during a transaction.");
  if (db->live_stmts) return sqlite_error(PINO_SQLITE_ERR_BUSY, "The database is busy.");
  int rc = db->api->close_v2(db->raw);
  if (rc) return sqlite_raw_error(db->api, db->raw, PINO_SQLITE_ERR_ENGINE, rc,
                                  "Could not close the database.");
  db->raw = NULL;
  return pino_sqlite_status_ok();
}

void pino_sqlite_db_retain(PinoSQLiteDB* db) {
  if (!db) return;
  if (db->rc == INT32_MAX) pino_panic_cstr_at("Too many database references.", PINO_HERE);
  db->rc++;
}

void pino_sqlite_db_release(PinoSQLiteDB* db) {
  if (!db || --db->rc) return;
  if (db->raw) db->api->close_v2(db->raw);
  pino_dealloc(db->alloc, db, sizeof *db);
}

#endif /* PINO_SQLITE_DB_LAYOUT_ONLY */
