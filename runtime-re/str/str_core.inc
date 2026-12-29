/* PinoStrBuf allocation/sealing, UTF-8/SWAR helpers, slicing, and concatenation. */
/* Included from pino_str.c as a single C99 translation unit. */

/* ------------------------------------------------------------------------- */
/* Buffers, retain / release                                                  */
/* ------------------------------------------------------------------------- */

static size_t strbuf_total_size(int64_t cap) { return sizeof(PinoStrBuf) + (size_t)cap + 1; }

PinoStrBuf* pino_strbuf_alloc(int64_t cap) {
  if (cap < 0) {
    cap = 0;
  }
  PinoStrBuf* b = (PinoStrBuf*)PINO_RC_ALLOC(pino_cur_alloc, strbuf_total_size(cap), 0, 0, "string buffer");
  b->cap = cap;
  b->used = 0;
  b->data[0] = '\0';
  return b;
}

static bool bytes_are_ascii(const char* bytes, int64_t len) {
  const unsigned char* p = (const unsigned char*)bytes;
  int64_t i = 0;
  for (; i + 8 <= len; i += 8) {
    uint64_t word;
    memcpy(&word, p + i, 8);
    if ((word & 0x8080808080808080ull) != 0) {
      return false;
    }
  }
  for (; i < len; i++) {
    if (p[i] >= 0x80) {
      return false;
    }
  }
  return true;
}

PinoString pino_strbuf_seal(PinoStrBuf* buf, int64_t len) {
  buf->used = len;
  buf->data[len] = '\0';
  if (bytes_are_ascii(buf->data, len)) {
    buf->hdr.flags |= PINO_FLAG_ASCII;
  } else {
    buf->hdr.flags &= (uint16_t)~PINO_FLAG_ASCII;
  }
  return pino_str_make_heap(buf, buf->data, len);
}

PinoString pino_strbuf_seal_ascii(PinoStrBuf* buf, int64_t len) {
  if (len <= 0) {
    if (pino_rc_dec(&buf->hdr)) {
      pino_str_free_buf(buf);
    }
    return PINO_STR_EMPTY;
  }
  if ((uint64_t)len <= PINO_STR_INLINE_MAX) {
    PinoString s = pino_str_make_inline_ascii(buf->data, (size_t)len);
    if (pino_rc_dec(&buf->hdr)) {
      pino_str_free_buf(buf);
    }
    return s;
  }
  buf->used = len;
  buf->data[len] = '\0';
  buf->hdr.flags |= PINO_FLAG_ASCII;
  return pino_str_make_heap(buf, buf->data, len);
}

void pino_str_free_buf(PinoStrBuf* buf) {
  pino_dealloc(pino_cur_alloc, buf, strbuf_total_size(buf->cap));
}

PinoString pino_str_from_bytes(const char* bytes, int64_t len) {
  if (len <= 0) {
    return PINO_STR_EMPTY;
  }
  if ((uint64_t)len <= PINO_STR_INLINE_MAX) {
    return pino_str_make_inline(bytes, (size_t)len);
  }
  PinoStrBuf* b = pino_strbuf_alloc(len);
  memcpy(b->data, bytes, (size_t)len);
  return pino_strbuf_seal(b, len);
}

/* ------------------------------------------------------------------------- */
/* UTF-8                                                                      */
/* ------------------------------------------------------------------------- */

int pino_utf8_encode(int32_t rune, char out[4]) {
  uint32_t r = (uint32_t)rune;
  if (rune < 0 || r > 0x10FFFFu || (r >= 0xD800u && r <= 0xDFFFu)) {
    r = 0xFFFDu;
  }
  if (r < 0x80u) {
    out[0] = (char)r;
    return 1;
  }
  if (r < 0x800u) {
    out[0] = (char)(0xC0u | (r >> 6));
    out[1] = (char)(0x80u | (r & 0x3Fu));
    return 2;
  }
  if (r < 0x10000u) {
    out[0] = (char)(0xE0u | (r >> 12));
    out[1] = (char)(0x80u | ((r >> 6) & 0x3Fu));
    out[2] = (char)(0x80u | (r & 0x3Fu));
    return 3;
  }
  out[0] = (char)(0xF0u | (r >> 18));
  out[1] = (char)(0x80u | ((r >> 12) & 0x3Fu));
  out[2] = (char)(0x80u | ((r >> 6) & 0x3Fu));
  out[3] = (char)(0x80u | (r & 0x3Fu));
  return 4;
}

static bool is_cont(const char* p, const char* end) { return p < end && (((unsigned char)*p) & 0xC0u) == 0x80u; }

int32_t pino_utf8_decode(const char* p, const char* end, int* len_out) {
  const unsigned char c = (unsigned char)*p;
  int n = 1;
  int32_t r = 0xFFFD;
  if (c < 0x80u) {
    r = c;
  } else if (c >= 0xC2u && c <= 0xDFu && is_cont(p + 1, end)) {
    r = (int32_t)(((c & 0x1Fu) << 6) | ((unsigned char)p[1] & 0x3Fu));
    n = 2;
  } else if (c >= 0xE0u && c <= 0xEFu && is_cont(p + 1, end) && is_cont(p + 2, end)) {
    int32_t v = (int32_t)(((c & 0x0Fu) << 12) | (((unsigned char)p[1] & 0x3Fu) << 6) | ((unsigned char)p[2] & 0x3Fu));
    if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) {
      r = v;
      n = 3;
    }
  } else if (c >= 0xF0u && c <= 0xF4u && is_cont(p + 1, end) && is_cont(p + 2, end) && is_cont(p + 3, end)) {
    int32_t v = (int32_t)(((c & 0x07u) << 18) | (((unsigned char)p[1] & 0x3Fu) << 12) |
                          (((unsigned char)p[2] & 0x3Fu) << 6) | ((unsigned char)p[3] & 0x3Fu));
    if (v >= 0x10000 && v <= 0x10FFFF) {
      r = v;
      n = 4;
    }
  }
  *len_out = n;
  return r;
}

/* Count non-continuation bytes (not 10xxxxxx) across 8 bytes using strict-C99 SWAR. */
static int64_t swar_count_non_cont(uint64_t word) {
  uint64_t lead = ((~(word >> 1) | word) & 0x4040404040404040ull) >> 6;
  return (int64_t)((lead * 0x0101010101010101ull) >> 56);
}

/* Number of runes in bytes [p, p+len): counts every byte that is not a continuation byte. */
static int64_t count_runes(const char* p, int64_t len) {
  int64_t n = 0;
  int64_t i = 0;
  for (; i + 8 <= len; i += 8) {
    uint64_t word;
    memcpy(&word, p + i, 8);
    n += swar_count_non_cont(word);
  }
  for (; i < len; i++) {
    if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) {
      n++;
    }
  }
  return n;
}

/* Byte offset of the start of rune number `rune_index` (0 <= rune_index <= rune count). */
static int64_t rune_to_byte_offset(const PinoString* s, int64_t rune_index) {
  if (pino_str_is_ascii(s)) {
    return rune_index;
  }
  const char* data = pino_str_data(s);
  int64_t slen = pino_str_len(s);
  int64_t i = 0;
  int64_t seen = 0;
  while (i + 8 <= slen) {
    uint64_t word;
    memcpy(&word, data + i, 8);
    int64_t chunk = swar_count_non_cont(word);
    if (seen + chunk > rune_index) {
      break;
    }
    seen += chunk;
    i += 8;
  }
  while (i < slen) {
    if ((((unsigned char)data[i]) & 0xC0u) != 0x80u) {
      if (seen == rune_index) {
        return i;
      }
      seen++;
    }
    i++;
  }
  return slen;
}

int64_t pino_str_rune_len(PinoString s) {
  int64_t slen = pino_str_len(&s);
  if (pino_str_is_ascii(&s)) {
    return slen;
  }
  return count_runes(pino_str_data(&s), slen);
}

int32_t pino_str_get_rune(PinoString s, int64_t index, PinoLoc loc) {
  int64_t n = pino_str_rune_len(s);
  if (index < 0 || index >= n) {
    char msg[160];
    snprintf(msg, sizeof msg, "Index %lld is out of range for a string of length %lld.", (long long)index,
             (long long)n);
    pino_panic_cstr_at(msg, loc);
  }
  const char* data = pino_str_data(&s);
  if (pino_str_is_ascii(&s)) {
    return (unsigned char)data[index];
  }
  int64_t slen = pino_str_len(&s);
  int64_t off = rune_to_byte_offset(&s, index);
  int used = 0;
  return pino_utf8_decode(data + off, data + slen, &used);
}

static bool byte_boundary(const char* data, int64_t len, int64_t offset) {
  return offset == len || ((unsigned char)data[offset] & 0xc0) != 0x80;
}

PinoString pino_str_byte_slice(PinoString s, int64_t start, int64_t end) {
  int64_t len = pino_str_len(&s);
  if (start < 0 || end < start || end > len) {
    pino_panic_cstr_at("Byte range is out of bounds for this string.", PINO_HERE);
  }
  const char* data = pino_str_data(&s);
  if (!byte_boundary(data, len, start) || !byte_boundary(data, len, end)) {
    pino_panic_cstr_at("Byte range splits a UTF-8 character.", PINO_HERE);
  }
  return pino_str_from_bytes(data + start, end - start);
}

PinoString pino_str_substring_slow(PinoString s, int64_t start, int64_t len, PinoLoc loc) {
  int64_t n = pino_str_rune_len(s);
  if (start < 0 || len < 0 || start > n || len > n - start) {
    char msg[200];
    snprintf(msg, sizeof msg,
             "Substring starting at %lld with length %lld is out of range for a string of length %lld.",
             (long long)start, (long long)len, (long long)n);
    pino_panic_cstr_at(msg, loc);
  }
  int64_t b0 = rune_to_byte_offset(&s, start);
  int64_t b1 = (start + len == n) ? pino_str_len(&s) : rune_to_byte_offset(&s, start + len);
  return pino_str_slice_from(&s, b0, b1 - b0);
}

int32_t pino_str_first_rune(PinoString s) {
  int64_t slen = pino_str_len(&s);
  if (slen <= 0) {
    return 0;
  }
  const char* data = pino_str_data(&s);
  int used = 0;
  return pino_utf8_decode(data, data + slen, &used);
}

/* ------------------------------------------------------------------------- */
/* Copies and concatenation                                                   */
/* ------------------------------------------------------------------------- */

PinoString pino_str_to_owned(PinoString s) { return pino_str_from_bytes(pino_str_data(&s), pino_str_len(&s)); }
PinoString pino_str_clone(PinoString s) { return pino_str_to_owned(s); }

PinoString pino_str_to_cstring(PinoString s) {
  if (pino_str_is_inline(&s)) {
    return s; /* inline SSO strings are always NUL-terminated at buf[len] */
  }
  const char* data = pino_str_data(&s);
  int64_t slen = pino_str_len(&s);
  if (data[slen] == '\0') {
    return pino_str_retain(s);
  }
  return pino_str_to_owned(s);
}

static PinoString str_join_parts(const PinoString* parts, int64_t n, const PinoString* sep) {
  if (n <= 0) return PINO_STR_EMPTY;
  int64_t gap = sep && n > 1 ? pino_str_len(sep) : 0;
  if (gap && n - 1 > PINO_STR_MAX_BYTES / gap) pino_panic_cstr_at("The string is too long.", PINO_HERE);
  int64_t total = (n - 1) * gap;
  const char* separator = gap ? pino_str_data(sep) : NULL;
  /* Literal separators have no owner to cache their ASCII flag. */
  bool all_ascii = !gap || pino_str_is_ascii(sep) || bytes_are_ascii(separator, gap);
  int64_t non_empty = 0, last = -1;
  for (int64_t i = 0; i < n; i++) {
    int64_t plen = pino_str_len(&parts[i]);
    if (plen > 0) {
      if (total > PINO_STR_MAX_BYTES - plen) pino_panic_cstr_at("The string is too long.", PINO_HERE);
      total += plen;
      all_ascii = all_ascii && pino_str_is_ascii(&parts[i]);
      non_empty++;
      last = i;
    }
  }
  if (!total) return PINO_STR_EMPTY;
  if (!gap && non_empty == 1) return pino_str_retain(parts[last]);

  char tmp[PINO_STR_INLINE_CAP];
  PinoStrBuf* b = (uint64_t)total > PINO_STR_INLINE_MAX ? pino_strbuf_alloc(total) : NULL;
  char* dst = b ? b->data : tmp;
  for (int64_t i = 0; i < n; i++) {
    if (gap && i) {
      if (gap == 1) *dst = *separator;
      else memcpy(dst, separator, (size_t)gap);
      dst += gap;
    }
    int64_t plen = pino_str_len(&parts[i]);
    if (plen > 0) {
      memcpy(dst, pino_str_data(&parts[i]), (size_t)plen);
      dst += plen;
    }
  }
  if (b) return all_ascii ? pino_strbuf_seal_ascii(b, total) : pino_strbuf_seal(b, total);
  return all_ascii ? pino_str_make_inline_ascii(tmp, (size_t)total) : pino_str_make_inline(tmp, (size_t)total);
}

PinoString pino_str_concat_n(const PinoString* parts, int64_t n) {
  return str_join_parts(parts, n, NULL);
}

PinoString pino_str_join(const PinoString* parts, int64_t count, PinoString sep) {
  return str_join_parts(parts, count, &sep);
}

PinoString pino_str_concat(PinoString a, PinoString b) {
  PinoString parts[2];
  parts[0] = a;
  parts[1] = b;
  return pino_str_concat_n(parts, 2);
}

static PinoStrBuf* strbuf_grow(PinoStrBuf* buf, int64_t needed) {
  if (needed <= buf->cap) return buf;
  int64_t cap = buf->cap < 8 ? 16 : buf->cap;
  while (cap < needed) {
    cap = cap > PINO_STR_MAX_BYTES / 2 ? needed : cap * 2;
  }
  buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, buf, strbuf_total_size(buf->cap),
                                  strbuf_total_size(cap), "string buffer");
  buf->cap = cap;
  return buf;
}

/* A negative cached flag is conclusive only for inline or full-owner
 * strings. Literals have no cache and a slice may omit non-ASCII bytes. */
static bool str_part_ascii(const PinoString* s, int64_t len) {
  if (pino_str_is_ascii(s)) return true;
  if (pino_str_is_inline(s)) return false;
  PinoStrBuf* owner = s->u.heap.owner;
  return (!owner || len != owner->used) && bytes_are_ascii(pino_str_data(s), len);
}

/* The caller keeps a alive until any borrowed suffixes have been copied.
 * When reuse is true the unique buffer transfers directly to the result. */
static PinoStrBuf* str_append_heap(const PinoString* a, int64_t alen, int64_t total, bool ascii, bool reuse) {
  PinoStrBuf* buf;
  if (reuse) {
    /* Reclaim a slice's unused prefix before growth can move the buffer. */
    PinoStrBuf* owner = a->u.heap.owner;
    if (a->u.heap.ptr != owner->data) memmove(owner->data, a->u.heap.ptr, (size_t)alen);
    buf = strbuf_grow(owner, total);
  } else {
    buf = pino_strbuf_alloc(total);
    if (alen) memcpy(buf->data, pino_str_data(a), (size_t)alen);
  }
  buf->used = total;
  if (ascii) buf->hdr.flags |= PINO_FLAG_ASCII;
  else buf->hdr.flags &= (uint16_t)~PINO_FLAG_ASCII;
  return buf;
}

static char* str_write_i64(char* end, int64_t v); /* str_format.inc */

/* A span inside the visible string survives compaction and growth by
 * offset. For other views into the same owner, keep the old buffer alive. */
static size_t str_append_offset(const PinoString* s, const char* p, size_t n, bool* reuse) {
  if (!*reuse || !n) return SIZE_MAX;
  PinoStrBuf* owner = s->u.heap.owner;
  if ((uintptr_t)p - (uintptr_t)owner->data > (uintptr_t)owner->cap) return SIZE_MAX;
  size_t offset = (uintptr_t)p - (uintptr_t)s->u.heap.ptr;
  size_t len = (size_t)s->u.heap.byte_len;
  if (offset <= len && n <= len - offset) return offset;
  *reuse = false;
  return SIZE_MAX;
}

PinoString pino_str_append_lit_i64_lit(PinoString dst, const char* pre, size_t pre_len, int64_t val,
                                       const char* suf, size_t suf_len) {
  PinoStrBuf* owner = pino_str_is_inline(&dst) ? NULL : dst.u.heap.owner;
  if (owner) PINO_DEBUG_CHECK(&owner->hdr, "pino_str_append_lit_i64_lit");
  char digits[24];
  char* num = str_write_i64(digits + sizeof digits, val);
  size_t num_len = (size_t)(digits + sizeof digits - num);
  size_t len = (size_t)pino_str_len(&dst);
  size_t room = (size_t)PINO_STR_MAX_BYTES - len;
  if (num_len > room || pre_len > room - num_len || suf_len > room - num_len - pre_len) {
    pino_panic_cstr_at("The string is too long.", PINO_HERE);
  }
  size_t total = len + pre_len + num_len + suf_len;
  bool ascii = str_part_ascii(&dst, (int64_t)len) && bytes_are_ascii(pre, (int64_t)pre_len) &&
               bytes_are_ascii(suf, (int64_t)suf_len);
  bool reuse = owner && owner->hdr.rc == 1;
  PinoString result = PINO_STR_STATIC_INIT(NULL, 0);
  char* out;
  if (total <= PINO_STR_INLINE_MAX) {
    reuse = false;
    out = result.u.inl.buf;
    if (len) memcpy(out, pino_str_data(&dst), len);
    result.u.inl.tag = (uint8_t)(PINO_STR_TAG_INLINE | (ascii ? PINO_STR_TAG_ASCII : 0u) | total);
  } else {
    size_t pre_off = str_append_offset(&dst, pre, pre_len, &reuse);
    size_t suf_off = str_append_offset(&dst, suf, suf_len, &reuse);
    PinoStrBuf* buf = str_append_heap(&dst, (int64_t)len, (int64_t)total, ascii, reuse);
    out = buf->data;
    if (pre_off != SIZE_MAX) pre = out + pre_off;
    if (suf_off != SIZE_MAX) suf = out + suf_off;
    result = pino_str_make_heap(buf, out, (int64_t)total);
  }
  if (pre_len) memcpy(out + len, pre, pre_len);
  memcpy(out + len + pre_len, num, num_len);
  if (suf_len) memcpy(out + len + pre_len + num_len, suf, suf_len);
  out[total] = '\0';
  if (!reuse) pino_str_release(dst);
  return result;
}

PinoString pino_str_append_owned_n(PinoString a, const PinoString* parts, int64_t count) {
  if (count <= 0) return a;
  PinoStrBuf* owner = pino_str_is_inline(&a) ? NULL : a.u.heap.owner;
  if (owner) PINO_DEBUG_CHECK(&owner->hdr, "pino_str_append_owned_n");
  bool reuse = owner && owner->hdr.rc == 1;
  int64_t alen = pino_str_len(&a), total = alen;
  bool ascii = str_part_ascii(&a, alen);
  for (int64_t i = 0; i < count; i++) {
    const PinoString* part = &parts[i];
    int64_t len = pino_str_len(part);
    if (len > PINO_STR_MAX_BYTES - total) pino_panic_cstr_at("The string is too long.", PINO_HERE);
    total += len;
    if (!pino_str_is_inline(part)) {
      PinoStrBuf* other = part->u.heap.owner;
      if (other) PINO_DEBUG_CHECK(&other->hdr, "pino_str_append_owned_n");
      if (reuse) {
        /* An ownerless byte view can also point into a's storage. */
        bool view = !other && (uintptr_t)part->u.heap.ptr - (uintptr_t)owner->data <= (uintptr_t)owner->cap;
        if (other == owner || view) reuse = false;
      }
    }
    ascii = ascii && str_part_ascii(part, len);
  }
  if (total == alen) return a;

  PinoString result = PINO_STR_STATIC_INIT(NULL, 0);
  char* dst;
  if ((uint64_t)total <= PINO_STR_INLINE_MAX) {
    reuse = false;
    dst = result.u.inl.buf;
    if (alen) memcpy(dst, pino_str_data(&a), (size_t)alen);
    result.u.inl.tag = (uint8_t)(PINO_STR_TAG_INLINE | (ascii ? PINO_STR_TAG_ASCII : 0u) | (uint8_t)total);
  } else {
    PinoStrBuf* buf = str_append_heap(&a, alen, total, ascii, reuse);
    dst = buf->data;
    result = pino_str_make_heap(buf, dst, total);
  }
  dst += alen;
  for (int64_t i = 0; i < count; i++) {
    int64_t len = pino_str_len(&parts[i]);
    if (len) memcpy(dst, pino_str_data(&parts[i]), (size_t)len);
    dst += len;
  }
  *dst = '\0';
  if (!reuse) pino_str_release(a);
  return result;
}

PinoString pino_str_append_owned(PinoString a, PinoString b) {
  bool a_inline = pino_str_is_inline(&a);
  bool b_inline = pino_str_is_inline(&b);
  if (!a_inline && a.u.heap.owner != NULL) {
    PINO_DEBUG_CHECK(&a.u.heap.owner->hdr, "pino_str_append_owned");
  }
  if (!b_inline && b.u.heap.owner != NULL) {
    PINO_DEBUG_CHECK(&b.u.heap.owner->hdr, "pino_str_append_owned");
  }
  int64_t alen = pino_str_len(&a);
  int64_t blen = pino_str_len(&b);
  if (blen <= 0) {
    return a;
  }
  if (alen <= 0) {
    bool b_views_a = !a_inline && a.u.heap.owner != NULL && !b_inline && b.u.heap.owner == NULL &&
                     (uintptr_t)pino_str_data(&b) - (uintptr_t)a.u.heap.owner->data <=
                         (uintptr_t)a.u.heap.owner->cap;
    if (b_views_a) {
      PinoString copy = pino_str_from_bytes(pino_str_data(&b), blen);
      pino_str_release(a);
      return copy;
    }
    pino_str_release(a);
    return pino_str_retain(b);
  }
  const char* adata = pino_str_data(&a);
  const char* bdata = pino_str_data(&b);
  int64_t total = alen + blen;

  if ((uint64_t)total <= PINO_STR_INLINE_MAX) {
    if (a_inline) {
      /* Append directly in place into inline bytes (a and b are distinct by-value args). */
      memcpy(a.u.inl.buf + alen, bdata, (size_t)blen);
      a.u.inl.buf[total] = '\0';
      bool ascii = ((a.u.inl.tag & PINO_STR_TAG_ASCII) != 0) &&
                   (pino_str_is_ascii(&b) || bytes_are_ascii(bdata, blen));
      a.u.inl.tag = (uint8_t)(PINO_STR_TAG_INLINE | (ascii ? PINO_STR_TAG_ASCII : 0u) | (uint8_t)total);
      return a;
    }
    char tmp[PINO_STR_INLINE_CAP];
    memcpy(tmp, adata, (size_t)alen);
    memcpy(tmp + alen, bdata, (size_t)blen);
    PinoString res = pino_str_make_inline(tmp, (size_t)total);
    pino_str_release(a);
    return res;
  }

  PinoStrBuf* a_owner = a_inline ? NULL : a.u.heap.owner;
  PinoStrBuf* b_owner = b_inline ? NULL : b.u.heap.owner;
  bool b_views_a = a_owner != NULL && !b_inline && b_owner == NULL &&
                   (uintptr_t)bdata - (uintptr_t)a_owner->data <= (uintptr_t)a_owner->cap;
  if (a_owner != NULL && a_owner != b_owner && !b_views_a && a_owner->hdr.rc == 1) {
    PinoStrBuf* buf = a_owner;
    int64_t prefix = adata - buf->data;
    if (prefix >= 0 && prefix + alen == buf->used) {
      int64_t needed = buf->used + blen;
      buf = strbuf_grow(buf, needed);
      memcpy(buf->data + buf->used, bdata, (size_t)blen);
      buf->used = needed;
      buf->data[needed] = '\0';
      if ((buf->hdr.flags & PINO_FLAG_ASCII) != 0 && !pino_str_is_ascii(&b) &&
          !bytes_are_ascii(bdata, blen)) {
        buf->hdr.flags &= (uint16_t)~PINO_FLAG_ASCII;
      }
      return pino_str_make_heap(buf, buf->data + prefix, total);
    }
  }
  int64_t cap = total < 39 ? 39 : total;
  PinoStrBuf* nb = pino_strbuf_alloc(cap);
  memcpy(nb->data, adata, (size_t)alen);
  memcpy(nb->data + alen, bdata, (size_t)blen);
  PinoString res = pino_strbuf_seal(nb, total);
  pino_str_release(a);
  return res;
}

PinoString pino_str_concat_rune(PinoString s, int32_t rune) {
  char enc[4];
  int n = pino_utf8_encode(rune, enc);
  int64_t slen = pino_str_len(&s);
  const char* sdata = pino_str_data(&s);
  int64_t total = slen + n;
  if ((uint64_t)total <= PINO_STR_INLINE_MAX) {
    char tmp[PINO_STR_INLINE_CAP];
    if (slen > 0) {
      memcpy(tmp, sdata, (size_t)slen);
    }
    memcpy(tmp + slen, enc, (size_t)n);
    return pino_str_make_inline(tmp, (size_t)total);
  }
  PinoStrBuf* b = pino_strbuf_alloc(total);
  memcpy(b->data, sdata, (size_t)slen);
  memcpy(b->data + slen, enc, (size_t)n);
  return pino_strbuf_seal(b, total);
}

PinoString pino_rune_concat_str(int32_t rune, PinoString s) {
  char enc[4];
  int n = pino_utf8_encode(rune, enc);
  int64_t slen = pino_str_len(&s);
  const char* sdata = pino_str_data(&s);
  int64_t total = slen + n;
  if ((uint64_t)total <= PINO_STR_INLINE_MAX) {
    char tmp[PINO_STR_INLINE_CAP];
    memcpy(tmp, enc, (size_t)n);
    if (slen > 0) {
      memcpy(tmp + n, sdata, (size_t)slen);
    }
    return pino_str_make_inline(tmp, (size_t)total);
  }
  PinoStrBuf* b = pino_strbuf_alloc(total);
  memcpy(b->data, enc, (size_t)n);
  memcpy(b->data + n, sdata, (size_t)slen);
  return pino_strbuf_seal(b, total);
}
