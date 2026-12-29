/* Exact single-byte split and separator-aware join. */
static void check_split_join(const char* bytes, size_t n, char delimiter, bool ascii) {
  PinoString src = pino_str_from_bytes(bytes, (int64_t)n);
  PinoString sep = pino_str_from_bytes(&delimiter, 1);
  uint64_t before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t grows = pino_stat_realloc_count;
#endif
  PinoVec_string* parts = pino_str_split(src, sep);
  CHECK(pino_stat_alloc_count - before == (n ? 2u : 0u)); /* vector + exact element array */
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == grows);
#endif
  CHECK(parts->cap == parts->len);
  pino_str_release(src); /* Long slices must keep their owner alive. */
  int64_t index = 0;
  size_t start = 0;
  for (size_t i = 0; n && i <= n; i++) {
    if (i < n && bytes[i] != delimiter) continue;
    CHECK(index < parts->len);
    if (index < parts->len) {
      const PinoString* part = &parts->data[index];
      CHECK((size_t)pino_str_len(part) == i - start && !memcmp(pino_str_data(part), bytes + start, i - start));
      CHECK(!ascii || pino_str_is_ascii(part));
    }
    index++;
    start = i + 1;
  }
  CHECK(index == parts->len);
  PinoString joined = pino_str_join(parts->data, parts->len, sep);
  pino_vec_string_release(parts);
  CHECK((size_t)pino_str_len(&joined) == n && !memcmp(pino_str_data(&joined), bytes, n));
  CHECK(pino_str_is_ascii(&joined) == ascii);
  pino_str_release(joined);
  pino_str_release(sep);
}

static void test_split_ascii_runes(void) {
  char bytes[50000];
  for (size_t i = 0; i < sizeof bytes; i++) bytes[i] = (char)(i % 128);
  PinoString src = pino_str_from_bytes(bytes, sizeof bytes);
  uint64_t before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t grows = pino_stat_realloc_count;
#endif
  PinoVec_string* chars = pino_str_split(src, PINO_STR_EMPTY);
  CHECK(pino_stat_alloc_count == before + 2);
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == grows);
#endif
  pino_str_release(src);
  CHECK(chars->len == (int64_t)sizeof bytes && chars->cap == chars->len);
  for (int64_t i = 0; i < chars->len; i++) {
    PinoString* c = &chars->data[i];
    CHECK(pino_str_is_inline(c) && pino_str_is_ascii(c) && pino_str_len(c) == 1 &&
          pino_str_data(c)[0] == bytes[i] && pino_str_data(c)[1] == '\0');
  }
  pino_vec_string_release(chars);
  chars = pino_str_split(PINO_STR_EMPTY, PINO_STR_EMPTY);
  CHECK(chars == &pino_vec_string_empty);
  pino_vec_string_release(chars);
  src = pino_str_from_bytes("x\xc3\xa9\xf0\x9f\x98\x80", 7);
  chars = pino_str_split(src, PINO_STR_EMPTY);
  CHECK(chars->len == 3 && str_is(chars->data[0], "x") && str_is(chars->data[1], "\xc3\xa9") &&
        str_is(chars->data[2], "\xf0\x9f\x98\x80"));
  pino_vec_string_release(chars);
  pino_str_release(src);
}

static void test_split_utf8_runes(void) {
  PinoStrBuf* buf = pino_strbuf_alloc(100000);
  for (int i = 0; i < 100000; i += 2) memcpy(buf->data + i, "\xc3\xa9", 2);
  PinoString src = pino_strbuf_seal(buf, 100000);
  uint64_t before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t grows = pino_stat_realloc_count;
#endif
  PinoVec_string* chars = pino_str_split(src, PINO_STR_EMPTY);
  CHECK(pino_stat_alloc_count == before + 2);
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == grows);
#endif
  pino_str_release(src);
  CHECK(chars->len == 50000 && chars->cap == chars->len);
  for (int64_t i = 0; i < chars->len; i++) {
    PinoString* c = &chars->data[i];
    CHECK(pino_str_is_inline(c) && !pino_str_is_ascii(c) && str_is(*c, "\xc3\xa9") && !pino_str_data(c)[2]);
  }
  pino_vec_string_release(chars);

  /* A byte view beginning inside a rune still needs a leading slot. */
  chars = pino_str_split(LIT("\x80\x81\0\xe2\x82\xac" "a"), PINO_STR_EMPTY);
  CHECK(chars->len == 4 && chars->cap == 4 && str_is(chars->data[0], "\x80\x81") &&
        pino_str_eq(chars->data[1], LIT("\0")) && str_is(chars->data[2], "\xe2\x82\xac") &&
        str_is(chars->data[3], "a"));
  pino_vec_string_release(chars);
}

static void test_append_i64(void) {
  uint64_t before = pino_stat_alloc_count;
  PinoString a = pino_str_append_i64(PINO_STR_EMPTY, 0);
  CHECK(pino_str_is_inline(&a) && pino_str_is_ascii(&a) && str_is(a, "0"));
  a = pino_str_append_i64(a, -7);
  a = pino_str_append_i64(a, INT64_MAX);
  CHECK(pino_str_is_inline(&a) && pino_str_is_ascii(&a) && str_is(a, "0-79223372036854775807"));
  CHECK(!pino_str_data(&a)[22] && pino_stat_alloc_count == before);
  a = pino_str_append_i64(a, 9);
  CHECK(!pino_str_is_inline(&a) && pino_str_is_ascii(&a) && pino_stat_alloc_count == before + 1);
  a = pino_str_append_i64(a, INT64_MIN);
  CHECK(str_is(a, "0-792233720368547758079-9223372036854775808"));
  PinoStrBuf* owner = a.u.heap.owner;
  before = pino_stat_alloc_count;
  a = pino_str_append_i64(a, 10);
  CHECK(a.u.heap.owner == owner && owner->used == 45 && !owner->data[45] && pino_stat_alloc_count == before);
  PinoString shared = pino_str_retain(a);
  a = pino_str_append_i64(a, 0); /* Even with room for the digit, shared storage must detach. */
  CHECK(a.u.heap.owner != owner && owner->hdr.rc == 1 && pino_stat_alloc_count == before + 1);
  check_owned_string(shared, "0-792233720368547758079-922337203685477580810");
  check_owned_string(a, "0-792233720368547758079-9223372036854775808100");

  a = pino_str_append_i64(LIT("\xc3\xa9"), INT64_MIN);
  CHECK(pino_str_is_inline(&a) && !pino_str_is_ascii(&a) && str_is(a, "\xc3\xa9-9223372036854775808"));
  a = pino_str_append_i64(a, 10000);
  CHECK(!pino_str_is_inline(&a) && !pino_str_is_ascii(&a));
  a = pino_str_append_i64(a, -99);
  CHECK(!pino_str_is_ascii(&a));
  check_owned_string(a, "\xc3\xa9-922337203685477580810000-99");
  a = pino_str_to_owned(LIT("\xc3\xa9" "abcdefghijklmnopqrstuvwx!"));
  PinoString slice = pino_str_slice_from(&a, 2, 24);
  owner = a.u.heap.owner;
  pino_str_release(a);
  a = pino_str_append_i64(slice, 123);
  CHECK(a.u.heap.owner == owner && pino_str_data(&a) == owner->data && pino_str_is_ascii(&a));
  check_owned_string(a, "abcdefghijklmnopqrstuvwx123");

  for (int64_t power = 1; ; power *= 10) {
    for (int delta = -1; delta <= 1; delta++) {
      int64_t v = power + delta;
      char expected[32];
      snprintf(expected, sizeof expected, "n=%lld", (long long)v);
      check_owned_string(pino_str_append_i64(LIT("n="), v), expected);
      snprintf(expected, sizeof expected, "n=%lld", (long long)-v);
      check_owned_string(pino_str_append_i64(LIT("n="), -v), expected);
    }
    if (power > INT64_MAX / 10) break;
  }
}

static void test_append_owned_n(void) {
  PinoString base = LIT("abcdefghijklmnopqrstuvwx");
  PinoString parts[3] = {LIT("a"), PINO_STR_EMPTY, LIT("bc")};
  PinoString a = pino_str_to_owned(base);
  PinoStrBuf* owner = a.u.heap.owner;
  a = pino_str_append_owned_n(a, NULL, 0);
  a = pino_str_append_owned_n(a, &parts[1], 1);
  CHECK(a.u.heap.owner == owner && pino_str_eq(a, base));
  uint64_t before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t grows = pino_stat_realloc_count;
#endif
  a = pino_str_append_owned_n(a, parts, 3);
  CHECK(a.u.heap.owner->cap >= 48);
#ifdef PINO_DEBUG_RC
  CHECK(pino_stat_alloc_count == before + 1); /* Debug realloc quarantines the old block. */
#else
  CHECK(pino_stat_alloc_count == before);
#endif
  CHECK(str_is(a, "abcdefghijklmnopqrstuvwxabc") && pino_str_is_ascii(&a));
  owner = a.u.heap.owner;
  PinoString utf8[2] = {pino_str_from_bytes("\xc3\xa9", 2), LIT("!")};
  a = pino_str_append_owned_n(a, utf8, 2);
  CHECK(a.u.heap.owner == owner && !pino_str_is_ascii(&a) && owner->used == 30 && !owner->data[30]);
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == grows + 1);
#endif
  check_owned_string(a, "abcdefghijklmnopqrstuvwxabc\xc3\xa9!");
  a = pino_str_append_owned_n(LIT("x"), utf8, 2);
  CHECK(pino_str_is_inline(&a) && !pino_str_is_ascii(&a));
  check_owned_string(a, "x\xc3\xa9!");
  pino_str_release(utf8[0]);

  a = pino_str_to_owned(base);
  PinoString shared = pino_str_retain(a);
  before = pino_stat_alloc_count;
  a = pino_str_append_owned_n(a, parts, 3);
  CHECK(pino_stat_alloc_count == before + 1 && pino_str_eq(shared, base) && shared.u.heap.owner->hdr.rc == 1);
  check_owned_string(a, "abcdefghijklmnopqrstuvwxabc");
  pino_str_release(shared);

  a = pino_str_to_owned(base);
  PinoString aliases[3] = {LIT("/"), a, pino_str_make_heap(a.u.heap.owner, pino_str_data(&a) + 1, 23)};
  before = pino_stat_alloc_count;
  a = pino_str_append_owned_n(a, aliases, 3);
  CHECK(pino_stat_alloc_count == before + 1 && pino_str_is_ascii(&a));
  check_owned_string(a, "abcdefghijklmnopqrstuvwx/abcdefghijklmnopqrstuvwxbcdefghijklmnopqrstuvwx");

  a = pino_str_to_owned(base);
  PinoString views[2] = {LIT("-"), PINO_STR_STATIC(pino_str_data(&a) + 4, 3)};
  check_owned_string(pino_str_append_owned_n(a, views, 2), "abcdefghijklmnopqrstuvwx-efg");
  a = pino_str_to_owned(LIT("\xc3\xa9" "abcdefghijklmnopqrstuvwx!"));
  PinoString slice = pino_str_slice_from(&a, 2, 24);
  pino_str_release(a);
  a = pino_str_append_owned_n(slice, parts, 3);
  CHECK(pino_str_is_ascii(&a));
  check_owned_string(a, "abcdefghijklmnopqrstuvwxabc");

  before = pino_stat_alloc_count;
  a = pino_str_append_owned_n(PINO_STR_EMPTY, parts, 3);
  CHECK(pino_str_is_inline(&a) && pino_str_is_ascii(&a) && pino_str_eq(a, pino_str_make_inline_ascii("abc", 3)));
  a = pino_str_append_owned_n(a, &a, 1);
  CHECK(str_is(a, "abcabc") && pino_stat_alloc_count == before);
  PinoString tail[2] = {LIT("0123456789"), LIT("123456")};
  a = pino_str_append_owned_n(a, tail, 2);
  CHECK(pino_str_is_inline(&a) && pino_str_len(&a) == 22 && pino_stat_alloc_count == before);
  a = pino_str_append_owned_n(a, parts, 3);
  CHECK(!pino_str_is_inline(&a) && pino_str_is_ascii(&a) && pino_stat_alloc_count == before + 1);
  check_owned_string(a, "abcabc0123456789123456abc");
}

static void test_split_join(void) {
  test_split_ascii_runes();
  test_split_utf8_runes();
  test_append_i64();
  test_append_owned_n();
  char buf[64] = {0};
  for (size_t n = 0; n <= sizeof buf; n++) {
    memset(buf, ',', n);
    check_split_join(buf, n, ',', true);
    /* '-' XOR ',' is 1. A subtract-and-borrow zero test would overcount. */
    for (size_t i = 0; i < n; i++) buf[i] = ",--,,--,"[i % 8];
    check_split_join(buf, n, ',', true);
    if (n >= 2) {
      buf[0] = (char)0xc3;
      buf[1] = (char)0xa9;
      check_split_join(buf, n, ',', false);
    }
  }
  memset(buf, 'x', sizeof buf);
  buf[31] = '\0';
  check_split_join(buf, sizeof buf, '\0', true);
  buf[31] = (char)0xc3;
  buf[32] = (char)0xa9;
  check_split_join(buf, sizeof buf, ',', false);
  check_split_join(buf, sizeof buf, 'x', false);

  PinoString parts[3];
  parts[0] = PINO_STR_EMPTY;
  parts[1] = LIT("ab");
  parts[2] = PINO_STR_EMPTY;
  check_owned_string(pino_str_join(parts, 3, LIT("::")), "::ab::");
  check_owned_string(pino_str_join(parts, 3, PINO_STR_EMPTY), "ab");
  PinoString s = pino_str_from_bytes("abcdefghij", 10);
  PinoString repeated[3] = {s, s, s};
  PinoString u = pino_str_from_bytes("\xc3\xa9", 2);
  PinoString mixed = pino_str_join(repeated, 3, u);
  CHECK(!pino_str_is_ascii(&mixed) && pino_str_rune_len(mixed) == 32);
  check_owned_string(mixed, "abcdefghij\xc3\xa9" "abcdefghij\xc3\xa9" "abcdefghij");
  PinoString cat = pino_str_concat_n(repeated, 3);
  CHECK(pino_str_is_ascii(&cat));
  check_owned_string(cat, "abcdefghijabcdefghijabcdefghij");
  pino_str_release(u);
  pino_str_release(s);
}
