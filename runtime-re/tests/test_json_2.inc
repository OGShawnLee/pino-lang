/* JSON writer tests (section 9) and top-level test_json() leak check (section 10). */
/* Included under #ifdef PINO_TEST_JSON from test_runtime.c. */

static void test_json_writer(void) {
  /* 9. Writer SSO fast path, escaping, UTF-8 preservation, number formatting, and non-finite rejection. */
  {
    /* Short output (<= 22 bytes) uses inline SSO with 0 heap allocations. */
    uint64_t a0 = pino_stat_alloc_count;
    PinoJsonWriter w;
    pino_json_writer_init(&w);
    CHECK(pino_json_write_array_begin(&w));
    CHECK(pino_json_write_null(&w));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_bool(&w, true));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_bool(&w, false));
    CHECK(pino_json_write_array_end(&w));
    PinoString short_out = pino_json_writer_finish(&w);
    CHECK(pino_stat_alloc_count == a0);
    CHECK(pino_str_is_inline(&short_out));
    CHECK(str_is(short_out, "[null,true,false]"));
    pino_str_release(short_out);

    /* All control bytes 0x00..0x1F plus quotes, backslashes, HTML chars, U+2028/U+2029, emoji. */
    char ctrl[32];
    for (int i = 0; i < 32; i++) ctrl[i] = (char)i;
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, ctrl, 32u));
    PinoString ctrl_out = pino_json_writer_finish(&w);
    CHECK(str_is(ctrl_out,
                 "\"\\u0000\\u0001\\u0002\\u0003\\u0004\\u0005\\u0006\\u0007"
                 "\\b\\t\\n\\u000b\\f\\r\\u000e\\u000f"
                 "\\u0010\\u0011\\u0012\\u0013\\u0014\\u0015\\u0016\\u0017"
                 "\\u0018\\u0019\\u001a\\u001b\\u001c\\u001d\\u001e\\u001f\""));
    pino_str_release(ctrl_out);

    /* Ten short escapes fill SSO exactly. The eleventh must move the prefix. */
    for (size_t n = 10u; n <= 11u; n++) {
      char raw[11], expected[25];
      memset(raw, '\n', n);
      expected[0] = '"';
      for (size_t j = 0; j < n; j++) memcpy(expected + 1u + j * 2u, "\\n", 2u);
      expected[1u + 2u * n] = '"';
      expected[2u + 2u * n] = '\0';
      pino_json_writer_init(&w);
      CHECK(pino_json_write_string(&w, raw, n));
      CHECK((w.buf == NULL) == (n == 10u));
      check_owned_string(pino_json_writer_finish(&w), expected);
    }

    /* Cross multiple growth boundaries with a prefix, NULs and mixed UTF-8 runs. */
    {
      static const char input[] = "\0\x1f\n\"\\\xc3\xa9-0123456789-";
      static const char escaped[] = "\\u0000\\u001f\\n\\\"\\\\\xc3\xa9-0123456789-";
      enum { REPEATS = 257 };
      char raw[REPEATS * (sizeof input - 1u)];
      char expected[REPEATS * (sizeof escaped - 1u) + 5u];
      memcpy(expected, "[\"", 2u);
      for (size_t j = 0; j < REPEATS; j++) {
        memcpy(raw + j * (sizeof input - 1u), input, sizeof input - 1u);
        memcpy(expected + 2u + j * (sizeof escaped - 1u), escaped, sizeof escaped - 1u);
      }
      memcpy(expected + sizeof expected - 3u, "\"]", 3u);
      pino_json_writer_init(&w);
      CHECK(!pino_json_write_string(&w, raw, SIZE_MAX));
      CHECK(pino_json_write_array_begin(&w));
      CHECK(pino_json_write_string(&w, raw, sizeof raw));
      CHECK(pino_json_write_array_end(&w));
      check_owned_string(pino_json_writer_finish(&w), expected);
    }

    pino_json_writer_init(&w);
    const char* raw_utf8 = "\"\\<>&'/\x7F\xE2\x80\xA8\xE2\x80\xA9\xF0\x9F\x98\x80";
    CHECK(pino_json_write_pino_str(&w, pino_str_make_heap(NULL, raw_utf8, (int64_t)strlen(raw_utf8))));
    PinoString utf8_out = pino_json_writer_finish(&w);
    CHECK(str_is(utf8_out, "\"\\\"\\\\<>&'/\x7F\xE2\x80\xA8\xE2\x80\xA9\xF0\x9F\x98\x80\""));
    pino_str_release(utf8_out);

    /* Number spellings match pino_f64_to_str including -0.0, exponents, DBL_MAX/MIN, subnormals,
     * and pino_json_write_number performs zero extra PinoString heap allocations even for 23-24B floats. */
    const double nums[] = {
        0.0,
        -0.0,
        1.5,
        -1.0,
        -42.0,
        42.0,
        -3.5,
        1e20,
        1e-10,
        1.5e-7,
        0.0001,
        0.00001,
        1e16,
        1e17,
        5e-324,
        -5e-324,
        f64_from_bits(0x000FFFFFFFFFFFFFULL), /* largest subnormal */
        2.2250738585072014e-308,             /* DBL_MIN */
        -2.2250738585072014e-308,            /* -DBL_MIN */
        1.7976931348623157e308,              /* DBL_MAX */
        -1.7976931348623157e308,             /* -DBL_MAX */
    };
    for (size_t i = 0; i < sizeof(nums) / sizeof(nums[0]); i++) {
      pino_json_writer_init(&w);
      CHECK(pino_json_write_number(&w, nums[i]));
      PinoString got = pino_json_writer_finish(&w);
      PinoString exp = pino_f64_to_str(nums[i]);
      CHECK(pino_str_eq(got, exp));
      pino_str_release(got);
      pino_str_release(exp);
    }
    /* Zero extra PinoString allocs (or reallocs) when appending >22B floats into a pre-sized writer buffer. */
    static const char k_pad_160[] =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef";
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, k_pad_160, 160u)); /* reserves 256B capacity */
    uint64_t num_a0 = pino_stat_alloc_count;
#ifdef PINO_STATS
    uint64_t num_r0 = pino_stat_realloc_count;
#endif
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, -1.7976931348623157e308));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, -2.2250738585072014e-308));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, 1.7976931348623157e308));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, -5e-324));
    CHECK(pino_stat_alloc_count == num_a0);
#ifdef PINO_STATS
    CHECK(pino_stat_realloc_count == num_r0);
#endif
    pino_json_writer_free(&w);

    /* Direct-buffer pino_json_write_number near 64B boundary (both direct and fallback paths). */
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, k_pad_160, 160u)); /* cap=256, len=162 -> avail=94 >= 64 (direct) */
    CHECK(pino_json_write_number(&w, 12345.0));         /* direct small-int fast path */
    CHECK(pino_json_write_number(&w, -1.7976931348623157e308)); /* direct 24B float */
    CHECK(pino_json_write_number(&w, 0.5));             /* now avail < 64 -> fallback path */
    PinoString dir_out = pino_json_writer_finish(&w);
    CHECK(strstr(pino_str_data(&dir_out), "12345.0-1.7976931348623157E+3080.5") != NULL);
    pino_str_release(dir_out);

    /* Unescaped single-reserve fast path: empty, inline SSO boundary (20B -> 22B), heap (21B -> 23B, 100B). */
    const size_t fast_lens[] = {0u, 1u, 20u, 21u, 100u};
    for (size_t i = 0; i < sizeof fast_lens / sizeof fast_lens[0]; i++) {
      size_t n = fast_lens[i];
      char raw[128], exp[132];
      memset(raw, 'q', n);
      exp[0] = '"';
      if (n) memcpy(exp + 1u, raw, n);
      exp[n + 1u] = '"';
      exp[n + 2u] = '\0';
      uint64_t fa0 = pino_stat_alloc_count;
      pino_json_writer_init(&w);
      CHECK(pino_json_write_string(&w, raw, n));
      PinoString fo = pino_json_writer_finish(&w);
      CHECK(str_is(fo, exp));
      if (n <= 20u) CHECK(pino_stat_alloc_count == fa0 && pino_str_is_inline(&fo));
      pino_str_release(fo);
    }

    /* Non-finite NaN / +Inf / -Inf return false cleanly without leaking (inline & heap). */
    const double bad_nums[3] = {
        f64_from_bits(0x7FF8000000000000ULL), /* NaN */
        f64_from_bits(0x7FF0000000000000ULL), /* +Inf */
        f64_from_bits(0xFFF0000000000000ULL), /* -Inf */
    };
    for (int i = 0; i < 3; i++) {
      pino_json_writer_init(&w);
      CHECK(!pino_json_write_number(&w, bad_nums[i]));
      pino_json_writer_free(&w);

      pino_json_writer_init(&w);
      CHECK(pino_json_write_string(&w, "force-heap-buffer-beyond-22-bytes", 33u));
      CHECK(!pino_json_write_number(&w, bad_nums[i]));
      pino_json_writer_free(&w);
    }
    /* SWAR pino_json_write_string escapes at every byte offset 0..39 plus UTF-8 and DEL. */
    const struct {
      unsigned char ch;
      const char* esc;
    } esc_cases[] = {
        {'"', "\\\""},
        {'\\', "\\\\"},
        {'\n', "\\n"},
        {0x00u, "\\u0000"},
        {0x01u, "\\u0001"},
        {0x1Fu, "\\u001f"},
    };
    for (size_t c = 0; c < sizeof(esc_cases) / sizeof(esc_cases[0]); c++) {
      for (size_t pos = 0; pos < 40u; pos++) {
        char raw[40];
        memset(raw, 'a', sizeof raw);
        raw[pos] = (char)esc_cases[c].ch;
        char expected[64];
        size_t elen = strlen(esc_cases[c].esc);
        size_t k = 0;
        expected[k++] = '"';
        if (pos > 0) {
          memset(expected + k, 'a', pos);
          k += pos;
        }
        memcpy(expected + k, esc_cases[c].esc, elen);
        k += elen;
        if (pos + 1u < 40u) {
          memset(expected + k, 'a', 40u - pos - 1u);
          k += 40u - pos - 1u;
        }
        expected[k++] = '"';
        expected[k] = '\0';

        pino_json_writer_init(&w);
        CHECK(pino_json_write_string(&w, raw, sizeof raw));
        PinoString got = pino_json_writer_finish(&w);
        CHECK(str_is(got, expected));
        pino_str_release(got);
      }
    }
    /* UTF-8 multibyte (é, 🚀) and DEL (0x7F) pass through unescaped across 8-byte boundaries. */
    for (size_t pos = 0; pos < 16u; pos++) {
      const char* mb = "\xC3\xA9" "x\xF0\x9F\x9A\x80"; /* 7 bytes */
      char raw[32];
      memset(raw, 'z', sizeof raw);
      memcpy(raw + pos, mb, 7u);
      raw[pos + 7u] = (char)0x7Fu;
      char expected[40];
      expected[0] = '"';
      memcpy(expected + 1, raw, sizeof raw);
      expected[1 + sizeof raw] = '"';
      expected[2 + sizeof raw] = '\0';

      pino_json_writer_init(&w);
      CHECK(pino_json_write_string(&w, raw, sizeof raw));
      PinoString got = pino_json_writer_finish(&w);
      CHECK((size_t)pino_str_len(&got) == sizeof raw + 2u &&
            memcmp(pino_str_data(&got), expected, sizeof raw + 2u) == 0);
      pino_str_release(got);
    }
    /* Mixed UTF-8 and escape sequences in the same word. */
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, "\xC3\xA9\n\xF0\x9F\x9A\x80\"", 8u));
    PinoString mixed_utf8 = pino_json_writer_finish(&w);
    CHECK(str_is(mixed_utf8, "\"\xC3\xA9\\n\xF0\x9F\x9A\x80\\\"\""));
    pino_str_release(mixed_utf8);

    /* SWAR parser_parse_string boundaries at offsets 0..39 (escapes, UTF-8, control chars, bad UTF-8). */
    for (size_t pos = 0; pos < 40u; pos++) {
      /* Unescaped plain ASCII (exact length 40..40). */
      char plain[44];
      plain[0] = '"';
      memset(plain + 1, 'b', 40u);
      plain[41u] = '"';
      plain[42u] = '\0';
      CHECK(json_roundtrip_eq(plain, 42u, plain));

      /* Escape sequence '\\n' placed at offset pos (both before and after SWAR skip). */
      char esc_in[45];
      esc_in[0] = '"';
      memset(esc_in + 1, 'a', 41u);
      esc_in[1u + pos] = '\\';
      esc_in[2u + pos] = 'n';
      esc_in[42u] = '"';
      esc_in[43u] = '\0';
      CHECK(json_roundtrip_eq(esc_in, 43u, esc_in));

      /* Multibyte UTF-8 ("é") at offset pos. */
      char utf_in[45];
      utf_in[0] = '"';
      memset(utf_in + 1, 'c', 41u);
      utf_in[1u + pos] = (char)0xC3u;
      utf_in[2u + pos] = (char)0xA9u;
      utf_in[42u] = '"';
      utf_in[43u] = '\0';
      CHECK(json_roundtrip_eq(utf_in, 43u, utf_in));

      /* Unescaped control character 0x1F at offset pos must be rejected. */
      char ctrl_in[43];
      ctrl_in[0] = '"';
      memset(ctrl_in + 1, 'd', 40u);
      ctrl_in[1u + pos] = (char)0x1Fu;
      ctrl_in[41u] = '"';
      ctrl_in[42u] = '\0';
      JsonTestSink bad_sink;
      json_sink_init(&bad_sink, 0);
      CHECK(!pino_json_parse_bytes(ctrl_in, 42u, &k_json_sink_cbs, &bad_sink));
      json_sink_free(&bad_sink);

      /* Invalid UTF-8 lead byte 0xFF at offset pos must be rejected. */
      char bad_utf[43];
      bad_utf[0] = '"';
      memset(bad_utf + 1, 'e', 40u);
      bad_utf[1u + pos] = (char)0xFFu;
      bad_utf[41u] = '"';
      bad_utf[42u] = '\0';
      json_sink_init(&bad_sink, 0);
      CHECK(!pino_json_parse_bytes(bad_utf, 42u, &k_json_sink_cbs, &bad_sink));
      json_sink_free(&bad_sink);
    }
    /* Escaped prefix followed by >16 plain ASCII bytes and another escape. */
    {
      const char* mixed_esc = "\"\\t0123456789abcdef0123456789abcdef\\\"end\"";
      CHECK(json_roundtrip_eq(mixed_esc, strlen(mixed_esc), mixed_esc));
    }
    /* Escaped tail-batching regression: 1..7 plain ASCII bytes after SWAR stop and before terminator/escape. */
    for (size_t tail = 1u; tail <= 7u; tail++) {
      char in_close[64];
      size_t k = 0u;
      in_close[k++] = '"';
      in_close[k++] = '\\';
      in_close[k++] = 'n';
      for (size_t j = 0u; j < tail; j++) in_close[k++] = (char)('a' + (j % 26u));
      in_close[k++] = '"';
      in_close[k] = '\0';
      CHECK(json_roundtrip_eq(in_close, k, in_close));

      char in_esc[64];
      k = 0u;
      in_esc[k++] = '"';
      in_esc[k++] = '\\';
      in_esc[k++] = 't';
      for (size_t j = 0u; j < 8u + tail; j++) in_esc[k++] = (char)('0' + (j % 10u));
      in_esc[k++] = '\\';
      in_esc[k++] = '"';
      for (size_t j = 0u; j < tail; j++) in_esc[k++] = (char)('A' + (j % 26u));
      in_esc[k++] = '"';
      in_esc[k] = '\0';
      CHECK(json_roundtrip_eq(in_esc, k, in_esc));
    }
  }
}

static void test_json(void) {
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif

  test_json_parser();
  test_json_writer();

  /* 10. Zero leaks across every single JSON parser & writer test above. */
  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes == live_before);
#endif
}
