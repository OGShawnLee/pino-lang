/* Byte encodings and one-shot SHA-256. All inputs are borrowed. */
#ifndef PINO_ENCODING_H
#define PINO_ENCODING_H
#include "pino_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Encoders return owned strings. Decoders return owned bytes or a Gremlin
 * diagnostic. See PinoBytesResult for release and empty-input conventions. */
PinoString pino_base64_encode(const uint8_t* data, int64_t len);
PinoBytesResult pino_base64_decode(PinoString s);
PinoString pino_hex_encode(const uint8_t* data, int64_t len);
PinoBytesResult pino_hex_decode(PinoString s);
PinoString pino_sha256_bytes(const uint8_t* data, int64_t len);
PinoString pino_sha256_str(PinoString s);

#ifdef __cplusplus
}
#endif
#endif
