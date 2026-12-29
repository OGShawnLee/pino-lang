/*
 * pino_json.h - strict RFC 8259 / D-196 UTF-8 JSON parser and streaming writer
 * for runtime-re/ (ticket 139).
 *
 * Rules for this header:
 *   - UTF-8 without BOM, LF line endings (TCC 0.9.27 rejects a BOM).
 *   - Plain C99, compiling cleanly under TCC 0.9.27 and
 *     gcc -std=c99 -pedantic-errors -Wall -Wextra -Werror.
 *   - Typed callback hooks (no casts between incompatible function pointers).
 */
#ifndef PINO_JSON_H
#define PINO_JSON_H

#include "pino_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum container (array/object) nesting depth (D-196). Depth 64 succeeds; depth 65 fails. */
#define PINO_JSON_MAX_DEPTH 64

/* Normalized diagnostic messages (D-196). */
#define PINO_JSON_INVALID_ERR "Invalid JSON."
#define PINO_JSON_WRITE_PANIC "This value cannot be written as JSON."

/*
 * Typed event callbacks for pino_json_parse_bytes / pino_json_parse_str.
 * Every callback receives the caller's opaque `ctx` and returns `true` to
 * continue or `false` to abort parsing cleanly. Any NULL hook is treated as a
 * no-op that returns `true`.
 *
 * String slices passed to `on_string` and `on_object_key` are valid UTF-8
 * bytes, length-bounded (may contain embedded NUL bytes), and are only valid
 * for the duration of the callback invocation.
 */
typedef struct PinoJsonCallbacks {
  bool (*on_null)(void* ctx);
  bool (*on_bool)(void* ctx, bool value);
  bool (*on_number)(void* ctx, double value);
  bool (*on_string)(void* ctx, const char* utf8, size_t len);
  bool (*on_array_begin)(void* ctx);
  bool (*on_array_end)(void* ctx);
  bool (*on_object_begin)(void* ctx);
  bool (*on_object_key)(void* ctx, const char* utf8, size_t len);
  bool (*on_object_end)(void* ctx);
} PinoJsonCallbacks;

/*
 * Parses exactly one complete UTF-8 JSON value from `data[0..len)`.
 * Never reads past `data + len` and does not require NUL termination.
 * Uses an explicit bounded container stack (PINO_JSON_MAX_DEPTH == 64).
 * Frees all internal scratch allocations before returning on every path.
 */
bool pino_json_parse_bytes(const char* data, size_t len, const PinoJsonCallbacks* cb, void* ctx);

/* Convenience wrapper borrowing `text` via pino_str_data / pino_str_len. */
bool pino_json_parse_str(PinoString text, const PinoJsonCallbacks* cb, void* ctx);

#ifdef PINO_NUMERIC
/*
 * Parse exactly one JSON number in src[0..len). Whitespace is invalid.
 * The span need not be NUL-terminated.
 * Integer targets reject fractions and exponents. Unsigned targets also
 * reject -0. Floats round directly to the requested width (nearest, ties
 * to even), preserving signed zero. Binary16 returns its raw encoding.
 * Invalid syntax and overflow return false without changing *out.
 */
bool pino_json_parse_i32_span(const char* src, size_t len, int32_t* out);
bool pino_json_parse_u32_span(const char* src, size_t len, uint32_t* out);
bool pino_json_parse_u64_span(const char* src, size_t len, uint64_t* out);
bool pino_json_parse_f32_span(const char* src, size_t len, float* out);
bool pino_json_parse_f16_span(const char* src, size_t len, uint16_t* out);
#endif

/*
 * Streaming compact UTF-8 JSON writer.
 * Buffers short outputs (<= PINO_STR_INLINE_MAX bytes) inline with zero heap
 * allocations and grows into a PinoStrBuf sealed directly via pino_strbuf_seal
 * on finish. Call pino_json_writer_free on any error/panic path before finish.
 */
typedef struct PinoJsonWriter {
  PinoStrBuf* buf;
  size_t len;
  char inline_buf[PINO_STR_INLINE_CAP];
} PinoJsonWriter;

void pino_json_writer_init(PinoJsonWriter* w);
void pino_json_writer_free(PinoJsonWriter* w);
PinoString pino_json_writer_finish(PinoJsonWriter* w);

bool pino_json_write_null(PinoJsonWriter* w);
bool pino_json_write_bool(PinoJsonWriter* w, bool value);
/* Formats finite numbers with pino_f64_to_str; returns false on NaN / +/-Infinity. */
bool pino_json_write_number(PinoJsonWriter* w, double value);
/* Writes a quoted JSON string escaping ", \, \b, \f, \n, \r, \t, and \u00xx for 0x00..0x1F. */
bool pino_json_write_string(PinoJsonWriter* w, const char* utf8, size_t len);
bool pino_json_write_pino_str(PinoJsonWriter* w, PinoString s);
bool pino_json_write_char(PinoJsonWriter* w, char c);

static inline bool pino_json_write_array_begin(PinoJsonWriter* w) { return pino_json_write_char(w, '['); }
static inline bool pino_json_write_array_end(PinoJsonWriter* w) { return pino_json_write_char(w, ']'); }
static inline bool pino_json_write_object_begin(PinoJsonWriter* w) { return pino_json_write_char(w, '{'); }
static inline bool pino_json_write_object_end(PinoJsonWriter* w) { return pino_json_write_char(w, '}'); }
static inline bool pino_json_write_comma(PinoJsonWriter* w) { return pino_json_write_char(w, ','); }
static inline bool pino_json_write_colon(PinoJsonWriter* w) { return pino_json_write_char(w, ':'); }

#ifdef __cplusplus
}
#endif

#endif /* PINO_JSON_H */
