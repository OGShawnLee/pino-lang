/*
 * pino_alloc.c - default allocator and the -DPINO_DEBUG_RC debug mode
 * (design 056 sections 4.3 and 4.5).
 *
 * Thin hub compiling the internal allocator subsystem under runtime-re/alloc/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 */
#include "pino_rt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
#define PINO_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PINO_HAS_ASAN 1
#endif
#endif

#if !defined(PINO_DEBUG_RC) && !defined(PINO_HAS_ASAN)
#define PINO_USE_FREELIST 1
#endif

#ifdef PINO_USE_FREELIST
#define PINO_FL_CLASSES 6
#define PINO_FL_SLAB_BYTES 8192u
#define PINO_FL_HDR_BYTES 64u
#define PINO_FL_MAX_IDLE_SLABS 2u
#endif
#ifdef PINO_DEBUG_RC
#define PINO_DEBUG_QUARANTINE 256
#endif

#include "alloc/alloc_core.inc"
#include "alloc/alloc_debug.inc"
