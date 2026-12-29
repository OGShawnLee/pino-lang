/* SSO, string hashing, formatting, byte helper, and StringBuilder tests. */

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

  /* 7. pino_strbuf_seal_ascii: length 0, inline SSO (1, 22), heap (23, 64) */
  uint64_t seal_allocs = pino_stat_alloc_count;
  uint64_t seal_frees = pino_stat_dealloc_count;
  const int seal_lens[] = {0, 1, 22, 23, 64};
  for (size_t i = 0; i < sizeof(seal_lens) / sizeof(seal_lens[0]); i++) {
    int n = seal_lens[i];
    PinoStrBuf* sb = pino_strbuf_alloc(n);
    for (int j = 0; j < n; j++) sb->data[j] = (char)('A' + (j % 26));
    PinoString sealed = pino_strbuf_seal_ascii(sb, n);
    CHECK(pino_str_len(&sealed) == n);
    CHECK(pino_str_rune_len(sealed) == n);
    CHECK(pino_str_is_ascii(&sealed));
    CHECK(pino_str_data(&sealed)[n] == '\0');
    if (n == 0) {
      CHECK(!pino_str_is_inline(&sealed) && sealed.u.heap.owner == NULL);
    } else if (n <= (int)PINO_STR_INLINE_MAX) {
      CHECK(pino_str_is_inline(&sealed));
    } else {
      CHECK(!pino_str_is_inline(&sealed) && sealed.u.heap.owner != NULL);
      CHECK((sealed.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
    }
    pino_str_release(sealed);
  }
  CHECK(pino_stat_alloc_count - seal_allocs == pino_stat_dealloc_count - seal_frees);

  /* 8. SWAR bytes_are_ascii boundary tests: offsets 0..15, 23, 31, and tail bytes (1..7 mod 8). */
  {
    uint64_t ascii_allocs = pino_stat_alloc_count;
    uint64_t ascii_frees = pino_stat_dealloc_count;
    const int offsets[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 23, 31};
    char buf[48];
    /* Heap strings (> 22 B) go through pino_strbuf_seal -> bytes_are_ascii. */
    for (int len = 32; len <= 39; len++) {
      memset(buf, 'a', (size_t)len);
      PinoString clean = pino_str_from_bytes(buf, len);
      CHECK(!pino_str_is_inline(&clean) && pino_str_is_ascii(&clean));
      pino_str_release(clean);
      /* Non-ASCII at every tail byte for lengths 33..39 (1..7 mod 8). */
      for (int pos = 32; pos < len; pos++) {
        memset(buf, 'a', (size_t)len);
        buf[pos] = (char)0x80u;
        PinoString bad = pino_str_from_bytes(buf, len);
        CHECK(!pino_str_is_inline(&bad) && !pino_str_is_ascii(&bad));
        pino_str_release(bad);
      }
    }
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
      int pos = offsets[i];
      memset(buf, 'z', 32);
      buf[pos] = (char)0x80u;
      PinoString bad = pino_str_from_bytes(buf, 32);
      CHECK(!pino_str_is_inline(&bad) && !pino_str_is_ascii(&bad));
      pino_str_release(bad);
    }
    /* pino_str_append_owned calls bytes_are_ascii directly on non-flagged static slices of length 1..39. */
    memset(buf, 'm', sizeof buf);
    PinoString base24 = pino_str_from_bytes(buf, 24);
    for (int len = 1; len <= 39; len++) {
      memset(buf, 'x', (size_t)len);
      PinoString a_ok = pino_str_append_owned(pino_str_retain(base24), PINO_STR_STATIC(buf, len));
      CHECK(pino_str_is_ascii(&a_ok));
      pino_str_release(a_ok);
      buf[len - 1] = (char)0xC3u;
      PinoString a_bad = pino_str_append_owned(pino_str_retain(base24), PINO_STR_STATIC(buf, len));
      CHECK(!pino_str_is_ascii(&a_bad));
      pino_str_release(a_bad);
    }
    pino_str_release(base24);
    CHECK(pino_stat_alloc_count - ascii_allocs == pino_stat_dealloc_count - ascii_frees);
  }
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
  /* 1. Determinism, keyed per-process seed, and empty-string representation parity. */
  uint64_t hseed = pino_str_hash_seed();
  CHECK(hseed != 0u);
  CHECK(pino_str_hash_seed() == hseed);
  PinoString z = {0};
  PinoString inl0 = pino_str_make_inline("", 0);
  PinoString inl0_ascii = pino_str_make_inline_ascii("", 0);
  PinoStrBuf* hbuf0 = pino_strbuf_alloc(0);
  PinoString heap0 = pino_strbuf_seal(hbuf0, 0);
  uint64_t empty_h = pino_str_hash(PINO_STR_EMPTY);
  CHECK(empty_h != 0x243F6A8885A308D3ull);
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

static void test_f64_ryu_parity(void);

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
  test_f64_ryu_parity();
}

#if !defined(__TINYC__)
static size_t ref_snprintf_f64(double v, char out[64]) {
  uint64_t bits = 0u;
  memcpy(&bits, &v, sizeof bits);
  bool neg = (bits >> 63) != 0u;
  double av = neg ? -v : v;
  if (av == 0.0) { memcpy(out, neg ? "-0.0" : "0.0", neg ? 4u : 3u); return neg ? 4u : 3u; }
  char ebuf[64];
  int e_len = 0;
  for (int prec = 1; prec <= 17; prec++) {
    e_len = snprintf(ebuf, sizeof ebuf, "%.*e", prec - 1, av);
    if (prec == 17 || strtod(ebuf, NULL) == av) break;
  }
  char digits[32];
  int nd = 0, i = 0;
  while (i < e_len && ebuf[i] != 'e' && ebuf[i] != 'E') {
    if (ebuf[i] >= '0' && ebuf[i] <= '9') digits[nd++] = ebuf[i];
    i++;
  }
  while (nd > 1 && digits[nd - 1] == '0') nd--;
  int exp10 = atoi(ebuf + i + 1);
  size_t pos = 0u;
  if (neg) out[pos++] = '-';
  if (exp10 < -4 || exp10 >= 17) {
    out[pos++] = digits[0];
    if (nd > 1) { out[pos++] = '.'; memcpy(out + pos, digits + 1, (size_t)(nd - 1)); pos += (size_t)(nd - 1); }
    out[pos++] = 'E'; out[pos++] = exp10 < 0 ? '-' : '+';
    int ae = exp10 < 0 ? -exp10 : exp10;
    if (ae >= 100) { out[pos++] = (char)('0' + ae / 100); ae %= 100; }
    out[pos++] = (char)('0' + ae / 10); out[pos++] = (char)('0' + ae % 10);
  } else if (exp10 < 0) {
    out[pos++] = '0'; out[pos++] = '.';
    for (int z = 0; z < -exp10 - 1; z++) out[pos++] = '0';
    memcpy(out + pos, digits, (size_t)nd); pos += (size_t)nd;
  } else {
    int id = exp10 + 1;
    if (nd <= id) {
      memcpy(out + pos, digits, (size_t)nd); pos += (size_t)nd;
      for (int z = nd; z < id; z++) out[pos++] = '0';
      out[pos++] = '.'; out[pos++] = '0';
    } else {
      memcpy(out + pos, digits, (size_t)id); pos += (size_t)id;
      out[pos++] = '.'; memcpy(out + pos, digits + id, (size_t)(nd - id)); pos += (size_t)(nd - id);
    }
  }
  return pos;
}
#endif

static void check_f64_one(double v) {
  uint64_t bits = 0u;
  memcpy(&bits, &v, sizeof bits);
  uint32_t ie = (uint32_t)((bits >> 52) & 0x7FFu);
  uint64_t im = bits & ((UINT64_C(1) << 52) - 1u);
  char buf[64];
  size_t n = pino_format_f64_buf(v, buf);
  CHECK(n > 0u && n < sizeof buf);
  buf[n] = '\0';
  if (ie == 0x7FFu) {
    if (im != 0u) CHECK(strcmp(buf, "NaN") == 0);
    else CHECK(strcmp(buf, (bits >> 63) ? "-Infinity" : "Infinity") == 0);
    return;
  }
  char* end = NULL;
  double rt = strtod(buf, &end);
  uint64_t rt_bits = 0u;
  memcpy(&rt_bits, &rt, sizeof rt_bits);
  CHECK(end == buf + n);
#if !defined(__TINYC__)
  CHECK(rt_bits == bits);
  if (im != 0u || ie == 0u) {
    char ref[64];
    size_t rn = ref_snprintf_f64(v, ref);
    ref[rn] = '\0';
    CHECK(n == rn && memcmp(buf, ref, n) == 0);
  }
#else
  /* MSVCRT strtod() mis-rounds some subnormals/extreme exponents; check normals in [1e-300, 1e300]. */
  if (ie >= 27u && ie <= 2019u) CHECK(rt_bits == bits);
#endif
}

static void test_f64_ryu_parity(void) {
  const struct { uint64_t bits; const char* expect; } exact[] = {
    {UINT64_C(0x0000000000000000), "0.0"},
    {UINT64_C(0x8000000000000000), "-0.0"},
    {UINT64_C(0x7ff0000000000000), "Infinity"},
    {UINT64_C(0xfff0000000000000), "-Infinity"},
    {UINT64_C(0x7ff8000000000000), "NaN"},
    {UINT64_C(0x0000000000000001), "5E-324"},
    {UINT64_C(0x0010000000000000), "2.2250738585072014E-308"},
    {UINT64_C(0x7fefffffffffffff), "1.7976931348623157E+308"},
    {UINT64_C(0x0060000000000000), "7.120236347223045E-307"}, /* shorter than snprintf 17-digit */
    {UINT64_C(0x3fb999999999999a), "0.1"},
    {UINT64_C(0x3fc999999999999a), "0.2"},
    {UINT64_C(0x3fd3333333333333), "0.3"},
    {UINT64_C(0xc0fe240c9fbe76c9), "-123456.789"},
    {UINT64_C(0x433fffffffffffff), "9007199254740991.0"}, /* 2^53 - 1 exact int fast path */
    {UINT64_C(0xc33fffffffffffff), "-9007199254740991.0"},
    {UINT64_C(0x4340000000000000), "9007199254740992.0"}, /* inclusive fast path limit */
    {UINT64_C(0xc340000000000000), "-9007199254740992.0"},
    {UINT64_C(0x4340000000000001), "9007199254740994.0"}, /* first values outside it */
    {UINT64_C(0xc340000000000001), "-9007199254740994.0"},
    {UINT64_C(0x4341c37937e08000), "10000000000000000.0"}, /* 1e16 */
    {UINT64_C(0x4376345785d8a000), "1E+17"},               /* 1e17 */
  };
  /* Exact 2-digit LUT str_write_i64 edge values across pino_i64_to_str and pino_sb_write_int. */
  const struct { int64_t v; const char* s; } ivs[] = {
    {0, "0"}, {9, "9"}, {10, "10"}, {99, "99"}, {100, "100"}, {999, "999"},
    {-1, "-1"}, {-9, "-9"}, {-10, "-10"}, {-99, "-99"}, {-100, "-100"},
    {1234567890123456789, "1234567890123456789"},
    {INT64_MAX, "9223372036854775807"}, {INT64_MIN, "-9223372036854775808"},
  };
  for (size_t i = 0; i < sizeof ivs / sizeof ivs[0]; i++) {
    PinoString is = pino_i64_to_str(ivs[i].v);
    CHECK(str_is(is, ivs[i].s));
    pino_str_release(is);
  }
  for (size_t i = 0; i < sizeof exact / sizeof exact[0]; i++) {
    double v = 0.0;
    memcpy(&v, &exact[i].bits, sizeof v);
    char buf[64];
    size_t n = pino_format_f64_buf(v, buf);
    buf[n] = '\0';
    CHECK(strcmp(buf, exact[i].expect) == 0);
  }
  for (int offset = -1; offset <= 2; offset++) {
    double v = 9007199254740992.0 + (double)offset;
    check_f64_one(v);
    check_f64_one(-v);
  }
  const double ties[] = {0.5, 1.5, 2.5, 3.5, 4.5, -0.5, -2.5, 1e-4, 1e-5, 1e14, 1e15, 1e16, 1e17};
  for (size_t i = 0; i < sizeof ties / sizeof ties[0]; i++) check_f64_one(ties[i]);
  for (int e = -323; e <= 308; e++) {
    char pbuf[24];
    snprintf(pbuf, sizeof pbuf, "1e%d", e);
    check_f64_one(strtod(pbuf, NULL));
  }
  for (uint64_t m = 1u; m <= 64u; m++) {
    double v = 0.0;
    memcpy(&v, &m, sizeof v);
    check_f64_one(v);
    check_f64_one(-v);
  }
  uint64_t rng = UINT64_C(0x9e3779b97f4a7c15);
  for (int i = 0; i < 2500; i++) {
    rng ^= rng >> 12; rng ^= rng << 25; rng ^= rng >> 27;
    uint64_t bits = rng * UINT64_C(0x2545f4914f6cdd1d);
    double v = 0.0;
    memcpy(&v, &bits, sizeof v);
    check_f64_one(v);
  }
}

static void test_string_builder(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  char err[4096];
  CHECK(run_child("builder_limit", err, sizeof err) == 101);
  CHECK(contains(err, "The string is too long."));
  PinoStringBuilder* sb = pino_sb_new(-1);
  CHECK(pino_sb_len(sb) == 0);
  check_owned_string(pino_sb_to_string(sb), "");
  pino_sb_write_str(sb, LIT("h\xc3\xa9"));
  pino_sb_write_byte(sb, 0);
  pino_sb_write_line(sb, LIT("ok"));
  PinoString small = pino_sb_to_string(sb);
  CHECK(pino_sb_len(sb) == 7 && pino_str_eq(small, LIT("h\xc3\xa9\0ok\n")));
  pino_str_release(small);
  PinoStringBuilder* alias = pino_sb_retain(sb);
  pino_sb_clear(alias);
  pino_sb_reserve(sb, 64);
  pino_sb_reserve(sb, 1);
  uint64_t before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t reallocs = pino_stat_realloc_count;
#endif
  pino_sb_write_int(sb, INT64_MIN);
  pino_sb_write_int(sb, 0);
  pino_sb_write_int(sb, INT64_MAX);
  CHECK(pino_stat_alloc_count == before);
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == reallocs);
#endif
  PinoString snap = pino_sb_to_string(alias);
  CHECK(str_is(snap, "-922337203685477580809223372036854775807"));
  pino_sb_clear(sb);
  pino_sb_release(sb);
  for (int i = 0; i < 1000; i++) pino_sb_write_int(alias, -10);
  CHECK(pino_sb_len(alias) == 3000);
  pino_sb_write_str(alias, snap);
  PinoString large = pino_sb_to_string(alias);
  pino_sb_release(alias);
  CHECK(pino_str_len(&large) == 3040 && !memcmp(pino_str_data(&large) + 2997, "-10-922", 7));
  check_owned_string(snap, "-922337203685477580809223372036854775807");
  pino_str_release(large);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}

static void test_byte_helpers(void) {
  char err[4096];
  CHECK(run_child("raw_stdio", err, sizeof err) == 0);
  CHECK(run_child("readline_stack", err, sizeof err) == 0);
  PinoString text = LIT("\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80");
  CHECK(str_is(pino_str_byte_slice(PINO_STR_EMPTY, 0, 0), ""));
  CHECK(str_is(pino_str_byte_slice(text, 9, 9), ""));
  CHECK(str_is(pino_str_byte_slice(text, 0, 2), "\xc3\xa9"));
  CHECK(str_is(pino_str_byte_slice(text, 2, 5), "\xe2\x82\xac"));
  CHECK(str_is(pino_str_byte_slice(text, 5, 9), "\xf0\x9f\x98\x80"));
  PinoString src = pino_str_from_bytes("abcdefghijklmnopqrstuvwxyz", 26);
  PinoString small = pino_str_byte_slice(src, 1, 23);
  PinoString large = pino_str_byte_slice(src, 1, 24);
  PinoString full = pino_str_byte_slice(src, 0, 26);
  CHECK(pino_str_is_inline(&small) && str_is(small, "bcdefghijklmnopqrstuvw"));
  CHECK(!pino_str_is_inline(&large) && large.u.heap.owner != src.u.heap.owner);
  pino_str_release(src);
  CHECK(str_is(large, "bcdefghijklmnopqrstuvwx"));
  CHECK(str_is(full, "abcdefghijklmnopqrstuvwxyz"));
  pino_str_release(small);
  pino_str_release(large);
  pino_str_release(full);

  const char* cases[] = {"byte_negative", "byte_reversed", "byte_past", "byte_start", "byte_end"};
  for (int i = 0; i < 5; i++) {
    CHECK(run_child(cases[i], err, sizeof err) == 101);
    CHECK(contains(err, i < 3 ? "Byte range is out of bounds" : "Byte range splits a UTF-8 character."));
  }
}
