/*
 * test_runtime.c - standalone tests for runtime-re/ (ticket 064).
 *
 * Build (from the repository root), for example:
 *   tooling/tcc/tcc.exe -Iruntime-re -Iruntime runtime-re/tests/test_runtime.c \
 *       runtime-re/pino_alloc.c runtime-re/pino_str.c runtime-re/pino_io.c runtime-re/pino_regex.c -o test_runtime.exe
 * Add -DPINO_DEBUG_RC for the debug mode checks (poisoning, leak reports, use after free).
 *
 * Panic and leak behaviour is verified in child processes: the test program runs itself
 * again with `--child <case>` and checks the exit code and the text written to stderr.
 */
#include "../pino_rt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#endif

static int g_failures = 0;
static int g_checks = 0;
static const char* g_argv0 = NULL;

#define CHECK(cond)                                                       \
  do {                                                                    \
    g_checks++;                                                           \
    if (!(cond)) {                                                        \
      g_failures++;                                                       \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
    }                                                                     \
  } while (0)

#define LIT(s) PINO_STR_LIT(s)

static bool str_is(PinoString s, const char* expected) {
  size_t n = strlen(expected);
  return (size_t)pino_str_len(&s) == n && (n == 0 || memcmp(pino_str_data(&s), expected, n) == 0);
}

/* ------------------------------------------------------------------------- */
/* Child processes                                                            */
/* ------------------------------------------------------------------------- */

static int run_child(const char* name, char* err_text, size_t err_cap) {
  const char* tmp = getenv("TEMP");
  if (tmp == NULL) tmp = getenv("TMPDIR");
  if (tmp == NULL) tmp = "/tmp";
  char err_path[512];
  snprintf(err_path, sizeof err_path, "%s/pino_rt_child_%s.txt", tmp, name);
  char cmd[1536];
#ifdef _WIN32
  /* cmd.exe strips the outer pair of quotes, so wrap the whole command once more. */
  snprintf(cmd, sizeof cmd, "\"\"%s\" --child %s 2>\"%s\"\"", g_argv0, name, err_path);
#else
  snprintf(cmd, sizeof cmd, "\"%s\" --child %s 2>\"%s\"", g_argv0, name, err_path);
#endif
  int status = system(cmd);
  int code = status;
#ifndef _WIN32
  code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  err_text[0] = '\0';
  FILE* f = fopen(err_path, "rb");
  if (f != NULL) {
    size_t n = fread(err_text, 1, err_cap - 1, f);
    err_text[n] = '\0';
    fclose(f);
    remove(err_path);
  }
  return code;
}

static bool contains(const char* text, const char* needle) { return strstr(text, needle) != NULL; }

/* Runs a child that must panic with exit code 101 and print `message` and a location. */
static void expect_panic(const char* name, const char* message) {
  char err[4096];
  int code = run_child(name, err, sizeof err);
  if (code != 101 || !contains(err, message) || !contains(err, "thread 'main' panicked at '") ||
      !contains(err, "  at ")) {
    printf("child '%s' exit=%d stderr=<<%s>>\n", name, code, err);
  }
  CHECK(code == 101);
  CHECK(contains(err, "thread 'main' panicked at '"));
  CHECK(contains(err, message));
  CHECK(contains(err, "  at "));
  CHECK(contains(err, "test_runtime.c:"));
}

static void inner_fn(void) {
  PINO_FRAME_PUSH("inner");
  pino_panic_cstr_at("boom", PINO_HERE);
  PINO_FRAME_POP();
}

static void outer_fn(void) {
  PINO_FRAME_PUSH("outer");
  inner_fn();
  PINO_FRAME_POP();
}

/* Child entry points. Each one is expected to terminate the process. */
static int child_main(const char* name) {
  PinoLoc loc = PINO_HERE;
  if (strcmp(name, "exit") == 0) {
    fputs("before exit", stderr);
    pino_exit(42);
  }
  if (strcmp(name, "div_zero") == 0) {
    volatile int64_t z = 0;
    return (int)pino_floordiv_i64(5, z, loc);
  } else if (strcmp(name, "mod_zero") == 0) {
    volatile int64_t z = 0;
    return (int)pino_floormod_i64(5, z, loc);
  } else if (strcmp(name, "div_overflow") == 0) {
    volatile int64_t m = INT64_MIN;
    return (int)pino_floordiv_i64(m, -1, loc);
  } else if (strcmp(name, "mod_overflow") == 0) {
    volatile int64_t m = INT64_MIN;
    return (int)pino_floormod_i64(m, -1, loc);
  } else if (strcmp(name, "div_zero_f64") == 0) {
    volatile double z = 0.0;
    return (int)pino_div_f64(1.0, z, loc);
  } else if (strcmp(name, "substring") == 0) {
    pino_str_substring(LIT("hello"), 3, 5, loc);
  } else if (strcmp(name, "get_rune") == 0) {
    pino_str_get_rune(LIT("abc"), 3, loc);
  } else if (strcmp(name, "vec_index") == 0) {
    pino_panic_vec_index(5, 3, loc);
  } else if (strcmp(name, "map_key") == 0) {
    pino_panic_map_key(LIT("\"x\""), loc);
  } else if (strcmp(name, "alias") == 0) {
    pino_panic_aliased_mut("enemies", "duel", loc);
  } else if (strcmp(name, "alias_fn") == 0) {
    pino_panic_aliased_mut("enemies", NULL, loc);
  } else if (strcmp(name, "stale") == 0) {
    pino_panic_stale_handle("world", loc);
  } else if (strcmp(name, "regex_bad") == 0) {
    pino_regex_compile(LIT("["), loc);
  } else if (strcmp(name, "user_panic") == 0) {
    outer_fn();
#ifdef PINO_DEBUG_RC
  } else if (strcmp(name, "leak") == 0) {
    putenv("PINO_FAIL_ON_LEAK=1");
    void* p = PINO_ALLOC(pino_cur_alloc, 24, "intentionally leaked test block");
    (void)p;
    return 0; /* leaves through the normal exit path, so the atexit leak report runs */
  } else if (strcmp(name, "cycle_leak") == 0) {
    putenv("PINO_FAIL_ON_LEAK=1");
    PinoRcHeader* h = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 7, PINO_FLAG_CYCLE_CANDIDATE, "closure cell");
    (void)h;
    return 0;
  } else if (strcmp(name, "use_after_free") == 0) {
    PinoRcHeader* h = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 1, 0, "test object");
    if (pino_rc_dec(h)) {
      pino_dealloc(pino_cur_alloc, h, 16);
    }
    pino_rc_inc(h);
    return 0;
  } else if (strcmp(name, "double_release") == 0) {
    PinoRcHeader* h = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 1, 0, "test object");
    if (pino_rc_dec(h)) {
      pino_dealloc(pino_cur_alloc, h, 16);
    }
    pino_rc_dec(h);
    return 0;
  } else if (strcmp(name, "double_free") == 0) {
    void* p = PINO_ALLOC(pino_cur_alloc, 16, "test block");
    pino_dealloc(pino_cur_alloc, p, 16);
    pino_dealloc(pino_cur_alloc, p, 16);
    return 0;
#endif
#ifdef PINO_STATS
  } else if (strcmp(name, "stats_smoke") == 0) {
    void* blk = PINO_ALLOC(pino_cur_alloc, 32, "stats block");
    blk = PINO_REALLOC(pino_cur_alloc, blk, 32, 64, "stats block");
    pino_dealloc(pino_cur_alloc, blk, 64);
    /* Short string (<= 22 bytes) uses SSO: 0 allocs, 0 RC ops. */
    PinoString sso = pino_str_from_bytes("hi", 2);
    PinoString sso2 = pino_str_retain(sso);
    pino_str_release(sso2);
    pino_str_release(sso);
    /* Long string (> 22 bytes) uses heap PinoStrBuf: 1 alloc, 1 free, 1 rc_inc, 2 rc_dec. */
    PinoString s = pino_str_from_bytes("hello world from pino stats smoke!", 34);
    PinoString s2 = pino_str_retain(s);
    pino_str_release(s2);
    pino_str_release(s);
    return 0;
#endif
  }
  return 0; /* reaching this means the expected panic did not happen */
}

/* ------------------------------------------------------------------------- */
/* Tests                                                                      */
/* ------------------------------------------------------------------------- */

static void test_layout(void) {
  CHECK(sizeof(PinoRcHeader) == 8);
  CHECK(sizeof(PinoHandle) == 8);
  CHECK(sizeof(PinoClosure) == 16);
  CHECK(sizeof(PinoString) == 24);
  CHECK(sizeof(PinoLoc) >= 16);
}

typedef struct {
  PinoRcHeader hdr;
  int64_t payload;
} TestObj;

static int g_counting_allocs = 0;
static int g_counting_frees = 0;

static void* counting_alloc(void* ctx, size_t size) {
  (void)ctx;
  g_counting_allocs++;
  return pino_sys_alloc.alloc(NULL, size);
}
static void* counting_realloc(void* ctx, void* p, size_t o, size_t n) {
  (void)ctx;
  return pino_sys_alloc.realloc(NULL, p, o, n);
}
static void counting_dealloc(void* ctx, void* p, size_t size) {
  (void)ctx;
  g_counting_frees++;
  pino_sys_alloc.dealloc(NULL, p, size);
}

static void test_rc_and_allocator(void) {
  /* regular count */
  TestObj* o = (TestObj*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(TestObj), 5, 0, "TestObj");
  CHECK(o->hdr.rc == 1 && o->hdr.type_id == 5);
  pino_rc_inc(&o->hdr);
  CHECK(o->hdr.rc == 2);
  CHECK(!pino_rc_dec(&o->hdr));
  CHECK(o->hdr.rc == 1);
  CHECK(pino_rc_dec(&o->hdr));
  CHECK(o->hdr.rc == 0);
  pino_dealloc(pino_cur_alloc, o, sizeof(TestObj));

  /* immortal singleton: never changes, never reaches zero */
  static TestObj immortal = {PINO_RC_IMMORTAL_HDR, 0};
  pino_rc_inc(&immortal.hdr);
  CHECK(immortal.hdr.rc == PINO_RC_IMMORTAL);
  CHECK(!pino_rc_dec(&immortal.hdr));
  CHECK(immortal.hdr.rc == PINO_RC_IMMORTAL);

  /* arena object: rc == 0 means no counting at all */
  TestObj arena = {{PINO_RC_ARENA, PINO_FLAG_ARENA, 0}, 0};
  pino_rc_inc(&arena.hdr);
  CHECK(arena.hdr.rc == 0);
  CHECK(!pino_rc_dec(&arena.hdr));
  CHECK(arena.hdr.rc == 0);

  /* atomic (negative) count: -rc is the number of references */
  TestObj* a = (TestObj*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(TestObj), 6, PINO_FLAG_ATOMIC, "TestObj");
  a->hdr.rc = -1;
  pino_rc_inc(&a->hdr);
  CHECK(a->hdr.rc == -2);
  CHECK(!pino_rc_dec(&a->hdr));
  CHECK(a->hdr.rc == -1);
  CHECK(pino_rc_dec(&a->hdr));
  CHECK(a->hdr.rc == 0);
  pino_dealloc(pino_cur_alloc, a, sizeof(TestObj));

  /* a pluggable allocator is really used, and the statistics follow */
  static PinoAlloc counting = {counting_alloc, counting_realloc, counting_dealloc, NULL};
  uint64_t before_allocs = pino_stat_alloc_count;
  void* blk = PINO_ALLOC(&counting, 100, "counted block");
  CHECK(g_counting_allocs == 1);
  CHECK(pino_stat_alloc_count == before_allocs + 1);
  blk = PINO_REALLOC(&counting, blk, 100, 200, "counted block");
  pino_dealloc(&counting, blk, 200);
#ifndef PINO_DEBUG_RC
  CHECK(g_counting_frees >= 1); /* debug mode holds freed blocks in quarantine first */
#endif

  /* the runtime itself allocates through pino_cur_alloc (heap strings > 22B; short strings use SSO) */
  PinoAlloc* saved = pino_cur_alloc;
  int allocs_seen = g_counting_allocs;
  pino_cur_alloc = &counting;
  PinoString short_s = pino_str_from_bytes("through the plug", 16);
  CHECK(pino_str_is_inline(&short_s));
  CHECK(g_counting_allocs == allocs_seen);
  pino_str_release(short_s);
  PinoString s = pino_str_from_bytes("through the pluggable allocator!", 32);
  CHECK(!pino_str_is_inline(&s));
  CHECK(g_counting_allocs == allocs_seen + 1);
  pino_str_release(s);
  pino_cur_alloc = saved;
}

static void test_small_freelist(void) {
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif

  /* Exercise every small size class (16, 32, 48, 64, 96, 128) plus >128 fallback. */
  const size_t sizes[9] = {1u, 16u, 24u, 32u, 48u, 64u, 80u, 128u, 256u};
  for (int i = 0; i < 9; i++) {
    size_t sz = sizes[i];
    unsigned char* p1 = (unsigned char*)PINO_ALLOC(pino_cur_alloc, sz, "fl class test");
    CHECK(p1 != NULL);
    memset(p1, (int)(0xA0 + i), sz);
    pino_dealloc(pino_cur_alloc, p1, sz);

    unsigned char* p2 = (unsigned char*)PINO_ALLOC(pino_cur_alloc, sz, "fl class reuse");
    CHECK(p2 != NULL);
#if !defined(PINO_DEBUG_RC) && !defined(__SANITIZE_ADDRESS__)
    if (sz <= 128u) {
      CHECK(p2 == p1); /* LIFO free-list reuse */
    }
#endif
    memset(p2, (int)(0x50 + i), sz);
    pino_dealloc(pino_cur_alloc, p2, sz);
  }

  /* Slab exhaustion and refill (>256 concurrent 32-byte blocks). */
  enum { NSLOTS = 320 };
  uint64_t* blocks[NSLOTS];
  for (int i = 0; i < NSLOTS; i++) {
    blocks[i] = (uint64_t*)PINO_ALLOC(pino_cur_alloc, 32u, "fl slab refill");
    CHECK(blocks[i] != NULL);
    blocks[i][0] = (uint64_t)i * 0x10001ull + 7ull;
    blocks[i][3] = (uint64_t)(NSLOTS - i);
  }
  int intact = 1;
  for (int i = 0; i < NSLOTS; i++) {
    if (blocks[i][0] != (uint64_t)i * 0x10001ull + 7ull || blocks[i][3] != (uint64_t)(NSLOTS - i)) {
      intact = 0;
    }
  }
  CHECK(intact);
  for (int i = 0; i < NSLOTS; i++) {
    pino_dealloc(pino_cur_alloc, blocks[i], 32u);
  }

  /* Cross-class realloc: same class, small->small, small->large, large->large, large->small. */
  unsigned char* r = (unsigned char*)PINO_ALLOC(pino_cur_alloc, 12u, "fl realloc");
  for (int i = 0; i < 12; i++) r[i] = (unsigned char)(i + 1);
  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 12u, 16u, "fl realloc same");
  int ok = 1;
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 16u, 64u, "fl realloc grow small");
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  for (int i = 12; i < 64; i++) r[i] = (unsigned char)(i + 3);
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 64u, 256u, "fl realloc small->large");
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  for (int i = 12; i < 64; i++) {
    if (r[i] != (unsigned char)(i + 3)) ok = 0;
  }
  for (int i = 64; i < 256; i++) r[i] = (unsigned char)(i & 0xFF);
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 256u, 512u, "fl realloc large->large");
  for (int i = 64; i < 256; i++) {
    if (r[i] != (unsigned char)(i & 0xFF)) ok = 0;
  }
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 512u, 24u, "fl realloc large->small");
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  for (int i = 12; i < 24; i++) {
    if (r[i] != (unsigned char)(i + 3)) ok = 0;
  }
  CHECK(ok);
  pino_dealloc(pino_cur_alloc, r, 24u);

  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes == live_before);
#endif
}

#if defined(__SANITIZE_ADDRESS__)
#define TEST_PINO_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define TEST_PINO_HAS_ASAN 1
#endif
#endif

#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
extern size_t pino_fl_live_slab_count(void);
#endif

static void test_freelist_slab_reclaim(void) {
  enum { SPIKE_N = 10000, CLASS_COUNT = 6, MAX_IDLE_PER_CLASS = 2 };
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif
#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  size_t slabs_before = pino_fl_live_slab_count();
#endif

  uint64_t** ptrs = (uint64_t**)malloc((size_t)SPIKE_N * sizeof(uint64_t*));
  CHECK(ptrs != NULL);

  /* Allocate 10,000 32-byte objects (~40 slabs at 254 slots/slab). */
  for (int i = 0; i < SPIKE_N; i++) {
    ptrs[i] = (uint64_t*)PINO_ALLOC(pino_cur_alloc, 32u, "fl reclaim spike");
    CHECK(ptrs[i] != NULL);
    ptrs[i][0] = (uint64_t)i * 0x9E3779B97F4A7C15ull + 13ull;
    ptrs[i][3] = (uint64_t)(SPIKE_N - i);
  }

#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  size_t peak_slabs = pino_fl_live_slab_count();
  CHECK(peak_slabs >= slabs_before + 30u);
#endif

  /* Verify all 10,000 objects are intact (no slab header corruption or aliasing). */
  int intact = 1;
  for (int i = 0; i < SPIKE_N; i++) {
    if (ptrs[i][0] != (uint64_t)i * 0x9E3779B97F4A7C15ull + 13ull || ptrs[i][3] != (uint64_t)(SPIKE_N - i)) {
      intact = 0;
    }
  }
  CHECK(intact);

  /* Free every other object, re-allocate them to exercise partial-slab reuse, then verify. */
  for (int i = 1; i < SPIKE_N; i += 2) {
    pino_dealloc(pino_cur_alloc, ptrs[i], 32u);
    ptrs[i] = NULL;
  }
  for (int i = 1; i < SPIKE_N; i += 2) {
    ptrs[i] = (uint64_t*)PINO_ALLOC(pino_cur_alloc, 32u, "fl reclaim reuse");
    CHECK(ptrs[i] != NULL);
    ptrs[i][0] = (uint64_t)i * 0x9E3779B97F4A7C15ull + 99ull;
    ptrs[i][3] = (uint64_t)(SPIKE_N + i);
  }
  int reused_ok = 1;
  for (int i = 0; i < SPIKE_N; i++) {
    uint64_t expected0 = (i % 2 == 0) ? ((uint64_t)i * 0x9E3779B97F4A7C15ull + 13ull)
                                      : ((uint64_t)i * 0x9E3779B97F4A7C15ull + 99ull);
    uint64_t expected3 = (i % 2 == 0) ? (uint64_t)(SPIKE_N - i) : (uint64_t)(SPIKE_N + i);
    if (ptrs[i][0] != expected0 || ptrs[i][3] != expected3) {
      reused_ok = 0;
    }
  }
  CHECK(reused_ok);

  /* Free all 10,000 objects: excess empty slabs must be reclaimed back to the OS. */
  for (int i = 0; i < SPIKE_N; i++) {
    pino_dealloc(pino_cur_alloc, ptrs[i], 32u);
  }
  free(ptrs);

#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  size_t after_slabs = pino_fl_live_slab_count();
  CHECK(after_slabs < peak_slabs);
  CHECK(after_slabs <= (size_t)(CLASS_COUNT * MAX_IDLE_PER_CLASS));
  CHECK(after_slabs <= slabs_before + (size_t)MAX_IDLE_PER_CLASS);
#endif

  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes == live_before);
#endif
}

static void test_strings(void) {
  /* length in runes */
  CHECK(pino_str_rune_len(LIT("Hello")) == 5);
  CHECK(pino_str_rune_len(LIT("\xF0\x9F\x8C\xB2")) == 1); /* U+1F332 */
  CHECK(pino_str_rune_len(LIT("h\xC3\xA9llo\xF0\x9F\x8C\xB2")) == 6);
  CHECK(pino_str_rune_len(PINO_STR_EMPTY) == 0);

  /* rune indexing */
  PinoString mixed = LIT("a\xF0\x9F\x8C\xB2" "b");
  CHECK(pino_str_get_rune(mixed, 0, PINO_HERE) == 'a');
  CHECK(pino_str_get_rune(mixed, 1, PINO_HERE) == 0x1F332);
  CHECK(pino_str_get_rune(mixed, 2, PINO_HERE) == 'b');

  /* short concatenation uses inline SSO: 0 heap allocs, O(1) ASCII, NUL-terminated inline */
  uint64_t allocs_before = pino_stat_alloc_count;
  PinoString hw = pino_str_concat(LIT("hello "), LIT("world"));
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(hw, "hello world"));
  CHECK(pino_str_is_inline(&hw));
  CHECK(pino_str_is_ascii(&hw));
  CHECK(pino_str_data(&hw)[pino_str_len(&hw)] == '\0');

  /* long concatenation (> 22 bytes) uses heap buffer with ASCII flag */
  PinoString long_hw = pino_str_concat(LIT("hello world from "), LIT("a heap string buffer"));
  CHECK(str_is(long_hw, "hello world from a heap string buffer"));
  CHECK(!pino_str_is_inline(&long_hw));
  CHECK(long_hw.u.heap.owner != NULL && long_hw.u.heap.owner->hdr.rc == 1);
  CHECK((long_hw.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
  CHECK(pino_str_data(&long_hw)[pino_str_len(&long_hw)] == '\0');

  /* short slice (<= 22 bytes) from a heap string becomes inline SSO: 0 allocs, 0 RC ops on parent */
  allocs_before = pino_stat_alloc_count;
  PinoString short_sub = pino_str_substring(long_hw, 6, 5, PINO_HERE);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(short_sub, "world"));
  CHECK(pino_str_is_inline(&short_sub));
  CHECK(long_hw.u.heap.owner->hdr.rc == 1);
  pino_str_release(short_sub);

  /* long slice (> 22 bytes) from a heap string is zero-copy: 0 allocs, shared owner, rc + 1 */
  allocs_before = pino_stat_alloc_count;
  PinoString sub = pino_str_substring(long_hw, 6, 31, PINO_HERE);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(sub, "world from a heap string buffer"));
  CHECK(!pino_str_is_inline(&sub));
  CHECK(sub.u.heap.owner == long_hw.u.heap.owner);
  CHECK(long_hw.u.heap.owner->hdr.rc == 2);
  CHECK(pino_str_data(&sub) == pino_str_data(&long_hw) + 6);
  PinoString sub0 = pino_str_substring(long_hw, 0, 0, PINO_HERE);
  CHECK(pino_str_len(&sub0) == 0);
  CHECK(long_hw.u.heap.owner->hdr.rc == 2); /* empty slice returns PINO_STR_EMPTY, 0 RC ops */
  pino_str_release(sub0);
  pino_str_release(sub);
  CHECK(long_hw.u.heap.owner->hdr.rc == 1);

  /* substring of a string with multi-byte runes (both inline SSO and heap) */
  PinoString emoji = pino_str_concat(LIT("a\xF0\x9F\x8C\xB2" "b\xF0\x9F\x8C\xB2"), LIT("c"));
  CHECK(pino_str_rune_len(emoji) == 5);
  CHECK(pino_str_is_inline(&emoji));
  CHECK(!pino_str_is_ascii(&emoji));
  allocs_before = pino_stat_alloc_count;
  PinoString mid = pino_str_substring(emoji, 1, 3, PINO_HERE);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&mid));
  CHECK(str_is(mid, "\xF0\x9F\x8C\xB2" "b\xF0\x9F\x8C\xB2"));
  PinoString tail = pino_str_substring(emoji, 4, 1, PINO_HERE);
  CHECK(str_is(tail, "c"));
  CHECK(pino_str_is_inline(&tail) && pino_str_is_ascii(&tail));
  pino_str_release(tail);
  pino_str_release(mid);
  CHECK(pino_str_index_of(emoji, LIT("b")) == 2);
  CHECK(pino_str_last_index_of(emoji, LIT("\xF0\x9F\x8C\xB2")) == 3);
  pino_str_release(emoji);

  /* concat variants */
  PinoString parts[3] = {LIT("a"), PINO_STR_EMPTY, LIT("bc")};
  allocs_before = pino_stat_alloc_count;
  PinoString cn = pino_str_concat_n(parts, 3);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&cn) && str_is(cn, "abc"));
  pino_str_release(cn);
  allocs_before = pino_stat_alloc_count;
  PinoString only = pino_str_concat(PINO_STR_EMPTY, long_hw); /* one non-empty part: shared, no copy */
  CHECK(pino_stat_alloc_count == allocs_before && only.u.heap.owner == long_hw.u.heap.owner);
  pino_str_release(only);
  allocs_before = pino_stat_alloc_count;
  PinoString cr = pino_str_concat_rune(LIT("x"), 0x1F332);
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&cr));
  CHECK(str_is(cr, "x\xF0\x9F\x8C\xB2"));
  pino_str_release(cr);
  allocs_before = pino_stat_alloc_count;
  PinoString rc = pino_rune_concat_str(0xE9, LIT("t"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rc));
  CHECK(str_is(rc, "\xC3\xA9" "t"));
  pino_str_release(rc);

  /* to_owned / clone / to_cstring */
  PinoString own = pino_str_to_owned(long_hw);
  CHECK(pino_str_eq(own, long_hw) && !pino_str_is_inline(&own) && own.u.heap.owner != long_hw.u.heap.owner);
  pino_str_release(own);
  allocs_before = pino_stat_alloc_count;
  PinoString cl = pino_str_clone(LIT("lit"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&cl) && str_is(cl, "lit"));
  pino_str_release(cl);
  PinoString lit_c = pino_str_to_cstring(LIT("abc"));
  CHECK(!pino_str_is_inline(&lit_c) && lit_c.u.heap.owner == NULL && pino_str_data(&lit_c)[pino_str_len(&lit_c)] == '\0');
  allocs_before = pino_stat_alloc_count;
  PinoString sso_c = pino_str_to_cstring(hw);
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&sso_c) && strcmp(pino_str_data(&sso_c), "hello world") == 0);
  pino_str_release(sso_c);
  /* long slice (> 22 bytes) not ending at NUL copies on to_cstring */
  PinoString slice = pino_str_substring(long_hw, 0, 24, PINO_HERE); /* followed by 'r', not NUL */
  CHECK(!pino_str_is_inline(&slice));
  PinoString slice_c = pino_str_to_cstring(slice);
  CHECK(!pino_str_is_inline(&slice_c) && slice_c.u.heap.owner != slice.u.heap.owner &&
        strcmp(pino_str_data(&slice_c), "hello world from a heap ") == 0);
  pino_str_release(slice_c);
  pino_str_release(slice);

  /* case mapping (short -> inline SSO 0 allocs; long -> heap) */
  allocs_before = pino_stat_alloc_count;
  PinoString lo = pino_str_lower(LIT("ABC \xC3\x80\xC3\x89 \xCE\x91 \xD0\x96"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&lo));
  CHECK(str_is(lo, "abc \xC3\xA0\xC3\xA9 \xCE\xB1 \xD0\xB6"));
  pino_str_release(lo);
  allocs_before = pino_stat_alloc_count;
  PinoString up = pino_str_upper(LIT("abc \xC3\xA0\xC3\xA9"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&up));
  CHECK(str_is(up, "ABC \xC3\x80\xC3\x89"));
  pino_str_release(up);

  /* trim: short result -> inline SSO (0 allocs, 0 RC), long result -> zero-copy shared owner */
  PinoString padded = pino_str_concat(LIT("  \t padded text that exceeds twenty-two bytes \r\n"), LIT("."));
  allocs_before = pino_stat_alloc_count;
  PinoString cut = pino_str_substring(padded, 0, 48, PINO_HERE);
  PinoString t = pino_str_trim(cut);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(t, "padded text that exceeds twenty-two bytes"));
  CHECK(!pino_str_is_inline(&t) && t.u.heap.owner == padded.u.heap.owner);
  pino_str_release(t);
  pino_str_release(cut);
  PinoString short_trim = pino_str_trim(LIT("  \t hello \r\n"));
  CHECK(pino_str_is_inline(&short_trim) && str_is(short_trim, "hello"));
  pino_str_release(short_trim);
  PinoString ts = pino_str_trim_start(padded);
  CHECK(str_is(ts, "padded text that exceeds twenty-two bytes \r\n."));
  PinoString te = pino_str_trim_end(padded);
  CHECK(str_is(te, "  \t padded text that exceeds twenty-two bytes \r\n."));
  pino_str_release(te);
  pino_str_release(ts);
  pino_str_release(padded);

  /* searching */
  PinoString text = LIT("one two one");
  CHECK(pino_str_contains(text, LIT("two")) && !pino_str_contains(text, LIT("three")));
  CHECK(pino_str_contains(text, PINO_STR_EMPTY));
  CHECK(pino_str_starts_with(text, LIT("one")) && !pino_str_starts_with(text, LIT("two")));
  CHECK(pino_str_ends_with(text, LIT("one")) && !pino_str_ends_with(text, LIT("two")));
  CHECK(pino_str_index_of(text, LIT("one")) == 0);
  CHECK(pino_str_index_of(text, LIT("zzz")) == -1);
  CHECK(pino_str_last_index_of(text, LIT("one")) == 8);
  CHECK(pino_str_last_index_of(LIT("aaa"), LIT("aa")) == 1);
  CHECK(pino_str_last_index_of(text, LIT("zzz")) == -1);

  /* replace */
  allocs_before = pino_stat_alloc_count;
  PinoString rep = pino_str_replace(text, LIT("one"), LIT("1"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rep));
  CHECK(str_is(rep, "1 two 1"));
  pino_str_release(rep);
  PinoString none = pino_str_replace(long_hw, LIT("zzz"), LIT("y"));
  CHECK(!pino_str_is_inline(&none) && none.u.heap.owner == long_hw.u.heap.owner);
  pino_str_release(none);
  PinoString del = pino_str_replace(LIT("a-b-c"), LIT("-"), PINO_STR_EMPTY);
  CHECK(pino_str_is_inline(&del) && str_is(del, "abc"));
  pino_str_release(del);

  /* split: short parts are inline SSO (0 RC ops on parent), long parts share parent owner */
  PinoString csv = pino_str_concat(LIT("a,b,,"), LIT("this-segment-is-longer-than-22-bytes"));
  allocs_before = pino_stat_alloc_count;
  PinoVec_string* sp = pino_str_split(csv, LIT(","));
  CHECK(sp->len == 4);
  CHECK(pino_stat_alloc_count == allocs_before + 2); /* vector header + element array only */
  CHECK(str_is(sp->data[0], "a") && pino_str_is_inline(&sp->data[0]));
  CHECK(str_is(sp->data[1], "b") && pino_str_is_inline(&sp->data[1]));
  CHECK(pino_str_len(&sp->data[2]) == 0);
  CHECK(str_is(sp->data[3], "this-segment-is-longer-than-22-bytes") && !pino_str_is_inline(&sp->data[3]) &&
        sp->data[3].u.heap.owner == csv.u.heap.owner);
  CHECK(csv.u.heap.owner->hdr.rc == 2); /* only the long segment retains csv */
  pino_vec_string_release(sp);
  CHECK(csv.u.heap.owner->hdr.rc == 1);
  pino_str_release(csv);
  PinoVec_string* runes = pino_str_split(LIT("h\xC3\xA9y"), PINO_STR_EMPTY);
  CHECK(runes->len == 3 && str_is(runes->data[1], "\xC3\xA9") && pino_str_is_inline(&runes->data[1]));
  pino_vec_string_release(runes);
  PinoVec_string* nothing = pino_str_split(PINO_STR_EMPTY, LIT(","));
  CHECK(nothing->len == 0 && nothing->hdr.rc == PINO_RC_IMMORTAL);
  pino_vec_string_release(nothing);

  /* equality, ordering, hash */
  PinoString abc_copy = pino_str_to_owned(LIT("abc"));
  CHECK(pino_str_eq(LIT("abc"), abc_copy));
  pino_str_release(abc_copy);
  CHECK(!pino_str_eq(LIT("abc"), LIT("abd")));
  CHECK(pino_str_cmp(LIT("a"), LIT("b")) == -1);
  CHECK(pino_str_cmp(LIT("b"), LIT("a")) == 1);
  CHECK(pino_str_cmp(LIT("ab"), LIT("ab")) == 0);
  CHECK(pino_str_cmp(LIT("ab"), LIT("abc")) == -1);
  CHECK(pino_str_cmp(LIT("\xF0\x9F\x8C\xB2"), LIT("z")) == 1); /* code point order */
  CHECK(pino_str_hash(PINO_STR_EMPTY) == pino_str_hash(LIT("")));
  CHECK(pino_str_hash(LIT("a")) == pino_str_hash(pino_str_from_bytes("a", 1)));
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(LIT("b")));
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(PINO_STR_EMPTY));

  pino_str_release(long_hw);
  pino_str_release(hw);
}

static void test_string_append_owned(void) {
  /* 1. Empty left / empty right */
  PinoString e1 = pino_str_append_owned(PINO_STR_EMPTY, LIT("abc"));
  CHECK(str_is(e1, "abc") && !pino_str_is_inline(&e1) && e1.u.heap.owner == NULL);
  PinoString e2 = pino_str_append_owned(e1, PINO_STR_EMPTY);
  CHECK(str_is(e2, "abc") && !pino_str_is_inline(&e2) && e2.u.heap.owner == NULL);

  /* 2. Short append stays inline SSO (0 heap allocs), then promotes cleanly at > 22 bytes */
  uint64_t allocs_before = pino_stat_alloc_count;
  PinoString s = pino_str_append_owned(LIT("hi"), LIT("!"));
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(s, "hi!") && pino_str_is_inline(&s) && pino_str_is_ascii(&s));
  CHECK(pino_str_data(&s)[pino_str_len(&s)] == '\0');

  PinoString s_alias = pino_str_retain(s);
  s = pino_str_append_owned(s, LIT(" world"));
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(s, "hi! world") && pino_str_is_inline(&s) && pino_str_is_ascii(&s));
  CHECK(str_is(s_alias, "hi!")); /* value copy unaffected by inline append */
  pino_str_release(s_alias);

  /* 3. Promote inline (9B) + 16B = 25B -> heap PinoStrBuf with headroom, then extend in place */
  s = pino_str_append_owned(s, LIT("0123456789abcdef"));
  CHECK(str_is(s, "hi! world0123456789abcdef"));
  CHECK(!pino_str_is_inline(&s) && s.u.heap.owner != NULL && s.u.heap.owner->hdr.rc == 1);
  CHECK(s.u.heap.owner->used == 25 && pino_str_data(&s)[pino_str_len(&s)] == '\0');
  CHECK((s.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);

  PinoStrBuf* orig_owner = s.u.heap.owner;
  allocs_before = pino_stat_alloc_count;
  s = pino_str_append_owned(s, LIT("_fit"));
  CHECK(s.u.heap.owner == orig_owner && pino_stat_alloc_count == allocs_before);
  CHECK(str_is(s, "hi! world0123456789abcdef_fit"));

  /* 3b. Geometric growth >= 2x when heap capacity is exceeded */
  int64_t cap_before = s.u.heap.owner->cap;
  s = pino_str_append_owned(s, LIT("_0123456789abcdef0123456789abcdef"));
  CHECK(s.u.heap.owner->hdr.rc == 1 && s.u.heap.owner->cap >= cap_before * 2);
  CHECK(s.u.heap.owner->used == pino_str_len(&s) && pino_str_data(&s)[pino_str_len(&s)] == '\0');

  /* 4. Shared heap buffer (rc == 2) copies and leaves the other holder unchanged */
  PinoString saved = pino_str_retain(s);
  CHECK(s.u.heap.owner->hdr.rc == 2);
  PinoStrBuf* shared_owner = s.u.heap.owner;
  s = pino_str_append_owned(s, LIT("_next"));
  CHECK(s.u.heap.owner != shared_owner);
  CHECK(shared_owner->hdr.rc == 1 && saved.u.heap.owner == shared_owner);
  CHECK(str_is(saved, "hi! world0123456789abcdef_fit_0123456789abcdef0123456789abcdef"));
  CHECK(str_is(s, "hi! world0123456789abcdef_fit_0123456789abcdef0123456789abcdef_next"));
  pino_str_release(saved);

  /* 5. Self-append (a and b share owner, rc == 2) copies cleanly */
  PinoString dup_b = pino_str_retain(s);
  int64_t len_before = pino_str_len(&s);
  s = pino_str_append_owned(s, dup_b);
  pino_str_release(dup_b);
  CHECK(pino_str_len(&s) == len_before * 2);
  CHECK(s.u.heap.owner->hdr.rc == 1);

  /* 6. Non-ASCII append clears PINO_FLAG_ASCII so rune_len and indexing stay exact */
  CHECK((s.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
  s = pino_str_append_owned(s, LIT("\xF0\x9F\x8C\xB2"));
  CHECK((s.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) == 0);
  CHECK(pino_str_rune_len(s) == len_before * 2 + 1);
  CHECK(pino_str_get_rune(s, len_before * 2, PINO_HERE) == 0x1F332);
  pino_str_release(s);

  /* 7. Long slice ending BEFORE used copies even when rc == 1 */
  PinoString full = pino_str_concat(LIT("hello world from a long "), LIT("heap buffer tail"));
  PinoString head = pino_str_substring(full, 0, 24, PINO_HERE);
  pino_str_release(full);
  CHECK(!pino_str_is_inline(&head) && head.u.heap.owner->hdr.rc == 1 && head.u.heap.owner->used == 40);
  PinoStrBuf* head_owner = head.u.heap.owner;
  head = pino_str_append_owned(head, LIT("!"));
  CHECK(head.u.heap.owner != head_owner);
  CHECK(str_is(head, "hello world from a long !"));
  pino_str_release(head);

  /* 8. Long slice ending AT used with rc == 1 extends in place (including across realloc) */
  PinoString full2 = pino_str_append_owned(LIT("prefix: "), LIT("hello world from a long tail!!"));
  PinoString tail = pino_str_substring(full2, 8, 30, PINO_HERE);
  pino_str_release(full2);
  CHECK(!pino_str_is_inline(&tail) && tail.u.heap.owner->hdr.rc == 1 && tail.u.heap.owner->used == 38);
  PinoStrBuf* tail_owner = tail.u.heap.owner;
  tail = pino_str_append_owned(tail, LIT("!"));
  CHECK(tail.u.heap.owner == tail_owner);
  CHECK(str_is(tail, "hello world from a long tail!!!") && pino_str_data(&tail)[pino_str_len(&tail)] == '\0');
  tail = pino_str_append_owned(tail, LIT("_0123456789012345678901234567890123456789"));
  CHECK(str_is(tail, "hello world from a long tail!!!_0123456789012345678901234567890123456789"));
  CHECK(pino_str_data(&tail)[pino_str_len(&tail)] == '\0' && tail.u.heap.owner->hdr.rc == 1);
  pino_str_release(tail);
}

static const PinoString g_sso_static_init = PINO_STR_STATIC_INIT("static-init-ok", 14);

static void test_sso(void) {
  /* 1. Compile-time static initializer and PINO_STR_STATIC / PINO_STR_LIT / PINO_STR_EMPTY */
  CHECK(!pino_str_is_inline(&g_sso_static_init));
  CHECK(pino_str_len(&g_sso_static_init) == 14);
  CHECK(str_is(g_sso_static_init, "static-init-ok"));
  CHECK(pino_str_len_val(PINO_STR_LIT("rvalue-len")) == 10);
  CHECK(pino_str_len_val(PINO_STR_EMPTY) == 0);

  /* 2. {0} zero-initialized PinoString invariant: valid empty string, non-NULL "" */
  PinoString z = {0};
  uint64_t allocs_before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t inc_before = pino_stat_rc_inc_count;
  uint64_t dec_before = pino_stat_rc_dec_count;
#endif
  CHECK(!pino_str_is_inline(&z));
  CHECK(pino_str_len(&z) == 0);
  CHECK(pino_str_len_val(z) == 0);
  CHECK(pino_str_data(&z) != NULL);
  CHECK(pino_str_data(&z)[0] == '\0');
  CHECK(pino_str_is_ascii(&z));
  CHECK(pino_str_rune_len(z) == 0);
  CHECK(pino_str_first_rune(z) == 0);
  CHECK(pino_str_eq(z, PINO_STR_EMPTY));
  CHECK(pino_str_cmp(z, PINO_STR_EMPTY) == 0);
  CHECK(pino_str_hash(z) == pino_str_hash(PINO_STR_EMPTY));
  PinoString zc = pino_str_to_cstring(z);
  CHECK(pino_str_data(&zc) != NULL && pino_str_data(&zc)[0] == '\0');
  PinoString zr = pino_str_retain(z);
  pino_str_release(zr);
  pino_str_release(zc);
  CHECK(pino_stat_alloc_count == allocs_before);
#ifdef PINO_STATS
  CHECK(pino_stat_rc_inc_count == inc_before);
  CHECK(pino_stat_rc_dec_count == dec_before);
#endif

  /* 3. Boundary lengths: 0, 1, 21, 22 (inline SSO) and 23, 24, 100 (heap) for ASCII */
  const int lengths[] = {0, 1, 21, 22, 23, 24, 100};
  char buf[128];
  for (size_t li = 0; li < sizeof(lengths) / sizeof(lengths[0]); li++) {
    int n = lengths[li];
    for (int i = 0; i < n; i++) {
      buf[i] = (char)('a' + (i % 26));
    }
    buf[n] = '\0';

    uint64_t a0 = pino_stat_alloc_count;
#ifdef PINO_STATS
    uint64_t ri0 = pino_stat_rc_inc_count;
    uint64_t rd0 = pino_stat_rc_dec_count;
#endif
    PinoString s = pino_str_from_bytes(buf, n);
    CHECK(pino_str_len(&s) == n);
    CHECK(pino_str_rune_len(s) == n);
    CHECK(pino_str_is_ascii(&s));
    CHECK(pino_str_data(&s)[n] == '\0');
    CHECK(n == 0 || memcmp(pino_str_data(&s), buf, (size_t)n) == 0);
    PinoString cpy = pino_str_retain(s);
    CHECK(pino_str_eq(s, cpy));
    CHECK(pino_str_hash(s) == pino_str_hash(cpy));
    PinoString cs = pino_str_to_cstring(s);
    CHECK(strcmp(pino_str_data(&cs), buf) == 0);
    pino_str_release(cs);
    pino_str_release(cpy);
    pino_str_release(s);

    if (n == 0) {
      CHECK(!pino_str_is_inline(&s));
      CHECK(pino_stat_alloc_count == a0);
#ifdef PINO_STATS
      CHECK(pino_stat_rc_inc_count == ri0 && pino_stat_rc_dec_count == rd0);
#endif
    } else if (n <= (int)PINO_STR_INLINE_MAX) {
      CHECK(pino_str_is_inline(&s));
      CHECK(pino_stat_alloc_count == a0);
#ifdef PINO_STATS
      CHECK(pino_stat_rc_inc_count == ri0 && pino_stat_rc_dec_count == rd0);
#endif
    } else {
      CHECK(!pino_str_is_inline(&s));
      CHECK(pino_stat_alloc_count == a0 + 1);
#ifdef PINO_STATS
      CHECK(pino_stat_rc_inc_count == ri0 + 2 && pino_stat_rc_dec_count == rd0 + 3);
#endif
    }
  }

  /* 4. Multi-byte UTF-8 boundary: 21B, 22B (inline, non-ASCII), 23B, 24B (heap, non-ASCII) */
  /* 5 x 4-byte emoji (20B) + 1B = 21B; + 2B 'é' = 22B; + 3B '€' = 23B; + 4B emoji = 24B */
  const char* u21 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2" "a";
  const char* u22 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xC3\xA9";
  const char* u23 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xE2\x82\xAC";
  const char* u24 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2";

  allocs_before = pino_stat_alloc_count;
  PinoString su21 = pino_str_from_bytes(u21, 21);
  PinoString su22 = pino_str_from_bytes(u22, 22);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&su21) && !pino_str_is_ascii(&su21) && pino_str_rune_len(su21) == 6);
  CHECK(pino_str_get_rune(su21, 5, PINO_HERE) == 'a');
  CHECK(pino_str_is_inline(&su22) && !pino_str_is_ascii(&su22) && pino_str_rune_len(su22) == 6);
  CHECK(pino_str_get_rune(su22, 5, PINO_HERE) == 0xE9);
  pino_str_release(su21);
  pino_str_release(su22);

  PinoString su23 = pino_str_from_bytes(u23, 23);
  PinoString su24 = pino_str_from_bytes(u24, 24);
  CHECK(!pino_str_is_inline(&su23) && !pino_str_is_ascii(&su23) && pino_str_rune_len(su23) == 6);
  CHECK(pino_str_get_rune(su23, 5, PINO_HERE) == 0x20AC);
  CHECK(!pino_str_is_inline(&su24) && !pino_str_is_ascii(&su24) && pino_str_rune_len(su24) == 6);
  CHECK(pino_str_get_rune(su24, 5, PINO_HERE) == 0x1F332);
  pino_str_release(su23);
  pino_str_release(su24);

  /* 5. Step-by-step append across 0..22 (0 allocs) -> 23 (promotion) -> 40 with alias snapshot */
  allocs_before = pino_stat_alloc_count;
  PinoString grow = PINO_STR_EMPTY;
  for (int i = 0; i < 22; i++) {
    char ch = (char)('0' + (i % 10));
    PinoString piece = pino_str_make_inline(&ch, 1);
    grow = pino_str_append_owned(grow, piece);
    CHECK(pino_str_is_inline(&grow) && pino_str_len(&grow) == i + 1);
  }
  CHECK(pino_stat_alloc_count == allocs_before);
  PinoString snap22 = pino_str_retain(grow);
  grow = pino_str_append_owned(grow, LIT("X"));
  CHECK(!pino_str_is_inline(&grow) && pino_str_len(&grow) == 23);
  CHECK(pino_stat_alloc_count == allocs_before + 1);
  CHECK(pino_str_is_inline(&snap22) && pino_str_len(&snap22) == 22);
  CHECK(str_is(snap22, "0123456789012345678901"));
  CHECK(str_is(grow, "0123456789012345678901X"));
  pino_str_release(snap22);
  pino_str_release(grow);

  /* 6. i64_to_str and rune_to_str are ALWAYS inline SSO (0 heap allocs, 0 RC ops) */
  allocs_before = pino_stat_alloc_count;
  PinoString imin = pino_i64_to_str(INT64_MIN);
  PinoString imax = pino_i64_to_str(INT64_MAX);
  PinoString r4 = pino_rune_to_str(0x1F332);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&imin) && pino_str_is_ascii(&imin) && str_is(imin, "-9223372036854775808"));
  CHECK(pino_str_is_inline(&imax) && pino_str_is_ascii(&imax) && str_is(imax, "9223372036854775807"));
  CHECK(pino_str_is_inline(&r4) && !pino_str_is_ascii(&r4) && str_is(r4, "\xF0\x9F\x8C\xB2"));
  pino_str_release(imin);
  pino_str_release(imax);
  pino_str_release(r4);
}

static int popcount64(uint64_t x) {
  int c = 0;
  while (x != 0) {
    x &= x - 1u;
    c++;
  }
  return c;
}

static void test_string_hash(void) {
  /* 1. Determinism and empty-string representation parity ({0}, PINO_STR_EMPTY, inline empty, heap empty). */
  PinoString z = {0};
  PinoString inl0 = pino_str_make_inline("", 0);
  PinoString inl0_ascii = pino_str_make_inline_ascii("", 0);
  PinoStrBuf* hbuf0 = pino_strbuf_alloc(0);
  PinoString heap0 = pino_strbuf_seal(hbuf0, 0);
  uint64_t empty_h = pino_str_hash(PINO_STR_EMPTY);
  CHECK(pino_str_hash(z) == empty_h);
  CHECK(pino_str_hash(inl0) == empty_h);
  CHECK(pino_str_hash(inl0_ascii) == empty_h);
  CHECK(pino_str_hash(heap0) == empty_h);
  CHECK(pino_str_eq(z, inl0) && pino_str_eq(inl0, heap0));
  pino_str_release(heap0);

  /* 2. Exact SSO-vs-heap-vs-literal hash & equality parity across 1..64 bytes (ASCII and non-ASCII). */
  char buf[80];
  for (int pass = 0; pass < 2; pass++) {
    for (int len = 1; len <= 64; len++) {
      for (int i = 0; i < len; i++) {
        buf[i] = pass == 0 ? (char)('a' + ((i * 7 + len) % 26)) : (char)(0x80u + ((unsigned)(i * 13 + len) & 0x7Fu));
      }
      buf[len] = '\0';

      PinoString lit = pino_str_make_heap(NULL, buf, len);
      PinoStrBuf* hb = pino_strbuf_alloc(len);
      memcpy(hb->data, buf, (size_t)len);
      PinoString heap_s = pino_strbuf_seal(hb, len);
      PinoString from_b = pino_str_from_bytes(buf, len);

      uint64_t h_lit = pino_str_hash(lit);
      uint64_t h_heap = pino_str_hash(heap_s);
      uint64_t h_from = pino_str_hash(from_b);
      CHECK(h_lit == h_heap);
      CHECK(h_lit == h_from);
      CHECK(pino_str_eq(lit, heap_s));
      CHECK(pino_str_eq(lit, from_b));
      CHECK(pino_str_eq(heap_s, from_b));

      if ((uint64_t)len <= PINO_STR_INLINE_MAX) {
        CHECK(pino_str_is_inline(&from_b));
        PinoString inl_s = pass == 0 ? pino_str_make_inline_ascii(buf, (size_t)len)
                                     : pino_str_make_inline(buf, (size_t)len);
        CHECK(pino_str_hash(inl_s) == h_heap);
        CHECK(pino_str_hash(inl_s) == h_lit);
        CHECK(pino_str_eq(inl_s, heap_s));
        CHECK(pino_str_eq(inl_s, lit));
        CHECK(pino_str_eq(inl_s, from_b));
      }
      pino_str_release(from_b);
      pino_str_release(heap_s);
    }
  }

  /* 3. Length sensitivity on repeated/NUL bytes ("", "\0", "\0\0", ..., "a", "aa", "aaa"). */
  char zeros[16];
  memset(zeros, 0, sizeof zeros);
  uint64_t zero_hashes[10];
  for (int len = 0; len < 10; len++) {
    PinoString zs = pino_str_make_heap(NULL, zeros, len);
    zero_hashes[len] = pino_str_hash(zs);
    for (int prev = 0; prev < len; prev++) {
      CHECK(zero_hashes[len] != zero_hashes[prev]);
    }
  }
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(LIT("aa")));
  CHECK(pino_str_hash(LIT("aa")) != pino_str_hash(LIT("aaa")));
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(LIT("aaa")));

  /* 4. Avalanche sanity across 1..64 bytes: 1-bit flips flip ~32 bits on average. */
  const int av_lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 12, 15, 16, 17, 22, 23, 24, 25, 31, 32, 48, 64};
  int total_flips = 0;
  int total_bits_changed = 0;
  int min_bits = 64;
  for (size_t li = 0; li < sizeof(av_lens) / sizeof(av_lens[0]); li++) {
    int len = av_lens[li];
    for (int i = 0; i < len; i++) {
      buf[i] = (char)('!' + ((i * 11 + len * 3) % 90));
    }
    PinoString base = pino_str_from_bytes(buf, len);
    uint64_t h_base = pino_str_hash(base);
    int positions[3] = {0, len / 2, len - 1};
    for (int pi = 0; pi < 3; pi++) {
      int pos = positions[pi];
      for (int bit = 0; bit < 8; bit++) {
        buf[pos] ^= (char)(1u << bit);
        PinoString mut_s = pino_str_from_bytes(buf, len);
        uint64_t h_mut = pino_str_hash(mut_s);
        pino_str_release(mut_s);
        buf[pos] ^= (char)(1u << bit);
        int diff = popcount64(h_base ^ h_mut);
        if (diff < min_bits) min_bits = diff;
        total_bits_changed += diff;
        total_flips++;
      }
    }
    pino_str_release(base);
  }
  CHECK(min_bits >= 12);
  CHECK(total_bits_changed * 10 >= total_flips * 280); /* avg >= 28.0 bits */
  CHECK(total_bits_changed * 10 <= total_flips * 360); /* avg <= 36.0 bits */

  /* 5. Collision & low-bit bucket distribution sanity on 2,000 word-count-style ASCII keys. */
  enum { NWORDS = 2000, NBUCKETS = 4096 };
  uint64_t* hashes = (uint64_t*)malloc((size_t)NWORDS * sizeof(uint64_t));
  unsigned char* seen = (unsigned char*)calloc((size_t)NBUCKETS, 1u);
  CHECK(hashes != NULL && seen != NULL);
  int distinct_buckets = 0;
  for (int i = 0; i < NWORDS; i++) {
    char wbuf[16];
    int n = snprintf(wbuf, sizeof wbuf, "word%04d", i);
    PinoString ws = pino_str_from_bytes(wbuf, n);
    uint64_t h = pino_str_hash(ws);
    pino_str_release(ws);
    hashes[i] = h;
    size_t b = (size_t)(h & (uint64_t)(NBUCKETS - 1));
    if (!seen[b]) {
      seen[b] = 1;
      distinct_buckets++;
    }
  }
  int exact_collisions = 0;
  for (int i = 0; i < NWORDS; i++) {
    for (int j = i + 1; j < NWORDS; j++) {
      if (hashes[i] == hashes[j]) exact_collisions++;
    }
  }
  CHECK(exact_collisions == 0);
  CHECK(distinct_buckets >= 1450); /* ideal random expectation for 2000 in 4096 is ~1582 */
  free(seen);
  free(hashes);
}

static void test_formatting(void) {
  PinoString s;
  s = pino_i64_to_str(0);
  CHECK(str_is(s, "0"));
  pino_str_release(s);
  s = pino_i64_to_str(-42);
  CHECK(str_is(s, "-42"));
  pino_str_release(s);
  s = pino_i64_to_str(INT64_MIN);
  CHECK(str_is(s, "-9223372036854775808"));
  pino_str_release(s);
  s = pino_i64_to_str(INT64_MAX);
  CHECK(str_is(s, "9223372036854775807"));
  pino_str_release(s);

  s = pino_f64_to_str(1.0);
  CHECK(str_is(s, "1.0"));
  pino_str_release(s);
  s = pino_f64_to_str(42.0);
  CHECK(str_is(s, "42.0"));
  pino_str_release(s);
  s = pino_f64_to_str(-3.0);
  CHECK(str_is(s, "-3.0"));
  pino_str_release(s);
  s = pino_f64_to_str(3.14159);
  CHECK(str_is(s, "3.14159"));
  pino_str_release(s);
  s = pino_f64_to_str(0.1);
  CHECK(str_is(s, "0.1"));
  pino_str_release(s);
  s = pino_f64_to_str(-0.005);
  CHECK(str_is(s, "-0.005"));
  pino_str_release(s);
  s = pino_f64_to_str(1e20);
  CHECK(str_is(s, "1E+20"));
  pino_str_release(s);
  s = pino_f64_to_str(1e17);
  CHECK(str_is(s, "1E+17"));
  pino_str_release(s);
  s = pino_f64_to_str(1e16);
  CHECK(str_is(s, "10000000000000000.0"));
  pino_str_release(s);
  s = pino_f64_to_str(1e15);
  CHECK(str_is(s, "1000000000000000.0"));
  pino_str_release(s);
  s = pino_f64_to_str(1e14);
  CHECK(str_is(s, "100000000000000.0"));
  pino_str_release(s);
  s = pino_f64_to_str(123456789012345680.0);
  CHECK(str_is(s, "1.2345678901234568E+17"));
  pino_str_release(s);
  s = pino_f64_to_str(0.0001);
  CHECK(str_is(s, "0.0001"));
  pino_str_release(s);
  s = pino_f64_to_str(0.00001);
  CHECK(str_is(s, "1E-05"));
  pino_str_release(s);
  s = pino_f64_to_str(1.5e-7);
  CHECK(str_is(s, "1.5E-07"));
  pino_str_release(s);
  s = pino_f64_to_str(0.1 + 0.2);
  CHECK(str_is(s, "0.30000000000000004"));
  pino_str_release(s);
  s = pino_f64_to_str(-0.0);
  CHECK(str_is(s, "-0.0"));
  pino_str_release(s);
  s = pino_f64_to_str(3.0);
  CHECK(str_is(s, "3.0"));
  pino_str_release(s);
  s = pino_f64_to_str(2.5);
  CHECK(str_is(s, "2.5"));
  pino_str_release(s);

  uint64_t allocs = pino_stat_alloc_count;
  CHECK(str_is(pino_bool_to_str(true), "true"));
  CHECK(str_is(pino_bool_to_str(false), "false"));
  CHECK(pino_stat_alloc_count == allocs); /* static literals */

  s = pino_rune_to_str(0x1F332);
  CHECK(str_is(s, "\xF0\x9F\x8C\xB2"));
  pino_str_release(s);
  s = pino_rune_to_str('x');
  CHECK(str_is(s, "x"));
  pino_str_release(s);

  PinoHandle h = {3, 7};
  s = pino_handle_to_str(h);
  CHECK(str_is(s, "Handle(3, 7)"));
  pino_str_release(s);

  int64_t iv = 0;
  CHECK(pino_parse_int(LIT("42"), &iv) && iv == 42);
  CHECK(pino_parse_int(LIT("  -7 "), &iv) && iv == -7);
  CHECK(pino_parse_int(LIT("9223372036854775807"), &iv) && iv == INT64_MAX);
  CHECK(!pino_parse_int(LIT("9223372036854775808"), &iv));
  CHECK(!pino_parse_int(LIT("abc"), &iv));
  CHECK(!pino_parse_int(LIT("12abc"), &iv));
  CHECK(!pino_parse_int(LIT("1.5"), &iv));
  CHECK(!pino_parse_int(PINO_STR_EMPTY, &iv));
  double fv = 0.0;
  CHECK(pino_parse_float(LIT("3.5"), &fv) && fv == 3.5);
  CHECK(pino_parse_float(LIT("1e3"), &fv) && fv == 1000.0);
  CHECK(pino_parse_float(LIT(" -0.25 "), &fv) && fv == -0.25);
  CHECK(!pino_parse_float(LIT("abc"), &fv));
  CHECK(!pino_parse_float(LIT("1.5x"), &fv));
  CHECK(!pino_parse_float(LIT("inf"), &fv));
  CHECK(!pino_parse_float(PINO_STR_EMPTY, &fv));

  CHECK(pino_str_first_rune(LIT("\xF0\x9F\x8C\xB2yz")) == 0x1F332);
  CHECK(pino_str_first_rune(LIT("A")) == 'A');
}

static void test_regex(void) {
  PinoRegex* r = pino_regex_compile(LIT("[0-9]+"), PINO_HERE);
  CHECK(r->hdr.rc == 1);
  PinoString pat = pino_regex_pattern(r);
  CHECK(str_is(pat, "[0-9]+"));
  pino_str_release(pat);

  PinoString text = pino_str_concat(LIT("a1b22c"), LIT("333"));
  CHECK(pino_regex_has_match(r, text));
  CHECK(!pino_regex_has_match(r, LIT("abc")));

  PinoString found = pino_regex_find(r, text);
  CHECK(str_is(found, "1") && pino_str_is_inline(&found));
  pino_str_release(found);
  PinoString none = pino_regex_find(r, LIT("abc"));
  CHECK(pino_str_len(&none) == 0);

  PinoString pre = pino_regex_match_prefix(r, LIT("123abc"));
  CHECK(str_is(pre, "123") && pino_str_is_inline(&pre));
  pino_str_release(pre);
  PinoString nopre = pino_regex_match_prefix(r, LIT("abc123"));
  CHECK(pino_str_len(&nopre) == 0);

  /* long regex match (> 22 bytes) shares parent heap owner zero-copy */
  PinoString long_digits = pino_str_concat(LIT("x"), LIT("1234567890123456789012345y"));
  PinoString long_match = pino_regex_find(r, long_digits);
  CHECK(str_is(long_match, "1234567890123456789012345"));
  CHECK(!pino_str_is_inline(&long_match) && long_match.u.heap.owner == long_digits.u.heap.owner);
  pino_str_release(long_match);
  pino_str_release(long_digits);

  PinoVec_string* all = pino_regex_find_all(r, text);
  CHECK(all->len == 3 && str_is(all->data[0], "1") && str_is(all->data[1], "22") && str_is(all->data[2], "333"));
  pino_vec_string_release(all);
  PinoVec_string* none_all = pino_regex_find_all(r, LIT("abc"));
  CHECK(none_all->len == 0);
  pino_vec_string_release(none_all);

  PinoString rep = pino_regex_replace(r, text, LIT("#"));
  CHECK(str_is(rep, "a#b#c#"));
  pino_str_release(rep);
  PinoString same = pino_regex_replace(r, LIT("abc"), LIT("#"));
  CHECK(str_is(same, "abc"));
  pino_str_release(same);

  pino_str_release(text);
  pino_regex_release(r);

  PinoRegex* anchored = pino_regex_compile(LIT("^ab"), PINO_HERE);
  CHECK(pino_regex_has_match(anchored, LIT("abc")));
  CHECK(!pino_regex_has_match(anchored, LIT("cab")));
  pino_regex_release(anchored);

  PinoRegex* fold = pino_regex_compile(LIT("(?i)\xC3\xB1" "and\xC3\xBA"), PINO_HERE);
  CHECK(pino_regex_has_match(fold, LIT("\xC3\x91" "AND\xC3\x9A")));
  pino_regex_release(fold);

  PinoRegex* empty_rep = pino_regex_compile(LIT("a*"), PINO_HERE);
  PinoString rep_empty = pino_regex_replace(empty_rep, LIT("baaac"), LIT("-"));
  CHECK(str_is(rep_empty, "-b-c-"));
  pino_str_release(rep_empty);
  pino_regex_release(empty_rep);
}

static void test_math(void) {
  PinoLoc loc = PINO_HERE;
  CHECK(pino_floordiv_i64(7, 2, loc) == 3);
  CHECK(pino_floordiv_i64(-7, 2, loc) == -4);
  CHECK(pino_floordiv_i64(7, -2, loc) == -4);
  CHECK(pino_floordiv_i64(-7, -2, loc) == 3);
  CHECK(pino_floordiv_i64(6, 3, loc) == 2);
  CHECK(pino_floordiv_i64(-6, 3, loc) == -2);
  CHECK(pino_floordiv_i64(INT64_MIN, 1, loc) == INT64_MIN);
  CHECK(pino_floordiv_i64(5, -1, loc) == -5);
  CHECK(pino_floormod_i64(7, 3, loc) == 1);
  CHECK(pino_floormod_i64(-7, 3, loc) == 2);
  CHECK(pino_floormod_i64(7, -3, loc) == -2);
  CHECK(pino_floormod_i64(-7, -3, loc) == -1);
  CHECK(pino_floormod_i64(INT64_MIN, 2, loc) == 0);
  CHECK(pino_floormod_i64(5, -1, loc) == 0);
  CHECK(pino_div_f64(1.0, 4.0, loc) == 0.25);
  CHECK(pino_floordiv_f64(7.0, 2.0, loc) == 3.0);
  CHECK(pino_floordiv_f64(-7.0, 2.0, loc) == -4.0);
  CHECK(pino_floormod_f64(-7.0, 3.0, loc) == 2.0);
  CHECK(pino_floormod_f64(7.5, -2.0, loc) == -0.5);
}

static void test_system(void) {
  double t = pino_time();
  CHECK(t > 1700000000000.0);
  CHECK(t < 4000000000000.0);

  /* D-194: verify all 53 bits and mixed integer draws, including rejection. */
  pino_rand_seed(42);
  CHECK(pino_rand_float() * 9007199254740992.0 == 755370490430936.0);
  CHECK(pino_rand_int(100) == 2);
  CHECK(pino_rand_float() * 9007199254740992.0 == 6125286505004179.0);
  CHECK(pino_rand_int(100) == 93);
  pino_rand_seed(42);
  CHECK(pino_rand_int(0) == 0);
  CHECK(pino_rand_int(4611686018427387905LL) == 2379265674537155197LL);
  pino_rand_seed((uint64_t)-1);
  CHECK(pino_rand_int(100) == 92);

  pino_rand_seed(12345);
  int in_range = 1;
  int saw_low = 0;
  int saw_high = 0;
  for (int i = 0; i < 2000; i++) {
    double f = pino_rand_float();
    if (!(f >= 0.0 && f < 1.0)) in_range = 0;
    int64_t n = pino_rand_int(10);
    if (n < 0 || n >= 10) in_range = 0;
    if (n == 0) saw_low = 1;
    if (n == 9) saw_high = 1;
  }
  CHECK(in_range && saw_low && saw_high);
  CHECK(pino_rand_int(0) == 0 && pino_rand_int(-5) == 0 && pino_rand_int(1) == 0);

  pino_sleep(0);
  pino_sleep(1);
}

static void test_os(void) {
  char* argv[] = {"program", "first", "a long argument that requires heap storage", NULL};
  pino_set_args(3, argv);
  PinoVec_string* args = pino_args();
  CHECK(args->len == 2 && str_is(args->data[0], argv[1]) && str_is(args->data[1], argv[2]));
  pino_vec_string_release(args);
  pino_set_args(0, NULL);
  args = pino_args();
  CHECK(args->len == 0);
  pino_vec_string_release(args);

  PinoString value = PINO_STR_EMPTY;
  CHECK(!pino_env(LIT("__PINO_UNSET_TEST_VARIABLE__"), &value));
  if (getenv("PATH") != NULL) {
    CHECK(pino_env(LIT("PATH"), &value) && str_is(value, getenv("PATH")));
    pino_str_release(value);
  }
  char err[256];
  CHECK(run_child("exit", err, sizeof err) == 42);
  CHECK(strcmp(err, "before exit") == 0);

  PinoFileResult cwd = pino_cwd();
  CHECK(cwd.ok && pino_is_dir(cwd.value));
  pino_str_release(cwd.value);
}

static void test_directory(void) {
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char name[80];
  snprintf(name, sizeof name, "pino_rt_directory_test_%d", pid);
  PinoString dir = pino_str_from_bytes(name, (int64_t)strlen(name));
  PinoFileResult made = pino_make_dir(dir);
  CHECK(made.ok && pino_str_eq(made.value, dir) && pino_is_dir(dir));
  pino_str_release(made.value);
  if (made.ok) {
    PinoFileResult dup = pino_make_dir(dir);
    CHECK(!dup.ok && dup.err_tag == PINO_IOERR_ALREADY_EXISTS && pino_str_eq(dup.value, dir));
    pino_str_release(dup.value);
    PinoString paths[2];
    paths[0] = pino_str_concat(dir, LIT("/z"));
    paths[1] = pino_str_concat(dir, LIT("/A"));
    for (int i = 0; i < 2; i++) {
      PinoFileResult appended = pino_append_file(paths[i], LIT("abc"));
      CHECK(appended.ok && pino_str_eq(appended.value, paths[i]) && !pino_is_dir(paths[i]));
      pino_str_release(appended.value);
    }
    PinoVec_string* entries = NULL;
    PinoFileResult list = pino_list_dir(dir, &entries);
    CHECK(list.ok && entries->len == 2 && str_is(entries->data[0], "A") && str_is(entries->data[1], "z"));
    pino_vec_string_release(entries);
    pino_str_release(list.value);
    for (int i = 0; i < 2; i++) {
      PinoFileResult removed = pino_remove_file(paths[i]);
      CHECK(removed.ok && pino_str_eq(removed.value, paths[i]));
      pino_str_release(removed.value);
      pino_str_release(paths[i]);
    }
#ifdef _WIN32
    CHECK(_rmdir(name) == 0);
#else
    CHECK(rmdir(name) == 0);
#endif
    PinoFileResult missing = pino_list_dir(dir, &entries);
    CHECK(!missing.ok && missing.err_tag == PINO_IOERR_NOT_FOUND && pino_str_eq(missing.value, dir));
    pino_str_release(missing.value);
  }
  pino_str_release(dir);
}

static void test_files(void) {
  const char* tmp = getenv("TEMP");
  if (tmp == NULL) tmp = getenv("TMPDIR");
  if (tmp == NULL) tmp = "/tmp";
  char path[512];
  snprintf(path, sizeof path, "%s/pino_rt_file_test.txt", tmp);
  PinoString p = pino_str_from_bytes(path, (int64_t)strlen(path));

  PinoFileResult w = pino_write_file(p, LIT("line one\nh\xC3\xA9llo \xF0\x9F\x8C\xB2\n"));
  CHECK(w.ok && pino_str_eq(w.value, p));
  pino_str_release(w.value);
  CHECK(pino_file_exists(p));

  PinoFileResult r = pino_read_file(p);
  CHECK(r.ok && str_is(r.value, "line one\nh\xC3\xA9llo \xF0\x9F\x8C\xB2\n"));
  CHECK(pino_str_rune_len(r.value) == 17);
  pino_str_release(r.value);

  remove(path);
  CHECK(!pino_file_exists(p));
  PinoFileResult missing = pino_read_file(p);
  CHECK(!missing.ok && missing.err_tag == PINO_IOERR_NOT_FOUND && pino_str_eq(missing.value, p));
  pino_str_release(missing.value);

  CHECK(pino_errno_to_ioerror_tag(2) == PINO_IOERR_NOT_FOUND);       /* ENOENT */
  CHECK(pino_errno_to_ioerror_tag(13) == PINO_IOERR_PERMISSION_DENIED); /* EACCES */
  CHECK(pino_errno_to_ioerror_tag(1) == PINO_IOERR_PERMISSION_DENIED);  /* EPERM */
  CHECK(pino_errno_to_ioerror_tag(17) == PINO_IOERR_ALREADY_EXISTS);    /* EEXIST */
  CHECK(pino_errno_to_ioerror_tag(5) == PINO_IOERR_GREMLIN);

  PinoFileResult bad_dir = pino_write_file(LIT("/definitely/not/a/real/dir/file.txt"), LIT("x"));
  CHECK(!bad_dir.ok);
  pino_str_release(bad_dir.value);
  pino_str_release(p);
}

static void test_panics(void) {
  expect_panic("div_zero", "Cannot divide by zero.");
  expect_panic("mod_zero", "Cannot divide by zero.");
  expect_panic("div_zero_f64", "Cannot divide by zero.");
  expect_panic("div_overflow",
               "Integer division overflowed: the smallest 64-bit integer cannot be divided by -1.");
  expect_panic("mod_overflow",
               "Integer division overflowed: the smallest 64-bit integer cannot be divided by -1.");
  expect_panic("substring",
               "Substring starting at 3 with length 5 is out of range for a string of length 5.");
  expect_panic("get_rune", "Index 3 is out of range for a string of length 3.");
  expect_panic("vec_index", "Index 5 is out of range for a vector of length 3.");
  expect_panic("map_key", "Key \"x\" was not found in map.");
  expect_panic("alias", "Cannot pass the same element of 'enemies' as two 'mut' arguments to 'duel'.");
  expect_panic("alias_fn", "Cannot pass the same element of 'enemies' as two 'mut' arguments to this function.");
  expect_panic("stale", "This handle no longer points to a value in 'world'; it was removed.");
  expect_panic("regex_bad", "Invalid pattern '[': missing ].");
  expect_panic("user_panic", "boom");

  char err[4096];
  int code = run_child("user_panic", err, sizeof err);
  CHECK(code == 101);
  CHECK(contains(err, "0: inner"));
  CHECK(contains(err, "1: outer"));
}

#ifdef PINO_DEBUG_RC
static void test_debug_mode(void) {
  int64_t live_before = pino_debug_live_count();
  void* p = PINO_ALLOC(pino_cur_alloc, 40, "debug test block");
  CHECK(pino_debug_live_count() == live_before + 1);
  int64_t cycles = 0;
  CHECK(pino_debug_leak_count(&cycles) == live_before + 1);
  memset(p, 0x11, 40);
  pino_dealloc(pino_cur_alloc, p, 40);
  CHECK(pino_debug_live_count() == live_before);

  /* the freed block is poisoned with 0xDD and marked with 0xDEADFACE (still readable in quarantine) */
  const unsigned char* bytes = (const unsigned char*)p;
  int all_poisoned = 1;
  for (int i = 0; i < 40; i++) {
    if (bytes[i] != 0xDD) all_poisoned = 0;
  }
  CHECK(all_poisoned);
  uint32_t magic = 0;
  memcpy(&magic, bytes - 64, sizeof magic);
  CHECK(magic == 0xDEADFACEu);

  /* a cycle candidate is counted separately */
  PinoRcHeader* cell = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 3, 0, "closure cell");
  pino_rc_mark_cycle_candidate(cell);
  CHECK((cell->flags & PINO_FLAG_CYCLE_CANDIDATE) != 0);
  int64_t plain = pino_debug_leak_count(&cycles);
  CHECK(cycles == 1 && plain == live_before);
  CHECK(pino_rc_dec(cell));
  pino_dealloc(pino_cur_alloc, cell, 16);
  CHECK(pino_debug_live_count() == live_before);

  /* pino_debug_reset_leaks reclaims any leaked blocks and clears the quarantine cleanly */
  void* leaked_plain = PINO_ALLOC(pino_cur_alloc, 32, "batch leak plain");
  PinoRcHeader* leaked_cycle =
      (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 4, PINO_FLAG_CYCLE_CANDIDATE, "batch leak cycle");
  (void)leaked_plain;
  (void)leaked_cycle;
  CHECK(pino_debug_live_count() == live_before + 2);
  cycles = 0;
  plain = pino_debug_leak_count(&cycles);
  CHECK(plain == live_before + 1 && cycles == 1);
  pino_debug_reset_leaks();
  CHECK(pino_debug_live_count() == 0);
  cycles = -1;
  CHECK(pino_debug_leak_count(&cycles) == 0 && cycles == 0);

  void* after_reset = PINO_ALLOC(pino_cur_alloc, 24, "post-reset block");
  CHECK(pino_debug_live_count() == 1);
  pino_dealloc(pino_cur_alloc, after_reset, 24);
  CHECK(pino_debug_live_count() == 0);

  /* child processes: leak report, cycle leak, use after free, double free */
  char err[4096];
  int code = run_child("leak", err, sizeof err);
  if (code != 102) printf("leak child exit=%d stderr=<<%s>>\n", code, err);
  CHECK(code == 102);
  CHECK(contains(err, "LEAK: intentionally leaked test block"));
  CHECK(!contains(err, "CYCLE-LEAK"));
  CHECK(contains(err, "test_runtime.c:"));

  code = run_child("cycle_leak", err, sizeof err);
  CHECK(code == 0); /* closure cycles are reported but do not fail the run */
  CHECK(contains(err, "CYCLE-LEAK: closure cell rc=1"));

  code = run_child("use_after_free", err, sizeof err);
  CHECK(code == 103);
  CHECK(contains(err, "already freed"));
  code = run_child("double_release", err, sizeof err);
  CHECK(code == 103);
  CHECK(contains(err, "already freed"));
  code = run_child("double_free", err, sizeof err);
  CHECK(code == 103);
  CHECK(contains(err, "double free"));
}
#endif

#ifdef PINO_STATS
static void test_stats_mode(void) {
  char err[4096];
  int code = run_child("stats_smoke", err, sizeof err);
  if (code != 0 || !contains(err, "PINO_STATS allocs=")) {
    printf("stats_smoke exit=%d stderr=<<%s>>\n", code, err);
  }
  CHECK(code == 0);
  CHECK(contains(err, "PINO_STATS allocs="));
  CHECK(contains(err, "reallocs=1"));
  CHECK(contains(err, "rc_inc=1 rc_dec=2"));
}
#endif

int main(int argc, char** argv) {
  g_argv0 = argv[0];
  if (argc >= 3 && strcmp(argv[1], "--child") == 0) {
    return child_main(argv[2]);
  }

  test_layout();
  test_rc_and_allocator();
  test_small_freelist();
  test_freelist_slab_reclaim();
  test_strings();
  test_string_append_owned();
  test_sso();
  test_string_hash();
  test_formatting();
  test_regex();
  test_math();
  test_system();
  test_os();
  test_directory();
  test_files();
  test_panics();
#ifdef PINO_DEBUG_RC
  test_debug_mode();
  CHECK(pino_debug_live_count() == 0);
#endif
#ifdef PINO_STATS
  test_stats_mode();
  CHECK(pino_stat_live_bytes == 0);
  CHECK(pino_stat_peak_live_bytes > 0);
  CHECK(pino_stat_realloc_count > 0);
  CHECK(pino_stat_rc_inc_count > 0);
  CHECK(pino_stat_rc_dec_count > 0);
#endif
  CHECK(pino_stat_alloc_count == pino_stat_dealloc_count); /* nothing leaked in normal mode either */

  if (g_failures == 0) {
    printf("OK: %d checks passed.\n", g_checks);
    return 0;
  }
  printf("FAILED: %d of %d checks failed.\n", g_failures, g_checks);
  return 1;
}
