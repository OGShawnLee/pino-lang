/*
 * pino_encoding.c - RFC 4648/3986/4122 encodings, SHA-256/HMAC, CSPRNG, and ISO-8601.
 *
 * Thin hub compiling the internal encoding subsystem under runtime-re/encoding/ (.inc modules)
 * as a single C99 translation unit with zero exported internal helpers.
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "pino_encoding.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

static const char enc_hex[] = "0123456789abcdef";
static const char enc_hex_upper[] = "0123456789ABCDEF";
static const char enc_base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char enc_base64url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static void enc_check(const uint8_t* data, int64_t len, int64_t limit) {
  if (len < 0 || len > limit || (uint64_t)len > SIZE_MAX || (!data && len)) {
    pino_panic_cstr_at("Invalid input size for encoding.", PINO_HERE);
  }
}

#include "encoding/enc_base_hex_url.inc"
#include "encoding/enc_crypto_time.inc"
