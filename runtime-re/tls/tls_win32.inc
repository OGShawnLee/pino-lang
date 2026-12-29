/* Win32 dynamic SChannel (secur32.dll) backend for pino_tls.c.
 * Self-contained SSPI/SChannel ABI declarations compile cleanly on TCC 0.9.27
 * and GCC 16 with zero OpenSSL install and zero extra .def or link flags. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef LONG PINO_SEC_STATUS;
typedef struct PinoSecHandle {
  ULONG_PTR dwLower;
  ULONG_PTR dwUpper;
} PinoSecHandle;

typedef struct PinoSecBuffer {
  unsigned long cbBuffer;
  unsigned long BufferType;
  void* pvBuffer;
} PinoSecBuffer;

typedef struct PinoSecBufferDesc {
  unsigned long ulVersion;
  unsigned long cBuffers;
  PinoSecBuffer* pBuffers;
} PinoSecBufferDesc;

typedef struct PinoSecStreamSizes {
  unsigned long cbHeader;
  unsigned long cbTrailer;
  unsigned long cbMaximumMessage;
  unsigned long cBuffers;
  unsigned long cbBlockSize;
} PinoSecStreamSizes;

typedef struct PinoSchannelCred {
  DWORD dwVersion;
  DWORD cCreds;
  void* paCred;
  void* hRootStore;
  DWORD cMappers;
  void* aphMappers;
  DWORD cSupportedAlgs;
  void* palgSupportedAlgs;
  DWORD grbitEnabledProtocols;
  DWORD dwMinimumCipherStrength;
  DWORD dwMaximumCipherStrength;
  DWORD dwSessionLifespan;
  DWORD dwFlags;
  DWORD dwCredFormat;
} PinoSchannelCred;

#define PINO_SEC_E_OK                  ((PINO_SEC_STATUS)0x00000000L)
#define PINO_SEC_I_CONTINUE_NEEDED     ((PINO_SEC_STATUS)0x00090312L)
#define PINO_SEC_I_CONTEXT_EXPIRED     ((PINO_SEC_STATUS)0x00090317L)
#define PINO_SEC_E_INCOMPLETE_MESSAGE  ((PINO_SEC_STATUS)0x80090318L)
#define PINO_SEC_I_RENEGOTIATE         ((PINO_SEC_STATUS)0x00090321L)

#define PINO_SECBUFFER_VERSION         0u
#define PINO_SECBUFFER_EMPTY           0u
#define PINO_SECBUFFER_DATA            1u
#define PINO_SECBUFFER_TOKEN           2u
#define PINO_SECBUFFER_EXTRA           5u
#define PINO_SECBUFFER_STREAM_TRAILER  6u
#define PINO_SECBUFFER_STREAM_HEADER   7u

#define PINO_SECURITY_NATIVE_DREP      0x00000010u
#define PINO_SECPKG_CRED_OUTBOUND      0x00000002u
#define PINO_SECPKG_ATTR_STREAM_SIZES  4u

#define PINO_ISC_REQ_REPLAY_DETECT     0x00000004u
#define PINO_ISC_REQ_SEQUENCE_DETECT   0x00000008u
#define PINO_ISC_REQ_CONFIDENTIALITY   0x00000010u
#define PINO_ISC_REQ_ALLOCATE_MEMORY   0x00000100u
#define PINO_ISC_REQ_EXTENDED_ERROR    0x00004000u
#define PINO_ISC_REQ_STREAM            0x00008000u
#define PINO_ISC_FLAGS \
  (PINO_ISC_REQ_SEQUENCE_DETECT | PINO_ISC_REQ_REPLAY_DETECT | \
   PINO_ISC_REQ_CONFIDENTIALITY | PINO_ISC_REQ_ALLOCATE_MEMORY | \
   PINO_ISC_REQ_EXTENDED_ERROR | PINO_ISC_REQ_STREAM)

#define PINO_SCHANNEL_CRED_VERSION                     0x00000004u
#define PINO_SCH_CRED_NO_DEFAULT_CREDS                 0x00000010u
#define PINO_SCH_CRED_AUTO_VALIDATION                  0x00000020u
#define PINO_SCH_CRED_REVOCATION_CHECK_CHAIN_EXCL_ROOT 0x00000400u
#define PINO_SCH_CRED_IGNORE_NO_REVOCATION_CHECK       0x00000800u
#define PINO_SCH_CRED_IGNORE_REVOCATION_OFFLINE        0x00001000u
#define PINO_SP_PROT_TLS1_2_CLIENT                     0x00000800u
#define PINO_SP_PROT_TLS1_3_CLIENT                     0x00002000u
#define PINO_SCHANNEL_SHUTDOWN                         1u
#ifndef PINO_LOAD_LIBRARY_SEARCH_SYSTEM32
#define PINO_LOAD_LIBRARY_SEARCH_SYSTEM32              0x00000800u
#endif

typedef PINO_SEC_STATUS (WINAPI *PinoAcquireCredFn)(
    char*, char*, unsigned long, void*, void*, void*, void*, PinoSecHandle*, LARGE_INTEGER*);
typedef PINO_SEC_STATUS (WINAPI *PinoInitSecCtxFn)(
    PinoSecHandle*, PinoSecHandle*, char*, unsigned long, unsigned long, unsigned long,
    PinoSecBufferDesc*, unsigned long, PinoSecHandle*, PinoSecBufferDesc*, unsigned long*, LARGE_INTEGER*);
typedef PINO_SEC_STATUS (WINAPI *PinoEncryptMsgFn)(
    PinoSecHandle*, unsigned long, PinoSecBufferDesc*, unsigned long);
typedef PINO_SEC_STATUS (WINAPI *PinoDecryptMsgFn)(
    PinoSecHandle*, PinoSecBufferDesc*, unsigned long, unsigned long*);
typedef PINO_SEC_STATUS (WINAPI *PinoQueryCtxAttrFn)(
    PinoSecHandle*, unsigned long, void*);
typedef PINO_SEC_STATUS (WINAPI *PinoApplyCtrlTokFn)(
    PinoSecHandle*, PinoSecBufferDesc*);
typedef PINO_SEC_STATUS (WINAPI *PinoDeleteSecCtxFn)(PinoSecHandle*);
typedef PINO_SEC_STATUS (WINAPI *PinoFreeCredFn)(PinoSecHandle*);
typedef PINO_SEC_STATUS (WINAPI *PinoFreeCtxBufFn)(void*);

typedef struct PinoSspiApi {
  PinoAcquireCredFn acquire_cred;
  PinoInitSecCtxFn init_ctx;
  PinoEncryptMsgFn encrypt_msg;
  PinoDecryptMsgFn decrypt_msg;
  PinoQueryCtxAttrFn query_attr;
  PinoApplyCtrlTokFn apply_token;
  PinoDeleteSecCtxFn delete_ctx;
  PinoFreeCredFn free_cred;
  PinoFreeCtxBufFn free_buf;
} PinoSspiApi;

static bool tls_load_sym(HMODULE mod, const char* name, void* out_fn) {
  FARPROC proc = GetProcAddress(mod, name);
  if (proc == NULL) return false;
  memcpy(out_fn, &proc, sizeof proc);
  return true;
}

static bool tls_sspi_load(PinoSspiApi* api) {
  HMODULE mod = LoadLibraryExA("secur32.dll", NULL, PINO_LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (mod == NULL) return false;
  return tls_load_sym(mod, "AcquireCredentialsHandleA", &api->acquire_cred) &&
         tls_load_sym(mod, "InitializeSecurityContextA", &api->init_ctx) &&
         tls_load_sym(mod, "EncryptMessage", &api->encrypt_msg) &&
         tls_load_sym(mod, "DecryptMessage", &api->decrypt_msg) &&
         tls_load_sym(mod, "QueryContextAttributesA", &api->query_attr) &&
         tls_load_sym(mod, "ApplyControlToken", &api->apply_token) &&
         tls_load_sym(mod, "DeleteSecurityContext", &api->delete_ctx) &&
         tls_load_sym(mod, "FreeCredentialsHandle", &api->free_cred) &&
         tls_load_sym(mod, "FreeContextBuffer", &api->free_buf);
}

static const PinoSspiApi* tls_sspi_get(void) {
  static PinoSspiApi cached;
#if defined(__GNUC__) || defined(__clang__)
  static int state = 0;
  int cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
  if (cur == 2) return &cached;
  if (cur == 0 && __atomic_load_n(&state, __ATOMIC_ACQUIRE) == 0) {
    PinoSspiApi tmp;
    memset(&tmp, 0, sizeof tmp);
    int expected = 0;
    if (__atomic_compare_exchange_n(&state, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      if (tls_sspi_load(&tmp)) {
        cached = tmp;
        __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
        return &cached;
      }
      __atomic_store_n(&state, 0, __ATOMIC_RELEASE);
      return NULL;
    }
  }
  while ((cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE)) == 1) Sleep(0);
  return cur == 2 ? &cached : NULL;
#elif defined(__TINYC__) && defined(PINO_THREADS)
  static volatile long state = 0; /* 0=uninit, 1=initializing, 2=ready */
  for (;;) {
    long cur = InterlockedCompareExchange(&state, 0, 0);
    if (cur == 2) return &cached;
    if (cur == 0 && InterlockedCompareExchange(&state, 1, 0) == 0) {
      PinoSspiApi tmp;
      memset(&tmp, 0, sizeof tmp);
      if (tls_sspi_load(&tmp)) {
        cached = tmp;
        InterlockedExchange(&state, 2);
        return &cached;
      }
      InterlockedExchange(&state, 0);
      return NULL;
    }
    Sleep(0);
  }
#else
  static bool ready = false;
  if (ready) return &cached;
  if (tls_sspi_load(&cached)) {
    ready = true;
    return &cached;
  }
  return NULL;
#endif
}

struct PinoTlsStream {
  PinoRcHeader hdr;
  PinoTcpStream* tcp;
  const PinoSspiApi* api;
  PinoSecHandle cred;
  PinoSecHandle ctx;
  PinoSecStreamSizes sizes;
  char server_name[256];
  TlsBuf in_buf;
  size_t in_pos;
  TlsBuf plain_buf;
  size_t plain_pos;
  TlsBuf write_buf;
  bool has_ctx;
  bool eof;
  bool closed;
};

static PinoNetResult tls_status_fail(const char* prefix, PINO_SEC_STATUS st) {
  char msg[96];
  snprintf(msg, sizeof msg, "%s (0x%08lx).", prefix, (unsigned long)st);
  return tls_fail(msg);
}

static void tls_win_reset_buf(TlsBuf* b, size_t* pos) {
  b->len = 0u;
  *pos = 0u;
  if (b->cap > TLS_WIRE_CHUNK * 4u) tls_buf_free(b);
}

static void tls_win_consume(TlsBuf* b, size_t* pos, size_t n) {
  if (n >= b->len - *pos) {
    tls_win_reset_buf(b, pos);
    return;
  }
  *pos += n;
  if (*pos >= b->cap / 2u) {
    tls_buf_consume(b, *pos);
    *pos = 0u;
  }
}

static PinoNetResult tls_win_recv_into_inbuf(PinoTlsStream* s, int64_t deadline_ms, size_t* got) {
  size_t rem = s->in_buf.len - s->in_pos;
  if (rem == 0u) {
    s->in_buf.len = 0u;
    s->in_pos = 0u;
  } else if (s->in_pos > 0u && s->in_buf.cap - s->in_buf.len < TLS_WIRE_CHUNK) {
    tls_buf_consume(&s->in_buf, s->in_pos);
    s->in_pos = 0u;
  }
  tls_buf_reserve(&s->in_buf, s->in_buf.len + TLS_WIRE_CHUNK);
  size_t room = s->in_buf.cap - s->in_buf.len;
  if (room > TLS_WIRE_CHUNK) room = TLS_WIRE_CHUNK;
  size_t n = 0;
  PinoNetResult rr = pino_tcp_stream_receive(
      s->tcp, s->in_buf.data + s->in_buf.len, room, deadline_ms, &n);
  if (rr.err_kind == 0) s->in_buf.len += n;
  *got = n;
  return rr;
}

static PinoNetResult tls_win32_handshake(PinoTlsStream* s, int64_t deadline_ms, bool initial) {
  const PinoSspiApi* api = s->api;
  PINO_SEC_STATUS st = PINO_SEC_I_CONTINUE_NEEDED;
  bool need_more = !initial;
  unsigned long ctx_attr = 0;
  LARGE_INTEGER expiry;

  if (initial) {
    PinoSecBuffer out_buf = {0u, PINO_SECBUFFER_TOKEN, NULL};
    PinoSecBufferDesc out_desc = {PINO_SECBUFFER_VERSION, 1u, &out_buf};
    st = api->init_ctx(&s->cred, NULL, s->server_name, PINO_ISC_FLAGS, 0u,
                       PINO_SECURITY_NATIVE_DREP, NULL, 0u, &s->ctx, &out_desc,
                       &ctx_attr, &expiry);
    if (st != PINO_SEC_E_OK && st != PINO_SEC_I_CONTINUE_NEEDED) {
      if (out_buf.pvBuffer != NULL) api->free_buf(out_buf.pvBuffer);
      return tls_status_fail("TLS handshake failed", st);
    }
    s->has_ctx = true;
    if (out_buf.cbBuffer > 0u && out_buf.pvBuffer != NULL) {
      PinoNetResult wr = pino_tcp_stream_write_deadline(
          s->tcp, (const uint8_t*)out_buf.pvBuffer, (int64_t)out_buf.cbBuffer, deadline_ms);
      api->free_buf(out_buf.pvBuffer);
      if (wr.err_kind != 0) return wr;
    }
    need_more = true;
  }

  while (st == PINO_SEC_I_CONTINUE_NEEDED || st == PINO_SEC_E_INCOMPLETE_MESSAGE) {
    if (s->in_buf.len == s->in_pos || need_more) {
      size_t got = 0;
      PinoNetResult rr = tls_win_recv_into_inbuf(s, deadline_ms, &got);
      if (rr.err_kind != 0) return rr;
      if (got == 0u) return tls_fail("The TLS connection closed during handshake.");
      need_more = false;
    }
    size_t avail = s->in_buf.len - s->in_pos;
    PinoSecBuffer in_bufs[2];
    in_bufs[0].cbBuffer = (unsigned long)avail;
    in_bufs[0].BufferType = PINO_SECBUFFER_TOKEN;
    in_bufs[0].pvBuffer = s->in_buf.data + s->in_pos;
    in_bufs[1].cbBuffer = 0u;
    in_bufs[1].BufferType = PINO_SECBUFFER_EMPTY;
    in_bufs[1].pvBuffer = NULL;
    PinoSecBufferDesc in_desc = {PINO_SECBUFFER_VERSION, 2u, in_bufs};

    PinoSecBuffer out_buf = {0u, PINO_SECBUFFER_TOKEN, NULL};
    PinoSecBufferDesc out_desc = {PINO_SECBUFFER_VERSION, 1u, &out_buf};
    st = api->init_ctx(&s->cred, s->has_ctx ? &s->ctx : NULL, s->server_name, PINO_ISC_FLAGS,
                       0u, PINO_SECURITY_NATIVE_DREP, &in_desc, 0u, &s->ctx, &out_desc,
                       &ctx_attr, &expiry);
    if (out_buf.cbBuffer > 0u && out_buf.pvBuffer != NULL) {
      PinoNetResult wr = pino_tcp_stream_write_deadline(
          s->tcp, (const uint8_t*)out_buf.pvBuffer, (int64_t)out_buf.cbBuffer, deadline_ms);
      api->free_buf(out_buf.pvBuffer);
      if (st == PINO_SEC_E_OK || st == PINO_SEC_I_CONTINUE_NEEDED) {
        if (wr.err_kind != 0) return wr;
      } else {
        pino_str_release(wr.err_msg);
      }
    }
    if (st == PINO_SEC_E_INCOMPLETE_MESSAGE) {
      need_more = true;
      continue;
    }
    if (st == PINO_SEC_E_OK || st == PINO_SEC_I_CONTINUE_NEEDED) {
      s->has_ctx = true;
      if (in_bufs[1].BufferType == PINO_SECBUFFER_EXTRA && in_bufs[1].cbBuffer > 0u &&
          in_bufs[1].cbBuffer <= avail) {
        tls_win_consume(&s->in_buf, &s->in_pos, avail - in_bufs[1].cbBuffer);
      } else {
        tls_win_reset_buf(&s->in_buf, &s->in_pos);
      }
      need_more = (s->in_buf.len == s->in_pos);
      continue;
    }
    return tls_status_fail("TLS handshake failed", st);
  }

  st = api->query_attr(&s->ctx, PINO_SECPKG_ATTR_STREAM_SIZES, &s->sizes);
  if (st != PINO_SEC_E_OK) return tls_status_fail("TLS stream sizes query failed", st);
  return tls_ok();
}

static bool tls_win32_acquire_shared_cred(const PinoSspiApi* api, PinoSecHandle* out_cred,
                                          PINO_SEC_STATUS* out_st) {
  PinoSchannelCred cred_cfg;
  memset(&cred_cfg, 0, sizeof cred_cfg);
  cred_cfg.dwVersion = PINO_SCHANNEL_CRED_VERSION;
  /* Explicitly pin minimum TLS 1.2 (no SSLv3/TLS 1.0/TLS 1.1) and enable
   * revocation checks while tolerating offline CRLs/certs without CDP. */
  cred_cfg.grbitEnabledProtocols = PINO_SP_PROT_TLS1_2_CLIENT | PINO_SP_PROT_TLS1_3_CLIENT;
  cred_cfg.dwFlags = PINO_SCH_CRED_NO_DEFAULT_CREDS | PINO_SCH_CRED_AUTO_VALIDATION |
                     PINO_SCH_CRED_REVOCATION_CHECK_CHAIN_EXCL_ROOT |
                     PINO_SCH_CRED_IGNORE_NO_REVOCATION_CHECK |
                     PINO_SCH_CRED_IGNORE_REVOCATION_OFFLINE;
  LARGE_INTEGER expiry;
  char pkg[] = "Microsoft Unified Security Protocol Provider";
  PINO_SEC_STATUS st = api->acquire_cred(NULL, pkg, PINO_SECPKG_CRED_OUTBOUND, NULL,
                                         &cred_cfg, NULL, NULL, out_cred, &expiry);
  if (st != PINO_SEC_E_OK) {
    cred_cfg.grbitEnabledProtocols = PINO_SP_PROT_TLS1_2_CLIENT;
    st = api->acquire_cred(NULL, pkg, PINO_SECPKG_CRED_OUTBOUND, NULL,
                           &cred_cfg, NULL, NULL, out_cred, &expiry);
  }
  *out_st = st;
  return st == PINO_SEC_E_OK;
}

static PINO_SEC_STATUS tls_win32_get_cred(const PinoSspiApi* api, PinoSecHandle* out_cred) {
  static PinoSecHandle cached;
#if defined(__GNUC__) || defined(__clang__)
  static int state = 0;
  int cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
  if (cur == 2) {
    *out_cred = cached;
    return PINO_SEC_E_OK;
  }
  for (;;) {
    cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (cur == 2) {
      *out_cred = cached;
      return PINO_SEC_E_OK;
    }
    int expected = 0;
    if (cur == 0 && __atomic_compare_exchange_n(&state, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      PinoSecHandle tmp;
      memset(&tmp, 0, sizeof tmp);
      PINO_SEC_STATUS st = PINO_SEC_E_OK;
      if (tls_win32_acquire_shared_cred(api, &tmp, &st)) {
        cached = tmp;
        __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
        *out_cred = cached;
        return PINO_SEC_E_OK;
      }
      __atomic_store_n(&state, 0, __ATOMIC_RELEASE);
      return st;
    }
    Sleep(0);
  }
#elif defined(__TINYC__) && defined(PINO_THREADS)
  static volatile long state = 0; /* 0=uninit, 1=initializing, 2=ready */
  for (;;) {
    long cur = InterlockedCompareExchange(&state, 0, 0);
    if (cur == 2) {
      *out_cred = cached;
      return PINO_SEC_E_OK;
    }
    if (cur == 0 && InterlockedCompareExchange(&state, 1, 0) == 0) {
      PinoSecHandle tmp;
      memset(&tmp, 0, sizeof tmp);
      PINO_SEC_STATUS st = PINO_SEC_E_OK;
      if (tls_win32_acquire_shared_cred(api, &tmp, &st)) {
        cached = tmp;
        InterlockedExchange(&state, 2);
        *out_cred = cached;
        return PINO_SEC_E_OK;
      }
      InterlockedExchange(&state, 0);
      return st;
    }
    Sleep(0);
  }
#else
  static bool ready = false;
  if (ready) {
    *out_cred = cached;
    return PINO_SEC_E_OK;
  }
  PINO_SEC_STATUS st = PINO_SEC_E_OK;
  if (tls_win32_acquire_shared_cred(api, &cached, &st)) {
    ready = true;
    *out_cred = cached;
    return PINO_SEC_E_OK;
  }
  return st;
#endif
}

static PinoNetResult tls_backend_open(PinoTlsStream* s, const char* host, int64_t deadline_ms) {
  const PinoSspiApi* api = tls_sspi_get();
  if (api == NULL) return tls_fail("Could not load Windows SChannel (secur32.dll).");
  s->api = api;
  size_t hlen = strlen(host);
  memcpy(s->server_name, host, hlen + 1u);
  PINO_SEC_STATUS st = tls_win32_get_cred(api, &s->cred);
  if (st != PINO_SEC_E_OK) return tls_status_fail("Could not acquire TLS credentials", st);
  return tls_win32_handshake(s, deadline_ms, true);
}

static PinoNetResult tls_backend_receive(PinoTlsStream* s, uint8_t* data, size_t cap,
                                         int64_t deadline_ms, size_t* count) {
  if (s->plain_buf.len > s->plain_pos) {
    size_t avail = s->plain_buf.len - s->plain_pos;
    size_t n = avail < cap ? avail : cap;
    memcpy(data, s->plain_buf.data + s->plain_pos, n);
    tls_win_consume(&s->plain_buf, &s->plain_pos, n);
    *count = n;
    return tls_ok();
  }
  if (s->eof) return tls_ok();

  bool need_more = (s->in_buf.len == s->in_pos);
  for (;;) {
    size_t avail = s->in_buf.len - s->in_pos;
    if (avail > 0u && !need_more) {
      PinoSecBuffer bufs[4];
      memset(bufs, 0, sizeof bufs);
      bufs[0].cbBuffer = (unsigned long)avail;
      bufs[0].BufferType = PINO_SECBUFFER_DATA;
      bufs[0].pvBuffer = s->in_buf.data + s->in_pos;
      PinoSecBufferDesc desc = {PINO_SECBUFFER_VERSION, 4u, bufs};
      PINO_SEC_STATUS st = s->api->decrypt_msg(&s->ctx, &desc, 0u, NULL);
      if (st == PINO_SEC_E_OK) {
        size_t out_n = 0;
        const uint8_t* extra_ptr = NULL;
        size_t extra_len = 0;
        for (int i = 0; i < 4; i++) {
          if (bufs[i].BufferType == PINO_SECBUFFER_DATA && bufs[i].cbBuffer > 0u) {
            const uint8_t* src = (const uint8_t*)bufs[i].pvBuffer;
            size_t len = bufs[i].cbBuffer;
            size_t room = cap - out_n;
            size_t take = len < room ? len : room;
            if (take > 0u) {
              memcpy(data + out_n, src, take);
              out_n += take;
            }
            if (len > take) {
              if (s->plain_buf.len == s->plain_pos) {
                s->plain_buf.len = 0u;
                s->plain_pos = 0u;
              }
              tls_buf_append(&s->plain_buf, src + take, len - take);
            }
          } else if (bufs[i].BufferType == PINO_SECBUFFER_EXTRA && bufs[i].cbBuffer > 0u) {
            extra_ptr = (const uint8_t*)bufs[i].pvBuffer;
            extra_len = bufs[i].cbBuffer;
          }
        }
        if (extra_ptr != NULL && extra_len > 0u && extra_len <= avail) {
          tls_win_consume(&s->in_buf, &s->in_pos, avail - extra_len);
        } else {
          tls_win_reset_buf(&s->in_buf, &s->in_pos);
        }
        if (out_n > 0u) {
          *count = out_n;
          return tls_ok();
        }
        need_more = (s->in_buf.len == s->in_pos);
        continue;
      }
      if (st == PINO_SEC_E_INCOMPLETE_MESSAGE) {
        need_more = true;
      } else if (st == PINO_SEC_I_CONTEXT_EXPIRED) {
        s->eof = true;
        tls_win_reset_buf(&s->in_buf, &s->in_pos);
        *count = 0u;
        return tls_ok();
      } else if (st == PINO_SEC_I_RENEGOTIATE) {
        const uint8_t* extra_ptr = NULL;
        size_t extra_len = 0;
        for (int i = 0; i < 4; i++) {
          if (bufs[i].BufferType == PINO_SECBUFFER_EXTRA && bufs[i].cbBuffer > 0u) {
            extra_ptr = (const uint8_t*)bufs[i].pvBuffer;
            extra_len = bufs[i].cbBuffer;
          }
        }
        if (extra_ptr != NULL && extra_len > 0u && extra_len <= avail) {
          tls_win_consume(&s->in_buf, &s->in_pos, avail - extra_len);
        } else {
          tls_win_reset_buf(&s->in_buf, &s->in_pos);
        }
        PinoNetResult hr = tls_win32_handshake(s, deadline_ms, false);
        if (hr.err_kind != 0) return hr;
        need_more = (s->in_buf.len == s->in_pos);
        continue;
      } else {
        return tls_status_fail("Could not decrypt TLS data", st);
      }
    }

    size_t got = 0;
    PinoNetResult rr = tls_win_recv_into_inbuf(s, deadline_ms, &got);
    if (rr.err_kind != 0) return rr;
    if (got == 0u) {
      if (s->in_buf.len > s->in_pos) return tls_fail("Unexpected EOF in TLS record.");
      return tls_fail("Unexpected EOF before TLS close_notify.");
    }
    need_more = false;
  }
}

static PinoNetResult tls_backend_write(PinoTlsStream* s, const uint8_t* data, int64_t len,
                                       int64_t deadline_ms) {
  size_t max_msg = s->sizes.cbMaximumMessage ? s->sizes.cbMaximumMessage : TLS_WIRE_CHUNK;
  size_t hdr_sz = s->sizes.cbHeader;
  size_t trl_sz = s->sizes.cbTrailer;
  while (len > 0) {
    size_t chunk = (uint64_t)len > (uint64_t)max_msg ? max_msg : (size_t)len;
    size_t total = hdr_sz + chunk + trl_sz;
    tls_buf_reserve(&s->write_buf, total);
    memcpy(s->write_buf.data + hdr_sz, data, chunk);
    PinoSecBuffer bufs[4];
    memset(bufs, 0, sizeof bufs);
    bufs[0].cbBuffer = (unsigned long)hdr_sz;
    bufs[0].BufferType = PINO_SECBUFFER_STREAM_HEADER;
    bufs[0].pvBuffer = s->write_buf.data;
    bufs[1].cbBuffer = (unsigned long)chunk;
    bufs[1].BufferType = PINO_SECBUFFER_DATA;
    bufs[1].pvBuffer = s->write_buf.data + hdr_sz;
    bufs[2].cbBuffer = (unsigned long)trl_sz;
    bufs[2].BufferType = PINO_SECBUFFER_STREAM_TRAILER;
    bufs[2].pvBuffer = s->write_buf.data + hdr_sz + chunk;
    PinoSecBufferDesc desc = {PINO_SECBUFFER_VERSION, 4u, bufs};
    PINO_SEC_STATUS st = s->api->encrypt_msg(&s->ctx, 0u, &desc, 0u);
    if (st != PINO_SEC_E_OK) return tls_status_fail("Could not encrypt TLS data", st);
    size_t wire_len = (size_t)bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer;
    PinoNetResult wr = pino_tcp_stream_write_deadline(s->tcp, s->write_buf.data, (int64_t)wire_len, deadline_ms);
    if (wr.err_kind != 0) return wr;
    data += chunk;
    len -= (int64_t)chunk;
  }
  return tls_ok();
}

static void tls_backend_close(PinoTlsStream* s, bool notify) {
  if (notify && s->api != NULL && s->has_ctx && !s->eof && s->tcp != NULL) {
    DWORD shutdown = PINO_SCHANNEL_SHUTDOWN;
    PinoSecBuffer in_buf = {sizeof shutdown, PINO_SECBUFFER_TOKEN, &shutdown};
    PinoSecBufferDesc in_desc = {PINO_SECBUFFER_VERSION, 1u, &in_buf};
    if (s->api->apply_token(&s->ctx, &in_desc) == PINO_SEC_E_OK) {
      PinoSecBuffer out_buf = {0u, PINO_SECBUFFER_TOKEN, NULL};
      PinoSecBufferDesc out_desc = {PINO_SECBUFFER_VERSION, 1u, &out_buf};
      unsigned long attr = 0;
      LARGE_INTEGER expiry;
      PINO_SEC_STATUS st = s->api->init_ctx(&s->cred, &s->ctx, s->server_name, PINO_ISC_FLAGS,
                                            0u, PINO_SECURITY_NATIVE_DREP, NULL, 0u, &s->ctx,
                                            &out_desc, &attr, &expiry);
      if ((st == PINO_SEC_E_OK || st == PINO_SEC_I_CONTINUE_NEEDED) &&
          out_buf.cbBuffer > 0u && out_buf.pvBuffer != NULL) {
        int64_t now = pino_net_now_ms();
        PinoNetResult wr = pino_tcp_stream_write_deadline(
            s->tcp, (const uint8_t*)out_buf.pvBuffer, (int64_t)out_buf.cbBuffer,
            now > INT64_MAX - 1000 ? INT64_MAX : now + 1000);
        pino_str_release(wr.err_msg);
      }
      if (out_buf.pvBuffer != NULL) s->api->free_buf(out_buf.pvBuffer);
    }
  }
  if (s->api != NULL && s->has_ctx) {
    s->api->delete_ctx(&s->ctx);
    s->has_ctx = false;
  }
  tls_buf_free(&s->in_buf);
  s->in_pos = 0u;
  tls_buf_free(&s->plain_buf);
  s->plain_pos = 0u;
  tls_buf_free(&s->write_buf);
}
