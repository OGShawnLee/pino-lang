/* ------------------------------------------------------------------------- */
/* Strings (pino_str.c, design 2.3)                                           */
/* ------------------------------------------------------------------------- */

/* Allocates a string buffer with room for `cap` bytes plus a NUL, rc = 1. */
PinoStrBuf* pino_strbuf_alloc(int64_t cap);
/* Finishes a buffer: writes the NUL after `len` bytes, caches the ASCII flag,
 * and returns the owned string covering data[0..len). */
PinoString pino_strbuf_seal(PinoStrBuf* buf, int64_t len);
/* Finishes a buffer whose data[0..len) bytes are guaranteed ASCII without
 * rescanning. Returns PINO_STR_EMPTY or inline SSO (releasing `buf`) for
 * len <= PINO_STR_INLINE_MAX, or a heap string with PINO_FLAG_ASCII set. */
PinoString pino_strbuf_seal_ascii(PinoStrBuf* buf, int64_t len);
/* Slow-path deallocator called by pino_str_release when a heap buffer's rc hits 0. */
void pino_str_free_buf(PinoStrBuf* buf);

static inline PinoString pino_str_retain(PinoString s) {
  if (!pino_str_is_inline(&s) && s.u.heap.owner != NULL) {
    pino_rc_inc(&s.u.heap.owner->hdr);
  }
  return s;
}

static inline void pino_str_release(PinoString s) {
  if (!pino_str_is_inline(&s) && s.u.heap.owner != NULL && pino_rc_dec(&s.u.heap.owner->hdr)) {
    pino_str_free_buf(s.u.heap.owner);
  }
}

static inline PinoString pino_str_slice_from(const PinoString* src, int64_t byte_off, int64_t byte_len) {
  if (byte_len <= 0) {
    return PINO_STR_EMPTY;
  }
  const char* data = pino_str_data(src);
  if ((uint64_t)byte_len <= PINO_STR_INLINE_MAX) {
    if (pino_str_is_ascii(src)) {
      return pino_str_make_inline_ascii(data + byte_off, (size_t)byte_len);
    }
    return pino_str_make_inline(data + byte_off, (size_t)byte_len);
  }
  return pino_str_retain(pino_str_make_heap(src->u.heap.owner, data + byte_off, byte_len));
}

PinoString pino_str_from_bytes(const char* bytes, int64_t len); /* owned (inline if <= 22B) */

int64_t pino_str_rune_len(PinoString s);                              /* STRLIB-1 */
int32_t pino_str_get_rune(PinoString s, int64_t index, PinoLoc loc);  /* STRLIB-19, RUNE-8 */
/* Owned copy of [start, end) at UTF-8 byte boundaries. */
PinoString pino_str_byte_slice(PinoString s, int64_t start, int64_t end);
PinoString pino_str_substring_slow(PinoString s, int64_t start, int64_t len, PinoLoc loc); /* STRLIB-18, E1 */

static inline PinoString pino_str_substring(PinoString s, int64_t start, int64_t len, PinoLoc loc) {
  if (pino_str_is_ascii(&s)) {
    int64_t slen = pino_str_len(&s);
    if ((uint64_t)start <= (uint64_t)slen && (uint64_t)len <= (uint64_t)(slen - start) &&
        (uint64_t)len <= PINO_STR_INLINE_MAX) {
      if (len == 0) {
        return PINO_STR_EMPTY;
      }
      return pino_str_make_inline_ascii(pino_str_data(&s) + start, (size_t)len);
    }
  }
  return pino_str_substring_slow(s, start, len, loc);
}
int32_t pino_str_first_rune(PinoString s);                            /* 0 for the empty string */

PinoString pino_str_to_owned(PinoString s);   /* STRLIB-9 */
PinoString pino_str_clone(PinoString s);      /* STRLIB-9 */
PinoString pino_str_to_cstring(PinoString s); /* STRLIB-10: ptr[byte_len] == '\0' guaranteed */

PinoString pino_str_concat(PinoString a, PinoString b);
PinoString pino_str_append_owned(PinoString a, PinoString b); /* consumes a, borrows b */
PinoString pino_str_append_i64(PinoString a, int64_t v); /* consumes a, appends signed decimal */
/* Consumes dst. Both borrowed spans may point into dst. */
PinoString pino_str_append_lit_i64_lit(PinoString dst, const char* pre, size_t pre_len, int64_t val,
                                       const char* suf, size_t suf_len);
/* Consumes a and borrows all parts, including any views of a. */
PinoString pino_str_append_owned_n(PinoString a, const PinoString* parts, int64_t count);
PinoString pino_str_concat_n(const PinoString* parts, int64_t n);
/* Borrows the parts and separator. The result is owned. */
PinoString pino_str_join(const PinoString* parts, int64_t count, PinoString sep);
PinoString pino_str_concat_rune(PinoString s, int32_t rune);   /* STR-11 */
PinoString pino_rune_concat_str(int32_t rune, PinoString s);   /* STR-12 */

PinoString pino_str_lower(PinoString s);
PinoString pino_str_upper(PinoString s);
PinoString pino_str_trim(PinoString s);        /* zero-copy */
PinoString pino_str_trim_start(PinoString s);  /* zero-copy */
PinoString pino_str_trim_end(PinoString s);    /* zero-copy */

bool pino_str_contains(PinoString s, PinoString sub);
bool pino_str_starts_with(PinoString s, PinoString prefix);
bool pino_str_ends_with(PinoString s, PinoString suffix);
int64_t pino_str_index_of(PinoString s, PinoString sub);       /* rune index or -1 */
int64_t pino_str_last_index_of(PinoString s, PinoString sub);  /* rune index or -1 */
PinoString pino_str_replace(PinoString s, PinoString old_sub, PinoString new_sub);

/* Per-process 64-bit random hash seed initialized once from OS CSPRNG (AEGIS-D-05). */
extern uint64_t pino_str_hash_seed_val;
uint64_t pino_str_hash_init_seed(void);

static inline uint64_t pino_str_hash_seed(void) {
#if defined(__GNUC__) || defined(__clang__)
  uint64_t s = __atomic_load_n(&pino_str_hash_seed_val, __ATOMIC_ACQUIRE);
  return s != 0u ? s : pino_str_hash_init_seed();
#elif defined(PINO_THREADS)
  return pino_str_hash_init_seed();
#else
  uint64_t s = pino_str_hash_seed_val;
  return s != 0u ? s : pino_str_hash_init_seed();
#endif
}

/* Slow-path 64-bit hash for strings longer than 24 bytes (defined in pino_str.c). */
uint64_t pino_str_hash_long(const char* p, size_t len);

static inline uint64_t pino_read_u64_le(const char* p) {
  uint64_t v = 0;
  memcpy(&v, p, sizeof v);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  v = ((v & 0x00000000000000FFull) << 56) | ((v & 0x000000000000FF00ull) << 40) |
      ((v & 0x0000000000FF0000ull) << 24) | ((v & 0x00000000FF000000ull) << 8) |
      ((v & 0x000000FF00000000ull) >> 8) | ((v & 0x0000FF0000000000ull) >> 24) |
      ((v & 0x00FF000000000000ull) >> 40) | ((v & 0xFF00000000000000ull) >> 56);
#endif
  return v;
}

static inline uint32_t pino_read_u32_le(const char* p) {
  uint32_t v = 0;
  memcpy(&v, p, sizeof v);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
      ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
#endif
  return v;
}

static inline uint64_t pino_str_fmix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

/* Word-at-a-time keyed 64-bit hash for strings of length 0..24 bytes (covers all SSO strings
 * as well as short heap/static literals identically). */
static inline uint64_t pino_str_hash_bytes_short(const char* p, size_t len) {
  uint64_t seed = pino_str_hash_seed();
  if (len == 0) {
    return pino_str_fmix64(0x243F6A8885A308D3ull ^ seed);
  }
  if (len <= 8u) {
    uint64_t w;
    if (len == 8u) {
      w = pino_read_u64_le(p);
    } else if (len >= 4u) {
      w = (uint64_t)pino_read_u32_le(p) | ((uint64_t)pino_read_u32_le(p + len - 4u) << 32);
    } else {
      w = ((uint64_t)(unsigned char)p[0] << 16) |
          ((uint64_t)(unsigned char)p[len >> 1] << 8) |
          (uint64_t)(unsigned char)p[len - 1u];
    }
    return pino_str_fmix64(w ^ seed ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull));
  }
  if (len <= 16u) {
    uint64_t w0 = pino_read_u64_le(p);
    uint64_t w1 = pino_read_u64_le(p + len - 8u);
    uint64_t h = (w0 ^ seed ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull;
    return pino_str_fmix64((h ^ (h >> 31)) ^ w1);
  }
  uint64_t w0 = pino_read_u64_le(p);
  uint64_t w1 = pino_read_u64_le(p + 8u);
  uint64_t w2 = pino_read_u64_le(p + len - 8u);
  uint64_t h = (w0 ^ seed ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull;
  h = ((h ^ (h >> 31)) ^ w1) * 0x94D049BB133111EBull;
  return pino_str_fmix64((h ^ (h >> 31)) ^ w2);
}

static inline uint64_t pino_str_hash_ptr(const PinoString* s) {
  if (pino_str_is_inline(s)) {
    size_t len = (size_t)(s->u.inl.tag & PINO_STR_TAG_LEN_MASK);
    return pino_str_hash_bytes_short(s->u.inl.buf, len);
  }
  int64_t len = s->u.heap.byte_len;
  if (len <= 0) {
    return pino_str_hash_bytes_short("", 0);
  }
  const char* p = s->u.heap.ptr != NULL ? s->u.heap.ptr : "";
  if ((uint64_t)len <= 24u) {
    return pino_str_hash_bytes_short(p, (size_t)len);
  }
  return pino_str_hash_long(p, (size_t)len);
}

static inline uint64_t pino_str_hash(PinoString s) {
  return pino_str_hash_ptr(&s);
}

/* Inline byte equality with SSO fast path (inline tail bytes are always zero-initialized)
 * and word-level compare for <= 8-byte mixed inline/literal strings. */
static inline bool pino_str_eq(PinoString a, PinoString b) {
  if (pino_str_is_inline(&a) && pino_str_is_inline(&b)) {
    return memcmp(&a, &b, sizeof(PinoString)) == 0;
  }
  int64_t la = pino_str_len(&a);
  int64_t lb = pino_str_len(&b);
  if (la != lb) {
    return false;
  }
  if (la == 0) {
    return true;
  }
  const char* pa = pino_str_data(&a);
  const char* pb = pino_str_data(&b);
  if (pa == pb) {
    return true;
  }
  if ((uint64_t)la <= 8u) {
    if (la == 8) {
      return pino_read_u64_le(pa) == pino_read_u64_le(pb);
    }
    if (la >= 4) {
      return pino_read_u32_le(pa) == pino_read_u32_le(pb) &&
             pino_read_u32_le(pa + la - 4) == pino_read_u32_le(pb + la - 4);
    }
    return pa[0] == pb[0] && pa[la >> 1] == pb[la >> 1] && pa[la - 1] == pb[la - 1];
  }
  return memcmp(pa, pb, (size_t)la) == 0;
}

int32_t pino_str_cmp(PinoString a, PinoString b);  /* -1, 0, 1 by code point (STR-10) */

/* Mutable handle. Aliases share writes, returned strings are independent. */
typedef struct PinoStringBuilder PinoStringBuilder;
PinoStringBuilder* pino_sb_new(int64_t cap);
PinoStringBuilder* pino_sb_retain(PinoStringBuilder* sb);
void pino_sb_release(PinoStringBuilder* sb);
void pino_sb_reserve(PinoStringBuilder* sb, int64_t capacity);
void pino_sb_write_str(PinoStringBuilder* sb, PinoString s);
void pino_sb_write_line(PinoStringBuilder* sb, PinoString s);
void pino_sb_write_byte(PinoStringBuilder* sb, uint8_t byte);
void pino_sb_write_int(PinoStringBuilder* sb, int64_t value);
void pino_sb_clear(PinoStringBuilder* sb);
int64_t pino_sb_len(const PinoStringBuilder* sb);
PinoString pino_sb_to_string(const PinoStringBuilder* sb);

/* Value formatters (D-022, POOL-6). The result is owned unless noted. */
size_t pino_format_f64_buf(double v, char out[64]); /* finite double; matches pino_f64_to_str */
PinoString pino_i64_to_str(int64_t v);
PinoString pino_f64_to_str(double v);   /* whole floats keep ".0" */
PinoString pino_bool_to_str(bool v);    /* static literal, needs no release */
PinoString pino_rune_to_str(int32_t r);
PinoString pino_handle_to_str(PinoHandle h); /* "Handle(<index>, <gen>)" */

/* Parsers. Return true on success and store the value in *out. */
bool pino_parse_int(PinoString s, int64_t* out);
bool pino_parse_float(PinoString s, double* out);
PinoString pino_parse_int_error(PinoString input);
PinoString pino_parse_float_error(PinoString input);

/* UTF-8 helpers shared by the runtime and by generated code. */
int pino_utf8_encode(int32_t rune, char out[4]);                         /* bytes written (1..4) */
int32_t pino_utf8_decode(const char* p, const char* end, int* len_out);  /* U+FFFD on bad input */

/* Vector of strings, layout-compatible with the emitter's monomorphized []string. */
typedef struct PinoVec_string {
  PinoRcHeader hdr;
  int64_t len;
  int64_t cap;
  PinoString* data;
} PinoVec_string;

extern PinoVec_string pino_vec_string_empty; /* immortal singleton, 0 allocations */

PinoVec_string* pino_vec_string_new(int64_t cap);
/* Appends `s`, taking ownership of it. Copies the vector first when it is shared
 * or the immortal empty singleton, so *vp may change. */
void pino_vec_string_push(PinoVec_string** vp, PinoString s);
void pino_vec_string_release(PinoVec_string* v);

PinoVec_string* pino_str_split(PinoString s, PinoString sep);
