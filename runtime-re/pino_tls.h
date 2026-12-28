/* Opt-in TLS 1.2/1.3 client over PinoTcpStream (-DPINO_TLS).
 * Win32 uses dynamic SChannel (secur32.dll); POSIX uses OpenSSL memory BIOs.
 * Under !PINO_TLS this header exposes no symbols and pino_tls.c is empty. */
#ifndef PINO_TLS_H
#define PINO_TLS_H

#include "pino_net.h"

#ifdef PINO_TLS
#ifdef __cplusplus
extern "C" {
#endif

typedef struct PinoTlsStream PinoTlsStream;

typedef struct PinoTlsStreamResult {
  int32_t err_kind;
  PinoString err_msg;
  PinoTlsStream* value;
} PinoTlsStreamResult;

/* Connects TCP to addr and performs a TLS handshake verifying server_name
 * (SNI + hostname + OS CA store). Closes and releases TCP on failure. */
PinoTlsStreamResult pino_tls_connect(PinoString addr, PinoString server_name);

/* StartTLS upgrade over an existing TCP stream. Retains stream on success;
 * on failure leaves the caller's reference open for cleanup. */
PinoTlsStreamResult pino_tls_upgrade_tcp(PinoTcpStream* stream, PinoString server_name);

PinoNetReadResult pino_tls_stream_read(PinoTlsStream* stream, int64_t max_bytes);
PinoReadIntoResult pino_tls_stream_read_into(PinoTlsStream* stream, uint8_t* dst, int64_t cap);
/* Matching PinoHttpRead signature. On success *count == 0 means orderly EOF. */
PinoNetResult pino_tls_stream_receive(PinoTlsStream* stream, uint8_t* data, size_t cap,
                                      int64_t deadline_ms, size_t* count);
PinoNetResult pino_tls_stream_write(PinoTlsStream* stream, const uint8_t* data, int64_t len);
PinoNetResult pino_tls_stream_write_deadline(PinoTlsStream* stream, const uint8_t* data, int64_t len,
                                             int64_t deadline_ms);
/* Best-effort close_notify, frees TLS state/buffers, closes TCP (idempotent). */
void pino_tls_stream_close(PinoTlsStream* stream);
PinoTlsStream* pino_tls_stream_retain(PinoTlsStream* stream);
void pino_tls_stream_release(PinoTlsStream* stream);

#ifdef __cplusplus
}
#endif
#endif /* PINO_TLS */
#endif /* PINO_TLS_H */
