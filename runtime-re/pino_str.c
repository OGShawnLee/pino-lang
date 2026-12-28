/*
 * pino_str.c - reference-counted, SSO-enabled UTF-8 strings (design 056 2.3, 5.9).
 *
 * A 24-byte PinoString is a tagged union of:
 *   - inline SSO (len <= 22 bytes): stored directly in u.inl.buf with NUL terminator
 *     and tag byte encoding inline=1, is_ascii, and len (0 allocs, 0 RC ops).
 *   - heap / static literal (tag bit 7 == 0): { owner, ptr, byte_len }.
 * Short strings and slices (<= 22 bytes) return inline SSO values directly; longer
 * slices share the parent owner with one rc increment and zero allocation.
 */
#include "pino_rt.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

PinoString pino_str_concat_n(const PinoString* parts, int64_t n) {
  int64_t total = 0;
  int64_t non_empty = 0;
  int64_t last = -1;
  for (int64_t i = 0; i < n; i++) {
    int64_t plen = pino_str_len(&parts[i]);
    if (plen > 0) {
      total += plen;
      non_empty++;
      last = i;
    }
  }
  if (non_empty == 0) {
    return PINO_STR_EMPTY;
  }
  if (non_empty == 1) {
    return pino_str_retain(parts[last]);
  }
  if ((uint64_t)total <= PINO_STR_INLINE_MAX) {
    char tmp[PINO_STR_INLINE_CAP];
    char* dst = tmp;
    for (int64_t i = 0; i < n; i++) {
      int64_t plen = pino_str_len(&parts[i]);
      if (plen > 0) {
        memcpy(dst, pino_str_data(&parts[i]), (size_t)plen);
        dst += plen;
      }
    }
    return pino_str_make_inline(tmp, (size_t)total);
  }
  PinoStrBuf* b = pino_strbuf_alloc(total);
  char* dst = b->data;
  for (int64_t i = 0; i < n; i++) {
    int64_t plen = pino_str_len(&parts[i]);
    if (plen > 0) {
      memcpy(dst, pino_str_data(&parts[i]), (size_t)plen);
      dst += plen;
    }
  }
  return pino_strbuf_seal(b, total);
}

PinoString pino_str_concat(PinoString a, PinoString b) {
  PinoString parts[2];
  parts[0] = a;
  parts[1] = b;
  return pino_str_concat_n(parts, 2);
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
  if (a_owner != NULL && a_owner != b_owner && a_owner->hdr.rc == 1) {
    PinoStrBuf* buf = a_owner;
    int64_t prefix = adata - buf->data;
    if (prefix >= 0 && prefix + alen == buf->used) {
      int64_t needed = buf->used + blen;
      if (needed > buf->cap) {
        int64_t old_cap = buf->cap;
        int64_t new_cap = old_cap < 8 ? 16 : (old_cap > INT64_MAX / 2 ? needed : old_cap * 2);
        while (new_cap < needed) {
          if (new_cap > INT64_MAX / 2) {
            new_cap = needed;
            break;
          }
          new_cap *= 2;
        }
        buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, buf, strbuf_total_size(old_cap),
                                        strbuf_total_size(new_cap), "string buffer");
        buf->cap = new_cap;
      }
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

/* ------------------------------------------------------------------------- */
/* Case mapping and trimming                                                  */
/* ------------------------------------------------------------------------- */

/* ASCII plus the Latin-1 letters, basic Greek and Cyrillic, which keep their UTF-8 byte length. */
static int32_t rune_lower(int32_t r) {
  if (r >= 'A' && r <= 'Z') return r + 32;
  if (r >= 0xC0 && r <= 0xDE && r != 0xD7) return r + 0x20;
  if (r >= 0x391 && r <= 0x3A9 && r != 0x3A2) return r + 0x20;
  if (r >= 0x410 && r <= 0x42F) return r + 0x20;
  if (r >= 0x400 && r <= 0x40F) return r + 0x50;
  return r;
}

static int32_t rune_upper(int32_t r) {
  if (r >= 'a' && r <= 'z') return r - 32;
  if (r >= 0xE0 && r <= 0xFE && r != 0xF7) return r - 0x20;
  if (r >= 0x3B1 && r <= 0x3C9 && r != 0x3C2) return r - 0x20;
  if (r >= 0x430 && r <= 0x44F) return r - 0x20;
  if (r >= 0x450 && r <= 0x45F) return r - 0x50;
  return r;
}

static void map_case_ascii(const char* src, int64_t slen, char* dst, bool to_lower) {
  int64_t i = 0;
  if (to_lower) {
    if (slen >= 16) {
      for (; i + 8 <= slen; i += 8) {
        uint64_t w;
        memcpy(&w, src + i, 8);
        uint64_t lo = w + 0x3F3F3F3F3F3F3F3Full;
        uint64_t hi = w + 0x2525252525252525ull;
        w ^= ((lo ^ hi) & 0x8080808080808080ull) >> 2;
        memcpy(dst + i, &w, 8);
      }
    }
    for (; i < slen; i++) {
      unsigned char c = (unsigned char)src[i];
      if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32u);
      dst[i] = (char)c;
    }
  } else {
    if (slen >= 16) {
      for (; i + 8 <= slen; i += 8) {
        uint64_t w;
        memcpy(&w, src + i, 8);
        uint64_t lo = w + 0x1F1F1F1F1F1F1F1Full;
        uint64_t hi = w + 0x0505050505050505ull;
        w ^= ((lo ^ hi) & 0x8080808080808080ull) >> 2;
        memcpy(dst + i, &w, 8);
      }
    }
    for (; i < slen; i++) {
      unsigned char c = (unsigned char)src[i];
      if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 32u);
      dst[i] = (char)c;
    }
  }
}

static void map_case_bytes(const char* src, int64_t slen, char* dst, int32_t (*fn)(int32_t)) {
  const char* p = src;
  const char* end = src + slen;
  bool is_lower = (fn == rune_lower);
  bool is_upper = (fn == rune_upper);
  while (p < end) {
    unsigned char c = (unsigned char)*p;
    if (c < 0x80u) {
      if (is_lower) {
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32u);
      } else if (is_upper) {
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 32u);
      } else {
        c = (unsigned char)fn((int32_t)c);
      }
      *dst++ = (char)c;
      p++;
      continue;
    }
    int used = 0;
    int32_t r = pino_utf8_decode(p, end, &used);
    if (r == 0xFFFD && used == 1) {
      *dst++ = *p++; /* keep invalid bytes unchanged */
      continue;
    }
    char enc[4];
    int n = pino_utf8_encode(fn(r), enc);
    if (n != used) { /* cannot happen for the supported ranges; keep the original */
      memcpy(dst, p, (size_t)used);
      dst += used;
    } else {
      memcpy(dst, enc, (size_t)n);
      dst += n;
    }
    p += used;
  }
}

static PinoString map_case(PinoString s, int32_t (*fn)(int32_t)) {
  int64_t slen = pino_str_len(&s);
  if (slen <= 0) {
    return PINO_STR_EMPTY;
  }
  const char* sdata = pino_str_data(&s);
  bool ascii = pino_str_is_ascii(&s);
  if ((uint64_t)slen <= PINO_STR_INLINE_MAX) {
    char tmp[PINO_STR_INLINE_CAP];
    if (ascii) {
      map_case_ascii(sdata, slen, tmp, fn == rune_lower);
      return pino_str_make_inline_ascii(tmp, (size_t)slen);
    }
    map_case_bytes(sdata, slen, tmp, fn);
    return pino_str_make_inline(tmp, (size_t)slen);
  }
  PinoStrBuf* b = pino_strbuf_alloc(slen);
  if (ascii) {
    map_case_ascii(sdata, slen, b->data, fn == rune_lower);
    return pino_strbuf_seal_ascii(b, slen);
  }
  map_case_bytes(sdata, slen, b->data, fn);
  return pino_strbuf_seal(b, slen);
}

PinoString pino_str_lower(PinoString s) { return map_case(s, rune_lower); }
PinoString pino_str_upper(PinoString s) { return map_case(s, rune_upper); }

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

PinoString pino_str_trim_start(PinoString s) {
  const char* base = pino_str_data(&s);
  const char* p = base;
  int64_t len = pino_str_len(&s);
  while (len > 0 && is_space(*p)) {
    p++;
    len--;
  }
  return pino_str_slice_from(&s, p - base, len);
}

PinoString pino_str_trim_end(PinoString s) {
  const char* base = pino_str_data(&s);
  int64_t len = pino_str_len(&s);
  while (len > 0 && is_space(base[len - 1])) {
    len--;
  }
  return pino_str_slice_from(&s, 0, len);
}

PinoString pino_str_trim(PinoString s) {
  const char* base = pino_str_data(&s);
  const char* p = base;
  int64_t len = pino_str_len(&s);
  while (len > 0 && is_space(*p)) {
    p++;
    len--;
  }
  while (len > 0 && is_space(p[len - 1])) {
    len--;
  }
  return pino_str_slice_from(&s, p - base, len);
}

/* ------------------------------------------------------------------------- */
/* Searching                                                                  */
/* ------------------------------------------------------------------------- */

static const char* find_bytes(const char* h, int64_t hl, const char* n, int64_t nl) {
  if (nl == 0) return h;
  if (hl < nl) return NULL;
  unsigned char first = (unsigned char)n[0];
  if (nl == 1) {
    return (const char*)memchr(h, first, (size_t)hl);
  }
  unsigned char last = (unsigned char)n[nl - 1];
  const char* limit = h + (hl - nl);
  const char* p = h;
  if (nl == 2) {
    while (p <= limit) {
      const char* hit = (const char*)memchr(p, first, (size_t)(limit - p + 1));
      if (hit == NULL) return NULL;
      if ((unsigned char)hit[1] == last) return hit;
      p = hit + 1;
    }
    return NULL;
  }
  while (p <= limit) {
    const char* hit = (const char*)memchr(p, first, (size_t)(limit - p + 1));
    if (hit == NULL) return NULL;
    if ((unsigned char)hit[nl - 1] == last &&
        memcmp(hit + 1, n + 1, (size_t)(nl - 2)) == 0) {
      return hit;
    }
    p = hit + 1;
  }
  return NULL;
}

bool pino_str_contains(PinoString s, PinoString sub) {
  return find_bytes(pino_str_data(&s), pino_str_len(&s), pino_str_data(&sub), pino_str_len(&sub)) != NULL;
}

bool pino_str_starts_with(PinoString s, PinoString prefix) {
  int64_t plen = pino_str_len(&prefix);
  int64_t slen = pino_str_len(&s);
  if (plen == 0) return true;
  return plen <= slen && memcmp(pino_str_data(&s), pino_str_data(&prefix), (size_t)plen) == 0;
}

bool pino_str_ends_with(PinoString s, PinoString suffix) {
  int64_t suflen = pino_str_len(&suffix);
  int64_t slen = pino_str_len(&s);
  if (suflen == 0) return true;
  return suflen <= slen &&
         memcmp(pino_str_data(&s) + (slen - suflen), pino_str_data(&suffix), (size_t)suflen) == 0;
}

int64_t pino_str_index_of(PinoString s, PinoString sub) {
  int64_t sublen = pino_str_len(&sub);
  if (sublen == 0) return 0;
  const char* sdata = pino_str_data(&s);
  const char* pos = find_bytes(sdata, pino_str_len(&s), pino_str_data(&sub), sublen);
  if (pos == NULL) return -1;
  if (pino_str_is_ascii(&s)) return pos - sdata;
  return count_runes(sdata, pos - sdata);
}

int64_t pino_str_last_index_of(PinoString s, PinoString sub) {
  int64_t sublen = pino_str_len(&sub);
  if (sublen == 0) return pino_str_rune_len(s);
  int64_t slen = pino_str_len(&s);
  if (sublen > slen) return -1;
  const char* sdata = pino_str_data(&s);
  const char* subdata = pino_str_data(&sub);
  char first = subdata[0];
  size_t tail = (size_t)(sublen - 1);
  char last = subdata[tail];
  int64_t end = slen - sublen + 1;
  uint64_t repeated = (unsigned char)first * 0x0101010101010101ull;
  uint64_t repeated_last = (unsigned char)last * 0x0101010101010101ull;
  while (end > 0) {
    int64_t begin = 0;
    if (slen >= 16 && end >= 8) {
      /* Only scan legal start positions. Confirm candidates in byte order
       * because subtraction can also flag a neighboring byte. */
      begin = end - 8;
      uint64_t word;
      memcpy(&word, sdata + begin, 8);
      uint64_t x = word ^ repeated;
      uint64_t hit = (x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull;
      if (!hit) {
        end = begin;
        continue;
      }
      if (tail > 0) {
        uint64_t last_word;
        memcpy(&last_word, sdata + begin + tail, 8);
        uint64_t y = last_word ^ repeated_last;
        uint64_t last_hit = (y - 0x0101010101010101ull) & ~y & 0x8080808080808080ull;
        if (!(hit & last_hit)) {
          end = begin;
          continue;
        }
      }
    }
    while (end > begin) {
      int64_t i = --end;
      if (sdata[i] == first &&
          (!tail || (sdata[i + tail] == last && (tail == 1 || memcmp(sdata + i + 1, subdata + 1, tail - 1) == 0)))) {
        return pino_str_is_ascii(&s) ? i : count_runes(sdata, i);
      }
    }
  }
  return -1;
}

typedef struct PinoRepAccum {
  char inline_buf[PINO_STR_INLINE_CAP];
  PinoStrBuf* heap;
  int64_t len;
  int64_t hint_cap;
} PinoRepAccum;

static void rep_accum_append(PinoRepAccum* acc, const char* data, int64_t n) {
  if (n <= 0) return;
  if (acc->len > PINO_STR_MAX_BYTES - n) {
    pino_panic_cstr_at("The string is too long.", PINO_HERE);
  }
  int64_t needed = acc->len + n;
  if (acc->heap == NULL) {
    if ((uint64_t)needed <= PINO_STR_INLINE_MAX) {
      memcpy(acc->inline_buf + acc->len, data, (size_t)n);
      acc->len = needed;
      return;
    }
    int64_t cap = acc->hint_cap > needed ? acc->hint_cap : needed;
    if (cap < 64) cap = 64;
    if (cap > PINO_STR_MAX_BYTES) cap = PINO_STR_MAX_BYTES;
    PinoStrBuf* b = pino_strbuf_alloc(cap);
    if (acc->len > 0) {
      memcpy(b->data, acc->inline_buf, (size_t)acc->len);
    }
    memcpy(b->data + acc->len, data, (size_t)n);
    acc->heap = b;
    acc->len = needed;
    return;
  }
  if (needed > acc->heap->cap) {
    int64_t old_cap = acc->heap->cap;
    int64_t new_cap = old_cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : old_cap * 2;
    while (new_cap < needed) {
      new_cap = new_cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : new_cap * 2;
    }
    acc->heap = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, acc->heap, strbuf_total_size(old_cap),
                                          strbuf_total_size(new_cap), "string buffer");
    acc->heap->cap = new_cap;
  }
  memcpy(acc->heap->data + acc->len, data, (size_t)n);
  acc->len = needed;
}

PinoString pino_str_replace(PinoString s, PinoString old_sub, PinoString new_sub) {
  int64_t slen = pino_str_len(&s);
  int64_t oldlen = pino_str_len(&old_sub);
  if (slen == 0 || oldlen == 0) {
    return pino_str_retain(s);
  }
  const char* sdata = pino_str_data(&s);
  const char* olddata = pino_str_data(&old_sub);
  const char* newdata = pino_str_data(&new_sub);
  int64_t newlen = pino_str_len(&new_sub);

  const char* pos = find_bytes(sdata, slen, olddata, oldlen);
  if (pos == NULL) {
    return pino_str_retain(s);
  }

  /* Equal-length replacement keeps output size == slen in a single pass. */
  if (newlen == oldlen) {
    char inline_tmp[PINO_STR_INLINE_CAP];
    PinoStrBuf* b = NULL;
    char* dst;
    if ((uint64_t)slen <= PINO_STR_INLINE_MAX) {
      dst = inline_tmp;
    } else {
      b = pino_strbuf_alloc(slen);
      dst = b->data;
    }
    const char* cur = sdata;
    int64_t rem = slen;
    for (;;) {
      int64_t part = pos - cur;
      if (part > 0) {
        memcpy(dst, cur, (size_t)part);
        dst += part;
      }
      memcpy(dst, newdata, (size_t)newlen);
      dst += newlen;
      int64_t adv = part + oldlen;
      cur += adv;
      rem -= adv;
      if (rem < oldlen) break;
      pos = find_bytes(cur, rem, olddata, oldlen);
      if (pos == NULL) break;
    }
    if (rem > 0) {
      memcpy(dst, cur, (size_t)rem);
    }
    if (b == NULL) {
      return pino_str_make_inline(inline_tmp, (size_t)slen);
    }
    return pino_strbuf_seal(b, slen);
  }

  PinoRepAccum acc;
  acc.heap = NULL;
  acc.len = 0;
  acc.hint_cap = newlen < oldlen ? slen : (slen > PINO_STR_MAX_BYTES / 2 ? slen : slen + (slen >> 1));
  const char* cur = sdata;
  int64_t rem = slen;
  for (;;) {
    int64_t part = pos - cur;
    rep_accum_append(&acc, cur, part);
    rep_accum_append(&acc, newdata, newlen);
    int64_t adv = part + oldlen;
    cur += adv;
    rem -= adv;
    if (rem < oldlen) break;
    pos = find_bytes(cur, rem, olddata, oldlen);
    if (pos == NULL) break;
  }
  rep_accum_append(&acc, cur, rem);
  if (acc.heap == NULL) {
    return acc.len == 0 ? PINO_STR_EMPTY : pino_str_make_inline(acc.inline_buf, (size_t)acc.len);
  }
  return pino_strbuf_seal(acc.heap, acc.len);
}

/* ------------------------------------------------------------------------- */
/* Comparison and hashing                                                     */
/* ------------------------------------------------------------------------- */

/* UTF-8 byte order equals code point order, so a byte comparison is enough (STR-10). */
int32_t pino_str_cmp(PinoString a, PinoString b) {
  int64_t la = pino_str_len(&a);
  int64_t lb = pino_str_len(&b);
  int64_t n = la < lb ? la : lb;
  if (n > 0) {
    int c = memcmp(pino_str_data(&a), pino_str_data(&b), (size_t)n);
    if (c != 0) return c < 0 ? -1 : 1;
  }
  if (la == lb) return 0;
  return la < lb ? -1 : 1;
}

/* Word-at-a-time 64-bit hash for strings longer than 24 bytes (called by inline pino_str_hash). */
uint64_t pino_str_hash_long(const char* p, size_t len) {
  uint64_t h0 = ((uint64_t)len * 0x9E3779B97F4A7C15ull) ^ 0x243F6A8885A308D3ull;
  uint64_t h1 = 0xBF58476D1CE4E5B9ull ^ ((uint64_t)len * 0x94D049BB133111EBull);
  size_t i = 0;
  while (i + 16u <= len) {
    uint64_t w0 = pino_read_u64_le(p + i);
    uint64_t w1 = pino_read_u64_le(p + i + 8u);
    h0 = (h0 ^ w0) * 0xBF58476D1CE4E5B9ull;
    h0 ^= h0 >> 31;
    h1 = (h1 ^ w1) * 0x94D049BB133111EBull;
    h1 ^= h1 >> 31;
    i += 16u;
  }
  if (i + 8u <= len) {
    uint64_t w0 = pino_read_u64_le(p + i);
    h0 = (h0 ^ w0) * 0xBF58476D1CE4E5B9ull;
    h0 ^= h0 >> 31;
  }
  uint64_t tail = pino_read_u64_le(p + len - 8u);
  h1 = (h1 ^ tail) * 0x94D049BB133111EBull;
  h1 ^= h1 >> 31;
  return pino_str_fmix64(h0 ^ (h1 * 0x517CC1B727220A95ull));
}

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
