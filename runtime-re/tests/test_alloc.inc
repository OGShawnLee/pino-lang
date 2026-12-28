/* Layout, RC, slab freelist, panic, debug mode, and stats mode tests. */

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

static void test_slab_transitions(void) {
  enum { SLOTS = (8192 - 64) / 32 };
  void* held[2 * SLOTS];
  void* slots[SLOTS];
  /* Occupy both possible idle slabs so the next allocation starts a fresh one. */
  for (int i = 0; i < 2 * SLOTS; i++) held[i] = PINO_ALLOC(pino_cur_alloc, 32u, "held");
  size_t before = pino_fl_live_slab_count();
  for (int i = 0; i < 4; i++) slots[i] = PINO_ALLOC(pino_cur_alloc, 32u, "bump");
  uintptr_t start = (uintptr_t)slots[0];
  CHECK(start % 8192u == 64u);
  CHECK(pino_fl_live_slab_count() == before + 1u);
  pino_dealloc(pino_cur_alloc, slots[1], 32u);
  pino_dealloc(pino_cur_alloc, slots[2], 32u);
  slots[2] = PINO_ALLOC(pino_cur_alloc, 32u, "LIFO");
  slots[1] = PINO_ALLOC(pino_cur_alloc, 32u, "LIFO");
  for (int i = 4; i < SLOTS; i++) slots[i] = PINO_ALLOC(pino_cur_alloc, 32u, "bump");
  for (int i = 0; i < SLOTS; i++) CHECK((uintptr_t)slots[i] == start + (size_t)i * 32u);
  CHECK(pino_fl_live_slab_count() == before + 1u);

  /* A full slab leaves the list, then takes priority when a slot opens. */
  void* spill = PINO_ALLOC(pino_cur_alloc, 32u, "spill");
  CHECK(pino_fl_live_slab_count() == before + 2u);
  pino_dealloc(pino_cur_alloc, slots[7], 32u);
  slots[7] = PINO_ALLOC(pino_cur_alloc, 32u, "refill");
  CHECK((uintptr_t)slots[7] == start + 7u * 32u);
  pino_dealloc(pino_cur_alloc, spill, 32u);
  for (int i = 0; i < SLOTS; i++) pino_dealloc(pino_cur_alloc, slots[i], 32u);
  /* Draining in ascending order must restart at zero, not the last free. */
  for (int i = 0; i < SLOTS; i++) {
    slots[i] = PINO_ALLOC(pino_cur_alloc, 32u, "idle reuse");
    CHECK((uintptr_t)slots[i] == start + (size_t)i * 32u);
  }
  CHECK(pino_fl_live_slab_count() == before + 2u);
  for (int i = 0; i < SLOTS; i++) pino_dealloc(pino_cur_alloc, slots[i], 32u);
  for (int i = 0; i < 2 * SLOTS; i++) pino_dealloc(pino_cur_alloc, held[i], 32u);
  CHECK(pino_fl_live_slab_count() == before);
}
#endif

static void test_freelist_slab_reclaim(void) {
  enum { SPIKE_N = 10000, CLASS_COUNT = 6, MAX_IDLE_PER_CLASS = 2 };
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif
#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  test_slab_transitions();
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
