/* Base64, hex, SHA-256, HMAC, URL, UUID v4, ISO-8601, and CSPRNG tests. */
/* Included under #ifdef PINO_TEST_ENCODING from test_runtime.c. */

static void test_encoding(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  const char* b64[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
  const char* hex[] = {"", "66", "666f", "666f6f", "666f6f62", "666f6f6261", "666f6f626172"};
  const uint8_t* sample = (const uint8_t*)"foobar";
  for (int i = 0; i <= 6; i++) {
    check_owned_string(pino_base64_encode(i ? sample : NULL, i), b64[i]);
    check_owned_string(pino_hex_encode(i ? sample : NULL, i), hex[i]);
    check_bytes(pino_base64_decode(PINO_STR_STATIC(b64[i], strlen(b64[i]))), sample, (size_t)i);
    check_bytes(pino_hex_decode(PINO_STR_STATIC(hex[i], strlen(hex[i]))), sample, (size_t)i);
  }
  check_bytes(pino_hex_decode(LIT("00fFaB")), "\0\xff\xab", 3);
  check_bytes(pino_base64_decode(LIT("+/8=")), "\xfb\xff", 2);
  const char* bad[] = {"A", "Zg", "Zg=", "====", "A===", "=AAA", "A=A=", "AA=A", "Zg==AAAA",
                       "Zm9vAA=!", "Zg==\n", " Zg=", "Zh==", "Zm9=", "____", "----"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    check_byte_error(pino_base64_decode(PINO_STR_STATIC(bad[i], strlen(bad[i]))), "Invalid Base64 input.");
  }
  check_byte_error(pino_base64_decode(LIT("Zm\0v")), "Invalid Base64 input.");
  check_byte_error(pino_hex_decode(LIT("012")), "Invalid hexadecimal input.");
  check_byte_error(pino_hex_decode(LIT("123g")), "Invalid hexadecimal input.");
  check_byte_error(pino_hex_decode(LIT("\xff" "a")), "Invalid hexadecimal input.");
  check_byte_error(pino_hex_decode(LIT("\0a")), "Invalid hexadecimal input.");

  uint8_t bytes[256];
  for (int i = 0; i < 256; i++) bytes[i] = (uint8_t)i;
  for (int i = 0; i <= 256; i++) {
    PinoString a = pino_base64_encode(bytes, i);
    PinoString b = pino_hex_encode(bytes, i);
    CHECK(pino_str_is_ascii(&a) && pino_str_rune_len(a) == pino_str_len(&a));
    CHECK(pino_str_is_ascii(&b) && pino_str_rune_len(b) == pino_str_len(&b));
    if ((uint64_t)pino_str_len(&a) > PINO_STR_INLINE_MAX) {
      CHECK(!pino_str_is_inline(&a) && (a.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
    }
    if ((uint64_t)pino_str_len(&b) > PINO_STR_INLINE_MAX) {
      CHECK(!pino_str_is_inline(&b) && (b.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
    }
    check_bytes(pino_base64_decode(a), bytes, (size_t)i);
    if (i > 0) {
      const char* pair = pino_str_data(&b) + 2 * (i - 1);
      CHECK(pair[0] == "0123456789abcdef"[(i - 1) >> 4]);
      CHECK(pair[1] == "0123456789abcdef"[(i - 1) & 15]);
    }
    check_bytes(pino_hex_decode(b), bytes, (size_t)i);
    pino_str_release(a);
    pino_str_release(b);
  }
  check_owned_string(pino_sha256_bytes(bytes, 64),
                     "fdeab9acf3710362bd2658cdc9a29e8f9c757fcf9811603a8c447cd1d9151108");
  check_owned_string(pino_sha256_bytes(NULL, 0),
                     "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  check_owned_string(pino_sha256_str(LIT("abc")),
                     "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  check_owned_string(pino_sha256_str(LIT("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
                     "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  check_owned_string(pino_sha256_str(PINO_STR_STATIC((const char*)bytes, sizeof bytes)),
                     "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880");
  check_owned_string(pino_sha256_bytes(bytes, sizeof bytes),
                     "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880");
  uint8_t* many = PINO_ALLOC(pino_cur_alloc, 1000000, "SHA-256 test input");
  memset(many, 'a', 1000000);
  check_owned_string(pino_sha256_bytes(many, 55),
                     "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
  check_owned_string(pino_sha256_bytes(many, 1000000),
                     "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  pino_dealloc(pino_cur_alloc, many, 1000000);

  /* URL percent-encoding (RFC 3986) */
  check_owned_string(pino_url_encode(PINO_STR_EMPTY), "");
  {
    PinoString unres = LIT("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~");
    PinoString enc = pino_url_encode(unres);
    CHECK(pino_str_is_ascii(&enc) && pino_str_eq(enc, unres));
    pino_str_release(enc);
  }
  {
    PinoString enc_sp = pino_url_encode(LIT("a b+c/d?e=f&g%h"));
    CHECK(pino_str_is_ascii(&enc_sp) && str_is(enc_sp, "a%20b%2Bc%2Fd%3Fe%3Df%26g%25h"));
    PinoStrResult dec = pino_url_decode(enc_sp);
    CHECK(dec.ok && str_is(dec.value, "a b+c/d?e=f&g%h"));
    pino_str_release(dec.value);
    pino_str_release(dec.err);
    pino_str_release(enc_sp);
  }
  {
    const char raw_utf8_nul[] = "caf\xC3\xA9\0!\xF0\x9F\x8C\xB2";
    PinoString orig = PINO_STR_STATIC(raw_utf8_nul, (int64_t)(sizeof(raw_utf8_nul) - 1));
    PinoString enc = pino_url_encode(orig);
    CHECK(pino_str_is_ascii(&enc) && str_is(enc, "caf%C3%A9%00%21%F0%9F%8C%B2"));
    PinoStrResult dec = pino_url_decode(enc);
    CHECK(dec.ok && pino_str_len(&dec.value) == pino_str_len(&orig) &&
          memcmp(pino_str_data(&dec.value), raw_utf8_nul, sizeof(raw_utf8_nul) - 1) == 0);
    pino_str_release(dec.value);
    pino_str_release(dec.err);
    pino_str_release(enc);
  }
  {
    PinoStrResult dec_lo = pino_url_decode(LIT("hi%2fthere+ok%c3%a9"));
    CHECK(dec_lo.ok && str_is(dec_lo.value, "hi/there+ok\xC3\xA9"));
    pino_str_release(dec_lo.value);
    pino_str_release(dec_lo.err);
    PinoStrResult dec_empty = pino_url_decode(PINO_STR_EMPTY);
    CHECK(dec_empty.ok && pino_str_len(&dec_empty.value) == 0);
    pino_str_release(dec_empty.value);
    pino_str_release(dec_empty.err);
    const char* bad_urls[] = {"%", "%2", "abc%", "abc%a", "%GG", "%2g", "%z0"};
    uint64_t ua0 = pino_stat_alloc_count, uf0 = pino_stat_dealloc_count;
    for (size_t i = 0; i < sizeof bad_urls / sizeof bad_urls[0]; i++) {
      PinoStrResult br = pino_url_decode(PINO_STR_STATIC(bad_urls[i], strlen(bad_urls[i])));
      CHECK(!br.ok && str_is(br.err, "Invalid URL encoding."));
      pino_str_release(br.value);
      pino_str_release(br.err);
    }
    CHECK(pino_stat_alloc_count == ua0 && pino_stat_dealloc_count == uf0);

    /* Single-pass stack-buffered pino_url_decode: <= 22 B SSO, 23..384 B 1 alloc, > 384 B 1 alloc. */
    uint64_t va0 = pino_stat_alloc_count, vf0 = pino_stat_dealloc_count;
    PinoStrResult dec22 = pino_url_decode(LIT("0123456789%2012345678901")); /* 24 B in -> 22 B out */
    CHECK(dec22.ok && pino_str_is_inline(&dec22.value) && str_is(dec22.value, "0123456789 12345678901"));
    CHECK(pino_stat_alloc_count == va0 && pino_stat_dealloc_count == vf0);
    pino_str_release(dec22.value);
    pino_str_release(dec22.err);

    char url_med[384], exp_med[384];
    for (size_t i = 0; i < sizeof url_med; i++) url_med[i] = exp_med[i] = (char)('a' + (i % 26));
    memcpy(url_med + 100, "%2F", 3);
    memcpy(exp_med + 100, "/", 1);
    memmove(exp_med + 101, exp_med + 103, sizeof exp_med - 103);
    uint64_t ma0 = pino_stat_alloc_count, mf0 = pino_stat_dealloc_count;
    PinoStrResult dec384 = pino_url_decode(PINO_STR_STATIC(url_med, sizeof url_med));
    CHECK(dec384.ok && !pino_str_is_inline(&dec384.value) &&
          pino_str_len(&dec384.value) == (int64_t)(sizeof exp_med - 2) &&
          memcmp(pino_str_data(&dec384.value), exp_med, sizeof exp_med - 2) == 0);
    CHECK(pino_stat_alloc_count == ma0 + 1 && pino_stat_dealloc_count == mf0);
    pino_str_release(dec384.value);
    pino_str_release(dec384.err);

    PinoStrResult dec23 = pino_url_decode(LIT("0123456789abcdef01234%20x")); /* 25 B in -> 23 B out */
    CHECK(dec23.ok && !pino_str_is_inline(&dec23.value) && str_is(dec23.value, "0123456789abcdef01234 x"));
    pino_str_release(dec23.value);
    pino_str_release(dec23.err);

    url_med[200] = '%';
    url_med[201] = 'Z';
    url_med[202] = '0';
    uint64_t mi0 = pino_stat_alloc_count, mif0 = pino_stat_dealloc_count;
    PinoStrResult bmed1 = pino_url_decode(PINO_STR_STATIC(url_med, sizeof url_med));
    CHECK(!bmed1.ok && str_is(bmed1.err, "Invalid URL encoding."));
    pino_str_release(bmed1.value);
    pino_str_release(bmed1.err);
    url_med[383] = '%';
    PinoStrResult bmed2 = pino_url_decode(PINO_STR_STATIC(url_med, 384));
    CHECK(!bmed2.ok && str_is(bmed2.err, "Invalid URL encoding."));
    pino_str_release(bmed2.value);
    pino_str_release(bmed2.err);
    CHECK(pino_stat_alloc_count == mi0 && pino_stat_dealloc_count == mif0);

    char url_big[420], exp_big[420];
    for (size_t i = 0; i < sizeof url_big; i++) url_big[i] = exp_big[i] = (char)('A' + (i % 26));
    uint64_t ba0 = pino_stat_alloc_count, bf0 = pino_stat_dealloc_count;
    PinoStrResult dec_big_raw = pino_url_decode(PINO_STR_STATIC(url_big, sizeof url_big));
    CHECK(dec_big_raw.ok && pino_str_len(&dec_big_raw.value) == (int64_t)sizeof url_big &&
          memcmp(pino_str_data(&dec_big_raw.value), url_big, sizeof url_big) == 0);
    CHECK(pino_stat_alloc_count == ba0 + 1 && pino_stat_dealloc_count == bf0);
    pino_str_release(dec_big_raw.value);
    pino_str_release(dec_big_raw.err);

    memcpy(url_big + 150, "%20", 3);
    memcpy(exp_big + 150, " ", 1);
    memmove(exp_big + 151, exp_big + 153, sizeof exp_big - 153);
    uint64_t be0 = pino_stat_alloc_count, bef0 = pino_stat_dealloc_count;
    PinoStrResult dec_big_esc = pino_url_decode(PINO_STR_STATIC(url_big, sizeof url_big));
    CHECK(dec_big_esc.ok && pino_str_len(&dec_big_esc.value) == (int64_t)(sizeof exp_big - 2) &&
          memcmp(pino_str_data(&dec_big_esc.value), exp_big, sizeof exp_big - 2) == 0);
    CHECK(pino_stat_alloc_count == be0 + 1 && pino_stat_dealloc_count == bef0);
    pino_str_release(dec_big_esc.value);
    pino_str_release(dec_big_esc.err);

    url_big[400] = '%';
    url_big[401] = '2';
    url_big[402] = 'g';
    uint64_t bi0 = pino_stat_alloc_count, bif0 = pino_stat_dealloc_count;
    PinoStrResult bbig1 = pino_url_decode(PINO_STR_STATIC(url_big, sizeof url_big));
    CHECK(!bbig1.ok && str_is(bbig1.err, "Invalid URL encoding."));
    pino_str_release(bbig1.value);
    pino_str_release(bbig1.err);
    url_big[400] = 'X';
    url_big[419] = '%';
    PinoStrResult bbig2 = pino_url_decode(PINO_STR_STATIC(url_big, sizeof url_big));
    CHECK(!bbig2.ok && str_is(bbig2.err, "Invalid URL encoding."));
    pino_str_release(bbig2.value);
    pino_str_release(bbig2.err);
    CHECK(pino_stat_alloc_count == bi0 && pino_stat_dealloc_count == bif0);
  }

  /* RFC 4122 UUID v4 */
  {
    enum { NUUID = 100 };
    PinoString uuids[NUUID];
    for (int i = 0; i < NUUID; i++) {
      PinoString u = pino_uuid_v4();
      CHECK(pino_str_len(&u) == 36 && !pino_str_is_inline(&u));
      CHECK((u.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      const char* s = pino_str_data(&u);
      for (int k = 0; k < 36; k++) {
        if (k == 8 || k == 13 || k == 18 || k == 23) {
          CHECK(s[k] == '-');
        } else {
          CHECK((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'f'));
        }
      }
      CHECK(s[14] == '4');
      CHECK(s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
      uuids[i] = u;
    }
    int dupes = 0;
    for (int i = 0; i < NUUID; i++) {
      for (int j = i + 1; j < NUUID; j++) {
        if (pino_str_eq(uuids[i], uuids[j])) dupes++;
      }
    }
    CHECK(dupes == 0);
    for (int i = 0; i < NUUID; i++) pino_str_release(uuids[i]);
  }

  /* ISO-8601 UTC datetime */
  {
    const struct {
      int64_t ms;
      const char* iso;
    } cases[] = {
        {0, "1970-01-01T00:00:00.000Z"},
        {-1, "1969-12-31T23:59:59.999Z"},
        {-86400000, "1969-12-31T00:00:00.000Z"},
        {951782400000LL, "2000-02-29T00:00:00.000Z"},
        {1709164800123LL, "2024-02-29T00:00:00.123Z"},
        {-2203891200000LL, "1900-03-01T00:00:00.000Z"},
        {-62167219200000LL, "0000-01-01T00:00:00.000Z"},
        {253402300799999LL, "9999-12-31T23:59:59.999Z"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
      PinoString f = pino_format_iso8601(cases[i].ms);
      CHECK(pino_str_len(&f) == 24 && !pino_str_is_inline(&f));
      CHECK((f.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      CHECK(str_is(f, cases[i].iso));
      PinoIntResult pr = pino_parse_iso8601(f);
      CHECK(pr.ok && pr.value == cases[i].ms);
      pino_str_release(pr.err);
      pino_str_release(f);
    }
    /* Clamping outside 0000..9999 */
    check_owned_string(pino_format_iso8601(-62167219200001LL), "0000-01-01T00:00:00.000Z");
    check_owned_string(pino_format_iso8601(253402300800000LL), "9999-12-31T23:59:59.999Z");
    /* Timezone offsets and variable fractional digits */
    PinoIntResult p;
    p = pino_parse_iso8601(LIT("2026-01-01T05:30:00+05:30"));
    CHECK(p.ok && p.value == 1767225600000LL);
    p = pino_parse_iso8601(LIT("2025-12-31T18:00:00-06:00"));
    CHECK(p.ok && p.value == 1767225600000LL);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00.5Z"));
    CHECK(p.ok && p.value == 500);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00.25Z"));
    CHECK(p.ok && p.value == 250);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00.125Z"));
    CHECK(p.ok && p.value == 125);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00Z"));
    CHECK(p.ok && p.value == 0);
    const char* bad_iso[] = {
        "",
        "1970-01-01 00:00:00Z",
        "1970-01-01T00:00:00",
        "1970-01-01T00:00:00.Z",
        "1970-01-01T00:00:00.1234Z",
        "1970-01-01T00:00:00Z ",
        "2023-02-29T00:00:00Z",
        "1900-02-29T00:00:00Z",
        "2026-13-01T00:00:00Z",
        "2026-00-01T00:00:00Z",
        "2026-04-31T00:00:00Z",
        "2026-01-01T24:00:00Z",
        "2026-01-01T00:60:00Z",
        "2026-01-01T00:00:60Z",
        "2026-01-01T00:00:00+24:00",
        "2026-01-01T00:00:00-00:60",
        "2026-01-01T00:00:00+0530",
        "2026-01-01t00:00:00Z",
        "2026-01-01T00:00:00z",
    };
    for (size_t i = 0; i < sizeof bad_iso / sizeof bad_iso[0]; i++) {
      PinoIntResult br = pino_parse_iso8601(PINO_STR_STATIC(bad_iso[i], strlen(bad_iso[i])));
      CHECK(!br.ok && str_is(br.err, "Invalid ISO-8601 timestamp."));
      pino_str_release(br.err);
    }
  }

  /* RFC 4648 §5 unpadded Base64url */
  {
    const char* b64u[] = {"", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy"};
    for (int i = 0; i <= 6; i++) {
      check_owned_string(pino_base64url_encode(i ? sample : NULL, i), b64u[i]);
      PinoStrResult dr = pino_base64url_decode(PINO_STR_STATIC(b64u[i], strlen(b64u[i])));
      CHECK(dr.ok && pino_str_len(&dr.value) == i &&
            (i == 0 || memcmp(pino_str_data(&dr.value), sample, (size_t)i) == 0));
      pino_str_release(dr.value);
      pino_str_release(dr.err);
    }
    const uint8_t url_diff[3] = {0xFBu, 0xFFu, 0xFEu};
    check_owned_string(pino_base64url_encode(url_diff, 3), "-__-");
    PinoStrResult dr_diff = pino_base64url_decode(LIT("-__-"));
    CHECK(dr_diff.ok && pino_str_len(&dr_diff.value) == 3 &&
          memcmp(pino_str_data(&dr_diff.value), url_diff, 3) == 0);
    pino_str_release(dr_diff.value);
    pino_str_release(dr_diff.err);

    for (int i = 0; i <= 256; i++) {
      PinoString enc = pino_base64url_encode(bytes, i);
      CHECK(pino_str_is_ascii(&enc));
      if ((uint64_t)pino_str_len(&enc) > PINO_STR_INLINE_MAX) {
        CHECK(!pino_str_is_inline(&enc) && (enc.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      }
      PinoStrResult dec = pino_base64url_decode(enc);
      CHECK(dec.ok && pino_str_len(&dec.value) == i &&
            (i == 0 || memcmp(pino_str_data(&dec.value), bytes, (size_t)i) == 0));
      pino_str_release(dec.value);
      pino_str_release(dec.err);
      pino_str_release(enc);
    }
    const char* bad_b64u[] = {"A", "Zg==", "Zg=", "+/8=", "Zm+v", "Zm/v", "Zm9v\n", " Zh",
                              "Zh", "Zm9", "AAAAA", "Zm9v!"};
    for (size_t i = 0; i < sizeof bad_b64u / sizeof bad_b64u[0]; i++) {
      PinoStrResult br = pino_base64url_decode(PINO_STR_STATIC(bad_b64u[i], strlen(bad_b64u[i])));
      CHECK(!br.ok && str_is(br.err, "Invalid Base64url input."));
      pino_str_release(br.value);
      pino_str_release(br.err);
    }
    PinoStrResult br_nul = pino_base64url_decode(LIT("Zm\0v"));
    CHECK(!br_nul.ok && str_is(br_nul.err, "Invalid Base64url input."));
    pino_str_release(br_nul.value);
    pino_str_release(br_nul.err);

    /* Validate-before-alloc regression: invalid >22 B Base64/Base64url inputs do 0 heap allocs. */
    const char* bad_b64_long[] = {
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA!", /* invalid char at end (40 chars -> 30 B) */
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB==", /* non-zero trailing bits with == (40 chars) */
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB=", /* non-zero trailing bits with = (40 chars) */
        "AAAA____AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", /* URL chars in standard Base64 */
    };
    const char* bad_b64u_long[] = {
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA!", /* invalid char at end */
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==", /* padding rejected in Base64url */
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB",   /* rem==2 non-zero trailing bits (38 chars) */
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB",  /* rem==3 non-zero trailing bits (39 chars) */
        "AAAA++++AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", /* standard chars rejected in Base64url */
    };
    uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
    for (size_t i = 0; i < sizeof bad_b64_long / sizeof bad_b64_long[0]; i++) {
      PinoString s = PINO_STR_STATIC(bad_b64_long[i], strlen(bad_b64_long[i]));
      PinoBytesResult br = pino_base64_decode(s);
      CHECK(!br.ok && br.data == NULL && str_is(br.err_msg, "Invalid Base64 input."));
      if (br.ok && br.data != NULL) pino_dealloc(pino_cur_alloc, br.data, (size_t)br.len);
      pino_str_release(br.err_msg);
    }
    for (size_t i = 0; i < sizeof bad_b64u_long / sizeof bad_b64u_long[0]; i++) {
      PinoString s = PINO_STR_STATIC(bad_b64u_long[i], strlen(bad_b64u_long[i]));
      PinoStrResult br = pino_base64url_decode(s);
      CHECK(!br.ok && str_is(br.err, "Invalid Base64url input."));
      pino_str_release(br.value);
      pino_str_release(br.err);
    }
    CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);

    /* Large (> 384 B decoded / > 512 chars) round-trip and validate-before-alloc coverage. */
    uint8_t big_bytes[600];
    for (size_t i = 0; i < sizeof big_bytes; i++) big_bytes[i] = (uint8_t)(i * 37u + 13u);
    PinoString big_b64 = pino_base64_encode(big_bytes, (int64_t)sizeof big_bytes);
    PinoString big_b64u = pino_base64url_encode(big_bytes, (int64_t)sizeof big_bytes);
    check_bytes(pino_base64_decode(big_b64), big_bytes, sizeof big_bytes);
    PinoStrResult big_dec_u = pino_base64url_decode(big_b64u);
    CHECK(big_dec_u.ok && pino_str_len(&big_dec_u.value) == (int64_t)sizeof big_bytes &&
          memcmp(pino_str_data(&big_dec_u.value), big_bytes, sizeof big_bytes) == 0);
    pino_str_release(big_dec_u.value);
    pino_str_release(big_dec_u.err);
    pino_str_release(big_b64);
    pino_str_release(big_b64u);

    char huge_bad[520];
    memset(huge_bad, 'A', sizeof huge_bad);
    huge_bad[260] = '!';
    uint64_t ha0 = pino_stat_alloc_count, hf0 = pino_stat_dealloc_count;
    PinoBytesResult hbr = pino_base64_decode(PINO_STR_STATIC(huge_bad, sizeof huge_bad));
    CHECK(!hbr.ok && hbr.data == NULL && str_is(hbr.err_msg, "Invalid Base64 input."));
    pino_str_release(hbr.err_msg);
    PinoStrResult hbu = pino_base64url_decode(PINO_STR_STATIC(huge_bad, sizeof huge_bad));
    CHECK(!hbu.ok && str_is(hbu.err, "Invalid Base64url input."));
    pino_str_release(hbu.value);
    pino_str_release(hbu.err);
    CHECK(pino_stat_alloc_count == ha0 && pino_stat_dealloc_count == hf0);
  }

  /* RFC 4231 HMAC-SHA256 test vectors (cases 1, 2, 3, 4, 6, 7) */
  {
    uint8_t k20_0b[20], k20_aa[20], k25_seq[25], k131_aa[131];
    uint8_t d50_dd[50], d50_cd[50];
    memset(k20_0b, 0x0bu, sizeof k20_0b);
    memset(k20_aa, 0xaau, sizeof k20_aa);
    memset(k131_aa, 0xaau, sizeof k131_aa);
    memset(d50_dd, 0xddu, sizeof d50_dd);
    memset(d50_cd, 0xcdu, sizeof d50_cd);
    for (int i = 0; i < 25; i++) k25_seq[i] = (uint8_t)(i + 1);

    const char* msg1 = "Hi There";
    const char* msg2 = "what do ya want for nothing?";
    const char* msg6 = "Test Using Larger Than Block-Size Key - Hash Key First";
    const char* msg7 =
        "This is a test using a larger than block-size key and a larger than block-size data. "
        "The key needs to be hashed before being used by the HMAC algorithm.";
    const struct {
      const uint8_t* key;
      int64_t key_len;
      const uint8_t* msg;
      int64_t msg_len;
      const char* hex;
    } hmac_cases[] = {
        {k20_0b, 20, (const uint8_t*)msg1, (int64_t)strlen(msg1),
         "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"},
        {(const uint8_t*)"Jefe", 4, (const uint8_t*)msg2, (int64_t)strlen(msg2),
         "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
        {k20_aa, 20, d50_dd, 50,
         "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"},
        {k25_seq, 25, d50_cd, 50,
         "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b"},
        {k131_aa, 131, (const uint8_t*)msg6, (int64_t)strlen(msg6),
         "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"},
        {k131_aa, 131, (const uint8_t*)msg7, (int64_t)strlen(msg7),
         "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"},
    };
    for (size_t i = 0; i < sizeof hmac_cases / sizeof hmac_cases[0]; i++) {
      uint8_t digest[32];
      pino_hmac_sha256_bytes(hmac_cases[i].key, hmac_cases[i].key_len,
                             hmac_cases[i].msg, hmac_cases[i].msg_len, digest);
      check_owned_string(pino_hex_encode(digest, 32), hmac_cases[i].hex);
      PinoString hk = PINO_STR_STATIC((const char*)hmac_cases[i].key, hmac_cases[i].key_len);
      PinoString hm = PINO_STR_STATIC((const char*)hmac_cases[i].msg, hmac_cases[i].msg_len);
      PinoString hhex = pino_hmac_sha256_hex(hk, hm);
      CHECK(pino_str_is_ascii(&hhex) && !pino_str_is_inline(&hhex));
      CHECK((hhex.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      CHECK(str_is(hhex, hmac_cases[i].hex));
      pino_str_release(hhex);
    }
    /* Empty key and empty message. */
    uint8_t empty_mac[32];
    pino_hmac_sha256_bytes(NULL, 0, NULL, 0, empty_mac);
    check_owned_string(pino_hex_encode(empty_mac, 32),
                       "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad");
  }

  /* pino_random_bytes */
  {
    CHECK(!pino_random_bytes(NULL, -1));
    CHECK(pino_random_bytes(NULL, 0));
    CHECK(!pino_random_bytes(NULL, 1));
    const int64_t lens[] = {16, 32, 64};
    for (size_t i = 0; i < sizeof lens / sizeof lens[0]; i++) {
      uint8_t a[64] = {0}, b[64] = {0};
      CHECK(pino_random_bytes(a, lens[i]));
      CHECK(pino_random_bytes(b, lens[i]));
      int nz_a = 0, diff = 0;
      for (int64_t k = 0; k < lens[i]; k++) {
        if (a[k] != 0) nz_a++;
        if (a[k] != b[k]) diff++;
      }
      CHECK(nz_a > 0 && diff > 0);
    }
  }

  /* pino_constant_time_eq */
  {
    const uint8_t x[17] = "0123456789abcdef";
    uint8_t y[17];
    memcpy(y, x, sizeof x);
    CHECK(pino_constant_time_eq(NULL, 0, NULL, 0));
    CHECK(pino_constant_time_eq(x, 0, y, 0));
    CHECK(pino_constant_time_eq(x, 16, y, 16));
    CHECK(!pino_constant_time_eq(x, -1, y, -1));
    CHECK(!pino_constant_time_eq(x, 15, y, 16));
    CHECK(!pino_constant_time_eq(x, 16, y, 15));
    CHECK(!pino_constant_time_eq(NULL, 1, y, 1));
    CHECK(!pino_constant_time_eq(x, 1, NULL, 1));
    y[0] ^= 0x01u;
    CHECK(!pino_constant_time_eq(x, 16, y, 16));
    y[0] ^= 0x01u;
    y[7] ^= 0x80u;
    CHECK(!pino_constant_time_eq(x, 16, y, 16));
    y[7] ^= 0x80u;
    y[15] ^= 0x01u;
    CHECK(!pino_constant_time_eq(x, 16, y, 16));
    /* AEGIS-B-05: 32-byte digest comparison (diff at first, middle, last byte). */
    uint8_t d1[32], d2[32];
    for (int i = 0; i < 32; i++) d1[i] = d2[i] = (uint8_t)(i * 7 + 3);
    CHECK(pino_constant_time_eq(d1, 32, d2, 32));
    d2[0] ^= 0x01u; CHECK(!pino_constant_time_eq(d1, 32, d2, 32)); d2[0] ^= 0x01u;
    d2[15] ^= 0x40u; CHECK(!pino_constant_time_eq(d1, 32, d2, 32)); d2[15] ^= 0x40u;
    d2[31] ^= 0x80u; CHECK(!pino_constant_time_eq(d1, 32, d2, 32)); d2[31] ^= 0x80u;
    CHECK(!pino_constant_time_eq(d1, 31, d2, 32));
  }
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
