/* Regex matching, counting, prefilter, and error tests. */

static void check_regex_matches(PinoString pattern, PinoString text, int64_t expected, const char* first) {
  PinoRegex* re = pino_regex_compile(pattern, PINO_HERE);
  int64_t count = pino_regex_count(re, text);
  PinoVec_string* all = pino_regex_find_all(re, text);
  CHECK(count == expected && count == all->len);
  CHECK(pino_regex_has_match(re, text) == (expected != 0));
  if (expected == 0) {
    CHECK(all == &pino_vec_string_empty);
  } else {
    CHECK(all->len > 0 && str_is(all->data[0], first));
  }
  pino_vec_string_release(all);
  pino_regex_release(re);
}

/* Repeating an empty group twice emits no instructions, but keeps the
 * simplified AST outside the run shapes. This exercises the ordinary
 * DFA search and its Pike fallback with the same matching instructions. */
static void check_ascii_run(PinoString pattern) {
  PinoString ref_pattern = pino_str_concat(LIT("(?:){2}"), pattern);
  PinoRegex* fast = pino_regex_compile(pattern, PINO_HERE);
  PinoRegex* ref = pino_regex_compile(ref_pattern, PINO_HERE);
  pino_str_release(ref_pattern);
  char ascii[128];
  for (size_t i = 0; i < sizeof ascii; i++) ascii[i] = (char)i;
  PinoString texts[16] = {
    PINO_STR_EMPTY, LIT("!!!"), LIT("a"), LIT("aa1a23a4a"), LIT("123_abc !A1a_0 99 _ zz"),
    LIT("a\0b\0\0abc"), LIT("abcdefghijklmnopqrstuvwxyz0123456789_"),
    LIT("\xc3\xa9" "abc12\xf0\x9f\x98\x80_3\xc3\xa9" "a"),
    LIT("a\xc3\xa9" "12__a3"), LIT("\xf0\x9f\x98\x80\xc3\xa9"),
    PINO_STR_STATIC(ascii, sizeof ascii), LIT("\0"), LIT("aaaaaaaaab1b2aaaa"),
    LIT("aaaaaaaa        a1        b2"), LIT("        a\0a\0        a"),
    LIT("aaaaaaa1\xf0\x9f\x98\x80\xc3\xa9\xc3\xa9" "ab12\0a")
  };
  PinoString replacements[3] = {PINO_STR_EMPTY, LIT("<>"), LIT("$1\\\0\xc3\xa9")};
  for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
    PinoString text = texts[i];
    const char* data = pino_str_data(&text);
    size_t len = (size_t)pino_str_len(&text);
    for (size_t pos = 0; pos <= len; pos = pino_re_next_rune_pos(data, len, pos)) {
      size_t a = 0, b = 0, x = 0, y = 0;
      bool found = pino_re_find_from(fast->prog, data, len, pos, &a, &b);
      bool expected = pino_re_find_from(ref->prog, data, len, pos, &x, &y);
      CHECK(found == expected && (!found || (a == x && b == y && a < b)));
      if (pos == len) break;
    }
    CHECK(pino_regex_has_match(fast, text) == pino_regex_has_match(ref, text));
    PinoString a = pino_regex_find(fast, text);
    PinoString b = pino_regex_find(ref, text);
    CHECK(pino_str_eq(a, b));
    pino_str_release(a);
    pino_str_release(b);
    a = pino_regex_match_prefix(fast, text);
    b = pino_regex_match_prefix(ref, text);
    CHECK(pino_str_eq(a, b));
    pino_str_release(a);
    pino_str_release(b);
    PinoVec_string* all = pino_regex_find_all(fast, text);
    PinoVec_string* expected = pino_regex_find_all(ref, text);
    CHECK(all->len == expected->len && pino_regex_count(fast, text) == all->len &&
          pino_regex_count(ref, text) == all->len);
    for (int64_t j = 0; j < all->len && j < expected->len; j++) {
      CHECK(pino_str_eq(all->data[j], expected->data[j]));
    }
    pino_vec_string_release(all);
    pino_vec_string_release(expected);
    for (size_t j = 0; j < sizeof replacements / sizeof replacements[0]; j++) {
      a = pino_regex_replace(fast, text, replacements[j]);
      b = pino_regex_replace(ref, text, replacements[j]);
      CHECK(pino_str_eq(a, b) && pino_str_is_ascii(&a) == pino_str_is_ascii(&b));
      pino_str_release(a);
      pino_str_release(b);
    }
  }
  pino_regex_release(fast);
  pino_regex_release(ref);
}

/* A run of identifiers separated by "::" exercises both exact vector sizes. */
static void test_identifier_vectors(void) {
  enum { MATCHES = 10000, PIECES = 50000 };
  PinoStrBuf* buf = pino_strbuf_alloc(5 * PIECES);
  for (int i = 0; i < PIECES; i++) {
    memcpy(buf->data + 5 * i, "id0::", 5);
    buf->data[5 * i + 2] = (char)('0' + i % 10);
  }
  PinoString text = pino_strbuf_seal_ascii(buf, 5 * PIECES - 2);
  PinoString prefix = pino_str_slice_from(&text, 0, 5 * MATCHES - 2);
  PinoRegex* ident = pino_regex_compile(LIT("[A-Za-z_][A-Za-z0-9_]*"), PINO_HERE);
  PinoRegex* ref = pino_regex_compile(LIT("(?:){2}[A-Za-z_][A-Za-z0-9_]*"), PINO_HERE);
  uint64_t allocs = pino_stat_alloc_count;
  PinoVec_string* none = pino_regex_find_all(ident, LIT("123::456"));
  CHECK(none == &pino_vec_string_empty && pino_stat_alloc_count == allocs);
  pino_vec_string_release(none);
  PinoString miss = pino_str_from_bytes("012345678901234567890123", 24);
  PinoString replacement = LIT("0123456789abcdef");
  allocs = pino_stat_alloc_count;
  PinoString kept = pino_regex_replace(ident, miss, replacement);
  CHECK(pino_str_data(&kept) == pino_str_data(&miss) && miss.u.heap.owner->hdr.rc == 2);
  pino_str_release(miss);
  CHECK(str_is(kept, "012345678901234567890123"));
  pino_str_release(kept);
  PinoString small = pino_regex_replace(ident, LIT("123456abc"), replacement);
  CHECK(pino_str_is_inline(&small) && pino_str_is_ascii(&small) && str_is(small, "1234560123456789abcdef"));
  pino_str_release(small);
  check_owned_string(pino_regex_replace(ident, LIT("abc"), PINO_STR_EMPTY), "");
  CHECK(pino_stat_alloc_count == allocs);
#ifdef PINO_STATS
  uint64_t reallocs = pino_stat_realloc_count;
#endif
  PinoString replaced = pino_regex_replace(ident, prefix, replacement);
  CHECK(pino_stat_alloc_count == allocs + 1 && pino_str_is_ascii(&replaced));
  CHECK(pino_str_len(&replaced) == 18 * MATCHES - 2 && replaced.u.heap.owner->cap == pino_str_len(&replaced));
  CHECK(pino_str_data(&replaced)[pino_str_len(&replaced)] == '\0');
  PinoVec_string* all = pino_regex_find_all(ident, prefix);
  PinoVec_string* parts = pino_str_split(text, LIT("::"));
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == reallocs);
#endif
  PinoString general = pino_regex_replace(ref, prefix, replacement);
  CHECK(pino_str_eq(replaced, general));
  pino_str_release(general);
  pino_str_release(replaced);
  PinoVec_string* expected = pino_regex_find_all(ref, prefix);
  CHECK(all->len == MATCHES && all->cap == MATCHES && expected->len == MATCHES);
  CHECK(parts->len == PIECES && parts->cap == PIECES);
  for (int64_t i = 0; i < all->len && i < expected->len; i++) {
    CHECK(pino_str_eq(all->data[i], expected->data[i]));
  }
  for (int64_t i = 0; i < parts->len; i++) {
    CHECK(i % MATCHES < expected->len && pino_str_eq(parts->data[i], expected->data[i % MATCHES]));
  }
  pino_vec_string_release(expected);
  pino_vec_string_release(parts);
  pino_vec_string_release(all);
  pino_regex_release(ref);
  pino_regex_release(ident);
  pino_str_release(prefix);
  pino_str_release(text);

  parts = pino_str_split(LIT("aaa"), LIT("aa"));
  CHECK(parts->len == 2 && parts->cap == 2 && str_is(parts->data[0], "") && str_is(parts->data[1], "a"));
  pino_vec_string_release(parts);
  parts = pino_str_split(LIT("a::::"), LIT("::"));
  CHECK(parts->len == 3 && parts->cap == 3 && str_is(parts->data[0], "a") &&
        str_is(parts->data[1], "") && str_is(parts->data[2], ""));
  pino_vec_string_release(parts);
  parts = pino_str_split(LIT("abxaby"), LIT("abc"));
  CHECK(parts->len == 1 && parts->cap == 1 && str_is(parts->data[0], "abxaby"));
  pino_vec_string_release(parts);
}

static void test_regex_count(void) {
  test_identifier_vectors();
  check_ascii_run(LIT("[A-Za-z_][A-Za-z0-9_]*"));
  check_ascii_run(LIT("\\w+"));
  check_ascii_run(LIT("\\d+"));
  check_ascii_run(LIT("[a-z]+"));
  check_ascii_run(LIT("[ab][0-9]+"));
  check_ascii_run(LIT("a[ab]*"));
  check_ascii_run(LIT("[\\x00a]+"));
  check_ascii_run(LIT("[a-z]{1,}"));
  check_ascii_run(LIT("a[a ]*")); /* space extends but cannot start */
  check_ascii_run(LIT("[ a]b*")); /* every space starts another match */
  check_ascii_run(LIT("[ab][bc]*")); /* a new start can also be a continuation */
  check_regex_matches(LIT("[a-z]+?"), LIT("abc"), 3, "a");
  check_regex_matches(LIT("[a-z]{1,2}"), LIT("abc"), 2, "ab");
  check_regex_matches(LIT("[a-z][0-9]*$"), LIT("a1 b22"), 1, "b22");
  check_regex_matches(LIT("[a-z\xc3\xa9]+"), LIT("a\xc3\xa9"), 1, "a\xc3\xa9");
  PinoString email = LIT("\\w+@\\w+\\.com");
  check_regex_matches(email, LIT("a@b@c.com"), 1, "b@c.com");
  check_regex_matches(email, LIT("@@@.com"), 0, NULL);
  check_regex_matches(email, LIT("x@.com a@b.co invalid@@x.com"), 0, NULL);
  check_regex_matches(email, LIT("@@foo_bar@baz.comx@y.com"), 2, "foo_bar@baz.com");
  check_regex_matches(email, LIT("\xC3\xA9" "a@b.com\xC3\xA9" "_@0.com"), 2, "a@b.com");
  PinoRegex* nul = pino_regex_compile(LIT("[a-z]+\\x00!"), PINO_HERE);
  PinoVec_string* binary = pino_regex_find_all(nul, LIT("9abc\0!"));
  CHECK(pino_regex_count(nul, LIT("9abc\0!")) == 1 && binary->len == 1);
  CHECK(binary->len == 1 && pino_str_eq(binary->data[0], LIT("abc\0!")));
  pino_vec_string_release(binary);
  pino_regex_release(nul);
  check_regex_matches(LIT("[a@]+@x"), LIT("a@@x"), 1, "a@@x");
  check_regex_matches(LIT("[a-z]+@(?:b|bc)"), LIT("aa@bc"), 1, "aa@b");
  check_regex_matches(LIT("[a-z]+@.*?x"), LIT("aa@bb@xx"), 1, "aa@bb@x");
  check_regex_matches(LIT("[a-z]+(?:@x)?"), LIT("abc def@x"), 2, "abc");
  check_regex_matches(LIT("[a-z]+@x|[0-9]+"), LIT("123 abc@x"), 2, "123");
  check_regex_matches(LIT("[a-z\xC3\xA9]+@x"), LIT("\xC3\xA9" "a@x"), 1, "\xC3\xA9" "a@x");
  check_regex_matches(LIT("(?i)[a-z]+x"), LIT("aX"), 1, "aX");
  check_regex_matches(LIT("(?i)\\w+@\\w+\\.com"), LIT("Ab@cd.CoM"), 1, "Ab@cd.CoM");
  check_regex_matches(LIT("(?m)^"), LIT("a\nb\n"), 3, "");
  check_regex_matches(LIT("(?m)$"), LIT("a\nb\n"), 3, "");
  check_regex_matches(LIT("^"), LIT("abc"), 1, "");
  check_regex_matches(LIT("$"), LIT("abc"), 1, "");
  check_regex_matches(LIT("\\b"), LIT("ab cd"), 4, "");
  /* ASCII & multi-byte UTF-8 Pike VM \b word boundaries at start/middle/end */
  check_regex_matches(LIT("\\bfoo\\b"), LIT("foo"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("foo bar"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("bar foo"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("bar foo baz"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("xfoo foox"), 0, NULL);
  check_regex_matches(LIT("\\bfoo\\b"), LIT("\xC3\xA9" "foo\xF0\x9F\x8C\xB2"), 1, "foo");
  check_regex_matches(LIT("\\b\\w+\\b"), LIT("\xC3\xA9" "ab cd\xF0\x9F\x8C\xB2" "ef"), 3, "ab");
  {
    /* Verify mid-string from_pos with multi-byte rune directly before word boundary. */
    PinoRegex* wb = pino_regex_compile(LIT("\\bfoo\\b"), PINO_HERE);
    const char wb_utf8[] = "\xC3\xA9" "foo\xF0\x9F\x8C\xB2" "foo";
    size_t ms = 0, me = 0;
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 0, &ms, &me) && ms == 2 && me == 5);
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 2, &ms, &me) && ms == 2 && me == 5);
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 3, &ms, &me) && ms == 9 && me == 12);
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 9, &ms, &me) && ms == 9 && me == 12);
    pino_regex_release(wb);
  }
  /* Large NFA epsilon closure (> 32 states) exercising insertion-sort fallback to qsort */
  check_regex_matches(LIT("(?:a|b|c|d|e|f|g|h|i|j|k|l|m|n|o|p|q|r|s|t|u|v|w|x|y|z|0|1|2|3|4|5|6|7|8|9)Z"),
                      LIT("xx0Z yyZ zZ"), 3, "0Z");
  check_regex_matches(LIT("(?:a?){40}a{40}"), LIT("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), 1,
                      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  check_regex_matches(LIT("(?:[a-c]|[b-d]|[c-e]|[d-f]|[e-g]|[f-h]|[g-i]|[h-j]|[i-k]|[j-l]|[k-m]|[l-n]|"
                          "[m-o]|[n-p]|[o-q]|[p-r]|[q-s]|[r-t]|[s-u]|[t-v]|[u-w]|[v-x]|[w-y]|[x-z]|"
                          "[0-2]|[1-3]|[2-4]|[3-5]|[4-6]|[5-7]|[6-8]|[7-9]|[A-C]|[B-D]|[C-E])+!"),
                      LIT("99zB!"), 1, "99zB!");
  check_regex_matches(LIT(""), LIT(""), 1, "");
  check_regex_matches(LIT("a*"), LIT("baaac"), 3, "");
  check_regex_matches(LIT("a*"), LIT("aaa"), 1, "aaa");
  check_regex_matches(LIT("a*"), LIT("\xC3\xA9\xF0\x9F\x98\x80"), 3, "");
  check_regex_matches(LIT("a*b"), LIT("!!aaab"), 1, "aaab");
  check_regex_matches(LIT("ab"), LIT("ababab"), 3, "ab");
  check_regex_matches(LIT("aa"), LIT("aaa"), 1, "aa");
  check_regex_matches(LIT("(?:a?){25}a{25}"), LIT("aaaaaaaaaaaaaaaaaaaaaaaaa"), 1,
                      "aaaaaaaaaaaaaaaaaaaaaaaaa");

  /* Counting must not allocate or retain long slices. Only find_all owns them. */
  PinoRegex* ident = pino_regex_compile(LIT("[A-Za-z_][A-Za-z0-9_]*"), PINO_HERE);
  PinoString text = pino_str_concat(LIT("99!_123456789012345678901 a1234567890123456789012 "),
                                    LIT("a b c d e f g h i j k l m n o p q r s t u v w x y z A B C D E F"));
  CHECK(pino_regex_count(ident, text) == 34);
  uint64_t allocs = pino_stat_alloc_count;
  CHECK(pino_regex_count(ident, text) == 34);
  CHECK(pino_stat_alloc_count == allocs && text.u.heap.owner->hdr.rc == 1);
  PinoVec_string* all = pino_regex_find_all(ident, text);
  CHECK(all->len == 34 && all->cap == 34);
  CHECK(pino_str_is_inline(&all->data[0]) && str_is(all->data[0], "_123456789012345678901"));
  CHECK(!pino_str_is_inline(&all->data[1]) && all->data[1].u.heap.owner == text.u.heap.owner);
  pino_str_release(text);
  CHECK(str_is(all->data[1], "a1234567890123456789012") && str_is(all->data[33], "F"));
  pino_vec_string_release(all);
  pino_regex_release(ident);
}

/* The assertion (\b|\B) always succeeds and forces the reference through
 * the Pike VM. Compare offsets as well as materialized matches, including
 * searches that begin inside the run immediately preceding a separator. */
static void check_regex_prefilter(PinoString pattern, PinoString reference) {
  PinoRegex* fast = pino_regex_compile(pattern, PINO_HERE);
  PinoRegex* pike = pino_regex_compile(reference, PINO_HERE);
  const char suffix[] = "@b.com_2@x.com";
  char bytes[5 + sizeof(suffix)];
  memcpy(bytes + 5, suffix, sizeof(suffix));
  for (int i = 0; i < 3125; i++) {
    int digits = i;
    for (int j = 0; j < 5; j++) {
      bytes[j] = "a0@. "[digits % 5];
      digits /= 5;
    }
    size_t len = sizeof(bytes) - 1;
    size_t from = (size_t)i % 6;
    size_t s1 = 0, e1 = 0, s2 = 0, e2 = 0;
    bool found = pino_re_find_from(fast->prog, bytes, len, from, &s1, &e1);
    bool expected = pino_re_find_from(pike->prog, bytes, len, from, &s2, &e2);
    CHECK(found == expected && s1 == s2 && e1 == e2);
    PinoString text = PINO_STR_STATIC(bytes, (int64_t)len);
    PinoVec_string* all = pino_regex_find_all(fast, text);
    PinoVec_string* oracle = pino_regex_find_all(pike, text);
    CHECK(pino_regex_count(fast, text) == all->len && all->len == oracle->len);
    for (int64_t j = 0; j < all->len && j < oracle->len; j++) {
      CHECK(pino_str_eq(all->data[j], oracle->data[j]));
    }
    pino_vec_string_release(oracle);
    pino_vec_string_release(all);
  }
  pino_regex_release(pike);
  pino_regex_release(fast);
}

static void test_regex_prefilters(void) {
  check_regex_prefilter(LIT("\\w+@\\w+\\.com"), LIT("(?:\\b|\\B)\\w+@\\w+\\.com"));
  check_regex_prefilter(LIT("[A-Za-z_][A-Za-z0-9_]*"), LIT("(?:\\b|\\B)[A-Za-z_][A-Za-z0-9_]*"));

  /* A failing unbounded suffix must not be retried at every candidate. */
  char misses[32768];
  for (size_t i = 0; i < sizeof(misses); i += 2) {
    misses[i] = 'a';
    misses[i + 1] = '@';
  }
  PinoString text = PINO_STR_STATIC(misses, sizeof(misses));
  check_regex_matches(LIT("[a]+@[^!]*!"), text, 0, NULL);
  check_regex_matches(LIT("a@[^!]*!"), text, 0, NULL);
}

static void test_regex(void) {
  /* Assertions force Pike. The unanchored class patterns exercise lazy DFA
   * transitions on both sides of the 256-instruction scratch threshold. */
  char input[300];
  memset(input, 'a', sizeof input);
  const char* patterns[] = {"^[ab]{3}$", "[ab]{3}", "^[ab]{300}$", "[ab]{300}"};
  for (int i = 0; i < 4; i++) {
    int n = i < 2 ? 3 : 300;
    PinoRegex* re = pino_regex_compile(PINO_STR_STATIC(patterns[i], strlen(patterns[i])), PINO_HERE);
    uint64_t before = pino_stat_alloc_count;
    CHECK(pino_regex_has_match(re, PINO_STR_STATIC(input, n)));
    CHECK(!pino_regex_has_match(re, PINO_STR_STATIC(input, n - 1)));
    if (i == 0) CHECK(pino_stat_alloc_count == before);
    pino_regex_release(re);
  }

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

  /* ReOutBuf inline 22B SSO (0 heap allocs) and > 22B spill */
  {
    PinoRegex* rx = pino_regex_compile(LIT("[0-9]+"), PINO_HERE);
    /* Warm up lazy DFA states so subsequent allocation checks measure ReOutBuf only. */
    PinoString rx_warm = pino_regex_replace(rx, LIT("a1b22c333"), LIT("#"));
    pino_str_release(rx_warm);
    uint64_t a0 = pino_stat_alloc_count;
    PinoString r_short = pino_regex_replace(rx, LIT("a1b22c333"), LIT("#"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_short) && str_is(r_short, "a#b#c#"));
    pino_str_release(r_short);

    /* Exact 22-byte boundary: stays inline with 0 heap allocs. */
    PinoRegex* rx_x = pino_regex_compile(LIT("X"), PINO_HERE);
    a0 = pino_stat_alloc_count;
    PinoString r_22 = pino_regex_replace(rx_x, LIT("01234567890123456789X"), LIT("YZ"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_22));
    CHECK(str_is(r_22, "01234567890123456789YZ"));
    pino_str_release(r_22);

    /* Exact 23-byte spill: allocates heap buffer. */
    a0 = pino_stat_alloc_count;
    PinoString r_23 = pino_regex_replace(rx_x, LIT("01234567890123456789X"), LIT("YZW"));
    CHECK(pino_stat_alloc_count == a0 + 1 && !pino_str_is_inline(&r_23));
    CHECK(str_is(r_23, "01234567890123456789YZW"));
    pino_str_release(r_23);
    pino_regex_release(rx_x);

    /* Long input shrinking to <= 22 bytes stays inline with 0 heap allocs. */
    PinoRegex* rx_runs = pino_regex_compile(LIT("x+"), PINO_HERE);
    PinoString runs_warm = pino_regex_replace(rx_runs, LIT("axxxb"), LIT("-"));
    pino_str_release(runs_warm);
    a0 = pino_stat_alloc_count;
    PinoString r_shrink = pino_regex_replace(rx_runs, LIT("a" "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" "b"), LIT("-"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_shrink) && str_is(r_shrink, "a-b"));
    pino_str_release(r_shrink);
    pino_regex_release(rx_runs);

    /* Multi-chunk replacement crossing 22B mid-loop spills cleanly. */
    a0 = pino_stat_alloc_count;
    PinoString r_multi_in = pino_regex_replace(rx, LIT("aaaa1111bbbb2222cccc3333"), LIT("---"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_multi_in));
    CHECK(str_is(r_multi_in, "aaaa---bbbb---cccc---"));
    pino_str_release(r_multi_in);
    a0 = pino_stat_alloc_count;
    PinoString r_multi_sp = pino_regex_replace(rx, LIT("aaaa1111bbbb2222cccc3333"), LIT("----"));
    CHECK(pino_stat_alloc_count > a0 && !pino_str_is_inline(&r_multi_sp));
    CHECK(str_is(r_multi_sp, "aaaa----bbbb----cccc----"));
    pino_str_release(r_multi_sp);
    pino_regex_release(rx);

    /* Assert-free non-ASCII Pike VM matching (including non-zero from_pos). */
    PinoRegex* rx_u = pino_regex_compile(LIT("[a-z]+\xC3\xA9+"), PINO_HERE);
    PinoString u_text = LIT("xx\xF0\x9F\x8C\xB2" "caf\xC3\xA9\xC3\xA9!\xF0\x9F\x8C\xB2" "th\xC3\xA9.");
    PinoVec_string* u_all = pino_regex_find_all(rx_u, u_text);
    CHECK(u_all->len == 2);
    CHECK(str_is(u_all->data[0], "caf\xC3\xA9\xC3\xA9"));
    CHECK(str_is(u_all->data[1], "th\xC3\xA9"));
    pino_vec_string_release(u_all);
    pino_regex_release(rx_u);

    /* ReOutBuf or_all ASCII tag sealing parity (pure ASCII, scrubbed non-ASCII, retained non-ASCII, 22B boundary). */
    PinoRegex* rx_nonascii = pino_regex_compile(LIT("\xC3\xA9+"), PINO_HERE);
    PinoString scrubbed = pino_regex_replace(rx_nonascii, LIT("caf\xC3\xA9!"), LIT("e"));
    CHECK(pino_str_is_inline(&scrubbed) && pino_str_is_ascii(&scrubbed) && str_is(scrubbed, "cafe!"));
    pino_str_release(scrubbed);
    PinoString scrubbed_22 = pino_regex_replace(rx_nonascii, LIT("01234567890123456789\xC3\xA9!"), LIT("e"));
    CHECK(pino_str_is_inline(&scrubbed_22) && pino_str_is_ascii(&scrubbed_22));
    CHECK(str_is(scrubbed_22, "01234567890123456789e!"));
    pino_str_release(scrubbed_22);
    PinoString kept_nonascii = pino_regex_replace(rx_nonascii, LIT("\xC3\xA9" "x\xC3\xB1"), LIT("e"));
    CHECK(pino_str_is_inline(&kept_nonascii) && !pino_str_is_ascii(&kept_nonascii));
    CHECK(str_is(kept_nonascii, "ex\xC3\xB1"));
    pino_str_release(kept_nonascii);
    pino_regex_release(rx_nonascii);

    PinoRegex* rx_e = pino_regex_compile(LIT("e"), PINO_HERE);
    PinoString ascii_to_ascii = pino_regex_replace(rx_e, LIT("hello"), LIT("a"));
    CHECK(pino_str_is_inline(&ascii_to_ascii) && pino_str_is_ascii(&ascii_to_ascii) && str_is(ascii_to_ascii, "hallo"));
    pino_str_release(ascii_to_ascii);
    PinoString ascii_to_utf8 = pino_regex_replace(rx_e, LIT("hello"), LIT("\xC3\xA9"));
    CHECK(pino_str_is_inline(&ascii_to_utf8) && !pino_str_is_ascii(&ascii_to_utf8));
    CHECK(str_is(ascii_to_utf8, "h\xC3\xA9llo"));
    pino_str_release(ascii_to_utf8);
    PinoString utf8_22 = pino_regex_replace(rx_e, LIT("01234567890123456789e"), LIT("\xC3\xA9"));
    CHECK(pino_str_is_inline(&utf8_22) && !pino_str_is_ascii(&utf8_22));
    CHECK(str_is(utf8_22, "01234567890123456789\xC3\xA9"));
    pino_str_release(utf8_22);
    pino_regex_release(rx_e);

    /* ReOutBuf heap (> 22 B) pure-ASCII seal_ascii vs non-ASCII sealing parity. */
    PinoRegex* rx_nonascii_h = pino_regex_compile(LIT("\xC3\xA9+"), PINO_HERE);
    PinoString heap_scrubbed = pino_regex_replace(
        rx_nonascii_h, LIT("01234567890123456789012345\xC3\xA9" "6789"), LIT("e"));
    CHECK(!pino_str_is_inline(&heap_scrubbed) && pino_str_is_ascii(&heap_scrubbed));
    CHECK(str_is(heap_scrubbed, "01234567890123456789012345e6789"));
    pino_str_release(heap_scrubbed);
    PinoString heap_kept_start = pino_regex_replace(
        rx_nonascii_h, LIT("\xC3\xB1" "01234567890123456789012345\xC3\xA9"), LIT("e"));
    CHECK(!pino_str_is_inline(&heap_kept_start) && !pino_str_is_ascii(&heap_kept_start));
    CHECK(str_is(heap_kept_start, "\xC3\xB1" "01234567890123456789012345e"));
    pino_str_release(heap_kept_start);
    PinoString heap_kept_end = pino_regex_replace(
        rx_nonascii_h, LIT("01234567890123456789012345\xC3\xA9" "end\xC3\xB1"), LIT("e"));
    CHECK(!pino_str_is_inline(&heap_kept_end) && !pino_str_is_ascii(&heap_kept_end));
    CHECK(str_is(heap_kept_end, "01234567890123456789012345eend\xC3\xB1"));
    pino_str_release(heap_kept_end);
    pino_regex_release(rx_nonascii_h);

    PinoRegex* rx_e_h = pino_regex_compile(LIT("e"), PINO_HERE);
    PinoString heap_ascii = pino_regex_replace(
        rx_e_h, LIT("01234567890123456789012345e6789"), LIT("E"));
    CHECK(!pino_str_is_inline(&heap_ascii) && pino_str_is_ascii(&heap_ascii));
    CHECK(str_is(heap_ascii, "01234567890123456789012345E6789"));
    pino_str_release(heap_ascii);
    PinoString heap_spill_ascii = pino_regex_replace(
        rx_e_h, LIT("01234567890123456789e"), LIT("ABCDEF"));
    CHECK(!pino_str_is_inline(&heap_spill_ascii) && pino_str_is_ascii(&heap_spill_ascii));
    CHECK(str_is(heap_spill_ascii, "01234567890123456789ABCDEF"));
    pino_str_release(heap_spill_ascii);
    PinoString heap_spill_utf8 = pino_regex_replace(
        rx_e_h, LIT("01234567890123456789e"), LIT("ABC\xC3\xA9"));
    CHECK(!pino_str_is_inline(&heap_spill_utf8) && !pino_str_is_ascii(&heap_spill_utf8));
    CHECK(str_is(heap_spill_utf8, "01234567890123456789ABC\xC3\xA9"));
    pino_str_release(heap_spill_utf8);
    pino_regex_release(rx_e_h);

    /* ReDfa pc_slab & growable hash_slots (rehashes 64 -> 128 -> 256 -> 512+, zero leaks under PINO_FAIL_ON_LEAK=1). */
    PinoRegex* rx_slab = pino_regex_compile(LIT("a[ab]{10}c"), PINO_HERE);
    char slab_in[512];
    uint32_t lfsr = 0xACE1u;
    for (size_t i = 0; i < sizeof(slab_in) - 1; i++) {
      lfsr = lfsr * 1664525u + 1013904223u;
      slab_in[i] = ((lfsr >> 16) & 1u) ? 'a' : 'b';
    }
    slab_in[sizeof(slab_in) - 1] = 'd';
    CHECK(!pino_regex_has_match(rx_slab, PINO_STR_STATIC(slab_in, (int64_t)sizeof(slab_in))));
    slab_in[sizeof(slab_in) - 1] = 'c';
    slab_in[sizeof(slab_in) - 12] = 'a';
    CHECK(pino_regex_has_match(rx_slab, PINO_STR_STATIC(slab_in, (int64_t)sizeof(slab_in))));
    pino_regex_release(rx_slab);

    /* Deterministic sweep guaranteeing > 64 distinct DFA states for growable ReDfa.hash_slots rehashes. */
    uint64_t dfa_a0 = pino_stat_alloc_count;
    uint64_t dfa_f0 = pino_stat_dealloc_count;
    PinoRegex* rx_rehash = pino_regex_compile(LIT("a[ab]{7}c"), PINO_HERE);
    char rehash_in[256 * 9 + 16];
    size_t rpos = 0;
    for (int pat = 0; pat < 256; pat++) {
      rehash_in[rpos++] = 'a';
      for (int b = 0; b < 7; b++) {
        rehash_in[rpos++] = ((pat >> b) & 1) ? 'a' : 'b';
      }
      rehash_in[rpos++] = 'd';
    }
    CHECK(!pino_regex_has_match(rx_rehash, PINO_STR_STATIC(rehash_in, (int64_t)rpos)));
    rehash_in[rpos - 1] = 'c';
    CHECK(pino_regex_has_match(rx_rehash, PINO_STR_STATIC(rehash_in, (int64_t)rpos)));
    pino_regex_release(rx_rehash);
    CHECK(pino_stat_alloc_count - dfa_a0 == pino_stat_dealloc_count - dfa_f0);

    /* re_out_append SWAR high-bit scan parity on heap buffers (offsets 0..39). */
    PinoRegex* rx_swar = pino_regex_compile(LIT("Z"), PINO_HERE);
    PinoString repl_empty = PINO_STR_EMPTY;
    for (size_t pos = 0; pos < 40u; pos++) {
      /* Pure ASCII prefix/suffix around 'Z' (non-ASCII flag cleared -> stays ASCII). */
      char ascii_in[42];
      memset(ascii_in, 'a', 41u);
      ascii_in[40u] = 'Z';
      ascii_in[41u] = '\0';
      PinoString ascii_src = PINO_STR_STATIC(ascii_in, 41);
      PinoString ascii_out = pino_regex_replace(rx_swar, ascii_src, repl_empty);
      CHECK(!pino_str_is_inline(&ascii_out) && pino_str_is_ascii(&ascii_out));
      CHECK(pino_str_len(&ascii_out) == 40 && memcmp(pino_str_data(&ascii_out), ascii_in, 40u) == 0);
      pino_str_release(ascii_out);

      /* Non-ASCII 2-byte UTF-8 ("é") placed at every offset 0..39 before 'Z'. */
      char utf8_in[43];
      memset(utf8_in, 'a', 41u);
      utf8_in[pos] = (char)0xC3u;
      utf8_in[pos + 1u] = (char)0xA9u;
      utf8_in[41u] = 'Z';
      utf8_in[42u] = '\0';
      PinoString utf8_src = PINO_STR_STATIC(utf8_in, 42);
      PinoString utf8_out = pino_regex_replace(rx_swar, utf8_src, repl_empty);
      CHECK(!pino_str_is_inline(&utf8_out) && !pino_str_is_ascii(&utf8_out));
      CHECK(pino_str_len(&utf8_out) == 41 && memcmp(pino_str_data(&utf8_out), utf8_in, 41u) == 0);
      pino_str_release(utf8_out);

      /* Replacement carrying non-ASCII byte after a heap ASCII prefix. */
      if (pos == 0u) {
        PinoString utf8_repl = pino_regex_replace(rx_swar, ascii_src, LIT("x\xC3\xA9y"));
        CHECK(!pino_str_is_inline(&utf8_repl) && !pino_str_is_ascii(&utf8_repl));
        CHECK(pino_str_len(&utf8_repl) == 44 && memcmp(pino_str_data(&utf8_repl), ascii_in, 40u) == 0 &&
              memcmp(pino_str_data(&utf8_repl) + 40u, "x\xC3\xA9y", 4u) == 0);
        pino_str_release(utf8_repl);
      }
    }
    /* Force !src_ascii on a pure-ASCII replacement slice to exercise the SWAR loop directly. */
    {
      PinoString pure_ascii_src = LIT("0123456789012345678901234567890123456789Z");
      PinoString non_ascii_repl = pino_str_from_bytes("012345678901234567890123456789\xC3\xA9", 32);
      CHECK(!pino_str_is_ascii(&non_ascii_repl));
      PinoString out_mixed = pino_regex_replace(rx_swar, pure_ascii_src, non_ascii_repl);
      CHECK(!pino_str_is_inline(&out_mixed) && !pino_str_is_ascii(&out_mixed));
      CHECK(pino_str_len(&out_mixed) == 72 &&
            memcmp(pino_str_data(&out_mixed) + 40, "012345678901234567890123456789\xC3\xA9", 32u) == 0);
      pino_str_release(out_mixed);
      pino_str_release(non_ascii_repl);
    }
    pino_regex_release(rx_swar);
  }

  /* AEGIS-B-01: reject nested quantifier expansion and excessive group nesting depth. */
  {
    char err_buf[512];
    PinoReProg* p_bad1 = pino_re_compile("((a{100}){100}){100}", 20, err_buf, sizeof err_buf);
    CHECK(p_bad1 == NULL && contains(err_buf, "compiled size limit"));

    PinoReProg* p_bad2 = pino_re_compile("([a-z]{100}){100}", 17, err_buf, sizeof err_buf);
    CHECK(p_bad2 == NULL && contains(err_buf, "character class limit"));

    /* 25 nested x2 quantifiers would blow up an unmemoized cost checker (2^25). */
    char exp_pat[256];
    size_t ep = 0;
    for (int i = 0; i < 25; i++) exp_pat[ep++] = '(';
    exp_pat[ep++] = 'a';
    for (int i = 0; i < 25; i++) {
      memcpy(exp_pat + ep, "){2}", 4);
      ep += 4;
    }
    exp_pat[ep] = '\0';
    PinoReProg* p_bad3 = pino_re_compile(exp_pat, ep, err_buf, sizeof err_buf);
    CHECK(p_bad3 == NULL && contains(err_buf, "compiled size limit"));

    /* Valid nested quantifier within budget (1000 instructions). */
    PinoReProg* p_ok = pino_re_compile("((a{10}){10}){10}", 17, err_buf, sizeof err_buf);
    CHECK(p_ok != NULL);
    if (p_ok != NULL) pino_re_free(p_ok);

    /* Nesting depth boundary: 128 compiles, 129 rejected. */
    char deep[320];
    for (int i = 0; i < 128; i++) deep[i] = '(';
    deep[128] = 'a';
    for (int i = 0; i < 128; i++) deep[129 + i] = ')';
    deep[257] = '\0';
    PinoReProg* p_d128 = pino_re_compile(deep, 257, err_buf, sizeof err_buf);
    CHECK(p_d128 != NULL && pino_re_has_match(p_d128, "a", 1));
    if (p_d128 != NULL) pino_re_free(p_d128);

    for (int i = 0; i < 129; i++) deep[i] = '(';
    deep[129] = 'a';
    for (int i = 0; i < 129; i++) deep[130 + i] = ')';
    deep[259] = '\0';
    PinoReProg* p_d129 = pino_re_compile(deep, 259, err_buf, sizeof err_buf);
    CHECK(p_d129 == NULL && contains(err_buf, "nesting depth"));
  }
}
