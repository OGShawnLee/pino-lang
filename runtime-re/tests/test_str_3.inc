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

static void test_split_join(void) {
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
