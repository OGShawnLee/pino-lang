/* A successful kit resolution is immutable. Failures can be retried, and a
 * test override shadows the kit without publishing fake pointers into it. */
#define PINO_SQLITE_NO_ENGINE "This Pino installation has no SQLite engine for this target."
#define PINO_SQLITE_BAD_PATH "Expected a trusted absolute SQLite engine path."

PinoSQLiteStatus pino_sqlite_status_ok(void) {
  return (PinoSQLiteStatus){PINO_SQLITE_OK, 0, 0, PINO_STR_EMPTY, PINO_STR_EMPTY};
}

void pino_sqlite_status_drop(PinoSQLiteStatus* s) {
  if (!s) return;
  pino_str_release(s->message);
  pino_str_release(s->cleanup);
  *s = pino_sqlite_status_ok();
}

static bool sqlite_provider_error(PinoSQLiteStatus* out, PinoSQLiteErrorKind kind, const char* msg) {
  if (out) {
    *out = pino_sqlite_status_ok();
    out->kind = kind;
    out->message = pino_str_from_bytes(msg, (int64_t)strlen(msg));
  }
  return false;
}

static bool sqlite_provider_validate(const PinoSQLiteApi* api, bool kit, PinoSQLiteStatus* err) {
#define PINO_SQLITE_CHECK(result, name, args) \
  if (!api->name) return sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, \
      "The SQLite engine is missing sqlite3_" #name ".");
  PINO_SQLITE_EXPORTS(PINO_SQLITE_CHECK)
#undef PINO_SQLITE_CHECK
  if (api->libversion_number() < 3051003)
    return sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, "SQLite 3.51.3 or later is required.");
  if (!api->threadsafe())
    return sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, "SQLite must support threads.");
  if (kit && !api->compileoption_used("OMIT_LOAD_EXTENSION"))
    return sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, "SQLite must disable extension loading.");
  return true;
}

#ifdef PINO_SQLITE_STATIC
#define PINO_SQLITE_DECLARE(result, name, args) extern result sqlite3_##name args;
PINO_SQLITE_EXPORTS(PINO_SQLITE_DECLARE)
#undef PINO_SQLITE_DECLARE

static const PinoSQLiteApi sqlite_linked_api = {
#define PINO_SQLITE_BIND(result, name, args) sqlite3_##name,
  PINO_SQLITE_EXPORTS(PINO_SQLITE_BIND)
#undef PINO_SQLITE_BIND
};
#elif defined(_WIN32)
#include "win32.inc"
#endif

/* Protect publication and test registration with the same lock. The table
 * itself needs no lock once returned and contains no worker-local state. */
#ifdef PINO_THREADS
#ifdef _WIN32
static volatile long sqlite_provider_busy;
static void sqlite_provider_lock(void) {
  while (InterlockedCompareExchange(&sqlite_provider_busy, 1, 0) != 0) Sleep(0);
}
static void sqlite_provider_unlock(void) {
  InterlockedExchange(&sqlite_provider_busy, 0);
}
#else
static pthread_mutex_t sqlite_provider_mutex = PTHREAD_MUTEX_INITIALIZER;
static void sqlite_provider_lock(void) { pthread_mutex_lock(&sqlite_provider_mutex); }
static void sqlite_provider_unlock(void) { pthread_mutex_unlock(&sqlite_provider_mutex); }
#endif
#else
static void sqlite_provider_lock(void) {}
static void sqlite_provider_unlock(void) {}
#endif

static const PinoSQLiteApi* sqlite_test_api;
static const PinoSQLiteApi* sqlite_kit_api;

void pino_sqlite_provider_set_test_override(const PinoSQLiteApi* fake_api) {
  sqlite_provider_lock();
  sqlite_test_api = fake_api;
  sqlite_provider_unlock();
}

static bool sqlite_provider_resolve(const char* path, size_t len, const PinoSQLiteApi** out,
                                    PinoSQLiteStatus* err) {
  if (err) *err = pino_sqlite_status_ok();
  *out = NULL;
#if defined(_WIN32) && !defined(PINO_SQLITE_STATIC)
  bool valid_path = path ? sqlite_win_path_valid(path, len) : len == 0;
#else
  bool valid_path = !path && !len;
#endif
  if (!valid_path)
    return sqlite_provider_error(err, PINO_SQLITE_ERR_INVALID, PINO_SQLITE_BAD_PATH);

  sqlite_provider_lock();
  if (sqlite_test_api) {
    if (sqlite_provider_validate(sqlite_test_api, false, err)) *out = sqlite_test_api;
  } else {
    if (!sqlite_kit_api) {
#ifdef PINO_SQLITE_STATIC
      if (sqlite_provider_validate(&sqlite_linked_api, true, err)) sqlite_kit_api = &sqlite_linked_api;
#elif defined(_WIN32)
      sqlite_kit_api = sqlite_win_load(path, len, err);
#else
      sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, PINO_SQLITE_NO_ENGINE);
#endif
    }
    *out = sqlite_kit_api;
  }
  sqlite_provider_unlock();
  return *out != NULL;
}

bool pino_sqlite_provider_init_n(const char* path, size_t len, PinoSQLiteStatus* err_out) {
  const PinoSQLiteApi* api;
  return sqlite_provider_resolve(path, len, &api, err_out);
}

bool pino_sqlite_provider_init(const char* dll_path_opt, PinoSQLiteStatus* err_out) {
  return pino_sqlite_provider_init_n(dll_path_opt, dll_path_opt ? strlen(dll_path_opt) : 0, err_out);
}

bool pino_sqlite_provider_get(const PinoSQLiteApi** api_out, PinoSQLiteStatus* err_out) {
  if (!api_out)
    return sqlite_provider_error(err_out, PINO_SQLITE_ERR_INVALID, "Expected a SQLite API output.");
  return sqlite_provider_resolve(NULL, 0, api_out, err_out);
}

#undef PINO_SQLITE_BAD_PATH
#undef PINO_SQLITE_NO_ENGINE
