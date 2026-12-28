/*
 * pino_rt.h - core header of the GC-free C99 reference-counting runtime used by
 * the `-re` C emitter (ticket 064, design 056 sections 2.2, 2.3, 4.3, 4.5, 4.6, 7).
 *
 * Rules for this header and every file in runtime-re/:
 *   - UTF-8 without BOM, LF line endings (TCC 0.9.27 rejects a BOM).
 *   - Plain C99. Builds with `tcc` 0.9.27 and `gcc -O2 -Wall -Wextra`.
 *   - No <gc.h>, no <stdatomic.h>, no __sync_* builtins under TCC.
 *
 * Ownership conventions (summary, see design 056 section 4.1):
 *   - Every function that takes a PinoString, PinoRegex* or PinoVec_string* only
 *     BORROWS it. The caller keeps its reference.
 *   - Every PinoString or pointer a function RETURNS is OWNED (+1). Release it
 *     with pino_str_release(), pino_regex_release() or pino_vec_string_release().
 *   - Static literals (PINO_STR_LIT) and immortal singletons need no release.
 */
#ifndef PINO_RT_H
#define PINO_RT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) || defined(__TINYC__)
#define PINO_NORETURN __attribute__((noreturn))
#else
#define PINO_NORETURN
#endif

/* ------------------------------------------------------------------------- */
/* Pluggable allocator (design 4.5)                                           */
/* ------------------------------------------------------------------------- */

typedef struct PinoAlloc {
  void* (*alloc)(void* ctx, size_t size);
  void* (*realloc)(void* ctx, void* ptr, size_t old_size, size_t new_size);
  void (*dealloc)(void* ctx, void* ptr, size_t size);
  void* ctx;
} PinoAlloc;

/* Default allocator, backed by malloc / realloc / free. */
extern PinoAlloc pino_sys_alloc;

/* The allocator the runtime itself (strings, regex, io) uses. Starts as
 * &pino_sys_alloc. Tests and arena-aware programs may swap it. */
#ifdef PINO_THREADS
/* Each worker publishes its counts at join. Only simultaneous live/peak
 * bytes need synchronization on the allocation path (PINO_STATS). */
typedef struct PinoThreadCounts {
  uint64_t allocs, frees, bytes;
#ifdef PINO_DEBUG_RC
  int64_t packets; /* net process allocations, possibly negative before join */
#endif
#ifdef PINO_STATS
  uint64_t reallocs, inc, dec;
#endif
} PinoThreadCounts;

typedef struct PinoThreadState {
  PinoAlloc* alloc;
  struct PinoFrame* frame;
  uint64_t rng[4];
  bool seeded, worker;
  PinoThreadCounts counts;
} PinoThreadState;

PinoThreadState* pino_thread_state(void);
#define pino_cur_alloc (pino_thread_state()->alloc)
#define pino_stat_alloc_count (pino_thread_state()->counts.allocs)
#define pino_stat_dealloc_count (pino_thread_state()->counts.frees)
#define pino_stat_alloc_bytes (pino_thread_state()->counts.bytes)
#ifdef PINO_STATS
#define pino_stat_realloc_count (pino_thread_state()->counts.reallocs)
#define pino_stat_rc_inc_count (pino_thread_state()->counts.inc)
#define pino_stat_rc_dec_count (pino_thread_state()->counts.dec)
#endif
#else
extern PinoAlloc* pino_cur_alloc;

/* Allocation statistics, kept in every build mode. */
extern uint64_t pino_stat_alloc_count;
extern uint64_t pino_stat_dealloc_count;
extern uint64_t pino_stat_alloc_bytes;

#ifdef PINO_STATS
/* Opt-in deterministic memory & RC telemetry (-DPINO_STATS). */
extern uint64_t pino_stat_realloc_count;
extern uint64_t pino_stat_rc_inc_count;
extern uint64_t pino_stat_rc_dec_count;
#endif
#endif
#ifdef PINO_STATS
extern uint64_t pino_stat_live_bytes;
extern uint64_t pino_stat_peak_live_bytes;
#endif

/* Allocate / reallocate / release through `a`. `type_name`, `file` and `line`
 * feed the -DPINO_DEBUG_RC live list; they are ignored otherwise. Allocation
 * failure prints a plain message and exits with code 101. `size` passed to
 * pino_dealloc / pino_realloc_at must equal the size that was allocated. */
void* pino_alloc_at(PinoAlloc* a, size_t size, const char* type_name, const char* file, int line);
void* pino_realloc_at(PinoAlloc* a, void* p, size_t old_size, size_t new_size, const char* type_name,
                      const char* file, int line);
void pino_dealloc(PinoAlloc* a, void* p, size_t size);

#define PINO_ALLOC(a, size, type_name) pino_alloc_at((a), (size), (type_name), __FILE__, __LINE__)
#define PINO_REALLOC(a, p, old_size, new_size, type_name) \
  pino_realloc_at((a), (p), (old_size), (new_size), (type_name), __FILE__, __LINE__)

/* ------------------------------------------------------------------------- */
/* 8-byte atomic-ready RC header (design 4.6)                                 */
/* ------------------------------------------------------------------------- */

#define PINO_RC_ARENA 0
#define PINO_RC_IMMORTAL INT32_MIN

#define PINO_FLAG_ATOMIC (1u << 0)
#define PINO_FLAG_IMMORTAL (1u << 1)
#define PINO_FLAG_ARENA (1u << 2)
#define PINO_FLAG_CYCLE_CANDIDATE (1u << 3)
#define PINO_FLAG_ASCII (1u << 4) /* PinoStrBuf only: every byte of the buffer is ASCII */

typedef struct PinoRcHeader {
  int32_t rc; /* > 0 local count | == 0 arena | INT32_MIN immortal | < 0 atomic (-rc) */
  uint16_t flags;
  uint16_t type_id;
} PinoRcHeader;

/* Initializer for a static immortal object header. */
#define PINO_RC_IMMORTAL_HDR \
  { PINO_RC_IMMORTAL, PINO_FLAG_IMMORTAL, 0 }

#ifdef PINO_DEBUG_RC
/* Aborts with a plain diagnostic (exit code 103) on use-after-free,
 * double free, or a pointer that does not come from pino_alloc_at. */
void pino_debug_check_rc(const PinoRcHeader* h, const char* op);
#define PINO_DEBUG_CHECK(h, op) pino_debug_check_rc((h), (op))
#else
#define PINO_DEBUG_CHECK(h, op) ((void)0)
#endif

/* Atomic shims. They act on the negative "atomic" count: more references means
 * a more negative rc, so an atomic increment of the reference count DECREMENTS
 * rc, and the last release brings rc back to 0. Both return the new rc. */
#if defined(__TINYC__)
/* TCC 0.9.27 has no <stdatomic.h>, no __sync_* and no exported Interlocked*
 * functions on x86-64, so use an inline `lock xadd`. */
#if defined(__x86_64__) || defined(__i386__)
static inline int32_t pino_atomic_add_fetch(volatile int32_t* p, int32_t d) {
  int32_t r = d;
  __asm__ __volatile__("lock; xaddl %0, %1" : "+r"(r), "+m"(*p) : : "memory", "cc");
  return r + d;
}
#else
#error "pino_rt.h: TCC atomic shim is only implemented for x86 and x86-64"
#endif
#elif defined(__GNUC__) || defined(__clang__)
static inline int32_t pino_atomic_add_fetch(volatile int32_t* p, int32_t d) {
  return __atomic_add_fetch(p, d, __ATOMIC_ACQ_REL);
}
#else
#error "pino_rt.h: no atomic shim for this compiler"
#endif

static inline int32_t pino_atomic_inc(volatile int32_t* rc) { return pino_atomic_add_fetch(rc, -1); }
static inline int32_t pino_atomic_dec(volatile int32_t* rc) { return pino_atomic_add_fetch(rc, 1); }

/* Under -DPINO_STATS, rc_inc / rc_dec count actual reference-count operations
 * on heap RC objects (local rc > 0 or atomic rc < 0), skipping arena and
 * immortal singletons. Default builds emit zero extra instructions here. */
static inline void pino_rc_inc(PinoRcHeader* h) {
  PINO_DEBUG_CHECK(h, "pino_rc_inc");
  if (h->rc > 0) {
#ifdef PINO_STATS
    pino_stat_rc_inc_count++;
#endif
    h->rc++;
    return;
  }
  if (h->rc < 0 && h->rc != PINO_RC_IMMORTAL) {
#ifdef PINO_STATS
    pino_stat_rc_inc_count++;
#endif
    pino_atomic_inc(&h->rc);
  }
}

/* Returns true when the count reached zero and the caller must now drop the
 * object's children and release its memory. Arena and immortal objects never
 * reach zero here. */
static inline bool pino_rc_dec(PinoRcHeader* h) {
  PINO_DEBUG_CHECK(h, "pino_rc_dec");
  if (h->rc > 0) {
#ifdef PINO_STATS
    pino_stat_rc_dec_count++;
#endif
    return --h->rc == 0;
  }
  if (h->rc < 0 && h->rc != PINO_RC_IMMORTAL) {
#ifdef PINO_STATS
    pino_stat_rc_dec_count++;
#endif
    return pino_atomic_dec(&h->rc) == 0;
  }
  return false;
}

/* Allocates `size` bytes, writes an RC header with rc = 1 at the start, and (in
 * debug mode) records the object as an RC object. `size` includes the header. */
void* pino_rc_alloc_at(PinoAlloc* a, size_t size, uint16_t type_id, uint16_t flags, const char* type_name,
                       const char* file, int line);
#define PINO_RC_ALLOC(a, size, type_id, flags, type_name) \
  pino_rc_alloc_at((a), (size), (type_id), (flags), (type_name), __FILE__, __LINE__)

/* Stamps PINO_FLAG_CYCLE_CANDIDATE on an RC object (and, in debug mode, marks
 * its leak record so leaks are reported as CYCLE-LEAK). */
void pino_rc_mark_cycle_candidate(PinoRcHeader* h);

#ifdef PINO_DEBUG_RC
/* Debug-mode introspection used by tests and by the leak report. */
int64_t pino_debug_live_count(void);
int64_t pino_debug_leak_count(int64_t* cycle_leaks_out);
void pino_debug_leak_report(void);
void pino_debug_test_leak_report(void);
void pino_debug_reset_leaks(void);
#endif

/* Set to true by the generated `pino test --c` harness so panics, asserts, and
 * leak reports emit structured records on stderr without changing normal runs. */
extern bool pino_test_mode;

/* ------------------------------------------------------------------------- */
/* Source locations and backtrace frames (design 7.3)                         */
/* ------------------------------------------------------------------------- */

typedef struct PinoLoc {
  const char* file;
  int32_t line;
  int32_t col;
} PinoLoc;

#define PINO_LOC(file, line, col) ((PinoLoc){(file), (int32_t)(line), (int32_t)(col)})
#define PINO_HERE PINO_LOC(__FILE__, __LINE__, 0)

typedef struct PinoFrame {
  struct PinoFrame* prev;
  const char* name;
} PinoFrame;

#ifdef PINO_THREADS
#define pino_frame_top (pino_thread_state()->frame)
#else
extern PinoFrame* pino_frame_top;
#endif

/* Use once per function: PINO_FRAME_PUSH("name"); ... PINO_FRAME_POP(); on every return. */
#define PINO_FRAME_PUSH(fn_name)                          \
  PinoFrame pino_frame_self_ = {pino_frame_top, (fn_name)}; \
  pino_frame_top = &pino_frame_self_
#define PINO_FRAME_POP() (pino_frame_top = pino_frame_self_.prev)

/* ------------------------------------------------------------------------- */
/* Core value types                                                           */
/* ------------------------------------------------------------------------- */

typedef struct PinoStrBuf {
  PinoRcHeader hdr;
  int64_t cap;  /* capacity in bytes, not counting the trailing NUL */
  int64_t used; /* used bytes currently sealed in data[0..used) */
  char data[];  /* UTF-8 bytes, always followed by a NUL byte after the used part */
} PinoStrBuf;

/* 24-byte (64-bit) tagged-union PinoString with 22-byte Small String Optimization (SSO):
 *
 * Heap / static literal mode (active when (u.inl.tag & PINO_STR_TAG_INLINE) == 0):
 *   u.heap = { owner, ptr, byte_len }
 *   byte_len is non-negative (< 2^56), so its MSB byte is always 0x00 (bit 7 == 0).
 *   Zero-initialization `{0}` sets all bytes to 0 -> non-inline, owner == NULL,
 *   ptr == NULL, byte_len == 0; pino_str_data(&s) returns "" (never NULL).
 *
 * Inline SSO mode (active when (u.inl.tag & PINO_STR_TAG_INLINE) != 0):
 *   u.inl.buf[0..len) holds UTF-8 bytes, u.inl.buf[len] == '\0' (len <= PINO_STR_INLINE_MAX).
 *   u.inl.tag encodes:
 *     bit 7 (0x80): PINO_STR_TAG_INLINE (1)
 *     bit 6 (0x40): PINO_STR_TAG_ASCII  (1 if all bytes < 0x80)
 *     bits 0..5   : byte length (0..22 on 64-bit, 0..14 on 32-bit)
 *   Zero heap allocations, zero RC operations, NUL-terminated inline, O(1) is_ascii.
 */
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
#define PINO_STR_INLINE_CAP 23u
#else
#define PINO_STR_INLINE_CAP 15u
#endif
#define PINO_STR_INLINE_MAX (PINO_STR_INLINE_CAP - 1u)
/* Heap lengths leave the tag byte clear. Allow room for the buffer header,
 * terminator and debug prefix on 32-bit hosts. */
#define PINO_STR_MAX_BYTES ((int64_t)(SIZE_MAX < (1ull << 56) ? SIZE_MAX - 128u : (1ull << 56) - 1u))

#define PINO_STR_TAG_INLINE 0x80u
#define PINO_STR_TAG_ASCII 0x40u
#define PINO_STR_TAG_LEN_MASK 0x3Fu

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
typedef struct PinoStringHeap {
  int64_t byte_len;
  PinoStrBuf* owner; /* NULL for static literals and {0} empty strings */
  const char* ptr;   /* NULL only when zero-initialized with {0}; pino_str_data() returns "" */
} PinoStringHeap;

typedef struct PinoStringInline {
  uint8_t tag;
  char buf[PINO_STR_INLINE_CAP];
} PinoStringInline;
#else
typedef struct PinoStringHeap {
  PinoStrBuf* owner; /* NULL for static literals and {0} empty strings */
  const char* ptr;   /* NULL only when zero-initialized with {0}; pino_str_data() returns "" */
  int64_t byte_len;
} PinoStringHeap;

typedef struct PinoStringInline {
  char buf[PINO_STR_INLINE_CAP];
  uint8_t tag;
} PinoStringInline;
#endif

typedef struct PinoString {
  union {
    PinoStringHeap heap;
    PinoStringInline inl;
  } u;
} PinoString;

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define PINO_STR_STATIC_INIT(p, n) \
  { { { (int64_t)(n), NULL, (p) } } }
#else
#define PINO_STR_STATIC_INIT(p, n) \
  { { { NULL, (p), (int64_t)(n) } } }
#endif

#define PINO_STR_STATIC(p, n) ((PinoString)PINO_STR_STATIC_INIT((p), (n)))
#define PINO_STR_LIT(s) PINO_STR_STATIC((s), (int64_t)(sizeof(s) - 1))
#define PINO_STR_EMPTY PINO_STR_STATIC("", 0)

typedef struct PinoHandle {
  uint32_t index;
  uint32_t gen;
} PinoHandle;

typedef void (*PinoDropFn)(PinoAlloc* a, void* obj);

typedef struct PinoEnvHdr {
  PinoRcHeader hdr;
  PinoDropFn drop; /* called with the env itself when rc reaches 0; frees its memory */
} PinoEnvHdr;

typedef struct PinoClosure {
  void (*fn_ptr)(void);
  PinoEnvHdr* env; /* NULL when the closure captures nothing */
} PinoClosure;

typedef struct PinoIfaceBox {
  PinoRcHeader hdr;
} PinoIfaceBox;

/* Layout checks (C99 compatible, no _Static_assert). */
typedef char pino_assert_rc_header_is_8[(sizeof(PinoRcHeader) == 8) ? 1 : -1];
typedef char pino_assert_handle_is_8[(sizeof(PinoHandle) == 8) ? 1 : -1];
typedef char pino_assert_str_inline_matches_heap[(sizeof(PinoStringInline) == sizeof(PinoStringHeap)) ? 1 : -1];
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
typedef char pino_assert_str_tag_at_byte_len_msb[
    (offsetof(PinoStringInline, tag) == offsetof(PinoStringHeap, byte_len)) ? 1 : -1];
#else
typedef char pino_assert_str_tag_at_byte_len_msb[
    (offsetof(PinoStringInline, tag) == offsetof(PinoStringHeap, byte_len) + sizeof(int64_t) - 1) ? 1 : -1];
#endif
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
typedef char pino_assert_closure_is_16[(sizeof(PinoClosure) == 16) ? 1 : -1];
typedef char pino_assert_string_is_24[(sizeof(PinoString) == 24) ? 1 : -1];
#endif

/* Inline SSO accessors and constructors. Note: pino_str_data() returns a pointer
 * into `*s` for inline strings, so callers must pass `&local_var`, never an rvalue. */
static inline bool pino_str_is_inline(const PinoString* s) {
  return (s->u.inl.tag & PINO_STR_TAG_INLINE) != 0;
}

static inline int64_t pino_str_len(const PinoString* s) {
  if (pino_str_is_inline(s)) {
    return (int64_t)(s->u.inl.tag & PINO_STR_TAG_LEN_MASK);
  }
  return s->u.heap.byte_len;
}

static inline int64_t pino_str_len_val(PinoString s) { return pino_str_len(&s); }

static inline const char* pino_str_data(const PinoString* s) {
  if (pino_str_is_inline(s)) {
    return s->u.inl.buf;
  }
  return s->u.heap.ptr != NULL ? s->u.heap.ptr : "";
}

static inline bool pino_str_is_ascii(const PinoString* s) {
  if (pino_str_is_inline(s)) {
    return (s->u.inl.tag & PINO_STR_TAG_ASCII) != 0;
  }
  if (s->u.heap.byte_len == 0) {
    return true;
  }
  return s->u.heap.owner != NULL && (s->u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0;
}

static inline PinoString pino_str_make_heap(PinoStrBuf* owner, const char* ptr, int64_t byte_len) {
  PinoString s;
  s.u.heap.owner = owner;
  s.u.heap.ptr = ptr;
  s.u.heap.byte_len = byte_len;
  return s;
}

static inline PinoString pino_str_make_inline_ascii(const char* bytes, size_t len) {
  PinoString s = PINO_STR_STATIC_INIT(NULL, 0);
  if (len > 0) {
    memcpy(s.u.inl.buf, bytes, len);
  }
  s.u.inl.buf[len] = '\0';
  s.u.inl.tag = (uint8_t)(PINO_STR_TAG_INLINE | PINO_STR_TAG_ASCII | (uint8_t)len);
  return s;
}

static inline PinoString pino_str_make_inline(const char* bytes, size_t len) {
  PinoString s = PINO_STR_STATIC_INIT(NULL, 0);
  unsigned char or_all = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)bytes[i];
    s.u.inl.buf[i] = (char)c;
    or_all |= c;
  }
  s.u.inl.buf[len] = '\0';
  s.u.inl.tag = (uint8_t)(PINO_STR_TAG_INLINE | (or_all < 0x80u ? PINO_STR_TAG_ASCII : 0u) | (uint8_t)len);
  return s;
}

/* Releases one reference to a closure environment. */
static inline void pino_env_release(PinoAlloc* a, PinoEnvHdr* env) {
  if (env != NULL && pino_rc_dec(&env->hdr)) {
    env->drop(a, env);
  }
}

/* ------------------------------------------------------------------------- */
/* Panics (exit code 101, ERR-3..5) with plain-English messages               */
/* ------------------------------------------------------------------------- */

/* Prints to stderr:
 *   thread 'main' panicked at '<message>'
 *     at <file>:<line>:<col>
 *     <n>: <frame name>          (one line per PinoFrame, innermost first)
 * and exits with code 101. */
PINO_NORETURN void pino_panic_at(PinoString msg, PinoLoc loc);
PINO_NORETURN void pino_assert_fail_at(PinoString msg, PinoLoc loc);
PINO_NORETURN void pino_panic_cstr_at(const char* msg, PinoLoc loc);

/* TYPE-E4: "Cannot divide by zero." */
PINO_NORETURN void pino_panic_div_zero(PinoLoc loc);
/* TYPE-E6 / D-186: "Integer division overflowed: the smallest 64-bit integer cannot be divided by -1." */
PINO_NORETURN void pino_panic_div_overflow(PinoLoc loc);
/* VEC-E4 / VECLIB-E2: "Index <i> is out of range for a vector of length <len>." */
PINO_NORETURN void pino_panic_vec_index(int64_t index, int64_t len, PinoLoc loc);
/* MAP-E1: "Key <key> was not found in map." (`key_text` is the already formatted key) */
PINO_NORETURN void pino_panic_map_key(PinoString key_text, PinoLoc loc);
/* FN-34 / D-184: "Cannot pass the same element of '<collection>' as two 'mut' arguments to '<target>'."
 * `target` is the unqualified function name, or NULL for a call through a function
 * value, which prints "this function" without quotes. */
PINO_NORETURN void pino_panic_aliased_mut(const char* collection, const char* target, PinoLoc loc);
/* POOL-E1 / D-185: "This handle no longer points to a value in '<pool>'; it was removed." */
PINO_NORETURN void pino_panic_stale_handle(const char* pool_name, PinoLoc loc);

/* Prints "[WARNING] <message>" to stderr (VEC-15 clamping warnings). */
void pino_warn_stderr(const char* msg);

/* ------------------------------------------------------------------------- */
/* Checked integer and float math (TYPE-E4, TYPE-E6, D-186)                   */
/* ------------------------------------------------------------------------- */

/* Floor division. Panics on a zero divisor and on INT64_MIN // -1. */
static inline int64_t pino_floordiv_i64(int64_t a, int64_t b, PinoLoc loc) {
  if (b == 0) {
    pino_panic_div_zero(loc);
  }
  if (b == -1) {
    if (a == INT64_MIN) {
      pino_panic_div_overflow(loc);
    }
    return -a;
  }
  int64_t q = a / b;
  if ((a % b != 0) && ((a < 0) != (b < 0))) {
    q--;
  }
  return q;
}

/* Floor modulo (result takes the sign of the divisor). Panics on a zero divisor
 * and on INT64_MIN % -1. */
static inline int64_t pino_floormod_i64(int64_t a, int64_t b, PinoLoc loc) {
  if (b == 0) {
    pino_panic_div_zero(loc);
  }
  if (b == -1) {
    if (a == INT64_MIN) {
      pino_panic_div_overflow(loc);
    }
    return 0;
  }
  int64_t r = a % b;
  if (r != 0 && ((r < 0) != (b < 0))) {
    r += b;
  }
  return r;
}

double pino_floor_f64(double x);
double pino_fmod_f64(double a, double b);

static inline double pino_div_f64(double a, double b, PinoLoc loc) {
  if (b == 0.0) {
    pino_panic_div_zero(loc);
  }
  return a / b;
}

static inline double pino_floordiv_f64(double a, double b, PinoLoc loc) {
  if (b == 0.0) {
    pino_panic_div_zero(loc);
  }
  return pino_floor_f64(a / b);
}

static inline double pino_floormod_f64(double a, double b, PinoLoc loc) {
  if (b == 0.0) {
    pino_panic_div_zero(loc);
  }
  double r = pino_fmod_f64(a, b);
  if (r != 0.0 && ((r < 0.0) != (b < 0.0))) {
    r += b;
  }
  return r;
}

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
PinoString pino_str_concat_n(const PinoString* parts, int64_t n);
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

/* Word-at-a-time 64-bit hash for strings of length 0..24 bytes (covers all SSO strings
 * as well as short heap/static literals identically). */
static inline uint64_t pino_str_hash_bytes_short(const char* p, size_t len) {
  if (len == 0) {
    return 0x243F6A8885A308D3ull;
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
    return pino_str_fmix64(w ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull));
  }
  if (len <= 16u) {
    uint64_t w0 = pino_read_u64_le(p);
    uint64_t w1 = pino_read_u64_le(p + len - 8u);
    uint64_t h = (w0 ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull;
    return pino_str_fmix64((h ^ (h >> 31)) ^ w1);
  }
  uint64_t w0 = pino_read_u64_le(p);
  uint64_t w1 = pino_read_u64_le(p + 8u);
  uint64_t w2 = pino_read_u64_le(p + len - 8u);
  uint64_t h = (w0 ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull)) * 0xBF58476D1CE4E5B9ull;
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
    return 0x243F6A8885A308D3ull;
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

/* ------------------------------------------------------------------------- */
/* I/O, system, regex (pino_io.c, design 5.9)                                 */
/* ------------------------------------------------------------------------- */

/* IOError union tags, in the order of PreludeSource.cs. */
enum {
  PINO_IOERR_NOT_FOUND = 0,
  PINO_IOERR_PERMISSION_DENIED = 1,
  PINO_IOERR_ALREADY_EXISTS = 2,
  PINO_IOERR_GREMLIN = 3
};

/* File operations return owned content or a path on success, or an IOError
 * tag with an owned path or message on failure. list_dir uses an out vector. */
typedef struct PinoFileResult {
  bool ok;
  int32_t err_tag;
  PinoString value;
} PinoFileResult;

/* Owned bytes from a file read or decoder. Empty success has NULL data.
 * Release nonempty data with pino_dealloc(pino_cur_alloc, data, (size_t)len).
 * On failure release err_msg (a path or diagnostic) with pino_str_release. */
typedef struct PinoBytesResult {
  bool ok;
  int32_t err_tag;
  PinoString err_msg;
  uint8_t* data;
  int64_t len;
} PinoBytesResult;

typedef struct PinoFile PinoFile;
typedef struct PinoFileHandleResult {
  bool ok;
  int32_t err_tag;
  PinoString err_msg;
  PinoFile* value;
} PinoFileHandleResult;

typedef struct PinoFileLineResult {
  bool ok;
  bool has_line;
  int32_t err_tag;
  PinoString value; /* Owned line on success or error message on failure. */
} PinoFileLineResult;

PinoFileHandleResult pino_file_open(PinoString path, PinoString mode);
PinoFile* pino_file_retain(PinoFile* file);
void pino_file_release(PinoFile* file);
void pino_file_close(PinoFile* file);
PinoBytesResult pino_file_read(PinoFile* file, int64_t max_bytes);
PinoFileLineResult pino_file_read_line(PinoFile* file);
/* Write and flush return an empty string on success or an owned error. */
PinoFileResult pino_file_write(PinoFile* file, const uint8_t* data, int64_t len);
PinoFileResult pino_file_write_str(PinoFile* file, PinoString s);
PinoFileResult pino_file_flush(PinoFile* file);

PinoString pino_path_join(PinoString a, PinoString b);
PinoString pino_path_dir(PinoString path);
PinoString pino_path_base(PinoString path);
PinoString pino_path_ext(PinoString path);

typedef struct PinoProcessResult {
  int64_t exit_code;
  PinoString out_text;
  PinoString err_text;
} PinoProcessResult;

/* Success transfers both captured strings to the caller, even on nonzero exit. */
PinoFileResult pino_exec_process(PinoString command, const PinoVec_string* args, PinoProcessResult* out);
PinoString pino_executable_path(void);
PinoString pino_temp_dir(void);
void pino_eprintln(const PinoString* parts, int64_t n);
void pino_println_n(const PinoString* parts, int64_t n);
/* Prints `prompt` (when not empty), reads one line. Returns true with the owned
 * line in *out (CR and LF removed). At end of input or on a read error returns
 * false and *out is the static message "There is no more input to read." (D-030, BUILTIN-9). */
bool pino_readline(PinoString prompt, PinoString* out);
/* Binary stdio for framed protocols. Read returns owned bytes, write borrows and flushes. */
PinoString pino_read_stdin_bytes(int64_t count);
void pino_write_stdout_raw(PinoString s);
/* argv remains valid for the program lifetime. args() copies argv[1..]. */
void pino_set_args(int argc, char** argv);
PinoVec_string* pino_args(void);
bool pino_env(PinoString key, PinoString* out);
PINO_NORETURN void pino_exit(int64_t code);
PinoFileResult pino_cwd(void);
/* On success *out owns the sorted names and the result's value is empty. */
PinoFileResult pino_list_dir(PinoString path, PinoVec_string** out);
PinoFileResult pino_make_dir(PinoString path);
PinoFileResult pino_remove_file(PinoString path);
bool pino_is_dir(PinoString path);
PinoFileResult pino_append_file(PinoString path, PinoString content);
PinoFileResult pino_read_file(PinoString path);
PinoFileResult pino_write_file(PinoString path, PinoString content);
bool pino_file_exists(PinoString path);
int32_t pino_errno_to_ioerror_tag(int err);

double pino_time(void); /* Unix epoch milliseconds on every platform (BUILTIN-7) */
int64_t pino_now_unix_ms(void);
int64_t pino_monotonic_ms(void);
void pino_sleep_ms(int64_t ms);
void pino_rand_seed(uint64_t seed);
double pino_rand_float(void);          /* [0.0, 1.0) */
int64_t pino_rand_int(int64_t limit);  /* [0, limit), 0 when limit <= 0 */
void pino_sleep(int64_t ms);
void pino_clear(void);

struct PinoReProg;

typedef struct PinoRegex {
  PinoRcHeader hdr;
  PinoString pattern; /* owned copy */
  struct PinoReProg* prog;
} PinoRegex;

/* Panics with RGX-E1 "Invalid pattern '<pattern>': <detail>." on a bad pattern. */
PinoRegex* pino_regex_compile(PinoString pattern, PinoLoc loc);
void pino_regex_release(PinoRegex* r);
PinoString pino_regex_pattern(const PinoRegex* r); /* owned (+1) */
bool pino_regex_has_match(const PinoRegex* r, PinoString text);
PinoString pino_regex_match_prefix(const PinoRegex* r, PinoString text);
PinoString pino_regex_find(const PinoRegex* r, PinoString text);
PinoVec_string* pino_regex_find_all(const PinoRegex* r, PinoString text);
PinoString pino_regex_replace(const PinoRegex* r, PinoString text, PinoString repl);

#ifdef __cplusplus
}
#endif

#endif /* PINO_RT_H */
