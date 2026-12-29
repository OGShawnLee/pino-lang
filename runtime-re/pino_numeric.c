/* Optional C99 numeric runtime. No code or data in ordinary builds. */
#ifdef PINO_NUMERIC
#include "pino_numeric.h"
#include <stddef.h>
#include <float.h>
#include <math.h>
#include <string.h>

typedef char pino_num_check_float_size[(sizeof(float) == 4) ? 1 : -1];
typedef char pino_num_check_double_size[(sizeof(double) == 8) ? 1 : -1];
typedef char pino_num_check_radix[(FLT_RADIX == 2) ? 1 : -1];
typedef char pino_num_check_float_precision[(FLT_MANT_DIG == 24) ? 1 : -1];
typedef char pino_num_check_double_precision[(DBL_MANT_DIG == 53) ? 1 : -1];

#include "numeric/convert.inc"
#include "numeric/half.inc"
#include "numeric/format.inc"
#else
typedef int pino_numeric_disabled_tu_;
#endif
