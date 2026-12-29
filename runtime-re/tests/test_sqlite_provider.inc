/* Offline ABI fixture. Give every slot a type-correct function, including
 * those the provider must only check for presence. */
static int sql_fake_version(void) { return 3051003; }
static int sql_fake_old(void) { return 3051002; }
static int sql_fake_threads(void) { return 1; }
static int sql_fake_unsafe(void) { return 0; }
static const char* sql_fake_id(void) { return "test"; }
static int sql_fake_option(const char* name) { return !strcmp(name, "OMIT_LOAD_EXTENSION"); }
static int sql_fake_open(const char* path, struct sqlite3** db, int flags, const char* vfs) {
  (void)path; (void)db; (void)flags; (void)vfs; return 0;
}
static int sql_fake_db(struct sqlite3* db) { (void)db; return 0; }
static int sql_fake_setting(struct sqlite3* db, int n) { (void)db; (void)n; return 0; }
static const char* sql_fake_msg(struct sqlite3* db) { (void)db; return ""; }
static int sql_fake_exec(struct sqlite3* db, const char* sql, PinoSQLiteCallback cb, void* p, char** msg) {
  (void)db; (void)sql; (void)cb; (void)p; (void)msg; return 0;
}
static void sql_fake_free(void* p) { (void)p; }
static int sql_fake_prepare(struct sqlite3* db, const char* sql, int n, unsigned flags,
                            struct sqlite3_stmt** stmt, const char** tail) {
  (void)db; (void)sql; (void)n; (void)flags; (void)stmt; (void)tail; return 0;
}
static int sql_fake_stmt(struct sqlite3_stmt* stmt) { (void)stmt; return 0; }
static int sql_fake_index(struct sqlite3_stmt* stmt, int i) { (void)stmt; return i; }
static int sql_fake_int(struct sqlite3_stmt* stmt, int i, long long v) {
  (void)stmt; (void)i; return v == 0x100000001LL;
}
static int sql_fake_double(struct sqlite3_stmt* stmt, int i, double v) {
  (void)stmt; (void)i; (void)v; return 0;
}
static int sql_fake_blob(struct sqlite3_stmt* stmt, int i, const void* p, int n, PinoSQLiteDestructor d) {
  (void)stmt; (void)i; (void)p; (void)n; (void)d; return 0;
}
static int sql_fake_text(struct sqlite3_stmt* stmt, int i, const char* p, int n, PinoSQLiteDestructor d) {
  return sql_fake_blob(stmt, i, p, n, d);
}
static const char* sql_fake_name(struct sqlite3_stmt* stmt, int i) { (void)stmt; (void)i; return ""; }
static long long sql_fake_i64(struct sqlite3_stmt* stmt, int i) { (void)stmt; (void)i; return 0x100000001LL; }
static double sql_fake_f64(struct sqlite3_stmt* stmt, int i) { (void)stmt; (void)i; return 0.0; }
static const unsigned char* sql_fake_chars(struct sqlite3_stmt* stmt, int i) {
  (void)stmt; (void)i; return NULL;
}
static const void* sql_fake_bytes(struct sqlite3_stmt* stmt, int i) { return sql_fake_chars(stmt, i); }
static long long sql_fake_count(struct sqlite3* db) { (void)db; return 0; }
static int sql_fake_auth(struct sqlite3* db, PinoSQLiteAuthorizer auth, void* p) {
  (void)db; (void)auth; (void)p; return 0;
}
static int sql_fake_limit(struct sqlite3* db, int what, int n) { (void)db; (void)what; return n; }

static const PinoSQLiteApi sql_fake_api = {
  .libversion_number = sql_fake_version, .sourceid = sql_fake_id, .threadsafe = sql_fake_threads,
  .compileoption_used = sql_fake_option, .open_v2 = sql_fake_open, .close_v2 = sql_fake_db,
  .extended_result_codes = sql_fake_setting, .errcode = sql_fake_db, .extended_errcode = sql_fake_db,
  .errmsg = sql_fake_msg, .busy_timeout = sql_fake_setting, .exec = sql_fake_exec, .free = sql_fake_free,
  .prepare_v3 = sql_fake_prepare, .finalize = sql_fake_stmt, .reset = sql_fake_stmt,
  .clear_bindings = sql_fake_stmt, .bind_parameter_count = sql_fake_stmt, .bind_null = sql_fake_index,
  .bind_int64 = sql_fake_int, .bind_double = sql_fake_double, .bind_text = sql_fake_text,
  .bind_blob = sql_fake_blob, .step = sql_fake_stmt, .column_count = sql_fake_stmt,
  .column_type = sql_fake_index, .column_name = sql_fake_name, .column_int64 = sql_fake_i64,
  .column_double = sql_fake_f64, .column_text = sql_fake_chars, .column_blob = sql_fake_bytes,
  .column_bytes = sql_fake_index, .changes64 = sql_fake_count, .last_insert_rowid = sql_fake_count,
  .get_autocommit = sql_fake_db, .set_authorizer = sql_fake_auth, .limit = sql_fake_limit
};

static void sql_check_error(PinoSQLiteStatus* err, PinoSQLiteErrorKind kind, const char* msg) {
  CHECK(err->kind == kind);
  CHECK(err->code == 0 && err->extended == 0);
  CHECK(str_is(err->message, msg));
  CHECK(str_is(err->cleanup, ""));
  pino_sqlite_status_drop(err);
  CHECK(err->kind == PINO_SQLITE_OK && str_is(err->message, ""));
}

static void sql_check_broken(const PinoSQLiteApi* broken, const char* msg) {
  PinoSQLiteStatus err;
  const PinoSQLiteApi* api = &sql_fake_api;
  pino_sqlite_provider_set_test_override(broken);
  CHECK(!pino_sqlite_provider_get(&api, &err));
  CHECK(api == NULL);
  sql_check_error(&err, PINO_SQLITE_ERR_ENGINE, msg);
  CHECK(!pino_sqlite_provider_init(NULL, NULL));
  pino_sqlite_provider_set_test_override(NULL);
}

#if defined(_WIN32) && !defined(PINO_SQLITE_STATIC)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifndef CP_UTF8
#define CP_UTF8 65001
WINBASEAPI int WINAPI WideCharToMultiByte(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
#endif

static void sql_check_loader(void) {
  const char* missing = "This Pino installation has no SQLite engine for this target.";
  PinoSQLiteStatus err;
  /* A file cannot have a child. Loading the executable itself instead gives
   * a real PE image without SQLite exports, independent of installed DLLs. */
  PinoString exe = pino_executable_path();
  PinoString absent = pino_str_concat(exe, LIT("\\absent.dll"));
  CHECK(!pino_sqlite_provider_init_n(pino_str_data(&absent), (size_t)pino_str_len(&absent), &err));
  sql_check_error(&err, PINO_SQLITE_ERR_ENGINE, missing);
  CHECK(!pino_sqlite_provider_init_n(pino_str_data(&exe), (size_t)pino_str_len(&exe), &err));
  sql_check_error(&err, PINO_SQLITE_ERR_ENGINE, "The SQLite engine is missing sqlite3_libversion_number.");
  pino_str_release(absent);
  pino_str_release(exe);

  /* A fresh, empty file is not a PE image. Keep it read-only to other
   * processes until the loader returns, then verify the file can be deleted. */
  WCHAR file[MAX_PATH];
  DWORD n = GetTempPathW(MAX_PATH, file);
  CHECK(n > 0 && n < MAX_PATH - 32);
  if (!n || n >= MAX_PATH - 32) return;
  char suffix[32];
  snprintf(suffix, sizeof suffix, "pino_sqlite_%d.dll", _getpid());
  for (size_t i = 0; i <= strlen(suffix); i++) file[n + i] = (WCHAR)suffix[i];
  HANDLE handle = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, CREATE_NEW, 0, NULL);
  CHECK(handle != INVALID_HANDLE_VALUE);
  if (handle != INVALID_HANDLE_VALUE) {
    char path[MAX_PATH * 3];
    int size = WideCharToMultiByte(CP_UTF8, 0, file, -1, path, sizeof path, NULL, NULL);
    CHECK(size > 0);
    if (size > 0) {
      CHECK(!pino_sqlite_provider_init(path, &err));
      sql_check_error(&err, PINO_SQLITE_ERR_ENGINE, missing);
    }
    CHECK(CloseHandle(handle));
    CHECK(DeleteFileW(file));
  }
}
#endif

static void test_sqlite_provider(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoSQLiteStatus err = pino_sqlite_status_ok();
  CHECK(err.kind == PINO_SQLITE_OK && str_is(err.message, "") && str_is(err.cleanup, ""));
  err.cleanup = pino_str_from_bytes("owned cleanup diagnostic", 24);
  pino_sqlite_status_drop(&err);
  pino_sqlite_status_drop(&err);
  CHECK(str_is(err.cleanup, ""));
  CHECK(!pino_sqlite_provider_get(NULL, &err));
  CHECK(err.kind == PINO_SQLITE_ERR_INVALID);
  pino_sqlite_status_drop(&err);

  const char* bad[] = {"", "sqlite3.dll", ".\\sqlite3.dll", "C:sqlite.dll", "\\sqlite.dll",
                       "C:\\..\\sqlite.dll", "C:\\dir\\", "\\\\server\\dir\\sqlite.dll",
                       "C:\\dir\\file:stream", "C:\\bad\xff.dll"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    CHECK(!pino_sqlite_provider_init(bad[i], &err));
    CHECK(err.kind == PINO_SQLITE_ERR_INVALID);
    pino_sqlite_status_drop(&err);
  }
  static const char embedded[] = "C:\\engine.dll\0suffix";
  CHECK(!pino_sqlite_provider_init_n(embedded, sizeof embedded - 1, &err));
  CHECK(err.kind == PINO_SQLITE_ERR_INVALID);
  pino_sqlite_status_drop(&err);
#if defined(_WIN32) && !defined(PINO_SQLITE_STATIC)
  sql_check_loader();
#elif !defined(PINO_SQLITE_STATIC)
  CHECK(!pino_sqlite_provider_init(NULL, &err));
  sql_check_error(&err, PINO_SQLITE_ERR_ENGINE, "This Pino installation has no SQLite engine for this target.");
#endif

  PinoSQLiteApi broken = sql_fake_api;
#define PINO_SQLITE_OMIT(result, name, args) do { \
    broken.name = NULL; \
    sql_check_broken(&broken, "The SQLite engine is missing sqlite3_" #name "."); \
    broken.name = sql_fake_api.name; \
  } while (0);
  PINO_SQLITE_EXPORTS(PINO_SQLITE_OMIT)
#undef PINO_SQLITE_OMIT
  broken.libversion_number = sql_fake_old;
  sql_check_broken(&broken, "SQLite 3.51.3 or later is required.");
  broken = sql_fake_api;
  broken.threadsafe = sql_fake_unsafe;
  sql_check_broken(&broken, "SQLite must support threads.");

  const PinoSQLiteApi* api = NULL;
  pino_sqlite_provider_set_test_override(&sql_fake_api);
  CHECK(pino_sqlite_provider_init(NULL, &err));
  CHECK(err.kind == PINO_SQLITE_OK);
  pino_sqlite_status_drop(&err);
  CHECK(pino_sqlite_provider_get(&api, &err));
  CHECK(api == &sql_fake_api && err.kind == PINO_SQLITE_OK);
  if (api) {
    CHECK(api->libversion_number() == 3051003 && api->threadsafe());
    CHECK(api->bind_int64(NULL, 1, api->column_int64(NULL, 0)) == 1);
  }
  pino_sqlite_status_drop(&err);
  pino_sqlite_provider_set_test_override(NULL);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
