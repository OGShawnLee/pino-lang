/* Hexadecimal, Base64, Base64url, and RFC 3986 URL percent-encoding. */
/* Included from pino_encoding.c as a single C99 translation unit. */

#define ENC_HEX_ROW(c) \
  c,'0', c,'1', c,'2', c,'3', c,'4', c,'5', c,'6', c,'7', \
  c,'8', c,'9', c,'a', c,'b', c,'c', c,'d', c,'e', c,'f'
static const char k_hex_pairs[512] = {
  ENC_HEX_ROW('0'), ENC_HEX_ROW('1'), ENC_HEX_ROW('2'), ENC_HEX_ROW('3'),
  ENC_HEX_ROW('4'), ENC_HEX_ROW('5'), ENC_HEX_ROW('6'), ENC_HEX_ROW('7'),
  ENC_HEX_ROW('8'), ENC_HEX_ROW('9'), ENC_HEX_ROW('a'), ENC_HEX_ROW('b'),
  ENC_HEX_ROW('c'), ENC_HEX_ROW('d'), ENC_HEX_ROW('e'), ENC_HEX_ROW('f')
};
#undef ENC_HEX_ROW

PinoString pino_hex_encode(const uint8_t* data, int64_t len) {
  enc_check(data, len, PINO_STR_MAX_BYTES / 2);
  int64_t n = len * 2;
  char small[PINO_STR_INLINE_CAP];
  bool is_small = (uint64_t)n <= PINO_STR_INLINE_MAX;
  PinoStrBuf* buf = is_small ? NULL : pino_strbuf_alloc(n);
  char* out = is_small ? small : buf->data;
  for (int64_t i = 0; i < len; i++) {
    memcpy(out + 2 * i, k_hex_pairs + 2 * data[i], 2);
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
    if ((hi | lo) < 0) {
      pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
      return enc_invalid("Invalid hexadecimal input.");
    }
    r.data[i / 2] = (uint8_t)((hi << 4) | lo);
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
  /* Only the final quantum can have padding. Its unused bits must be zero. */
  int la = enc_sextet(p[body]), lb = enc_sextet(p[body + 1]);
  int lc = pad == 2 ? 0 : enc_sextet(p[body + 2]);
  int ld = pad ? 0 : enc_sextet(p[body + 3]);
  if ((la | lb | lc | ld) < 0 || (pad == 2 && (lb & 15)) || (pad == 1 && (lc & 3))) {
    return enc_invalid("Invalid Base64 input.");
  }
  int64_t out_len = n / 4 * 3 - pad;
  uint8_t stack[384];
  if (out_len <= (int64_t)sizeof stack) {
    /* Single-pass decode into stack storage so invalid payloads never hit the heap. */
    uint8_t* w = stack;
    for (int64_t i = 0; i < body; i += 4) {
      int a = enc_sextet(p[i]), b = enc_sextet(p[i + 1]);
      int c = enc_sextet(p[i + 2]), d = enc_sextet(p[i + 3]);
      if ((a | b | c | d) < 0) return enc_invalid("Invalid Base64 input.");
      uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
      w[0] = (uint8_t)(v >> 16);
      w[1] = (uint8_t)(v >> 8);
      w[2] = (uint8_t)v;
      w += 3;
    }
    uint32_t tv = ((uint32_t)la << 18) | ((uint32_t)lb << 12) | ((uint32_t)lc << 6) | (uint32_t)ld;
    *w++ = (uint8_t)(tv >> 16);
    if (pad < 2) *w++ = (uint8_t)(tv >> 8);
    if (!pad) *w++ = (uint8_t)tv;
    PinoBytesResult r = enc_bytes(out_len);
    memcpy(r.data, stack, (size_t)out_len);
    return r;
  }
  /* Large payloads: validate before allocating so invalid inputs never hit the heap. */
  for (int64_t i = 0; i < body; i += 4) {
    if ((enc_sextet(p[i]) | enc_sextet(p[i + 1]) | enc_sextet(p[i + 2]) | enc_sextet(p[i + 3])) < 0) {
      return enc_invalid("Invalid Base64 input.");
    }
  }
  PinoBytesResult r = enc_bytes(out_len);
  uint8_t* out = r.data;
  for (int64_t i = 0; i < body; i += 4) {
    uint32_t v = ((uint32_t)enc_sextet(p[i]) << 18) | ((uint32_t)enc_sextet(p[i + 1]) << 12) |
                 ((uint32_t)enc_sextet(p[i + 2]) << 6) | (uint32_t)enc_sextet(p[i + 3]);
    out[0] = (uint8_t)(v >> 16);
    out[1] = (uint8_t)(v >> 8);
    out[2] = (uint8_t)v;
    out += 3;
  }
  uint32_t tv = ((uint32_t)la << 18) | ((uint32_t)lb << 12) | ((uint32_t)lc << 6) | (uint32_t)ld;
  *out++ = (uint8_t)(tv >> 16);
  if (pad < 2) *out++ = (uint8_t)(tv >> 8);
  if (!pad) *out++ = (uint8_t)tv;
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
  int ta = 0, tb = 0, tc = 0;
  if (rem == 2) {
    ta = enc_sextet_url(p[full]);
    tb = enc_sextet_url(p[full + 1]);
    if ((ta | tb) < 0 || (tb & 15)) return enc_base64url_invalid();
  } else if (rem == 3) {
    ta = enc_sextet_url(p[full]);
    tb = enc_sextet_url(p[full + 1]);
    tc = enc_sextet_url(p[full + 2]);
    if ((ta | tb | tc) < 0 || (tc & 3)) return enc_base64url_invalid();
  }
  int64_t out_len = (n / 4) * 3 + (rem == 0 ? 0 : rem - 1);
  char stack[384];
  if (out_len <= (int64_t)sizeof stack) {
    /* Single-pass decode into stack storage so invalid payloads never hit the heap. */
    char* w = stack;
    for (int64_t i = 0; i < full; i += 4) {
      int a = enc_sextet_url(p[i]), b = enc_sextet_url(p[i + 1]);
      int c = enc_sextet_url(p[i + 2]), d = enc_sextet_url(p[i + 3]);
      if ((a | b | c | d) < 0) return enc_base64url_invalid();
      uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
      w[0] = (char)(uint8_t)(v >> 16);
      w[1] = (char)(uint8_t)(v >> 8);
      w[2] = (char)(uint8_t)v;
      w += 3;
    }
    if (rem >= 2) {
      uint32_t tv = ((uint32_t)ta << 18) | ((uint32_t)tb << 12) | ((uint32_t)tc << 6);
      *w++ = (char)(uint8_t)(tv >> 16);
      if (rem == 3) *w++ = (char)(uint8_t)(tv >> 8);
    }
    r.ok = true;
    if ((uint64_t)out_len <= PINO_STR_INLINE_MAX) {
      r.value = pino_str_make_inline(stack, (size_t)out_len);
    } else {
      PinoStrBuf* buf = pino_strbuf_alloc(out_len);
      memcpy(buf->data, stack, (size_t)out_len);
      r.value = pino_strbuf_seal(buf, out_len);
    }
    return r;
  }
  /* Large payloads: validate before allocating so invalid inputs never hit the heap. */
  for (int64_t i = 0; i < full; i += 4) {
    if ((enc_sextet_url(p[i]) | enc_sextet_url(p[i + 1]) |
         enc_sextet_url(p[i + 2]) | enc_sextet_url(p[i + 3])) < 0) {
      return enc_base64url_invalid();
    }
  }
  PinoStrBuf* buf = pino_strbuf_alloc(out_len);
  char* out = buf->data;
  for (int64_t i = 0; i < full; i += 4) {
    uint32_t v = ((uint32_t)enc_sextet_url(p[i]) << 18) | ((uint32_t)enc_sextet_url(p[i + 1]) << 12) |
                 ((uint32_t)enc_sextet_url(p[i + 2]) << 6) | (uint32_t)enc_sextet_url(p[i + 3]);
    out[0] = (char)(uint8_t)(v >> 16);
    out[1] = (char)(uint8_t)(v >> 8);
    out[2] = (char)(uint8_t)v;
    out += 3;
  }
  if (rem >= 2) {
    uint32_t tv = ((uint32_t)ta << 18) | ((uint32_t)tb << 12) | ((uint32_t)tc << 6);
    *out++ = (char)(uint8_t)(tv >> 16);
    if (rem == 3) *out++ = (char)(uint8_t)(tv >> 8);
  }
  r.ok = true;
  r.value = pino_strbuf_seal(buf, out_len);
  return r;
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
  char stack[384];
  if (n <= (int64_t)sizeof stack) {
    /* Single-pass validate+decode into stack storage (0 heap allocs on invalid). */
    char* w = stack;
    for (int64_t i = 0; i < n; i++) {
      if (p[i] == '%') {
        if (i + 2 >= n) return enc_url_invalid();
        int hi = enc_nibble(p[i + 1]);
        int lo = enc_nibble(p[i + 2]);
        if ((hi | lo) < 0) return enc_url_invalid();
        *w++ = (char)((hi << 4) | lo);
        i += 2;
      } else {
        *w++ = p[i];
      }
    }
    int64_t out_len = (int64_t)(w - stack);
    r.ok = true;
    if ((uint64_t)out_len <= PINO_STR_INLINE_MAX) {
      r.value = pino_str_make_inline(stack, (size_t)out_len);
    } else {
      PinoStrBuf* buf = pino_strbuf_alloc(out_len);
      memcpy(buf->data, stack, (size_t)out_len);
      r.value = pino_strbuf_seal(buf, out_len);
    }
    return r;
  }
  /* Large inputs (> 384 B): validate before allocating so invalid inputs never hit the heap. */
  int64_t out_len = 0;
  bool escaped = false;
  for (int64_t i = 0; i < n; i++) {
    if (p[i] == '%') {
      if (i + 2 >= n || (enc_nibble(p[i + 1]) | enc_nibble(p[i + 2])) < 0) {
        return enc_url_invalid();
      }
      escaped = true;
      i += 2;
    }
    out_len++;
  }
  /* Every percent escape shrinks 3 input bytes to 1, so n > 384 implies out_len >= 129 > 22. */
  PinoStrBuf* buf = pino_strbuf_alloc(out_len);
  char* out = buf->data;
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
  r.value = pino_strbuf_seal(buf, out_len);
  return r;
}
