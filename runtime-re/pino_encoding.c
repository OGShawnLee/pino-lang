/* RFC 4648 sections 3, 4 and 8. FIPS 180-4 section 6.2.
 * RFC 3986 percent-encoding, RFC 4122 UUID v4, ISO-8601 UTC datetime. */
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

PinoString pino_hex_encode(const uint8_t* data, int64_t len) {
  enc_check(data, len, PINO_STR_MAX_BYTES / 2);
  int64_t n = len * 2;
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)n <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(n);
  char* out = is_small ? small : buf->data;
  for (int64_t i = 0; i < len; i++) {
    out[2 * i] = enc_hex[data[i] >> 4];
    out[2 * i + 1] = enc_hex[data[i] & 15];
  }
  return is_small ? pino_str_make_inline_ascii(small, (size_t)n) : pino_strbuf_seal_ascii(buf, n);
}

PinoString pino_base64_encode(const uint8_t* data, int64_t len) {
  enc_check(data, len, PINO_STR_MAX_BYTES / 4 * 3);
  int64_t n = (len + 2) / 3 * 4;
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)n <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(n);
  char* out = is_small ? small : buf->data;
  for (int64_t i = 0; i < len; i += 3) {
    uint32_t v = (uint32_t)data[i] << 16;
    if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
    if (i + 2 < len) v |= data[i + 2];
    *out++ = enc_base64[v >> 18];
    *out++ = enc_base64[(v >> 12) & 63];
    *out++ = i + 1 < len ? enc_base64[(v >> 6) & 63] : '=';
    *out++ = i + 2 < len ? enc_base64[v & 63] : '=';
  }
  return is_small ? pino_str_make_inline_ascii(small, (size_t)n) : pino_strbuf_seal_ascii(buf, n);
}

PinoString pino_base64url_encode(const uint8_t* data, int64_t len) {
  enc_check(data, len, PINO_STR_MAX_BYTES / 4 * 3);
  if (len == 0) return PINO_STR_EMPTY;
  int64_t rem = len % 3;
  int64_t n = (len / 3) * 4 + (rem == 0 ? 0 : rem + 1);
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)n <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(n);
  char* out = is_small ? small : buf->data;
  for (int64_t i = 0; i < len; i += 3) {
    uint32_t v = (uint32_t)data[i] << 16;
    if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
    if (i + 2 < len) v |= data[i + 2];
    *out++ = enc_base64url[v >> 18];
    *out++ = enc_base64url[(v >> 12) & 63];
    if (i + 1 < len) *out++ = enc_base64url[(v >> 6) & 63];
    if (i + 2 < len) *out++ = enc_base64url[v & 63];
  }
  return is_small ? pino_str_make_inline_ascii(small, (size_t)n) : pino_strbuf_seal_ascii(buf, n);
}

static PinoBytesResult enc_invalid(const char* msg) {
  PinoBytesResult r = {0};
  r.err_tag = PINO_IOERR_GREMLIN;
  r.err_msg = PINO_STR_STATIC(msg, strlen(msg));
  return r;
}

static PinoBytesResult enc_bytes(int64_t n) {
  PinoBytesResult r = {0};
  r.ok = true;
  r.len = n;
  if (n) r.data = PINO_ALLOC(pino_cur_alloc, (size_t)n, "decoded bytes");
  return r;
}

static int enc_nibble(char c) {
  static const int8_t table[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
     0,  1,  2,  3,  4,  5,  6,  7,  8,  9, -1, -1, -1, -1, -1, -1,
    -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
  };
  return table[(unsigned char)c];
}

PinoBytesResult pino_hex_decode(PinoString s) {
  const char* p = pino_str_data(&s);
  int64_t n = pino_str_len(&s);
  if (n % 2) return enc_invalid("Invalid hexadecimal input.");
  PinoBytesResult r = enc_bytes(n / 2);
  for (int64_t i = 0; i < n; i += 2) {
    int hi = enc_nibble(p[i]), lo = enc_nibble(p[i + 1]);
    if (hi < 0 || lo < 0) {
      pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
      return enc_invalid("Invalid hexadecimal input.");
    }
    r.data[i / 2] = (uint8_t)(hi * 16 + lo);
  }
  return r;
}

static int enc_sextet(char c) {
  static const int8_t table[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, -1, 63,
    52, 53, 54, 55, 56, 57, 58, 59, 60, 61, -1, -1, -1, -1, -1, -1,
    -1,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14,
    15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, -1,
    -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
    41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
  };
  return table[(unsigned char)c];
}

PinoBytesResult pino_base64_decode(PinoString s) {
  const char* p = pino_str_data(&s);
  int64_t n = pino_str_len(&s);
  if (!n) return enc_bytes(0);
  if (n % 4) return enc_invalid("Invalid Base64 input.");
  int pad = p[n - 1] == '=' ? (p[n - 2] == '=' ? 2 : 1) : 0;
  int64_t body = n - 4;
  /* Validate before allocating so invalid inputs never hit the heap. */
  for (int64_t i = 0; i < body; i += 4) {
    if ((enc_sextet(p[i]) | enc_sextet(p[i + 1]) | enc_sextet(p[i + 2]) | enc_sextet(p[i + 3])) < 0) {
      return enc_invalid("Invalid Base64 input.");
    }
  }
  /* Only the final quantum can have padding. Its unused bits must be zero. */
  int la = enc_sextet(p[body]), lb = enc_sextet(p[body + 1]);
  int lc = pad == 2 ? 0 : enc_sextet(p[body + 2]);
  int ld = pad ? 0 : enc_sextet(p[body + 3]);
  if ((la | lb | lc | ld) < 0 || (pad == 2 && (lb & 15)) || (pad == 1 && (lc & 3))) {
    return enc_invalid("Invalid Base64 input.");
  }
  PinoBytesResult r = enc_bytes(n / 4 * 3 - pad);
  uint8_t* out = r.data;
  for (int64_t i = 0; i < body; i += 4) {
    int a = enc_sextet(p[i]), b = enc_sextet(p[i + 1]);
    int c = enc_sextet(p[i + 2]), d = enc_sextet(p[i + 3]);
    *out++ = (uint8_t)((a << 2) | (b >> 4));
    *out++ = (uint8_t)((b << 4) | (c >> 2));
    *out++ = (uint8_t)((c << 6) | d);
  }
  *out++ = (uint8_t)((la << 2) | (lb >> 4));
  if (pad < 2) *out++ = (uint8_t)((lb << 4) | (lc >> 2));
  if (!pad) *out++ = (uint8_t)((lc << 6) | ld);
  return r;
}

static int enc_sextet_url(char c) {
  static const int8_t table[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1,
    52, 53, 54, 55, 56, 57, 58, 59, 60, 61, -1, -1, -1, -1, -1, -1,
    -1,  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14,
    15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, 63,
    -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
    41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
  };
  return table[(unsigned char)c];
}

static PinoStrResult enc_base64url_invalid(void) {
  static const char msg[] = "Invalid Base64url input.";
  PinoStrResult r = {0};
  r.err = PINO_STR_STATIC(msg, sizeof(msg) - 1);
  return r;
}

PinoStrResult pino_base64url_decode(PinoString input) {
  PinoStrResult r = {0};
  const char* p = pino_str_data(&input);
  int64_t n = pino_str_len(&input);
  if (n == 0) {
    r.ok = true;
    return r;
  }
  int64_t rem = n % 4;
  if (rem == 1) return enc_base64url_invalid();
  int64_t full = (n / 4) * 4;
  /* Validate before allocating so invalid inputs never hit the heap. */
  for (int64_t i = 0; i < full; i += 4) {
    if (enc_sextet_url(p[i]) < 0 || enc_sextet_url(p[i + 1]) < 0 ||
        enc_sextet_url(p[i + 2]) < 0 || enc_sextet_url(p[i + 3]) < 0) {
      return enc_base64url_invalid();
    }
  }
  if (rem == 2) {
    int a = enc_sextet_url(p[full]), b = enc_sextet_url(p[full + 1]);
    if (a < 0 || b < 0 || (b & 15)) return enc_base64url_invalid();
  } else if (rem == 3) {
    int a = enc_sextet_url(p[full]), b = enc_sextet_url(p[full + 1]), c = enc_sextet_url(p[full + 2]);
    if (a < 0 || b < 0 || c < 0 || (c & 3)) return enc_base64url_invalid();
  }
  int64_t out_len = (n / 4) * 3 + (rem == 0 ? 0 : rem - 1);
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)out_len <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(out_len);
  char* out = is_small ? small : buf->data;
  for (int64_t i = 0; i < full; i += 4) {
    int a = enc_sextet_url(p[i]), b = enc_sextet_url(p[i + 1]);
    int c = enc_sextet_url(p[i + 2]), d = enc_sextet_url(p[i + 3]);
    *out++ = (char)(uint8_t)((a << 2) | (b >> 4));
    *out++ = (char)(uint8_t)((b << 4) | (c >> 2));
    *out++ = (char)(uint8_t)((c << 6) | d);
  }
  if (rem == 2) {
    int a = enc_sextet_url(p[full]), b = enc_sextet_url(p[full + 1]);
    *out++ = (char)(uint8_t)((a << 2) | (b >> 4));
  } else if (rem == 3) {
    int a = enc_sextet_url(p[full]), b = enc_sextet_url(p[full + 1]), c = enc_sextet_url(p[full + 2]);
    *out++ = (char)(uint8_t)((a << 2) | (b >> 4));
    *out++ = (char)(uint8_t)((b << 4) | (c >> 2));
  }
  r.ok = true;
  r.value = is_small ? pino_str_make_inline(small, (size_t)out_len) : pino_strbuf_seal(buf, out_len);
  return r;
}

static uint32_t enc_rotr(uint32_t x, unsigned n) {
  return (x >> n) | (x << (32 - n));
}

static void enc_sha256_block(uint32_t state[8], const uint8_t* block) {
  static const uint32_t enc_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
  };
  uint32_t w[16];
  for (int i = 0; i < 16; i++) {
    const uint8_t* p = block + 4 * i;
    w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
  }
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
  uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
  for (int i = 0; i < 64; i++) {
    if (i >= 16) {
      uint32_t x = w[(i + 1) & 15], y = w[(i + 14) & 15];
      uint32_t s0 = enc_rotr(x, 7) ^ enc_rotr(x, 18) ^ (x >> 3);
      uint32_t s1 = enc_rotr(y, 17) ^ enc_rotr(y, 19) ^ (y >> 10);
      w[i & 15] = w[i & 15] + s0 + w[(i + 9) & 15] + s1;
    }
    uint32_t upper = enc_rotr(e, 6) ^ enc_rotr(e, 11) ^ enc_rotr(e, 25);
    uint32_t lower = enc_rotr(a, 2) ^ enc_rotr(a, 13) ^ enc_rotr(a, 22);
    uint32_t t1 = h + upper + ((e & f) ^ (~e & g)) + enc_k[i] + w[i & 15];
    uint32_t t2 = lower + ((a & b) ^ (a & c) ^ (b & c));
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;
}

typedef struct EncSha256Ctx {
  uint32_t state[8];
  uint64_t total_bits;
  uint8_t buf[64];
  size_t buf_len;
} EncSha256Ctx;

static void enc_sha256_init(EncSha256Ctx* ctx) {
  ctx->state[0] = 0x6a09e667u;
  ctx->state[1] = 0xbb67ae85u;
  ctx->state[2] = 0x3c6ef372u;
  ctx->state[3] = 0xa54ff53au;
  ctx->state[4] = 0x510e527fu;
  ctx->state[5] = 0x9b05688cu;
  ctx->state[6] = 0x1f83d9abu;
  ctx->state[7] = 0x5be0cd19u;
  ctx->total_bits = 0;
  ctx->buf_len = 0;
}

static void enc_sha256_update(EncSha256Ctx* ctx, const uint8_t* data, int64_t len) {
  if (len <= 0) return;
  ctx->total_bits += (uint64_t)len * 8u;
  if (ctx->buf_len > 0) {
    size_t need = 64u - ctx->buf_len;
    if ((uint64_t)len < need) {
      memcpy(ctx->buf + ctx->buf_len, data, (size_t)len);
      ctx->buf_len += (size_t)len;
      return;
    }
    memcpy(ctx->buf + ctx->buf_len, data, need);
    enc_sha256_block(ctx->state, ctx->buf);
    data += need;
    len -= (int64_t)need;
    ctx->buf_len = 0;
  }
  while (len >= 64) {
    enc_sha256_block(ctx->state, data);
    data += 64;
    len -= 64;
  }
  if (len > 0) {
    memcpy(ctx->buf, data, (size_t)len);
    ctx->buf_len = (size_t)len;
  }
}

static void enc_sha256_final(EncSha256Ctx* ctx, uint8_t out[32]) {
  uint8_t tail[128] = {0};
  if (ctx->buf_len > 0) memcpy(tail, ctx->buf, ctx->buf_len);
  tail[ctx->buf_len] = 0x80;
  int end = ctx->buf_len < 56u ? 64 : 128;
  for (int i = 0; i < 8; i++) tail[end - 1 - i] = (uint8_t)(ctx->total_bits >> (8 * i));
  enc_sha256_block(ctx->state, tail);
  if (end == 128) enc_sha256_block(ctx->state, tail + 64);
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)(ctx->state[i / 4] >> (24 - 8 * (i % 4)));
}

static void enc_sha256_raw(const uint8_t* data, int64_t len, uint8_t out[32]) {
  EncSha256Ctx ctx;
  enc_sha256_init(&ctx);
  enc_sha256_update(&ctx, data, len);
  enc_sha256_final(&ctx, out);
}

static void enc_wipe(void* ptr, size_t n) {
  volatile uint8_t* p = (volatile uint8_t*)ptr;
  for (size_t i = 0; i < n; i++) p[i] = 0;
}

PinoString pino_sha256_bytes(const uint8_t* data, int64_t len) {
  enc_check(data, len, (int64_t)(UINT64_MAX / 8));
  uint8_t digest[32];
  enc_sha256_raw(data, len, digest);
  return pino_hex_encode(digest, 32);
}

PinoString pino_sha256_str(PinoString s) {
  return pino_sha256_bytes((const uint8_t*)pino_str_data(&s), pino_str_len(&s));
}

void pino_hmac_sha256_bytes(const uint8_t* key, int64_t key_len,
                            const uint8_t* msg, int64_t msg_len,
                            uint8_t out[32]) {
  enc_check(key, key_len, (int64_t)(UINT64_MAX / 8));
  enc_check(msg, msg_len, (int64_t)(UINT64_MAX / 8) - 64);
  uint8_t k_pad[64] = {0};
  if (key_len > 64) {
    enc_sha256_raw(key, key_len, k_pad);
  } else if (key_len > 0) {
    memcpy(k_pad, key, (size_t)key_len);
  }
  uint8_t ipad[64];
  uint8_t opad[64];
  for (int i = 0; i < 64; i++) {
    ipad[i] = (uint8_t)(k_pad[i] ^ 0x36u);
    opad[i] = (uint8_t)(k_pad[i] ^ 0x5cu);
  }
  uint8_t inner[32];
  EncSha256Ctx ctx;
  enc_sha256_init(&ctx);
  enc_sha256_update(&ctx, ipad, 64);
  enc_sha256_update(&ctx, msg, msg_len);
  enc_sha256_final(&ctx, inner);
  enc_sha256_init(&ctx);
  enc_sha256_update(&ctx, opad, 64);
  enc_sha256_update(&ctx, inner, 32);
  enc_sha256_final(&ctx, out);
  enc_wipe(k_pad, sizeof k_pad);
  enc_wipe(ipad, sizeof ipad);
  enc_wipe(opad, sizeof opad);
  enc_wipe(inner, sizeof inner);
}

PinoString pino_hmac_sha256_hex(PinoString key, PinoString msg) {
  uint8_t digest[32];
  pino_hmac_sha256_bytes((const uint8_t*)pino_str_data(&key), pino_str_len(&key),
                         (const uint8_t*)pino_str_data(&msg), pino_str_len(&msg),
                         digest);
  return pino_hex_encode(digest, 32);
}

bool pino_constant_time_eq(const uint8_t* a, int64_t a_len,
                           const uint8_t* b, int64_t b_len) {
  if (a_len < 0 || b_len < 0) return false;
  if ((!a && a_len > 0) || (!b && b_len > 0)) return false;
  int64_t n = a_len < b_len ? a_len : b_len;
  uint8_t diff = 0;
  for (int64_t i = 0; i < n; i++) {
    diff |= (uint8_t)(a[i] ^ b[i]);
  }
  uint64_t len_diff = (uint64_t)a_len ^ (uint64_t)b_len;
  return ((uint64_t)diff | len_diff) == 0u;
}

/* ------------------------------------------------------------------------- */
/* RFC 3986 URL percent-encoding                                              */
/* ------------------------------------------------------------------------- */

static bool enc_is_unreserved(unsigned char c) {
  static const uint8_t table[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1,
    0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  };
  return table[c];
}

PinoString pino_url_encode(PinoString text) {
  int64_t n = pino_str_len(&text);
  if (n <= 0) return PINO_STR_EMPTY;
  const unsigned char* p = (const unsigned char*)pino_str_data(&text);
  int64_t out_len = n;
  for (int64_t i = 0; i < n; i++) {
    if (!enc_is_unreserved(p[i])) {
      if (out_len > PINO_STR_MAX_BYTES - 2) {
        pino_panic_cstr_at("Invalid input size for encoding.", PINO_HERE);
      }
      out_len += 2;
    }
  }
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)out_len <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(out_len);
  char* out = is_small ? small : buf->data;
  if (out_len == n) {
    memcpy(out, p, (size_t)n);
  } else {
    char* w = out;
    for (int64_t i = 0; i < n; i++) {
      unsigned char c = p[i];
      if (enc_is_unreserved(c)) {
        *w++ = (char)c;
      } else {
        *w++ = '%';
        *w++ = enc_hex_upper[c >> 4];
        *w++ = enc_hex_upper[c & 15u];
      }
    }
  }
  return is_small ? pino_str_make_inline_ascii(small, (size_t)out_len) : pino_strbuf_seal_ascii(buf, out_len);
}

static PinoStrResult enc_url_invalid(void) {
  static const char msg[] = "Invalid URL encoding.";
  PinoStrResult r = {0};
  r.err = PINO_STR_STATIC(msg, sizeof(msg) - 1);
  return r;
}

PinoStrResult pino_url_decode(PinoString text) {
  PinoStrResult r = {0};
  int64_t n = pino_str_len(&text);
  if (n <= 0) {
    r.ok = true;
    return r;
  }
  const char* p = pino_str_data(&text);
  int64_t out_len = 0;
  bool escaped = false;
  for (int64_t i = 0; i < n; i++) {
    if (p[i] == '%') {
      if (i + 2 >= n || enc_nibble(p[i + 1]) < 0 || enc_nibble(p[i + 2]) < 0) {
        return enc_url_invalid();
      }
      escaped = true;
      i += 2;
    }
    out_len++;
  }
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)out_len <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(out_len);
  char* out = is_small ? small : buf->data;
  if (!escaped) {
    memcpy(out, p, (size_t)n);
  } else {
    char* w = out;
    for (int64_t i = 0; i < n; i++) {
      if (p[i] == '%') {
        int hi = enc_nibble(p[i + 1]);
        int lo = enc_nibble(p[i + 2]);
        *w++ = (char)((hi << 4) | lo);
        i += 2;
      } else {
        *w++ = p[i];
      }
    }
  }
  r.ok = true;
  r.value = is_small ? pino_str_make_inline(small, (size_t)out_len) : pino_strbuf_seal(buf, out_len);
  return r;
}

/* ------------------------------------------------------------------------- */
/* RFC 4122 UUID v4                                                           */
/* ------------------------------------------------------------------------- */

#ifdef _WIN32
typedef BOOLEAN (WINAPI *PinoRtlGenRandomFn)(PVOID, ULONG);
typedef char pino_assert_rtlgenrandom_size[(sizeof(FARPROC) == sizeof(PinoRtlGenRandomFn)) ? 1 : -1];

static PinoRtlGenRandomFn enc_get_rtl_gen_random(void) {
  static PinoRtlGenRandomFn cached = NULL;
#if defined(__GNUC__) || defined(__clang__)
  PinoRtlGenRandomFn fn = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
#else
  PinoRtlGenRandomFn fn = cached;
#endif
  if (fn != NULL) return fn;
  HMODULE mod = LoadLibraryA("advapi32.dll");
  if (mod == NULL) return NULL;
  FARPROC proc = GetProcAddress(mod, "SystemFunction036");
  if (proc == NULL) return NULL;
  memcpy(&fn, &proc, sizeof fn);
#if defined(__GNUC__) || defined(__clang__)
  __atomic_store_n(&cached, fn, __ATOMIC_RELEASE);
#else
  cached = fn;
#endif
  return fn;
}

static bool enc_csprng_fill(uint8_t* out, size_t n) {
  PinoRtlGenRandomFn fn = enc_get_rtl_gen_random();
  if (fn == NULL) return false;
  const size_t max_chunk = 0x40000000u;
  size_t off = 0;
  while (off < n) {
    size_t chunk = n - off;
    if (chunk > max_chunk) chunk = max_chunk;
    if (fn(out + off, (ULONG)chunk) == 0) return false;
    off += chunk;
  }
  return true;
}
#else
static bool enc_csprng_fill(uint8_t* out, size_t n) {
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd < 0) return false;
  size_t got = 0;
  while (got < n) {
    ssize_t r = read(fd, out + got, n - got);
    if (r < 0) {
      if (errno == EINTR) continue;
      close(fd);
      return false;
    }
    if (r == 0) {
      close(fd);
      return false;
    }
    got += (size_t)r;
  }
  close(fd);
  return true;
}
#endif

bool pino_random_bytes(uint8_t* out, int64_t len) {
  if (len < 0) return false;
  if (len == 0) return true;
  if (!out || (uint64_t)len > SIZE_MAX) return false;
  return enc_csprng_fill(out, (size_t)len);
}

PinoString pino_uuid_v4(void) {
  uint8_t b[16];
  if (!enc_csprng_fill(b, sizeof b)) {
    pino_panic_cstr_at("OS random source failed.", PINO_HERE);
  }
  b[6] = (uint8_t)((b[6] & 0x0Fu) | 0x40u);
  b[8] = (uint8_t)((b[8] & 0x3Fu) | 0x80u);
  PinoStrBuf* buf = pino_strbuf_alloc(36);
  char* w = buf->data;
  for (int i = 0; i < 16; i++) {
    *w++ = enc_hex[b[i] >> 4];
    *w++ = enc_hex[b[i] & 15u];
    if (i == 3 || i == 5 || i == 7 || i == 9) {
      *w++ = '-';
    }
  }
  return pino_strbuf_seal_ascii(buf, 36);
}

/* ------------------------------------------------------------------------- */
/* Locale- and TZ-invariant ISO-8601 UTC DateTime                             */
/* ------------------------------------------------------------------------- */

/* Howard Hinnant's civil_from_days / days_from_civil (public domain). */
static void enc_civil_from_days(int64_t z, int64_t* y_out, unsigned* m_out, unsigned* d_out) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  uint64_t doe = (uint64_t)(z - era * 146097);
  uint64_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  int64_t y = (int64_t)yoe + era * 400;
  uint64_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  uint64_t mp = (5u * doy + 2u) / 153u;
  unsigned d = (unsigned)(doy - (153u * mp + 2u) / 5u + 1u);
  unsigned m = (unsigned)(mp < 10u ? mp + 3u : mp - 9u);
  y += (m <= 2u);
  *y_out = y;
  *m_out = m;
  *d_out = d;
}

static int64_t enc_days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= (m <= 2u);
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  uint64_t yoe = (uint64_t)(y - era * 400);
  uint64_t m_adj = m > 2u ? (uint64_t)(m - 3u) : (uint64_t)(m + 9u);
  uint64_t doy = (153u * m_adj + 2u) / 5u + d - 1u;
  uint64_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

static void enc_write_digits(char* dst, unsigned v, int width) {
  for (int i = width - 1; i >= 0; i--) {
    dst[i] = (char)('0' + (v % 10u));
    v /= 10u;
  }
}

PinoString pino_format_iso8601(int64_t unix_ms) {
  static const int64_t ms_per_day = 86400000;
  int64_t min_ms = enc_days_from_civil(0, 1, 1) * ms_per_day;
  int64_t max_ms = enc_days_from_civil(9999, 12, 31) * ms_per_day + (ms_per_day - 1);
  if (unix_ms < min_ms) unix_ms = min_ms;
  if (unix_ms > max_ms) unix_ms = max_ms;

  int64_t days = unix_ms / ms_per_day;
  int64_t rem = unix_ms % ms_per_day;
  if (rem < 0) {
    rem += ms_per_day;
    days -= 1;
  }

  int64_t y = 0;
  unsigned mo = 0, d = 0;
  enc_civil_from_days(days, &y, &mo, &d);
  unsigned ms = (unsigned)(rem % 1000);
  unsigned sec_of_day = (unsigned)(rem / 1000);
  unsigned hh = sec_of_day / 3600u;
  unsigned mm = (sec_of_day % 3600u) / 60u;
  unsigned ss = sec_of_day % 60u;

  PinoStrBuf* buf = pino_strbuf_alloc(24);
  char* w = buf->data;
  enc_write_digits(w + 0, (unsigned)y, 4);
  w[4] = '-';
  enc_write_digits(w + 5, mo, 2);
  w[7] = '-';
  enc_write_digits(w + 8, d, 2);
  w[10] = 'T';
  enc_write_digits(w + 11, hh, 2);
  w[13] = ':';
  enc_write_digits(w + 14, mm, 2);
  w[16] = ':';
  enc_write_digits(w + 17, ss, 2);
  w[19] = '.';
  enc_write_digits(w + 20, ms, 3);
  w[23] = 'Z';
  return pino_strbuf_seal_ascii(buf, 24);
}

static bool enc_is_leap_year(unsigned y) {
  return (y % 4u == 0u && y % 100u != 0u) || (y % 400u == 0u);
}

static unsigned enc_days_in_month(unsigned y, unsigned m) {
  static const unsigned dim[12] = {31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u};
  if (m == 2u && enc_is_leap_year(y)) return 29u;
  return dim[m - 1u];
}

static bool enc_parse_digits(const char* p, int count, unsigned* out) {
  unsigned v = 0;
  for (int i = 0; i < count; i++) {
    unsigned char c = (unsigned char)p[i];
    if (c < '0' || c > '9') return false;
    v = v * 10u + (unsigned)(c - '0');
  }
  *out = v;
  return true;
}

static PinoIntResult enc_iso_invalid(void) {
  static const char msg[] = "Invalid ISO-8601 timestamp.";
  PinoIntResult r = {0};
  r.err = PINO_STR_STATIC(msg, sizeof(msg) - 1);
  return r;
}

PinoIntResult pino_parse_iso8601(PinoString text) {
  int64_t n = pino_str_len(&text);
  const char* p = pino_str_data(&text);
  if (n < 20) return enc_iso_invalid();

  unsigned y = 0, mo = 0, d = 0, hh = 0, mm = 0, ss = 0;
  if (!enc_parse_digits(p + 0, 4, &y) || p[4] != '-' ||
      !enc_parse_digits(p + 5, 2, &mo) || p[7] != '-' ||
      !enc_parse_digits(p + 8, 2, &d) || p[10] != 'T' ||
      !enc_parse_digits(p + 11, 2, &hh) || p[13] != ':' ||
      !enc_parse_digits(p + 14, 2, &mm) || p[16] != ':' ||
      !enc_parse_digits(p + 17, 2, &ss)) {
    return enc_iso_invalid();
  }
  if (mo < 1u || mo > 12u || d < 1u || d > enc_days_in_month(y, mo) ||
      hh > 23u || mm > 59u || ss > 59u) {
    return enc_iso_invalid();
  }

  int64_t idx = 19;
  unsigned ms = 0;
  if (idx < n && p[idx] == '.') {
    idx++;
    int frac = 0;
    unsigned scale = 100u;
    while (idx < n && p[idx] >= '0' && p[idx] <= '9') {
      if (frac >= 3) return enc_iso_invalid();
      ms += (unsigned)(p[idx] - '0') * scale;
      scale /= 10u;
      frac++;
      idx++;
    }
    if (frac == 0) return enc_iso_invalid();
  }

  if (idx >= n) return enc_iso_invalid();
  int64_t offset_ms = 0;
  if (p[idx] == 'Z') {
    idx++;
  } else if (p[idx] == '+' || p[idx] == '-') {
    int64_t sign = (p[idx] == '+') ? 1 : -1;
    if (idx + 6 != n || p[idx + 3] != ':') return enc_iso_invalid();
    unsigned oh = 0, om = 0;
    if (!enc_parse_digits(p + idx + 1, 2, &oh) ||
        !enc_parse_digits(p + idx + 4, 2, &om) ||
        oh > 23u || om > 59u) {
      return enc_iso_invalid();
    }
    offset_ms = sign * ((int64_t)oh * 3600 + (int64_t)om * 60) * 1000;
    idx += 6;
  } else {
    return enc_iso_invalid();
  }
  if (idx != n) return enc_iso_invalid();

  int64_t days = enc_days_from_civil((int64_t)y, mo, d);
  int64_t day_ms = ((int64_t)hh * 3600 + (int64_t)mm * 60 + (int64_t)ss) * 1000 + (int64_t)ms;
  PinoIntResult r = {0};
  r.ok = true;
  r.value = days * 86400000 + day_ms - offset_ms;
  return r;
}
