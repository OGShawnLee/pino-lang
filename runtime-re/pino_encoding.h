/* Byte encodings, UUID v4, ISO-8601 UTC datetime, and one-shot SHA-256.
 * All inputs are borrowed. */
#ifndef PINO_ENCODING_H
#define PINO_ENCODING_H
#include "pino_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Owned string result for decoders. On ok == true release value with
 * pino_str_release (err is empty). On ok == false release err (value is empty). */
typedef struct PinoStrResult {
  bool ok;
  PinoString value;
  PinoString err;
} PinoStrResult;

/* Owned integer result for parsers. On ok == false release err with
 * pino_str_release. On ok == true err is empty. */
typedef struct PinoIntResult {
  bool ok;
  int64_t value;
  PinoString err;
} PinoIntResult;

/* Encoders return owned strings. Decoders return owned bytes or a Gremlin
 * diagnostic. See PinoBytesResult for release and empty-input conventions. */
PinoString pino_base64_encode(const uint8_t* data, int64_t len);
PinoBytesResult pino_base64_decode(PinoString s);
PinoString pino_base64url_encode(const uint8_t* data, int64_t len);
PinoStrResult pino_base64url_decode(PinoString input);
PinoString pino_hex_encode(const uint8_t* data, int64_t len);
PinoBytesResult pino_hex_decode(PinoString s);
PinoString pino_sha256_bytes(const uint8_t* data, int64_t len);
PinoString pino_sha256_str(PinoString s);
void pino_hmac_sha256_bytes(const uint8_t* key, int64_t key_len,
                            const uint8_t* msg, int64_t msg_len,
                            uint8_t out[32]);
PinoString pino_hmac_sha256_hex(PinoString key, PinoString msg);
bool pino_random_bytes(uint8_t* out, int64_t len);
bool pino_constant_time_eq(const uint8_t* a, int64_t a_len,
                           const uint8_t* b, int64_t b_len);

/* RFC 3986 percent-encoding (unreserved: A-Z a-z 0-9 - _ . ~; uppercase %XX).
 * Decode is case-insensitive and leaves '+' literal. */
PinoString pino_url_encode(PinoString text);
PinoStrResult pino_url_decode(PinoString text);

/* RFC 4122 version 4 UUID from the OS CSPRNG (36-byte lowercase ASCII). */
PinoString pino_uuid_v4(void);

/* Locale- and TZ-invariant ISO-8601 UTC datetime (years 0000..9999).
 * Format clamps outside [0000-01-01T00:00:00.000Z, 9999-12-31T23:59:59.999Z].
 * Parse accepts YYYY-MM-DDTHH:MM:SS[.f[f[f]]](Z|+HH:MM|-HH:MM). */
PinoString pino_format_iso8601(int64_t unix_ms);
PinoIntResult pino_parse_iso8601(PinoString text);

#ifdef __cplusplus
}
#endif
#endif
