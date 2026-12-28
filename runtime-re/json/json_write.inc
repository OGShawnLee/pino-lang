/* Streaming compact UTF-8 JSON writer sealing into PinoString. */
/* Included from pino_json.c as a single C99 translation unit. */

/* ------------------------------------------------------------------------- */
/* Streaming compact UTF-8 JSON writer                                        */
/* ------------------------------------------------------------------------- */

static size_t json_strbuf_total_size(int64_t cap) { return sizeof(PinoStrBuf) + (size_t)cap + 1u; }

void pino_json_writer_init(PinoJsonWriter* w) {
  w->buf = NULL;
  w->len = 0u;
  w->inline_buf[0] = '\0';
}

void pino_json_writer_free(PinoJsonWriter* w) {
  if (w->buf != NULL) {
    if (pino_rc_dec(&w->buf->hdr)) {
      pino_str_free_buf(w->buf);
    }
    w->buf = NULL;
  }
  w->len = 0u;
}

PinoString pino_json_writer_finish(PinoJsonWriter* w) {
  size_t n = w->len;
  w->len = 0u;
  if (w->buf != NULL) {
    PinoStrBuf* b = w->buf;
    w->buf = NULL;
    return pino_strbuf_seal(b, (int64_t)n);
  }
  return pino_str_from_bytes(w->inline_buf, (int64_t)n);
}

static bool writer_reserve(PinoJsonWriter* w, size_t add) {
  size_t max_payload = SIZE_MAX - sizeof(PinoStrBuf) - 1u;
  if ((uint64_t)max_payload > (uint64_t)INT64_MAX) {
    max_payload = (size_t)INT64_MAX;
  }
  if (add > max_payload || w->len > max_payload - add) {
    return false;
  }
  size_t needed = w->len + add;
  if (w->buf == NULL) {
    if (needed <= PINO_STR_INLINE_MAX) {
      return true;
    }
    size_t cap = 64u;
    while (cap < needed) {
      if (cap > max_payload / 2u) {
        cap = needed;
        break;
      }
      cap *= 2u;
    }
    PinoStrBuf* b = pino_strbuf_alloc((int64_t)cap);
    if (w->len > 0u) {
      memcpy(b->data, w->inline_buf, w->len);
    }
    w->buf = b;
    return true;
  }

  size_t cur_cap = (size_t)w->buf->cap;
  if (needed <= cur_cap) {
    return true;
  }
  size_t new_cap = cur_cap < 64u ? 64u : cur_cap;
  while (new_cap < needed) {
    if (new_cap > max_payload / 2u) {
      new_cap = needed;
      break;
    }
    new_cap *= 2u;
  }
  w->buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, w->buf, json_strbuf_total_size(w->buf->cap),
                                     json_strbuf_total_size((int64_t)new_cap), "string buffer");
  w->buf->cap = (int64_t)new_cap;
  return true;
}

static bool writer_append_bytes(PinoJsonWriter* w, const char* bytes, size_t n) {
  if (n == 0u) {
    return true;
  }
  if (!writer_reserve(w, n)) {
    return false;
  }
  char* dst = w->buf != NULL ? w->buf->data : w->inline_buf;
  memcpy(dst + w->len, bytes, n);
  w->len += n;
  return true;
}

bool pino_json_write_char(PinoJsonWriter* w, char c) {
  if (!writer_reserve(w, 1u)) {
    return false;
  }
  char* dst = w->buf != NULL ? w->buf->data : w->inline_buf;
  dst[w->len++] = c;
  return true;
}

bool pino_json_write_null(PinoJsonWriter* w) { return writer_append_bytes(w, "null", 4u); }

bool pino_json_write_bool(PinoJsonWriter* w, bool value) {
  return value ? writer_append_bytes(w, "true", 4u) : writer_append_bytes(w, "false", 5u);
}

bool pino_json_write_number(PinoJsonWriter* w, double value) {
  if (!json_is_finite(value)) {
    return false;
  }
  if (w->buf != NULL && (size_t)w->buf->cap - w->len >= 64u) {
    w->len += pino_format_f64_buf(value, w->buf->data + w->len);
    return true;
  }
  char buf[64];
  size_t n = pino_format_f64_buf(value, buf);
  return writer_append_bytes(w, buf, n);
}

/* Returns true if any byte in `word` is < 0x20, '"', or '\\'. UTF-8 bytes >= 0x80 pass through. */
static inline bool json_word_needs_escape(uint64_t word) {
  const uint64_t lo = 0x0101010101010101ull;
  const uint64_t hi = 0x8080808080808080ull;
  uint64_t ctrl = (word - 0x2020202020202020ull) & ~word & hi;
  uint64_t q = word ^ 0x2222222222222222ull;
  uint64_t quote = (q - lo) & ~q & hi;
  uint64_t s = word ^ 0x5C5C5C5C5C5C5C5Cull;
  uint64_t slash = (s - lo) & ~s & hi;
  return (ctrl | quote | slash) != 0u;
}

bool pino_json_write_string(PinoJsonWriter* w, const char* utf8, size_t len) {
  static const char k_hex[] = "0123456789abcdef";
  if (len > 0u && utf8 == NULL) {
    return false;
  }
  if (len > SIZE_MAX - 2u || !writer_reserve(w, len + 2u)) {
    return false;
  }
  size_t i = 0u;
  while (i + 8u <= len) {
    uint64_t word = 0u;
    memcpy(&word, utf8 + i, 8u);
    if (json_word_needs_escape(word)) {
      break;
    }
    i += 8u;
  }
  while (i < len) {
    unsigned char c = (unsigned char)utf8[i];
    if (c < 0x20u || c == '"' || c == '\\') {
      break;
    }
    i++;
  }
  if (i == len) {
    char* dst = (w->buf != NULL ? w->buf->data : w->inline_buf) + w->len;
    dst[0] = '"';
    if (len > 0u) memcpy(dst + 1u, utf8, len);
    dst[len + 1u] = '"';
    w->len += len + 2u;
    return true;
  }

  char* dst = w->buf != NULL ? w->buf->data : w->inline_buf;
  dst[w->len++] = '"';
  if (i > 0u) {
    memcpy(dst + w->len, utf8, i);
    w->len += i;
  }
  /* Keep the entire unescaped tail and closing quote covered. Only expansion
   * consumes spare capacity. Grow geometrically when that chunk runs out. */
  size_t cap = w->buf != NULL ? (size_t)w->buf->cap : PINO_STR_INLINE_MAX;
  size_t spare = cap - w->len - (len - i) - 1u;
  while (i < len) {
    unsigned char c = (unsigned char)utf8[i++];
    char code;
    switch (c) {
      case '"':  code = '"';  break;
      case '\\': code = '\\'; break;
      case '\b': code = 'b';  break;
      case '\f': code = 'f';  break;
      case '\n': code = 'n';  break;
      case '\r': code = 'r';  break;
      case '\t': code = 't';  break;
      default:   code = 'u';  break;
    }
    size_t extra = code == 'u' ? 5u : 1u;
    if (spare < extra) {
      size_t remaining = len - i;
      if (remaining > SIZE_MAX - extra - 2u || !writer_reserve(w, remaining + extra + 2u)) {
        return false;
      }
      dst = w->buf->data;
      spare = (size_t)w->buf->cap - w->len - remaining - 2u;
    }
    spare -= extra;
    dst[w->len++] = '\\';
    dst[w->len++] = code;
    if (code == 'u') {
      dst[w->len++] = '0';
      dst[w->len++] = '0';
      dst[w->len++] = k_hex[c >> 4];
      dst[w->len++] = k_hex[c & 0x0Fu];
    }
    /* Adjacent escapes need no overlapping word scan. */
    if (i == len) break;
    unsigned char next = (unsigned char)utf8[i];
    if (next < 0x20u || next == '"' || next == '\\') continue;
    size_t run_start = i++;
    while (i + 8u <= len) {
      uint64_t word = 0u;
      memcpy(&word, utf8 + i, 8u);
      if (json_word_needs_escape(word)) {
        break;
      }
      i += 8u;
    }
    while (i < len) {
      unsigned char ch = (unsigned char)utf8[i];
      if (ch < 0x20u || ch == '"' || ch == '\\') {
        break;
      }
      i++;
    }
    if (i > run_start) {
      memcpy(dst + w->len, utf8 + run_start, i - run_start);
      w->len += i - run_start;
    }
  }
  dst[w->len++] = '"';
  return true;
}

bool pino_json_write_pino_str(PinoJsonWriter* w, PinoString s) {
  int64_t slen = pino_str_len(&s);
  if (slen < 0) {
    return false;
  }
  return pino_json_write_string(w, pino_str_data(&s), (size_t)slen);
}
