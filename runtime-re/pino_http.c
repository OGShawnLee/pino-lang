/*
 * pino_http.c - bounded HTTP/1.1 exchanges (D-197, D-202).
 *
 * Thin hub compiling the internal HTTP subsystem under runtime-re/http/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 */
#if defined(PINO_THREADS) && !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pino_http.h"
#ifdef PINO_TLS
#include "pino_tls.h"
#endif

#include <stdio.h>
#include <string.h>

#ifdef PINO_THREADS
#include "pino_threads.h"
#include <signal.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#if defined(PINO_TEST_ENCODING) || defined(PINO_HTTP_UUID)
#include "pino_encoding.h"
#endif
#endif
#endif

#define LINE_LIMIT 8192
#define HEADER_LIMIT 32768
#define BODY_LIMIT 1048576
#define INVALID_REQUEST "Invalid HTTP request."
#define INVALID_RESPONSE "Invalid HTTP response."
#define FAIL(s) ((PinoNetResult){PINO_IOERR_GREMLIN, PINO_STR_LIT(s)})
#define OK ((PinoNetResult){0, PINO_STR_EMPTY})

#include "http/http_wire.inc"
#include "http/http_client.inc"
#include "http/http_pool.inc"

#undef LINE_LIMIT
#undef HEADER_LIMIT
#undef BODY_LIMIT
#undef INVALID_REQUEST
#undef INVALID_RESPONSE
#undef FAIL
#undef OK
