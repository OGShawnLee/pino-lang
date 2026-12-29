/* Register optional suites here to keep test_runtime.c small. */
#ifdef PINO_TEST_NUMERIC
#include "../pino_numeric.h"
#include "test_half.inc"
#include "test_numeric_format.inc"
#endif

static void test_optional_features(void) {
#ifdef PINO_TEST_NUMERIC
  test_numeric_half_and_convert();
  test_numeric_format();
#endif
}
