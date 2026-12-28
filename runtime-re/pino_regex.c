/*
 * pino_regex.c - Pino's linear-time regular expression engine (D-190).
 *
 * Thin hub compiling the internal regex subsystem under runtime-re/regex/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 * UTF-8 without BOM, LF line endings, plain C99.
 */
#include "pino_regex.h"
#include "pino_casefold.h"
#include "pino_rt.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "regex/re_types.inc"
#include "regex/re_parse_1.inc"
#include "regex/re_parse_2.inc"
#include "regex/re_compile.inc"
#include "regex/re_dfa.inc"
#include "regex/re_pike.inc"
#include "regex/re_api.inc"
