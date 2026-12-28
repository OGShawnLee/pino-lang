/*
 * pino_tls.c - opt-in TLS 1.2/1.3 client over PinoTcpStream (-DPINO_TLS).
 *
 * Thin hub compiling runtime-re/tls/tls_win32.inc (dynamic SChannel via secur32.dll)
 * or runtime-re/tls/tls_posix.inc (OpenSSL memory BIO pair) as a single C99 TU.
 */
#include "pino_tls.h"

#ifndef PINO_TLS
typedef int pino_tls_disabled_tu_;
#else

#include <stdio.h>
#include <stdlib.h>

#define TLS_MAX_IO 1048576
#define TLS_WIRE_CHUNK 16384
#define TLS_CLOSED_MSG "The TLS connection is closed."

static PinoNetResult tls_ok(void) {
  return (PinoNetResult){0, PINO_STR_EMPTY};
}

static PinoNetResult tls_fail(const char* msg) {
  return (PinoNetResult){PINO_IOERR_GREMLIN, pino_str_from_bytes(msg, (int64_t)strlen(msg))};
}

static PinoNetReadResult tls_read_fail(const char* msg) {
  PinoNetResult e = tls_fail(msg);
  return (PinoNetReadResult){e.err_kind, e.err_msg, NULL, 0};
}

static PinoTlsStreamResult tls_stream_fail(const char* msg) {
  PinoNetResult e = tls_fail(msg);
  return (PinoTlsStreamResult){e.err_kind, e.err_msg, NULL};
}

static int64_t tls_deadline(void) {
  int64_t now = pino_net_now_ms();
  return (now > 0 && PINO_NET_TIMEOUT_MS > INT64_MAX - now) ? INT64_MAX : now + PINO_NET_TIMEOUT_MS;
}

static bool tls_validate_server_name(PinoString server_name, char out[256]) {
  int64_t n = pino_str_len(&server_name);
  if (n < 1 || n > 255) return false;
  const char* p = pino_str_data(&server_name);
  if (memchr(p, '\0', (size_t)n) != NULL) return false;
  memcpy(out, p, (size_t)n);
  out[n] = '\0';
  return true;
}

typedef struct TlsBuf {
  uint8_t* data;
  size_t len;
  size_t cap;
} TlsBuf;

static void tls_buf_free(TlsBuf* b) {
  if (b->data != NULL) {
    pino_dealloc(pino_cur_alloc, b->data, b->cap);
    b->data = NULL;
  }
  b->len = 0;
  b->cap = 0;
}

static void tls_buf_reserve(TlsBuf* b, size_t need) {
  if (need <= b->cap) return;
  size_t next = b->cap ? b->cap : 4096u;
  while (next < need) {
    if (next > SIZE_MAX / 2u) {
      next = need;
      break;
    }
    next *= 2u;
  }
  if (b->data == NULL) {
    b->data = (uint8_t*)PINO_ALLOC(pino_cur_alloc, next, "TLS buffer");
  } else {
    b->data = (uint8_t*)PINO_REALLOC(pino_cur_alloc, b->data, b->cap, next, "TLS buffer");
  }
  b->cap = next;
}

static void tls_buf_append(TlsBuf* b, const uint8_t* src, size_t n) {
  if (!n) return;
  tls_buf_reserve(b, b->len + n);
  memcpy(b->data + b->len, src, n);
  b->len += n;
}

static void tls_buf_consume(TlsBuf* b, size_t n) {
  if (n >= b->len) {
    b->len = 0;
    return;
  }
  memmove(b->data, b->data + n, b->len - n);
  b->len -= n;
}

#ifdef _WIN32
#include "tls/tls_win32.inc"
#else
#include "tls/tls_posix.inc"
#endif

static PinoTlsStreamResult tls_start(PinoTcpStream* tcp, PinoString server_name, bool own_on_fail) {
  char host[256];
  if (tcp == NULL || !tls_validate_server_name(server_name, host)) {
    if (own_on_fail && tcp != NULL) {
      pino_tcp_stream_close(tcp);
      pino_tcp_stream_release(tcp);
    }
    return tls_stream_fail(tcp == NULL ? TLS_CLOSED_MSG : "Invalid TLS server name.");
  }
  PinoTlsStream* s = (PinoTlsStream*)PINO_RC_ALLOC(pino_cur_alloc, sizeof *s, 0, 0, "TLS stream");
  memset(((uint8_t*)s) + sizeof(PinoRcHeader), 0, sizeof *s - sizeof(PinoRcHeader));
  s->tcp = own_on_fail ? tcp : pino_tcp_stream_retain(tcp);
  PinoNetResult r = tls_backend_open(s, host, tls_deadline());
  if (r.err_kind != 0) {
    PinoTcpStream* held = s->tcp;
    s->tcp = NULL;
    tls_backend_close(s, false);
    if (own_on_fail) pino_tcp_stream_close(held);
    pino_tcp_stream_release(held);
    pino_dealloc(pino_cur_alloc, s, sizeof *s);
    return (PinoTlsStreamResult){r.err_kind, r.err_msg, NULL};
  }
  return (PinoTlsStreamResult){0, PINO_STR_EMPTY, s};
}

PinoTlsStreamResult pino_tls_connect(PinoString addr, PinoString server_name) {
  PinoTcpStreamResult conn = pino_net_connect(addr);
  if (conn.err_kind != 0) {
    return (PinoTlsStreamResult){conn.err_kind, conn.err_msg, NULL};
  }
  return tls_start(conn.value, server_name, true);
}

PinoTlsStreamResult pino_tls_upgrade_tcp(PinoTcpStream* stream, PinoString server_name) {
  return tls_start(stream, server_name, false);
}

PinoNetResult pino_tls_stream_receive(PinoTlsStream* stream, uint8_t* data, size_t cap,
                                      int64_t deadline_ms, size_t* count) {
  if (!count) return tls_fail("Invalid read buffer.");
  *count = 0;
  if (stream == NULL || stream->closed || stream->tcp == NULL) return tls_fail(TLS_CLOSED_MSG);
  if (!data || !cap || cap > TLS_MAX_IO) return tls_fail("Invalid read buffer.");
  return tls_backend_receive(stream, data, cap, deadline_ms, count);
}

PinoNetReadResult pino_tls_stream_read(PinoTlsStream* stream, int64_t max_bytes) {
  if (stream == NULL || stream->closed || stream->tcp == NULL) return tls_read_fail(TLS_CLOSED_MSG);
  if (max_bytes < 1 || max_bytes > TLS_MAX_IO) {
    return tls_read_fail("The read size must be between 1 and 1048576 bytes.");
  }
  size_t cap = (size_t)max_bytes;
  uint8_t* data = (uint8_t*)PINO_ALLOC(pino_cur_alloc, cap, "TLS read buffer");
  size_t count = 0;
  PinoNetResult r = pino_tls_stream_receive(stream, data, cap, tls_deadline(), &count);
  if (!count) {
    pino_dealloc(pino_cur_alloc, data, cap);
    return (PinoNetReadResult){r.err_kind, r.err_msg, NULL, 0};
  }
  if (count < cap) {
    data = (uint8_t*)PINO_REALLOC(pino_cur_alloc, data, cap, count, "TLS read buffer");
  }
  return (PinoNetReadResult){0, PINO_STR_EMPTY, data, (int64_t)count};
}

PinoReadIntoResult pino_tls_stream_read_into(PinoTlsStream* stream, uint8_t* dst, int64_t cap) {
  if (stream == NULL || stream->closed || stream->tcp == NULL) {
    PinoNetResult e = tls_fail(TLS_CLOSED_MSG);
    return (PinoReadIntoResult){false, 0, e.err_kind, e.err_msg};
  }
  if (!dst || cap < 1 || cap > TLS_MAX_IO) {
    PinoNetResult e = tls_fail("The read size must be between 1 and 1048576 bytes.");
    return (PinoReadIntoResult){false, 0, e.err_kind, e.err_msg};
  }
  size_t count = 0;
  PinoNetResult r = pino_tls_stream_receive(stream, dst, (size_t)cap, tls_deadline(), &count);
  if (r.err_kind != 0) return (PinoReadIntoResult){false, 0, r.err_kind, r.err_msg};
  return (PinoReadIntoResult){true, (int64_t)count, 0, PINO_STR_EMPTY};
}

PinoNetResult pino_tls_stream_write_deadline(PinoTlsStream* stream, const uint8_t* data, int64_t len,
                                             int64_t deadline_ms) {
  if (stream == NULL || stream->closed || stream->tcp == NULL) return tls_fail(TLS_CLOSED_MSG);
  if (len < 0 || (len > 0 && data == NULL)) return tls_fail("Invalid write buffer.");
  if (len == 0) return tls_ok();
  return tls_backend_write(stream, data, len, deadline_ms);
}

PinoNetResult pino_tls_stream_write(PinoTlsStream* stream, const uint8_t* data, int64_t len) {
  return pino_tls_stream_write_deadline(stream, data, len, tls_deadline());
}

void pino_tls_stream_close(PinoTlsStream* stream) {
  if (stream == NULL || stream->closed) return;
  tls_backend_close(stream, true);
  stream->closed = true;
  if (stream->tcp != NULL) {
    pino_tcp_stream_close(stream->tcp);
    pino_tcp_stream_release(stream->tcp);
    stream->tcp = NULL;
  }
}

PinoTlsStream* pino_tls_stream_retain(PinoTlsStream* stream) {
  if (stream != NULL) pino_rc_inc(&stream->hdr);
  return stream;
}

void pino_tls_stream_release(PinoTlsStream* stream) {
  if (stream != NULL && pino_rc_dec(&stream->hdr)) {
    pino_tls_stream_close(stream);
    pino_dealloc(pino_cur_alloc, stream, sizeof *stream);
  }
}

#undef TLS_MAX_IO
#undef TLS_WIRE_CHUNK
#undef TLS_CLOSED_MSG
#endif /* PINO_TLS */
