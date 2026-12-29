/* Register optional suites here to keep test_runtime.c small. */
#ifdef PINO_SQLITE
#if defined(__GNUC__) && __GNUC__ == 16 && defined(PINO_STATS)
/* With the SQLite suites in this TU, GCC 16 -O3 inlines str_is into
 * test_regex and treats a nonempty string as the empty fallback buffer.
 * Keep the harness comparison out of line without disabling bounds checks. */
static bool str_is(PinoString, const char*) __attribute__((noinline));
#endif
#include "../pino_sqlite.h"
#include "test_sqlite_provider.inc"
#include "test_sqlite_open.inc"
#include "test_sqlite_stmt.inc"
#include "test_sqlite_scope.inc"
#endif
#ifdef PINO_WEBVIEW
#include "../pino_webview.h"
#include "test_webview.inc"
#include "test_webview_ipc.inc"
#endif
#ifdef PINO_TEST_NUMERIC
#include "../pino_numeric.h"
#include "test_half.inc"
#include "test_numeric_format.inc"
#endif
#if defined(PINO_TEST_JSON) && defined(PINO_TEST_NUMERIC)
#include "test_json_target.inc"
#endif

static void test_optional_features(void) {
#ifdef PINO_SQLITE
  test_sqlite_provider();
  test_sqlite_open();
  test_sqlite_stmt_all();
  test_sqlite_scope_all();
#endif
#ifdef PINO_WEBVIEW
  test_webview_all();
  test_webview_ipc_all();
#endif
#ifdef PINO_TEST_NUMERIC
  test_numeric_half_and_convert();
  test_numeric_format();
#endif
#if defined(PINO_TEST_JSON) && defined(PINO_TEST_NUMERIC)
  test_json_target();
#endif
}
