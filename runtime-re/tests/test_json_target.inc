/* Exact JSON number spans, enabled alongside the numeric and JSON suites. */

static void test_json_reject_integers(const char* s, size_t n) {
  int32_t i = -7;
  uint32_t u = 42;
  uint64_t wide = 99;
  CHECK(!pino_json_parse_i32_span(s, n, &i) && i == -7);
  CHECK(!pino_json_parse_u32_span(s, n, &u) && u == 42);
  CHECK(!pino_json_parse_u64_span(s, n, &wide) && wide == 99);
}

static void test_json_reject_floats(const char* s, size_t n) {
  uint16_t h = 123;
  float f = -42.0f;
  CHECK(!pino_json_parse_f16_span(s, n, &h) && h == 123);
  CHECK(!pino_json_parse_f32_span(s, n, &f) && f == -42.0f);
}

static void test_json_target_syntax(void) {
  static const char* const bad[] = {
      "", "-", "+1", "--1", "-+0", " 1", "1 ", "1\n", "\t0", "01", "-00", "00.5", "01e2",
      ".", ".1", "-.1", "0.", "1.e2", "1..2", "0.1.2", "1e", "1e+", "-1E-", "1E.2", "0e++1",
      "1e2e3", "1e2.0", "1e-999x", "0e999 ", "0x1", "NaN", "Infinity", "-Infinity", "1,2",
      "1]", "null", "1\xff",
  };
  for (size_t j = 0; j < sizeof bad / sizeof bad[0]; j++) {
    test_json_reject_integers(bad[j], strlen(bad[j]));
    test_json_reject_floats(bad[j], strlen(bad[j]));
  }
  test_json_reject_integers("1\0x", 3);
  test_json_reject_floats("1\0x", 3);
  test_json_reject_integers(NULL, 0);
  test_json_reject_floats(NULL, 0);
  const char bytes[] = {'4', '2', '!'};
  int32_t i;
  uint32_t u;
  uint64_t wide;
  uint16_t h;
  float f;
  CHECK(pino_json_parse_i32_span(bytes, 2, &i) && i == 42);
  CHECK(pino_json_parse_u32_span(bytes, 2, &u) && u == 42);
  CHECK(pino_json_parse_u64_span(bytes, 2, &wide) && wide == 42);
  CHECK(pino_json_parse_f16_span(bytes, 2, &h) && h == 0x5140);
  CHECK(pino_json_parse_f32_span(bytes, 2, &f) && f == 42.0f);
}

static void test_json_target_integers(void) {
  static const struct { const char* s; uint64_t value; } cases[] = {
      {"0", 0}, {"9007199254740991", 9007199254740991ULL}, {"9007199254740993", 9007199254740993ULL},
      {"9223372036854775807", 9223372036854775807ULL}, {"9223372036854775808", 9223372036854775808ULL},
      {"18446744073709551615", UINT64_MAX},
  };
  uint64_t wide = 0;
  for (size_t j = 0; j < sizeof cases / sizeof cases[0]; j++) {
    CHECK(pino_json_parse_u64_span(cases[j].s, strlen(cases[j].s), &wide) && wide == cases[j].value);
  }
  test_json_reject_integers("18446744073709551616", 20);
  test_json_reject_integers("99999999999999999999", 20);
  test_json_reject_integers("100000000000000000000", 21);
  test_json_reject_integers("1.0", 3);
  test_json_reject_integers("1e2", 3);
  test_json_reject_integers("0E+0", 4);
  int32_t i = 1;
  uint32_t u = 1;
  CHECK(pino_json_parse_i32_span("-0", 2, &i) && i == 0);
  CHECK(pino_json_parse_i32_span("-2147483648", 11, &i) && i == INT32_MIN);
  CHECK(pino_json_parse_i32_span("2147483647", 10, &i) && i == INT32_MAX);
  CHECK(!pino_json_parse_i32_span("-2147483649", 11, &i) && i == INT32_MAX);
  CHECK(!pino_json_parse_i32_span("2147483648", 10, &i) && i == INT32_MAX);
  CHECK(pino_json_parse_u32_span("0", 1, &u) && u == 0);
  CHECK(pino_json_parse_u32_span("4294967295", 10, &u) && u == UINT32_MAX);
  CHECK(!pino_json_parse_u32_span("4294967296", 10, &u) && u == UINT32_MAX);
  CHECK(!pino_json_parse_u32_span("-0", 2, &u) && u == UINT32_MAX);
  CHECK(!pino_json_parse_u32_span("-1", 2, &u) && u == UINT32_MAX);
  CHECK(!pino_json_parse_u64_span("-0", 2, &wide) && wide == UINT64_MAX);
  CHECK(!pino_json_parse_u64_span("-1", 2, &wide) && wide == UINT64_MAX);
}

/* An explicit zero exponent forces the exact decimal conversion for
 * the same value. Compare signed zeros, rounded bits and failure writes. */
static void check_json_integer_float(const char* s, size_t len) {
  char decimal[32];
  memcpy(decimal, s, len);
  memcpy(decimal + len, "e0", 2);
  uint16_t h = 123, ref_h = 123;
  bool ok = pino_json_parse_f16_span(s, len, &h);
  bool expected = pino_json_parse_f16_span(decimal, len + 2, &ref_h);
  CHECK(ok == expected && h == ref_h && (ok || h == 123));
  float f = 0, ref_f = 0;
  CHECK(pino_json_parse_f32_span(s, len, &f) &&
        pino_json_parse_f32_span(decimal, len + 2, &ref_f) && test_f32_bits(f) == test_f32_bits(ref_f));
}

static void test_json_integer_floats(void) {
  for (int i = -65525; i <= 65525; i++) {
    PinoString s = pino_i64_to_str(i);
    check_json_integer_float(pino_str_data(&s), (size_t)pino_str_len(&s));
    pino_str_release(s);
  }
  static const char* const cases[] = {
      "-0", "16777215", "16777216", "16777217", "-16777219", "1000000000000000000",
      "9999999999999999999", "-9999999999999999999", "10000000000000000000", "18446744073709551616",
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    check_json_integer_float(cases[i], strlen(cases[i]));
  }
}

static void test_json_target_rounding(void) {
  static const struct { const char* s; uint16_t bits; } halves[] = {
      {"0", 0}, {"-0", 0x8000}, {"-0.0", 0x8000}, {"-0E+9999999999999999999999", 0x8000},
      {"1e-10", 0}, {"-1e-10", 0x8000}, {"-1e-400", 0x8000}, {"2.98023223876953125e-8", 0},
      {"2.98023223876953126e-8", 1}, {"-2.98023223876953126e-8", 0x8001},
      {"0.0000610053539276123046875", 0x0400}, /* subnormal/normal midpoint */
      {"1.0004882812499999", 0x3c00}, {"1.00048828125", 0x3c00},
      {"1.00048828125000000001", 0x3c01}, {"1.00146484374999999999", 0x3c01},
      {"1.00146484375", 0x3c02}, {"-1.00146484374999999999", 0xbc01},
      {"1.99951171875", 0x4000}, {"65519.9999999", 0x7bff}, {"-65519.999999999999999", 0xfbff},
  };
  static const struct { const char* s; uint32_t bits; } singles[] = {
      {"0", 0}, {"-0", 0x80000000u}, {"-0.0", 0x80000000u}, {"-0e9999999999999999999999", 0x80000000u},
      {"1e-100", 0}, {"-1e-100", 0x80000000u}, {"-1e-400", 0x80000000u},
      {"-1e-999999999999999999999999", 0x80000000u},
      /* Exactly 2^-150, then one unit above it in the last decimal place. */
      {"700649232162408535461864791644958065640130970938257885878534141944895541342930300743319094181060791015625e-150", 0},
      {"700649232162408535461864791644958065640130970938257885878534141944895541342930300743319094181060791015626e-150", 1},
      {"1.0000000596046447753906249999", 0x3f800000u},
      {"1.000000059604644775390625", 0x3f800000u},
      {"1.0000000596046447753906250001", 0x3f800001u},
      {"1.0000001788139343261718749999", 0x3f800001u},
      {"1.000000178813934326171875", 0x3f800002u},
      {"-1.0000000596046447753906250001", 0xbf800001u},
      {"3.40282356779733661637539395458142568447e38", 0x7f7fffffu},
  };
  uint16_t h = 0;
  float f = 0;
  for (size_t j = 0; j < sizeof halves / sizeof halves[0]; j++) {
    const char* s = halves[j].s;
    CHECK(pino_json_parse_f16_span(s, strlen(s), &h) && h == halves[j].bits);
  }
  for (size_t j = 0; j < sizeof singles / sizeof singles[0]; j++) {
    const char* s = singles[j].s;
    CHECK(pino_json_parse_f32_span(s, strlen(s), &f) && test_f32_bits(f) == singles[j].bits);
  }
  h = 123;
  CHECK(!pino_json_parse_f16_span("65520", 5, &h) && h == 123);
  CHECK(!pino_json_parse_f16_span("-65520", 6, &h) && h == 123);
  const char* overflow = "3.40282356779733661637539395458142568448e38";
  test_json_reject_floats(overflow, strlen(overflow));
  test_json_reject_floats("3.4028236e38", 12);
  test_json_reject_floats("-3.4028236e38", 13);
  test_json_reject_floats("1e39", 4);
  test_json_reject_floats("1e999999999999999999999", 23);
}

static void test_json_target_tails(void) {
  char buf[1024];
  const char* ties[] = {"1.00048828125", "1.000000059604644775390625"};
  uint16_t h;
  float f;
  for (int i = 0; i < 2; i++) {
    memset(buf, '0', sizeof buf);
    memcpy(buf, ties[i], strlen(ties[i]));
    for (int tail = 0; tail <= 1; tail++) {
      buf[sizeof buf - 1] = (char)('0' + tail);
      if (i == 0) {
        CHECK(pino_json_parse_f16_span(buf, sizeof buf, &h) && h == 0x3c00 + tail);
      } else {
        CHECK(pino_json_parse_f32_span(buf, sizeof buf, &f) && test_f32_bits(f) == 0x3f800000u + (unsigned)tail);
      }
    }
  }
  memset(buf, '0', sizeof buf);
  buf[0] = '1';
  memcpy(buf + 1001, "E-1000", 6);
  CHECK(pino_json_parse_f16_span(buf, 1007, &h) && h == 0x3c00);
  buf[0] = '0';
  buf[1] = '.';
  memcpy(buf + 1001, "1e+1000", 7);
  CHECK(pino_json_parse_f32_span(buf, 1008, &f) && f == 1.0f);
}

static bool test_json_capture_f64(void* ctx, double value) {
  *(double*)ctx = value;
  return true;
}

static void test_json_target_round_trips(void) {
  char buf[64];
  unsigned count = 0;
  for (unsigned raw = 0; raw < 65536; raw++) {
    if ((raw & 0x7c00u) == 0x7c00u) continue;
    uint16_t parsed;
    size_t n = pino_format_f16_buf((uint16_t)raw, buf);
    CHECK(pino_json_parse_f16_span(buf, n, &parsed) && parsed == raw);
    count++;
  }
  CHECK(count == 63488);

  /* Exercise both signs and every finite exponent against the independent
   * shortest formatters. Use the existing event parser for binary64. */
  PinoJsonCallbacks cb = {0};
  cb.on_number = test_json_capture_f64;
  uint64_t state = 0x354af773abe21c77ULL;
  for (unsigned e = 0; e < 2047; e++) {
    for (unsigned sign = 0; sign < 2; sign++) {
      state = state * 6364136223846793005ULL + 1;
      uint64_t bits = ((uint64_t)sign << 63) | ((uint64_t)e << 52) | (state >> 12);
      size_t n = pino_format_f64_buf(test_f64_from_bits(bits), buf);
      double d = 0;
      CHECK(pino_json_parse_bytes(buf, n, &cb, &d) && test_f64_bits(d) == bits);
      uint32_t single = (sign << 31) | ((e % 255u) << 23) | ((uint32_t)state >> 9);
      n = pino_format_f32_buf(test_f32_from_bits(single), buf);
      float f;
      CHECK(pino_json_parse_f32_span(buf, n, &f) && test_f32_bits(f) == single);
    }
  }

  /* Both decimals round to the exact midpoint in binary64. Narrowing
   * that value loses the extra digit that selects the upper neighbor. */
  const char* above_half = "1.00048828125000000001";
  const char* above_single = "1.0000000596046447753906250001";
  double d = 0;
  CHECK(pino_json_parse_bytes(above_half, strlen(above_half), &cb, &d) && pino_f64_to_f16(d) == 0x3c00);
  CHECK(pino_json_parse_bytes(above_single, strlen(above_single), &cb, &d) && test_f32_bits((float)d) == 0x3f800000u);
}

static void test_json_target(void) {
  uint64_t before = pino_stat_alloc_count;
  test_json_target_syntax();
  test_json_target_integers();
  test_json_integer_floats();
  test_json_target_rounding();
  test_json_target_tails();
  test_json_target_round_trips();
  CHECK(pino_stat_alloc_count == before);
}
