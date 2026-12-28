/* Value formatting, PinoStringBuilder, int/float parsing, PinoVec_string, and split. */
/* Included from pino_str.c as a single C99 translation unit. */

/* ------------------------------------------------------------------------- */
/* Formatting and parsing                                                     */
/* ------------------------------------------------------------------------- */

/* Write backwards into caller storage, including the sign of INT64_MIN. */
static char* str_write_i64(char* end, int64_t v) {
  char* p = end;
  uint64_t u = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
  do {
    *--p = (char)('0' + (int)(u % 10u));
    u /= 10u;
  } while (u != 0);
  if (v < 0) {
    *--p = '-';
  }
  return p;
}

PinoString pino_i64_to_str(int64_t v) {
  char buf[24];
  char* end = buf + sizeof buf;
  char* p = str_write_i64(end, v);
  return pino_str_from_bytes(p, end - p);
}

struct PinoStringBuilder {
  PinoRcHeader hdr;
  PinoStrBuf* buf;
};

static void sb_check_size(int64_t cap) {
  if (cap > PINO_STR_MAX_BYTES) pino_panic_cstr_at("The string is too long.", PINO_HERE);
}

PinoStringBuilder* pino_sb_new(int64_t cap) {
  sb_check_size(cap);
  PinoStringBuilder* sb = PINO_RC_ALLOC(pino_cur_alloc, sizeof *sb, 0, 0, "string builder");
  sb->buf = pino_strbuf_alloc(cap);
  return sb;
}

PinoStringBuilder* pino_sb_retain(PinoStringBuilder* sb) {
  pino_rc_inc(&sb->hdr);
  return sb;
}

void pino_sb_release(PinoStringBuilder* sb) {
  if (sb != NULL && pino_rc_dec(&sb->hdr)) {
    if (pino_rc_dec(&sb->buf->hdr)) pino_str_free_buf(sb->buf);
    pino_dealloc(pino_cur_alloc, sb, sizeof *sb);
  }
}

void pino_sb_reserve(PinoStringBuilder* sb, int64_t capacity) {
  PinoStrBuf* b = sb->buf;
  if (capacity <= b->cap) return;
  sb_check_size(capacity);
  int64_t next = b->cap < 16 ? 32 : b->cap * 2;
  if (next < capacity || next > PINO_STR_MAX_BYTES) next = capacity;
  sb->buf = PINO_REALLOC(pino_cur_alloc, b, strbuf_total_size(b->cap), strbuf_total_size(next), "string buffer");
  sb->buf->cap = next;
}

/* The builder owns the sole reference to its buffer. Source strings,
 * including earlier snapshots, remain valid across growth. */
static char* sb_extend(PinoStringBuilder* sb, int64_t count) {
  int64_t offset = sb->buf->used;
  pino_sb_reserve(sb, offset + count);
  sb->buf->used += count;
  sb->buf->data[sb->buf->used] = '\0';
  return sb->buf->data + offset;
}

void pino_sb_write_str(PinoStringBuilder* sb, PinoString s) {
  int64_t len = pino_str_len(&s);
  memcpy(sb_extend(sb, len), pino_str_data(&s), (size_t)len);
}

void pino_sb_write_line(PinoStringBuilder* sb, PinoString s) {
  int64_t len = pino_str_len(&s);
  char* dst = sb_extend(sb, len + 1);
  memcpy(dst, pino_str_data(&s), (size_t)len);
  dst[len] = '\n';
}

void pino_sb_write_byte(PinoStringBuilder* sb, uint8_t byte) {
  *sb_extend(sb, 1) = (char)byte;
}

void pino_sb_write_int(PinoStringBuilder* sb, int64_t value) {
  int width = value < 0 ? 2 : 1;
  for (int64_t n = value; n <= -10 || n >= 10; n /= 10) width++;
  str_write_i64(sb_extend(sb, width) + width, value);
}

void pino_sb_clear(PinoStringBuilder* sb) {
  sb->buf->used = 0;
  sb->buf->data[0] = '\0';
}

int64_t pino_sb_len(const PinoStringBuilder* sb) { return sb->buf->used; }

PinoString pino_sb_to_string(const PinoStringBuilder* sb) {
  return pino_str_from_bytes(sb->buf->data, sb->buf->used);
}

/* Formats a finite double into `out` matching .NET InvariantCulture + D-022 (".0"). */
size_t pino_format_f64_buf(double v, char out[64]) {
  uint64_t bits = 0;
  memcpy(&bits, &v, sizeof bits);
  bool neg = (bits >> 63) != 0;
  if (v == 0.0) {
    if (neg) {
      memcpy(out, "-0.0", 4u);
      return 4u;
    }
    memcpy(out, "0.0", 3u);
    return 3u;
  }

  double av = neg ? -v : v;
  char ebuf[64];
  int e_len = 0;
  for (int prec = 1; prec <= 17; prec++) {
    e_len = snprintf(ebuf, sizeof ebuf, "%.*e", prec - 1, av);
    if (prec == 17 || strtod(ebuf, NULL) == av) {
      break;
    }
  }
  if (e_len <= 0) {
    memcpy(out, "0.0", 3u);
    return 3u;
  }
  if (e_len >= (int)sizeof ebuf) {
    e_len = (int)sizeof ebuf - 1;
  }

  /* Parse mantissa digits and base-10 exponent from snprintf("%.*e") output. */
  char digits[32];
  int ndigits = 0;
  int i = 0;
  while (i < e_len && ebuf[i] != 'e' && ebuf[i] != 'E') {
    if (ebuf[i] >= '0' && ebuf[i] <= '9' && ndigits < (int)sizeof digits) {
      digits[ndigits++] = ebuf[i];
    }
    i++;
  }
  while (ndigits > 1 && digits[ndigits - 1] == '0') {
    ndigits--;
  }

  int exp10 = 0;
  if (i < e_len && (ebuf[i] == 'e' || ebuf[i] == 'E')) {
    exp10 = atoi(ebuf + i + 1);
  }

  size_t pos = 0u;
  if (neg) {
    out[pos++] = '-';
  }

  if (exp10 < -4 || exp10 >= 17) {
    out[pos++] = digits[0];
    if (ndigits > 1) {
      out[pos++] = '.';
      memcpy(out + pos, digits + 1, (size_t)(ndigits - 1));
      pos += (size_t)(ndigits - 1);
    }
    out[pos++] = 'E';
    out[pos++] = exp10 < 0 ? '-' : '+';
    int abs_exp = exp10 < 0 ? -exp10 : exp10;
    if (abs_exp >= 100) {
      out[pos++] = (char)('0' + (abs_exp / 100));
      out[pos++] = (char)('0' + ((abs_exp / 10) % 10));
      out[pos++] = (char)('0' + (abs_exp % 10));
    } else {
      out[pos++] = (char)('0' + (abs_exp / 10));
      out[pos++] = (char)('0' + (abs_exp % 10));
    }
  } else if (exp10 < 0) {
    out[pos++] = '0';
    out[pos++] = '.';
    for (int z = 0; z < -exp10 - 1; z++) {
      out[pos++] = '0';
    }
    memcpy(out + pos, digits, (size_t)ndigits);
    pos += (size_t)ndigits;
  } else {
    int int_digits = exp10 + 1;
    if (ndigits <= int_digits) {
      memcpy(out + pos, digits, (size_t)ndigits);
      pos += (size_t)ndigits;
      for (int z = ndigits; z < int_digits; z++) {
        out[pos++] = '0';
      }
      out[pos++] = '.';
      out[pos++] = '0';
    } else {
      memcpy(out + pos, digits, (size_t)int_digits);
      pos += (size_t)int_digits;
      out[pos++] = '.';
      memcpy(out + pos, digits + int_digits, (size_t)(ndigits - int_digits));
      pos += (size_t)(ndigits - int_digits);
    }
  }
  return pos;
}

PinoString pino_f64_to_str(double v) {
  if (v != v) {
    return PINO_STR_LIT("NaN");
  }
  if (v > 1.7976931348623157e308) {
    return PINO_STR_LIT("Infinity");
  }
  if (v < -1.7976931348623157e308) {
    return PINO_STR_LIT("-Infinity");
  }
  char out[64];
  size_t n = pino_format_f64_buf(v, out);
  return pino_str_from_bytes(out, (int64_t)n);
}

PinoString pino_bool_to_str(bool v) { return v ? PINO_STR_LIT("true") : PINO_STR_LIT("false"); }

PinoString pino_rune_to_str(int32_t r) {
  char enc[4];
  int n = pino_utf8_encode(r, enc);
  return pino_str_from_bytes(enc, n);
}

PinoString pino_handle_to_str(PinoHandle h) {
  char buf[48];
  int n = snprintf(buf, sizeof buf, "Handle(%lu, %lu)", (unsigned long)h.index, (unsigned long)h.gen);
  return pino_str_from_bytes(buf, n);
}

/* Copies the trimmed text of `s` into buf (NUL terminated). Returns false when it does not fit. */
static bool trimmed_copy(PinoString s, char* buf, size_t cap, size_t* len_out) {
  const char* p = pino_str_data(&s);
  int64_t len = pino_str_len(&s);
  while (len > 0 && is_space(*p)) {
    p++;
    len--;
  }
  while (len > 0 && is_space(p[len - 1])) {
    len--;
  }
  if (len <= 0 || (size_t)len >= cap) {
    return false;
  }
  memcpy(buf, p, (size_t)len);
  buf[len] = '\0';
  *len_out = (size_t)len;
  return memchr(buf, '\0', (size_t)len) == NULL;
}

bool pino_parse_int(PinoString s, int64_t* out) {
  char buf[64];
  size_t len = 0;
  if (!trimmed_copy(s, buf, sizeof buf, &len)) {
    return false;
  }
  /* Hand-written so it behaves the same on every C runtime (msvcrt has no strtoll). */
  size_t i = 0;
  bool negative = false;
  if (buf[0] == '+' || buf[0] == '-') {
    negative = buf[0] == '-';
    i = 1;
  }
  if (i >= len) {
    return false;
  }
  uint64_t limit = negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
  uint64_t acc = 0;
  for (; i < len; i++) {
    if (buf[i] < '0' || buf[i] > '9') {
      return false;
    }
    uint64_t digit = (uint64_t)(buf[i] - '0');
    if (acc > (limit - digit) / 10u) {
      return false; /* does not fit in a 64-bit integer */
    }
    acc = acc * 10u + digit;
  }
  *out = negative ? (int64_t)(0u - acc) : (int64_t)acc;
  return true;
}

bool pino_parse_float(PinoString s, double* out) {
  char buf[128];
  size_t len = 0;
  if (!trimmed_copy(s, buf, sizeof buf, &len)) {
    return false;
  }
  for (size_t i = 0; i < len; i++) {
    char c = buf[i];
    if (!((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E')) {
      return false;
    }
  }
  char* end = NULL;
  double v = strtod(buf, &end);
  if (end != buf + len) {
    return false;
  }
  *out = v;
  return true;
}

static PinoString format_parse_error(PinoString input, const char* suffix) {
  PinoString parts[3] = {
      PINO_STR_LIT("Cannot convert '"),
      input,
      PINO_STR_STATIC(suffix, (int64_t)strlen(suffix)),
  };
  return pino_str_concat_n(parts, 3);
}

PinoString pino_parse_int_error(PinoString input) { return format_parse_error(input, "' to an int."); }

PinoString pino_parse_float_error(PinoString input) { return format_parse_error(input, "' to a float."); }

/* ------------------------------------------------------------------------- */
/* Vector of strings and split                                                */
/* ------------------------------------------------------------------------- */

PinoVec_string pino_vec_string_empty = {PINO_RC_IMMORTAL_HDR, 0, 0, NULL};

PinoVec_string* pino_vec_string_new(int64_t cap) {
  PinoVec_string* v =
      (PinoVec_string*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(PinoVec_string), 0, 0, "vector of strings");
  v->len = 0;
  v->cap = 0;
  v->data = NULL;
  if (cap > 0) {
    v->data = (PinoString*)PINO_ALLOC(pino_cur_alloc, (size_t)cap * sizeof(PinoString), "string vector elements");
    v->cap = cap;
  }
  return v;
}

void pino_vec_string_release(PinoVec_string* v) {
  if (v == NULL || !pino_rc_dec(&v->hdr)) {
    return;
  }
  for (int64_t i = 0; i < v->len; i++) {
    pino_str_release(v->data[i]);
  }
  if (v->data != NULL) {
    pino_dealloc(pino_cur_alloc, v->data, (size_t)v->cap * sizeof(PinoString));
  }
  pino_dealloc(pino_cur_alloc, v, sizeof(PinoVec_string));
}

void pino_vec_string_push(PinoVec_string** vp, PinoString s) {
  PinoVec_string* v = *vp;
  if (v->hdr.rc != 1) { /* shared, atomic, or the immortal empty singleton: copy first */
    PinoVec_string* copy = pino_vec_string_new(v->len + 4);
    for (int64_t i = 0; i < v->len; i++) {
      copy->data[i] = pino_str_retain(v->data[i]);
    }
    copy->len = v->len;
    pino_vec_string_release(v);
    *vp = copy;
    v = copy;
  }
  if (v->len == v->cap) {
    int64_t new_cap = v->cap < 4 ? 4 : v->cap * 2;
    v->data = (PinoString*)PINO_REALLOC(pino_cur_alloc, v->data, (size_t)v->cap * sizeof(PinoString),
                                        (size_t)new_cap * sizeof(PinoString), "string vector elements");
    v->cap = new_cap;
  }
  v->data[v->len++] = s;
}

PinoVec_string* pino_str_split(PinoString s, PinoString sep) {
  int64_t slen = pino_str_len(&s);
  if (slen == 0) {
    return &pino_vec_string_empty;
  }
  const char* base = pino_str_data(&s);
  int64_t seplen = pino_str_len(&sep);
  PinoVec_string* v = pino_vec_string_new(4);
  if (seplen == 0) { /* one slice per rune (1..4 bytes -> always inline SSO) */
    int64_t i = 0;
    while (i < slen) {
      int64_t next = i + 1;
      while (next < slen && (((unsigned char)base[next]) & 0xC0u) == 0x80u) {
        next++;
      }
      pino_vec_string_push(&v, pino_str_make_inline(base + i, (size_t)(next - i)));
      i = next;
    }
    return v;
  }
  const char* sepdata = pino_str_data(&sep);
  const char* cur = base;
  int64_t rem = slen;
  for (;;) {
    const char* pos = find_bytes(cur, rem, sepdata, seplen);
    if (pos == NULL) break;
    pino_vec_string_push(&v, pino_str_slice_from(&s, cur - base, pos - cur));
    int64_t adv = (pos - cur) + seplen;
    cur += adv;
    rem -= adv;
  }
  pino_vec_string_push(&v, pino_str_slice_from(&s, cur - base, rem));
  return v;
}
