/* Register optional suites here to keep test_runtime.c small. */
#ifdef PINO_SQLITE
#include "../pino_sqlite.h"
#include "test_sqlite_provider.inc"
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
#endif
#ifdef PINO_TEST_NUMERIC
  test_numeric_half_and_convert();
  test_numeric_format();
#endif
#if defined(PINO_TEST_JSON) && defined(PINO_TEST_NUMERIC)
  test_json_target();
#endif
}
