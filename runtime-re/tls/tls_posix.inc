/* POSIX OpenSSL memory-BIO backend for pino_tls.c.
 * Drives all encrypted socket I/O through PinoTcpStream so monotonic deadlines
 * and socket accounting match Win32 SChannel identically. */
#include <limits.h>
#ifdef PINO_THREADS
#include <pthread.h>
#endif
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

struct PinoTlsStream {
  PinoRcHeader hdr;
  PinoTcpStream* tcp;
  SSL* ssl;
  BIO* rbio;
  BIO* wbio;
  bool eof;
  bool closed;
};

static SSL_CTX* g_tls_shared_ctx = NULL;
static char g_tls_ctx_err[224];

static void tls_posix_record_err(const char* prefix) {
  unsigned long code = ERR_get_error();
  if (code != 0ul) {
    char detail[160];
    ERR_error_string_n(code, detail, sizeof detail);
    snprintf(g_tls_ctx_err, sizeof g_tls_ctx_err, "%s: %s", prefix, detail);
  } else {
    snprintf(g_tls_ctx_err, sizeof g_tls_ctx_err, "%s", prefix);
  }
}

static void tls_posix_init_shared_ctx(void) {
  SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
  if (ctx == NULL) {
    tls_posix_record_err("Could not create TLS context");
    return;
  }
  if (!SSL_CTX_set_default_verify_paths(ctx)) {
    tls_posix_record_err("Could not load OS TLS trust store");
    SSL_CTX_free(ctx);
    return;
  }
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
  g_tls_shared_ctx = ctx;
}

static SSL_CTX* tls_posix_get_ctx(void) {
#ifdef PINO_THREADS
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, tls_posix_init_shared_ctx);
#else
  static bool init = false;
  if (!init) {
    init = true;
    tls_posix_init_shared_ctx();
  }
#endif
  return g_tls_shared_ctx;
}

static PinoNetResult tls_ssl_fail(const char* prefix) {
  unsigned long code = ERR_get_error();
  char detail[160];
  char msg[224];
  if (code != 0ul) {
    ERR_error_string_n(code, detail, sizeof detail);
    snprintf(msg, sizeof msg, "%s: %s", prefix, detail);
    return tls_fail(msg);
  }
  return tls_fail(prefix);
}

static PinoNetResult tls_posix_flush(PinoTlsStream* s, int64_t deadline_ms) {
  uint8_t tmp[TLS_WIRE_CHUNK];
  for (;;) {
    int pending = BIO_pending(s->wbio);
    if (pending <= 0) return tls_ok();
    int n = BIO_read(s->wbio, tmp, (int)sizeof tmp);
    if (n <= 0) return tls_ok();
    PinoNetResult wr = pino_tcp_stream_write_deadline(s->tcp, tmp, (int64_t)n, deadline_ms);
    if (wr.err_kind != 0) return wr;
  }
}

static PinoNetResult tls_posix_fill(PinoTlsStream* s, int64_t deadline_ms, bool* got_eof) {
  uint8_t tmp[TLS_WIRE_CHUNK];
  size_t got = 0;
  *got_eof = false;
  PinoNetResult rr = pino_tcp_stream_receive(s->tcp, tmp, sizeof tmp, deadline_ms, &got);
  if (rr.err_kind != 0) return rr;
  if (got == 0u) {
    *got_eof = true;
    return tls_ok();
  }
  size_t off = 0;
  while (off < got) {
    int w = BIO_write(s->rbio, tmp + off, (int)(got - off));
    if (w <= 0) return tls_fail("Could not buffer TLS network data.");
    off += (size_t)w;
  }
  return tls_ok();
}

static PinoNetResult tls_backend_open(PinoTlsStream* s, const char* host, int64_t deadline_ms) {
  SSL_CTX* ctx = tls_posix_get_ctx();
  if (ctx == NULL) {
    return tls_fail(g_tls_ctx_err[0] ? g_tls_ctx_err : "Could not create TLS context");
  }
  s->ssl = SSL_new(ctx);
  if (s->ssl == NULL) return tls_ssl_fail("Could not create TLS session");
  s->rbio = BIO_new(BIO_s_mem());
  s->wbio = BIO_new(BIO_s_mem());
  if (s->rbio == NULL || s->wbio == NULL) {
    if (s->rbio != NULL) BIO_free(s->rbio);
    if (s->wbio != NULL) BIO_free(s->wbio);
    s->rbio = NULL;
    s->wbio = NULL;
    return tls_fail("Could not allocate TLS BIO buffers.");
  }
  SSL_set_bio(s->ssl, s->rbio, s->wbio);
  SSL_set_connect_state(s->ssl);
  if (!SSL_set_tlsext_host_name(s->ssl, host)) {
    return tls_ssl_fail("Could not set TLS SNI server name");
  }
  if (!SSL_set1_host(s->ssl, host)) {
    return tls_ssl_fail("Could not configure TLS hostname verification");
  }

  for (;;) {
    ERR_clear_error();
    int rc = SSL_do_handshake(s->ssl);
    PinoNetResult fr = tls_posix_flush(s, deadline_ms);
    if (fr.err_kind != 0) return fr;
    if (rc == 1) return tls_ok();
    int err = SSL_get_error(s->ssl, rc);
    if (err == SSL_ERROR_WANT_READ) {
      bool got_eof = false;
      PinoNetResult rr = tls_posix_fill(s, deadline_ms, &got_eof);
      if (rr.err_kind != 0) return rr;
      if (got_eof) return tls_fail("The TLS connection closed during handshake.");
      continue;
    }
    if (err == SSL_ERROR_WANT_WRITE) continue;
    return tls_ssl_fail("TLS handshake failed");
  }
}

static PinoNetResult tls_backend_receive(PinoTlsStream* s, uint8_t* data, size_t cap,
                                         int64_t deadline_ms, size_t* count) {
  if (s->eof) return tls_ok();
  int want = cap > (size_t)INT_MAX ? INT_MAX : (int)cap;
  for (;;) {
    ERR_clear_error();
    int rc = SSL_read(s->ssl, data, want);
    PinoNetResult fr = tls_posix_flush(s, deadline_ms);
    if (fr.err_kind != 0) return fr;
    if (rc > 0) {
      *count = (size_t)rc;
      return tls_ok();
    }
    int err = SSL_get_error(s->ssl, rc);
    if (err == SSL_ERROR_ZERO_RETURN) {
      s->eof = true;
      *count = 0u;
      return tls_ok();
    }
    if (err == SSL_ERROR_WANT_READ) {
      bool got_eof = false;
      PinoNetResult rr = tls_posix_fill(s, deadline_ms, &got_eof);
      if (rr.err_kind != 0) return rr;
      if (got_eof) {
        s->eof = true;
        *count = 0u;
        return tls_ok();
      }
      continue;
    }
    if (err == SSL_ERROR_WANT_WRITE) continue;
    return tls_ssl_fail("Could not decrypt TLS data");
  }
}

static PinoNetResult tls_backend_write(PinoTlsStream* s, const uint8_t* data, int64_t len,
                                       int64_t deadline_ms) {
  while (len > 0) {
    int chunk = len > INT_MAX ? INT_MAX : (int)len;
    ERR_clear_error();
    int rc = SSL_write(s->ssl, data, chunk);
    PinoNetResult fr = tls_posix_flush(s, deadline_ms);
    if (fr.err_kind != 0) return fr;
    if (rc > 0) {
      data += rc;
      len -= (int64_t)rc;
      continue;
    }
    int err = SSL_get_error(s->ssl, rc);
    if (err == SSL_ERROR_WANT_READ) {
      bool got_eof = false;
      PinoNetResult rr = tls_posix_fill(s, deadline_ms, &got_eof);
      if (rr.err_kind != 0) return rr;
      if (got_eof) return tls_fail("The TLS connection closed while writing.");
      continue;
    }
    if (err == SSL_ERROR_WANT_WRITE) continue;
    return tls_ssl_fail("Could not encrypt TLS data");
  }
  return tls_ok();
}

static void tls_backend_close(PinoTlsStream* s, bool notify) {
  if (notify && s->ssl != NULL && s->tcp != NULL) {
    (void)SSL_shutdown(s->ssl);
    int64_t now = pino_net_now_ms();
    PinoNetResult fr = tls_posix_flush(s, now > INT64_MAX - 1000 ? INT64_MAX : now + 1000);
    pino_str_release(fr.err_msg);
  }
  if (s->ssl != NULL) {
    SSL_free(s->ssl);
    s->ssl = NULL;
    s->rbio = NULL;
    s->wbio = NULL;
  }
}
