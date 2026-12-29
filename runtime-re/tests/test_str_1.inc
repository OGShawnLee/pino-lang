/* Core string, UTF-8 SWAR boundary, and owned-append tests. */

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
  /* ASCII fast path: short inline & long heap with PINO_FLAG_ASCII, plus mixed UTF-8 (E-acute, sharp-s) */
  allocs_before = pino_stat_alloc_count;
  PinoString lo_a = pino_str_lower(LIT("Hello, WORLD! 123"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&lo_a) && pino_str_is_ascii(&lo_a));
  CHECK(str_is(lo_a, "hello, world! 123"));
  PinoString up_a = pino_str_upper(lo_a);
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&up_a) && pino_str_is_ascii(&up_a));
  CHECK(str_is(up_a, "HELLO, WORLD! 123"));
  pino_str_release(up_a);
  pino_str_release(lo_a);
  PinoString long_ascii = pino_str_to_owned(LIT("AbCdEfGhIjKlMnOpQrStUvWxYz_0123456789"));
  CHECK(!pino_str_is_inline(&long_ascii) && pino_str_is_ascii(&long_ascii));
  PinoString long_lo = pino_str_lower(long_ascii);
  PinoString long_up = pino_str_upper(long_lo);
  CHECK(!pino_str_is_inline(&long_lo) && pino_str_is_ascii(&long_lo));
  CHECK(str_is(long_lo, "abcdefghijklmnopqrstuvwxyz_0123456789"));
  CHECK(!pino_str_is_inline(&long_up) && pino_str_is_ascii(&long_up));
  CHECK(str_is(long_up, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789"));
  pino_str_release(long_up);
  pino_str_release(long_lo);
  pino_str_release(long_ascii);
  PinoString mix_lo = pino_str_lower(LIT("A\xC3\x89z\xC3\x9F-X"));
  PinoString mix_up = pino_str_upper(mix_lo);
  CHECK(str_is(mix_lo, "a\xC3\xA9z\xC3\x9F-x"));
  CHECK(str_is(mix_up, "A\xC3\x89Z\xC3\x9F-X"));
  pino_str_release(mix_up);
  pino_str_release(mix_lo);
  PinoString long_mix = pino_str_to_owned(LIT("Prefix_AbC_\xC3\x89\xC3\x9F_Suffix_XyZ_12345"));
  PinoString long_mix_lo = pino_str_lower(long_mix);
  PinoString long_mix_up = pino_str_upper(long_mix_lo);
  CHECK(!pino_str_is_inline(&long_mix_lo) && !pino_str_is_ascii(&long_mix_lo));
  CHECK(str_is(long_mix_lo, "prefix_abc_\xC3\xA9\xC3\x9F_suffix_xyz_12345"));
  CHECK(!pino_str_is_inline(&long_mix_up) && !pino_str_is_ascii(&long_mix_up));
  CHECK(str_is(long_mix_up, "PREFIX_ABC_\xC3\x89\xC3\x9F_SUFFIX_XYZ_12345"));
  pino_str_release(long_mix_up);
  pino_str_release(long_mix_lo);
  pino_str_release(long_mix);
  /* SWAR map_case_ascii across lengths 0..40 with boundary ASCII bytes. */
  {
    static const unsigned char k_bounds[] = {'@', 'A', 'Z', '[', '`', 'a', 'z', '{', 0x00, 0x7F};
    const size_t nb = sizeof(k_bounds) / sizeof(k_bounds[0]);
    for (size_t shift = 0; shift < nb; shift++) {
      char raw[40];
      char exp_lo[40];
      char exp_up[40];
      for (size_t i = 0; i < 40; i++) {
        unsigned char c = k_bounds[(i + shift) % nb];
        raw[i] = (char)c;
        exp_lo[i] = (char)((c >= 'A' && c <= 'Z') ? (c + 32u) : c);
        exp_up[i] = (char)((c >= 'a' && c <= 'z') ? (c - 32u) : c);
      }
      for (int64_t len = 0; len <= 40; len++) {
        PinoString src = pino_str_from_bytes(raw, len);
        CHECK(pino_str_is_ascii(&src));
        PinoString l = pino_str_lower(src);
        PinoString u = pino_str_upper(src);
        CHECK(pino_str_is_ascii(&l) && pino_str_len(&l) == len);
        CHECK(pino_str_is_ascii(&u) && pino_str_len(&u) == len);
        CHECK(len == 0 || memcmp(pino_str_data(&l), exp_lo, (size_t)len) == 0);
        CHECK(len == 0 || memcmp(pino_str_data(&u), exp_up, (size_t)len) == 0);
        pino_str_release(u);
        pino_str_release(l);
        pino_str_release(src);
      }
    }
  }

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

  /* find_bytes edge cases: embedded NUL, 1-byte needle, end-of-haystack match, repeated prefix */
  CHECK(pino_str_index_of(text, LIT("o")) == 0);
  CHECK(pino_str_index_of(text, LIT("w")) == 5);
  CHECK(pino_str_index_of(text, LIT("e")) == 2);
  CHECK(pino_str_index_of(LIT("xyz!"), LIT("!")) == 3);
  CHECK(pino_str_index_of(LIT("xyz!"), LIT("?")) == -1);
  CHECK(pino_str_index_of(LIT("hello_end"), LIT("_end")) == 5);
  CHECK(!pino_str_contains(LIT("hello_en"), LIT("_end")));
  CHECK(pino_str_index_of(LIT("aaaaab"), LIT("aaab")) == 2);
  CHECK(pino_str_index_of(LIT("abababac"), LIT("abac")) == 4);
  CHECK(!pino_str_contains(LIT("abababab"), LIT("abac")));
  /* nl == 2 and nl >= 3 repeated-prefix needles */
  CHECK(pino_str_index_of(LIT("aaaaaXab"), LIT("ab")) == 6);
  CHECK(pino_str_index_of(LIT("aaaab"), LIT("ac")) == -1);
  CHECK(pino_str_index_of(LIT("aaaa"), LIT("aa")) == 0);
  CHECK(pino_str_index_of(LIT("aa"), LIT("ab")) == -1);
  CHECK(pino_str_index_of(LIT("aaaaaaaXaaab"), LIT("aaab")) == 8);
  CHECK(pino_str_index_of(LIT("aaaaaaaa"), LIT("aaab")) == -1);
  CHECK(pino_str_index_of(LIT("a\xC3\xA9""a\xC3\xA9""ab"), LIT("a\xC3\xA9""ab")) == 2);
  CHECK(pino_str_index_of(LIT("abXabXaba"), LIT("aba")) == 6);
  {
    const char nul_hay[] = "ab\0cd\0ef\xFF\0\x80z";
    PinoString nh = PINO_STR_STATIC(nul_hay, (int64_t)(sizeof(nul_hay) - 1));
    CHECK(pino_str_index_of(nh, LIT("\0")) == 2);
    CHECK(pino_str_index_of(nh, LIT("\0ef")) == 5);
    CHECK(!pino_str_contains(nh, LIT("\0eg")));
    CHECK(pino_str_index_of(nh, LIT("\xFF\0\x80z")) == 8);
    CHECK(pino_str_index_of(nh, LIT("z")) == 10); /* rune index: \x80 is a UTF-8 continuation byte */
    const char nul_rep[] = "a\0a\0ab";
    PinoString nr = PINO_STR_STATIC(nul_rep, (int64_t)(sizeof(nul_rep) - 1));
    CHECK(pino_str_index_of(nr, LIT("a\0ab")) == 2);
    CHECK(pino_str_contains(nr, LIT("ab")));
    CHECK(!pino_str_contains(nr, LIT("abc")));
  }

  /* replace */
  allocs_before = pino_stat_alloc_count;
  PinoString rep = pino_str_replace(text, LIT("one"), LIT("1"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rep));
  CHECK(str_is(rep, "1 two 1"));
  pino_str_release(rep);
  allocs_before = pino_stat_alloc_count;
  PinoString rep_eq = pino_str_replace(text, LIT("one"), LIT("ONE"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rep_eq));
  CHECK(str_is(rep_eq, "ONE two ONE"));
  pino_str_release(rep_eq);
  PinoString none = pino_str_replace(long_hw, LIT("zzz"), LIT("y"));
  CHECK(!pino_str_is_inline(&none) && none.u.heap.owner == long_hw.u.heap.owner);
  pino_str_release(none);
  PinoString del = pino_str_replace(LIT("a-b-c"), LIT("-"), PINO_STR_EMPTY);
  CHECK(pino_str_is_inline(&del) && str_is(del, "abc"));
  pino_str_release(del);
  /* single-pass replace: inline -> heap growth, heap equal-length, heap -> inline shrink, heap -> empty */
  PinoString grow_rep = pino_str_replace(LIT("aaaaaaaaaaaa"), LIT("a"), LIT("XYZ"));
  CHECK(!pino_str_is_inline(&grow_rep) && str_is(grow_rep, "XYZXYZXYZXYZXYZXYZXYZXYZXYZXYZXYZXYZ"));
  pino_str_release(grow_rep);
  PinoString eq_long = pino_str_replace(long_hw, LIT("world"), LIT("WORLD"));
  CHECK(!pino_str_is_inline(&eq_long) && str_is(eq_long, "hello WORLD from a heap string buffer"));
  pino_str_release(eq_long);
  PinoString shrink_rep = pino_str_replace(long_hw, LIT("hello world from a heap string "), LIT("ok:"));
  CHECK(pino_str_is_inline(&shrink_rep) && str_is(shrink_rep, "ok:buffer"));
  pino_str_release(shrink_rep);
  PinoString all_del = pino_str_replace(LIT("xxxxxx"), LIT("xx"), PINO_STR_EMPTY);
  CHECK(pino_str_len(&all_del) == 0 && !pino_str_is_inline(&all_del));
  pino_str_release(all_del);
  PinoString utf8_literal = LIT("hello\xc3\xa9");
  CHECK(!pino_str_is_ascii(&utf8_literal) && pino_str_rune_len(utf8_literal) == 6);
  for (int n = 0; n < 40; n++) {
    char bytes[40];
    memset(bytes, 'a', sizeof bytes);
    PinoString hay = PINO_STR_STATIC(bytes, n);
    CHECK(pino_str_last_index_of(hay, LIT("")) == n);
    CHECK(pino_str_last_index_of(hay, LIT("aaa")) == (n < 3 ? -1 : n - 3));
    CHECK(pino_str_last_index_of(hay, LIT("aab")) == -1);
    for (int pos = 0; pos < n; pos++) {
      const unsigned char markers[] = {0, 0x80, 0xff};
      for (size_t k = 0; k < sizeof markers; k++) {
        bytes[pos] = (char)markers[k];
        CHECK(pino_str_last_index_of(hay, PINO_STR_STATIC(bytes + pos, 1)) == pos);
        if (pos >= 2) CHECK(pino_str_last_index_of(hay, PINO_STR_STATIC(bytes + pos - 2, 3)) == pos - 2);
      }
      bytes[pos] = 'a';
    }
  }

  /* last_index_of single-byte and multi-byte fast paths */
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("a")) == 4);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("b")) == 3);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("z")) == -1);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("ba")) == 3);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("ab")) == 2);
  CHECK(pino_str_last_index_of(LIT("ab"), LIT("abc")) == -1);

  /* 2-byte SWAR prefilter: repeated prefix with matching/non-matching last byte and UTF-8 rune offsets */
  {
    const char rep_hay[] = "axxxxxxxxxxxxxxxxxxxxxxxxxxxabcy";
    PinoString rh = PINO_STR_STATIC(rep_hay, (int64_t)(sizeof(rep_hay) - 1));
    CHECK(pino_str_last_index_of(rh, LIT("ab")) == 28);
    CHECK(pino_str_last_index_of(rh, LIT("ac")) == -1);
    CHECK(pino_str_last_index_of(rh, LIT("ay")) == -1);
    CHECK(pino_str_last_index_of(rh, LIT("ax")) == 0);
    CHECK(pino_str_last_index_of(rh, LIT("abc")) == 28);
    CHECK(pino_str_last_index_of(rh, LIT("axc")) == -1);
    CHECK(pino_str_last_index_of(rh, LIT("cy")) == 30);

    const char mid_diff[] = "aaaaaaaaaaaaaaaaabcaaaaaaaaaaaaz";
    PinoString md = PINO_STR_STATIC(mid_diff, (int64_t)(sizeof(mid_diff) - 1));
    CHECK(pino_str_last_index_of(md, LIT("az")) == 30);
    CHECK(pino_str_last_index_of(md, LIT("aaz")) == 29);
    CHECK(pino_str_last_index_of(md, LIT("axz")) == -1);
    CHECK(pino_str_last_index_of(md, LIT("abcz")) == -1);
    CHECK(pino_str_last_index_of(md, LIT("aaabc")) == 14);

    /* Non-ASCII repeated prefix with 2-byte SWAR window and rune count return. */
    PinoString u_hay = LIT("\xC3\xA9" "aaaaaaaaaaaaaaa\xF0\x9F\x8C\xB2" "aZaaaaaaaaaa");
    CHECK(pino_str_last_index_of(u_hay, LIT("aZ")) == 17);
    CHECK(pino_str_last_index_of(u_hay, LIT("a\xF0\x9F\x8C\xB2")) == 15);
    CHECK(pino_str_last_index_of(u_hay, LIT("aX")) == -1);
  }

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

static int64_t ref_count_runes(const char* p, int64_t len) {
  int64_t n = 0;
  for (int64_t i = 0; i < len; i++) {
    if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) n++;
  }
  return n;
}

static int64_t ref_rune_to_byte(const char* p, int64_t len, int64_t rune_index) {
  int64_t seen = 0;
  for (int64_t i = 0; i < len; i++) {
    if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) {
      if (seen == rune_index) return i;
      seen++;
    }
  }
  return len;
}

static void test_utf8_swar_boundaries(void) {
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;

  const char* glyphs[4] = {
      "x",                    /* 1-byte */
      "\xC3\xA9",             /* 2-byte U+00E9 */
      "\xE2\x82\xAC",         /* 3-byte U+20AC */
      "\xF0\x9F\x8C\xB2"      /* 4-byte U+1F332 */
  };
  const int widths[4] = {1, 2, 3, 4};

  /* 1/2/3/4-byte runes crossing every 8-byte boundary across offsets 0..39. */
  char buf[160];
  for (int gi = 0; gi < 4; gi++) {
    const char* g = glyphs[gi];
    int w = widths[gi];
    for (int pad = 0; pad <= 39; pad++) {
      int pos = 0;
      for (int i = 0; i < pad; i++) buf[pos++] = (char)('a' + (i % 26));
      for (int r = 0; r < 6; r++) {
        memcpy(buf + pos, g, (size_t)w);
        pos += w;
      }
      /* Ensure a non-ASCII byte is present even for gi == 0 to force the SWAR path. */
      if (gi == 0) {
        memcpy(buf + pos, "\xC3\xA9", 2);
        pos += 2;
      }
      buf[pos++] = 'Z';
      buf[pos] = '\0';

      PinoString s = pino_str_from_bytes(buf, pos);
      int64_t expected_runes = ref_count_runes(buf, pos);
      CHECK(pino_str_rune_len(s) == expected_runes);

      for (int64_t ri = 0; ri < expected_runes; ri++) {
        int64_t off = ref_rune_to_byte(buf, pos, ri);
        int used = 0;
        int32_t expected_r = pino_utf8_decode(buf + off, buf + pos, &used);
        CHECK(pino_str_get_rune(s, ri, PINO_HERE) == expected_r);
      }

      /* Exercise substring across start/end 8-byte boundaries. */
      int64_t start = pad > 2 ? pad - 2 : 0;
      int64_t sub_len = expected_runes - start > 5 ? 5 : expected_runes - start;
      PinoString sub = pino_str_substring(s, start, sub_len, PINO_HERE);
      int64_t b0 = ref_rune_to_byte(buf, pos, start);
      int64_t b1 = ref_rune_to_byte(buf, pos, start + sub_len);
      CHECK(pino_str_len(&sub) == b1 - b0);
      CHECK(memcmp(pino_str_data(&sub), buf + b0, (size_t)(b1 - b0)) == 0);
      pino_str_release(sub);

      /* index_of / last_index_of count runes via SWAR count_runes. */
      CHECK(pino_str_index_of(s, LIT("Z")) == expected_runes - 1);
      CHECK(pino_str_last_index_of(s, LIT("Z")) == expected_runes - 1);
      pino_str_release(s);
    }
  }

  /* Mixed 1/2/3/4-byte pattern starting at offsets 0..15 with lengths 0..64. */
  const char mixed[] = "a\xC3\xA9" "b\xE2\x82\xAC" "c\xF0\x9F\x8C\xB2" "d\xC3\xA9\xE2\x82\xAC\xF0\x9F\x8C\xB2"
                       "0123456789\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xC3\xA9\xE2\x82\xAC" "xyz\xC3\xA9\xE2\x82\xAC";
  int mixed_len = (int)sizeof(mixed) - 1;
  PinoString ms = pino_str_from_bytes(mixed, mixed_len);
  int64_t mr = ref_count_runes(mixed, mixed_len);
  CHECK(pino_str_rune_len(ms) == mr);
  for (int64_t ri = 0; ri < mr; ri++) {
    int64_t off = ref_rune_to_byte(mixed, mixed_len, ri);
    int used = 0;
    CHECK(pino_str_get_rune(ms, ri, PINO_HERE) == pino_utf8_decode(mixed + off, mixed + mixed_len, &used));
  }
  pino_str_release(ms);

  /* Continuation-only 8-byte chunk edge case (chunk_runes == 0). */
  for (int pad = 0; pad <= 9; pad++) {
    int pos = 0;
    for (int i = 0; i < pad; i++) buf[pos++] = 'A';
    for (int i = 0; i < 16; i++) buf[pos++] = (char)(0x80u + (unsigned)i);
    buf[pos++] = 'B';
    PinoString cs = pino_str_from_bytes(buf, pos);
    CHECK(pino_str_rune_len(cs) == pad + 1);
    CHECK(pino_str_get_rune(cs, pad, PINO_HERE) == 'B');
    pino_str_release(cs);
  }

  /* Leading continuation-only chunk before first rune. */
  memset(buf, 0x80, 16);
  buf[16] = 'Q';
  PinoString lead_cont = pino_str_from_bytes(buf, 17);
  CHECK(pino_str_rune_len(lead_cont) == 1);
  CHECK(pino_str_get_rune(lead_cont, 0, PINO_HERE) == 'Q');
  pino_str_release(lead_cont);

  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
}

static void test_string_append_lit_i64_lit(void) {
  uint64_t allocs = pino_stat_alloc_count;
  PinoString s = pino_str_append_lit_i64_lit(PINO_STR_EMPTY, "[", 1, INT64_MIN, "]", 1);
  CHECK(str_is(s, "[-9223372036854775808]") && pino_str_is_inline(&s) && pino_str_is_ascii(&s));
  CHECK(pino_stat_alloc_count == allocs && pino_str_data(&s)[22] == '\0');
  s = pino_str_append_lit_i64_lit(s, NULL, 0, 0, NULL, 0);
  CHECK(str_is(s, "[-9223372036854775808]0") && pino_stat_alloc_count == allocs + 1);
  CHECK(s.u.heap.owner->used == 23 && pino_str_is_ascii(&s));

  /* Both borrowed spans must survive growth of the unique destination. */
  const char* data = pino_str_data(&s);
#ifdef PINO_STATS
  uint64_t reallocs = pino_stat_realloc_count;
#endif
  s = pino_str_append_lit_i64_lit(s, data, 2, INT64_MAX, data + 21, 2);
  CHECK(str_is(s, "[-9223372036854775808]0[-9223372036854775807]0"));
  CHECK(s.u.heap.owner->used == 46 && s.u.heap.owner->hdr.rc == 1);
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == reallocs + 1);
#endif
  PinoString saved = pino_str_retain(s);
  s = pino_str_append_lit_i64_lit(s, "(", 1, -5, "\xc3\xa9", 2);
  CHECK(s.u.heap.owner != saved.u.heap.owner && saved.u.heap.owner->hdr.rc == 1);
  CHECK(str_is(saved, "[-9223372036854775808]0[-9223372036854775807]0") && pino_str_is_ascii(&saved));
  CHECK(!pino_str_is_ascii(&s) && pino_str_rune_len(s) == 50);
  CHECK(!memcmp(pino_str_data(&s) + 46, "(-5\xc3\xa9", 6));
  pino_str_release(saved);
  pino_str_release(s);

  s = pino_str_append_lit_i64_lit(LIT("a"), "\xc3\xa9", 2, 0, "!", 1);
  CHECK(pino_str_is_inline(&s) && !pino_str_is_ascii(&s) && str_is(s, "a\xc3\xa9" "0!"));
  s = pino_str_append_lit_i64_lit(s, pino_str_data(&s), 3, 7, pino_str_data(&s) + 4, 1);
  CHECK(str_is(s, "a\xc3\xa9" "0!a\xc3\xa9" "7!") && !pino_str_is_ascii(&s));
  pino_str_release(s);

  /* Compact a unique slice, rebase both views and reuse spare capacity. */
  PinoStrBuf* buf = pino_strbuf_alloc(128);
  memcpy(buf->data, "skip:abcdefghijklmnopqrstuvwx", 29);
  PinoString full = pino_strbuf_seal_ascii(buf, 29);
  s = pino_str_slice_from(&full, 5, 24);
  pino_str_release(full);
  allocs = pino_stat_alloc_count;
  data = pino_str_data(&s);
  s = pino_str_append_lit_i64_lit(s, data + 1, 3, 42, data + 21, 3);
  CHECK(s.u.heap.owner == buf && str_is(s, "abcdefghijklmnopqrstuvwxbcd42vwx"));
  s = pino_str_append_lit_i64_lit(s, "<", 1, -123, ">", 1);
  CHECK(s.u.heap.owner == buf && str_is(s, "abcdefghijklmnopqrstuvwxbcd42vwx<-123>"));
  CHECK(pino_stat_alloc_count == allocs && pino_str_data(&s)[pino_str_len(&s)] == '\0');
  pino_str_release(s);
}

static void test_string_append_owned(void) {
  test_string_append_lit_i64_lit();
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

  /* 9. AEGIS-A-08: ownerless byte view aliasing uniquely owned destination buffer. */
  {
    PinoStrBuf* vbuf = pino_strbuf_alloc(32);
    memcpy(vbuf->data, "abcdefghijklmnopqrstuvwxyz012345", 32);
    PinoString dst = pino_strbuf_seal_ascii(vbuf, 32);
    PinoString view = PINO_STR_STATIC(pino_str_data(&dst), 32);
    CHECK(!pino_str_is_inline(&view) && view.u.heap.owner == NULL);
    /* Appending 32 bytes forces strbuf_grow reallocation past cap == 32. */
    dst = pino_str_append_owned(dst, view);
    CHECK(str_is(dst, "abcdefghijklmnopqrstuvwxyz012345abcdefghijklmnopqrstuvwxyz012345"));
    CHECK(pino_str_is_ascii(&dst) && dst.u.heap.owner->hdr.rc == 1);
    pino_str_release(dst);

    /* Empty slice retaining a heap owner with ownerless view pointing into that owner. */
    PinoStrBuf* ebuf = pino_strbuf_alloc(28);
    memcpy(ebuf->data, "0123456789ABCDEFGHIJKLMNOPQR", 28);
    PinoString efull = pino_strbuf_seal_ascii(ebuf, 28);
    PinoString eempty = pino_str_make_heap(ebuf, ebuf->data, 0);
    pino_rc_inc(&ebuf->hdr);
    pino_str_release(efull);
    PinoString eview = PINO_STR_STATIC(ebuf->data, 28);
    PinoString eres = pino_str_append_owned(eempty, eview);
    CHECK(str_is(eres, "0123456789ABCDEFGHIJKLMNOPQR"));
    CHECK(!pino_str_is_inline(&eres) && eres.u.heap.owner != NULL && eres.u.heap.owner != ebuf);
    pino_str_release(eres);
  }
}
