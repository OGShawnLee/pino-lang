/* RFC 4648 sections 3, 4 and 8. FIPS 180-4 section 6.2. */
#include "pino_encoding.h"

static const char enc_hex[] = "0123456789abcdef";
static const char enc_base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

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
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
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
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

PinoBytesResult pino_base64_decode(PinoString s) {
  const char* p = pino_str_data(&s);
  int64_t n = pino_str_len(&s);
  if (!n) return enc_bytes(0);
  if (n % 4) return enc_invalid("Invalid Base64 input.");
  int pad = p[n - 1] == '=' ? (p[n - 2] == '=' ? 2 : 1) : 0;
  PinoBytesResult r = enc_bytes(n / 4 * 3 - pad);
  uint8_t* out = r.data;
  for (int64_t i = 0; i < n; i += 4) {
    int skip = i + 4 == n ? pad : 0;
    int a = enc_sextet(p[i]), b = enc_sextet(p[i + 1]);
    int c = skip == 2 ? 0 : enc_sextet(p[i + 2]);
    int d = skip ? 0 : enc_sextet(p[i + 3]);
    /* Only the final quantum can have padding. Its unused bits must be zero. */
    if (a < 0 || b < 0 || c < 0 || d < 0 || (skip == 2 && (b & 15)) || (skip == 1 && (c & 3))) {
      pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
      return enc_invalid("Invalid Base64 input.");
    }
    *out++ = (uint8_t)((a << 2) | (b >> 4));
    if (skip < 2) *out++ = (uint8_t)((b << 4) | (c >> 2));
    if (!skip) *out++ = (uint8_t)((c << 6) | d);
  }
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
  uint32_t w[64];
  for (int i = 0; i < 16; i++) {
    const uint8_t* p = block + 4 * i;
    w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
  }
  for (int i = 16; i < 64; i++) {
    uint32_t x = w[i - 15], y = w[i - 2];
    uint32_t s0 = enc_rotr(x, 7) ^ enc_rotr(x, 18) ^ (x >> 3);
    uint32_t s1 = enc_rotr(y, 17) ^ enc_rotr(y, 19) ^ (y >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
  uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
  for (int i = 0; i < 64; i++) {
    uint32_t upper = enc_rotr(e, 6) ^ enc_rotr(e, 11) ^ enc_rotr(e, 25);
    uint32_t lower = enc_rotr(a, 2) ^ enc_rotr(a, 13) ^ enc_rotr(a, 22);
    uint32_t t1 = h + upper + ((e & f) ^ (~e & g)) + enc_k[i] + w[i];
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

PinoString pino_sha256_bytes(const uint8_t* data, int64_t len) {
  enc_check(data, len, (int64_t)(UINT64_MAX / 8));
  uint32_t state[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                       0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  uint64_t bits = (uint64_t)len * 8;
  while (len >= 64) {
    enc_sha256_block(state, data);
    data += 64;
    len -= 64;
  }
  /* Append the one bit and big-endian length in one or two final blocks. */
  uint8_t tail[128] = {0};
  if (len) memcpy(tail, data, (size_t)len);
  tail[len] = 0x80;
  int end = len < 56 ? 64 : 128;
  for (int i = 0; i < 8; i++) tail[end - 1 - i] = (uint8_t)(bits >> (8 * i));
  enc_sha256_block(state, tail);
  if (end == 128) enc_sha256_block(state, tail + 64);
  uint8_t digest[32];
  for (int i = 0; i < 32; i++) digest[i] = (uint8_t)(state[i / 4] >> (24 - 8 * (i % 4)));
  return pino_hex_encode(digest, 32);
}

PinoString pino_sha256_str(PinoString s) {
  return pino_sha256_bytes((const uint8_t*)pino_str_data(&s), pino_str_len(&s));
}
