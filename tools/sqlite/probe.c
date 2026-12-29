/* Run in an empty scratch directory beside the private DLL. */
#include <stdio.h>
#include <string.h>
#include "sqlite3.h"

#if defined(PROBE_WIN32_DLL) && !defined(PROBE_STATIC)
#include <windows.h>
#define API(name) api_##name
#define FUNCTIONS(X) \
    X(libversion_number) X(sourceid) X(threadsafe) X(compileoption_used) \
    X(open_v2) X(close) X(prepare_v2) X(bind_int64) X(step) X(column_text) \
    X(finalize) X(config) X(memory_used) X(shutdown)
#define DECLARE(name) static __typeof__(&sqlite3_##name) API(name);
FUNCTIONS(DECLARE)

static HMODULE load_engine(void)
{
    WCHAR path[32768];
    const WCHAR file[] = L"pino_sqlite3.dll";
    DWORD n = GetModuleFileNameW(NULL, path, 32768);
    FARPROC proc;
    HMODULE dll;
    if (!n || n >= 32768) return NULL;
    while (n && path[n-1] != L'\\') --n;
    if (!n || n + sizeof file / sizeof *file > 32768) return NULL;
    memcpy(path + n, file, sizeof file);
    dll = LoadLibraryExW(path, NULL, 0x00000800 /* LOAD_LIBRARY_SEARCH_SYSTEM32 */);
    if (!dll) return NULL;
#define LOAD(name) do { \
        proc = GetProcAddress(dll, "sqlite3_" #name); \
        if (!proc) { \
            fprintf(stderr, "Missing sqlite3_" #name "\n"); \
            FreeLibrary(dll); \
            return NULL; \
        } \
        memcpy(&API(name), &proc, sizeof proc); \
    } while (0);
    FUNCTIONS(LOAD)
    return dll;
}
#elif defined(PROBE_STATIC) && !defined(PROBE_WIN32_DLL)
#define API(name) sqlite3_##name
#else
#error Select exactly one SQLite probe mode
#endif

static int statement(sqlite3 *db, const char *sql, int bind, const char *expected)
{
    sqlite3_stmt *stmt = NULL;
    int ok = API(prepare_v2)(db, sql, -1, &stmt, NULL) == SQLITE_OK;
    if (ok && bind)
        ok = API(bind_int64)(stmt, 1, 4294967297LL) == SQLITE_OK;
    if (ok && expected) {
        const unsigned char *value = NULL;
        if (API(step)(stmt) == SQLITE_ROW) value = API(column_text)(stmt, 0);
        ok = value && strcmp((const char *)value, expected) == 0;
    }
    if (ok) ok = API(step)(stmt) == SQLITE_DONE;
    if (API(finalize)(stmt) != SQLITE_OK) ok = 0;
    if (!ok) fprintf(stderr, "SQLite probe failed at %s\n", sql);
    return ok;
}

static int database(int create)
{
    sqlite3 *db = NULL;
    const char path[] = "pino-\xc3\xb1-\xe6\xb0\xb4.db";
    int flags = SQLITE_OPEN_READWRITE | (create ? SQLITE_OPEN_CREATE : 0);
    int ok = API(open_v2)(path, &db, flags, NULL) == SQLITE_OK;
    if (!ok) fprintf(stderr, "SQLite UTF-8 open failed\n");
    if (ok) ok = statement(db, "PRAGMA foreign_keys", 0, "1");
    if (ok && create) {
        ok = statement(db, "PRAGMA journal_mode=WAL", 0, "wal")
          && statement(db, "CREATE TABLE probe(n INTEGER)", 0, NULL)
          && statement(db, "INSERT INTO probe VALUES(?)", 1, NULL);
    }
    if (ok) ok = statement(db, "PRAGMA journal_mode", 0, "wal")
              && statement(db, "SELECT n FROM probe WHERE n=?", 1, "4294967297");
    if (API(close)(db) != SQLITE_OK) ok = 0;
    return ok;
}

int main(void)
{
    const char *id;
    int ok;
#ifdef PROBE_WIN32_DLL
    HMODULE dll = load_engine();
    if (!dll) {
        fprintf(stderr, "Cannot load private SQLite DLL\n");
        return 1;
    }
#endif
    id = API(sourceid)();
    ok = API(libversion_number)() >= 3051003
      && API(libversion_number)() == SQLITE_VERSION_NUMBER
      && id && strcmp(id, SQLITE_SOURCE_ID) == 0
      && API(threadsafe)() == 1
      && API(compileoption_used)("OMIT_LOAD_EXTENSION")
      && API(compileoption_used)("DQS=0")
      && API(compileoption_used)("DEFAULT_FOREIGN_KEYS")
      && API(compileoption_used)("DEFAULT_MEMSTATUS=0")
      && API(compileoption_used)("MAX_EXPR_DEPTH=1000");
    if (!ok) fprintf(stderr, "SQLite identity or compile options mismatch\n");
    /* Enable allocation accounting for this process only, before initialization. */
    if (ok) ok = API(config)(SQLITE_CONFIG_MEMSTATUS, 1) == SQLITE_OK;
    if (ok) ok = database(1) && database(0);
    if (API(shutdown)() != SQLITE_OK || API(memory_used)() != 0) ok = 0;
#ifdef PROBE_WIN32_DLL
    if (!FreeLibrary(dll)) ok = 0;
#endif
    if (!ok) {
        fprintf(stderr, "SQLite probe failed\n");
        return 1;
    }
    puts("SQLite " SQLITE_VERSION " UTF-8 WAL reopen passed");
    return 0;
}
