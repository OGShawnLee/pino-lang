/* Case mapping, trimming, substring search, replace, compare, and long hashing. */
/* Included from pino_str.c as a single C99 translation unit. */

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

/* Count exact zero lanes after XOR. Keeping the high bit clear before
 * addition prevents a carry into a neighboring byte (unlike haszero). */
static int64_t count_byte(const char* data, int64_t len, unsigned char byte) {
  const uint64_t ones = UINT64_C(0x0101010101010101);
  const uint64_t low = UINT64_C(0x7f7f7f7f7f7f7f7f);
  const uint64_t pattern = ones * byte;
  int64_t count = 0;
  while (len >= 8) {
    uint64_t word;
    memcpy(&word, data, 8);
    word ^= pattern;
    uint64_t hits = ~(((word & low) + low) | word | low);
    count += (int64_t)(((hits >> 7) * ones) >> 56);
    data += 8;
    len -= 8;
  }
  for (int64_t i = 0; i < len; i++) count += (unsigned char)data[i] == byte;
  return count;
}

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

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifndef PINO_LOAD_LIBRARY_SEARCH_SYSTEM32
#define PINO_LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800u
#endif
#else
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <fcntl.h>
#if defined(__TINYC__) && defined(PINO_THREADS)
#include <pthread.h>
#endif
#include <time.h>
#include <unistd.h>
#endif

uint64_t pino_str_hash_seed_val = 0;

static uint64_t str_hash_os_seed(void) {
  uint64_t seed = 0;
#ifdef _WIN32
  typedef BOOLEAN (WINAPI *PinoHashRtlGenRandomFn)(PVOID, ULONG);
  HMODULE mod = LoadLibraryExA("advapi32.dll", NULL, PINO_LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (mod != NULL) {
    FARPROC proc = GetProcAddress(mod, "SystemFunction036");
    if (proc != NULL) {
      PinoHashRtlGenRandomFn fn = NULL;
      memcpy(&fn, &proc, sizeof fn);
      if (fn(&seed, (ULONG)sizeof seed) == 0) seed = 0;
    }
    FreeLibrary(mod);
  }
  if (seed == 0u) {
    seed = (uint64_t)GetTickCount() ^ ((uint64_t)GetCurrentProcessId() << 32) ^
           (uint64_t)(uintptr_t)&pino_str_hash_seed_val;
  }
#else
  int flags = O_RDONLY;
#ifdef O_CLOEXEC
  flags |= O_CLOEXEC;
#endif
  int fd = open("/dev/urandom", flags);
  if (fd >= 0) {
    size_t got = 0;
    uint8_t* dst = (uint8_t*)&seed;
    while (got < sizeof seed) {
      ssize_t r = read(fd, dst + got, sizeof seed - got);
      if (r < 0) {
        if (errno == EINTR) continue;
        seed = 0;
        break;
      }
      if (r == 0) {
        seed = 0;
        break;
      }
      got += (size_t)r;
    }
    close(fd);
  }
  if (seed == 0u) {
    seed = (uint64_t)time(NULL) ^ ((uint64_t)getpid() << 32) ^
           (uint64_t)(uintptr_t)&pino_str_hash_seed_val;
  }
#endif
  seed = pino_str_fmix64(seed);
  return seed != 0u ? seed : 0x9E3779B97F4A7C15ull;
}

uint64_t pino_str_hash_init_seed(void) {
#if defined(__GNUC__) || defined(__clang__)
  static int state = 0;
  for (;;) {
    int cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (cur == 2) return __atomic_load_n(&pino_str_hash_seed_val, __ATOMIC_ACQUIRE);
    int expected = 0;
    if (cur == 0 && __atomic_compare_exchange_n(&state, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
      uint64_t s = str_hash_os_seed();
      __atomic_store_n(&pino_str_hash_seed_val, s, __ATOMIC_RELEASE);
      __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
      return s;
    }
#ifdef _WIN32
    Sleep(0);
#endif
  }
#elif defined(__TINYC__) && defined(PINO_THREADS) && defined(_WIN32)
  static volatile long state = 0;
  for (;;) {
    long cur = InterlockedCompareExchange(&state, 0, 0);
    if (cur == 2) return pino_str_hash_seed_val;
    if (cur == 0 && InterlockedCompareExchange(&state, 1, 0) == 0) {
      uint64_t s = str_hash_os_seed();
      pino_str_hash_seed_val = s;
      InterlockedExchange(&state, 2);
      return s;
    }
    Sleep(0);
  }
#elif defined(__TINYC__) && defined(PINO_THREADS)
  static pthread_mutex_t seed_mutex = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_lock(&seed_mutex);
  if (pino_str_hash_seed_val == 0u) {
    pino_str_hash_seed_val = str_hash_os_seed();
  }
  uint64_t s = pino_str_hash_seed_val;
  pthread_mutex_unlock(&seed_mutex);
  return s;
#else
  if (pino_str_hash_seed_val == 0u) {
    pino_str_hash_seed_val = str_hash_os_seed();
  }
  return pino_str_hash_seed_val;
#endif
}

/* Word-at-a-time keyed 64-bit hash for strings longer than 24 bytes (called by inline pino_str_hash). */
uint64_t pino_str_hash_long(const char* p, size_t len) {
  uint64_t seed = pino_str_hash_seed();
  uint64_t h0 = ((uint64_t)len * 0x9E3779B97F4A7C15ull) ^ 0x243F6A8885A308D3ull ^ seed;
  uint64_t h1 = 0xBF58476D1CE4E5B9ull ^ ((uint64_t)len * 0x94D049BB133111EBull) ^ pino_str_fmix64(seed);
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
