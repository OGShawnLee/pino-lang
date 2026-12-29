/*
 * pino_json.c - strict RFC 8259 / D-196 UTF-8 JSON parser and streaming writer
 * (ticket 139).
 *
 * Thin hub compiling the internal JSON subsystem under runtime-re/json/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 */
#include "pino_json.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef char pino_json_assert_f64_is_8[(sizeof(double) == 8) ? 1 : -1];

#include "json/json_number.inc"
#ifdef PINO_NUMERIC
#include "json/json_target.inc"
#endif
#include "json/json_parse.inc"
#include "json/json_write.inc"
