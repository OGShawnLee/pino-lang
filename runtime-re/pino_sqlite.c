/* Optional SQLite runtime. The engine is packaged separately from this hub. */
#ifdef PINO_SQLITE
#include "pino_sqlite.h"

#if defined(_WIN32) && (!defined(PINO_SQLITE_STATIC) || defined(PINO_THREADS))
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(PINO_THREADS)
#include <pthread.h>
#endif

#include "sqlite/provider.inc"
#include "sqlite/connection.inc"
#include "sqlite/statement.inc"
#include "sqlite/scope.inc"
#else
typedef int pino_sqlite_unused_t;
#endif
