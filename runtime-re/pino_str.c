/*
 * pino_str.c - reference-counted, SSO-enabled UTF-8 strings (design 056 2.3, 5.9).
 *
 * Thin hub compiling the internal string subsystem under runtime-re/str/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 */
#include "pino_rt.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "str/str_core.inc"
#include "str/str_search.inc"
#include "str/str_ryu.inc"
#include "str/str_format.inc"
