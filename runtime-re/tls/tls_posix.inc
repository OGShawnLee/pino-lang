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
  BIO* input; /* Network side of the BIO pair. SSL owns the reader. */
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
  if (!SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION)) {
    tls_posix_record_err("Could not enforce minimum TLS 1.2");
    SSL_CTX_free(ctx);
    return;
  }
  SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION);
#ifdef SSL_OP_NO_RENEGOTIATION
  SSL_CTX_set_options(ctx, SSL_OP_NO_RENEGOTIATION);
#endif
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
  g_tls_shared_ctx = ctx;
}

static SSL_CTX* tls_posix_get_ctx(char err_out[224]) {
#ifdef PINO_THREADS
  static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
  static SSL_CTX* cached = NULL;
  SSL_CTX* ctx;
#if defined(__GNUC__) || defined(__clang__)
  ctx = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
  if (ctx != NULL) return ctx;
#endif
  pthread_mutex_lock(&mu);
  if (g_tls_shared_ctx == NULL) {
    tls_posix_init_shared_ctx();
#if defined(__GNUC__) || defined(__clang__)
    if (g_tls_shared_ctx != NULL) {
      __atomic_store_n(&cached, g_tls_shared_ctx, __ATOMIC_RELEASE);
    }
#endif
  }
  ctx = g_tls_shared_ctx;
  if (ctx == NULL) memcpy(err_out, g_tls_ctx_err, sizeof g_tls_ctx_err);
  pthread_mutex_unlock(&mu);
  return ctx;
#else
  if (g_tls_shared_ctx == NULL) {
    tls_posix_init_shared_ctx();
    if (g_tls_shared_ctx == NULL) memcpy(err_out, g_tls_ctx_err, sizeof g_tls_ctx_err);
  }
  return g_tls_shared_ctx;
#endif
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
  char* ptr = NULL;
  long pending = BIO_get_mem_data(s->wbio, &ptr);
  if (pending <= 0 || ptr == NULL) return tls_ok();
  PinoNetResult wr = pino_tcp_stream_write_deadline(s->tcp, (const uint8_t*)ptr, (int64_t)pending, deadline_ms);
  (void)BIO_reset(s->wbio);
  return wr;
}

static PinoNetResult tls_posix_fill(PinoTlsStream* s, int64_t deadline_ms, bool* got_eof) {
  char* dst = NULL;
  size_t got = 0;
  *got_eof = false;
  /* Borrow contiguous space without advancing the write cursor until recv succeeds. */
  int avail = BIO_nwrite0(s->input, &dst);
  if (avail <= 0) return tls_fail("Could not buffer TLS network data.");
  PinoNetResult rr = pino_tcp_stream_receive(s->tcp, (uint8_t*)dst, (size_t)avail, deadline_ms, &got);
  if (rr.err_kind != 0) return rr;
  if (got == 0u) {
    *got_eof = true;
    return tls_ok();
  }
  if (BIO_nwrite(s->input, &dst, (int)got) != (int)got) return tls_fail("Could not buffer TLS network data.");
  return tls_ok();
}

static PinoNetResult tls_backend_open(PinoTlsStream* s, const char* host, int64_t deadline_ms) {
  char ctx_err[224];
  ctx_err[0] = '\0';
  SSL_CTX* ctx = tls_posix_get_ctx(ctx_err);
  if (ctx == NULL) {
    return tls_fail(ctx_err[0] ? ctx_err : "Could not create TLS context");
  }
  s->ssl = SSL_new(ctx);
  if (s->ssl == NULL) return tls_ssl_fail("Could not create TLS session");
  BIO* reader = NULL;
  s->wbio = BIO_new(BIO_s_mem());
  /* Only the network side writes to the pair. Outbound records use wbio. */
  if (s->wbio == NULL || BIO_new_bio_pair(&reader, 1, &s->input, TLS_WIRE_CHUNK) != 1) {
    BIO_free(s->wbio);
    s->wbio = NULL;
    return tls_fail("Could not allocate TLS BIO buffers.");
  }
  SSL_set_bio(s->ssl, reader, s->wbio);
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
        return tls_fail("Unexpected EOF before TLS close_notify.");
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
    BIO_free(s->input);
    s->ssl = NULL;
    s->input = NULL;
    s->wbio = NULL;
  }
}
