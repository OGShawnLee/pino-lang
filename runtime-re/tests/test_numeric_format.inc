/* Source-precision round trips and an independent exact interval oracle.
 * test_half.inc supplies bit transfers and the mathematical half value. */
#include <float.h>

static void test_format_inline(PinoString s, const char* text) {
  if ((uint64_t)pino_str_len(&s) <= PINO_STR_INLINE_MAX) CHECK(pino_str_is_inline(&s));
  else CHECK(!pino_str_is_inline(&s));
  CHECK(pino_str_is_ascii(&s));
  CHECK(str_is(s, text));
  CHECK(pino_str_data(&s)[pino_str_len(&s)] == '\0');
  pino_str_release(s);
}

static void test_format_unsigned(void) {
  static const struct {
    uint64_t value;
    const char* text;
  } cases[] = {
    {0, "0"}, {1, "1"}, {9, "9"}, {10, "10"}, {99, "99"}, {100, "100"},
    {101, "101"}, {10000, "10000"}, {4294967295ULL, "4294967295"},
    {4294967296ULL, "4294967296"}, {100000000000000ULL, "100000000000000"}, /* AEGIS-A-02: 15 bytes */
    {9223372036854775807ULL, "9223372036854775807"},
    {9223372036854775808ULL, "9223372036854775808"},
    {10000000000000000000ULL, "10000000000000000000"},
    {UINT64_MAX, "18446744073709551615"}
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    char buf[32];
    memset(buf, '?', sizeof buf);
    size_t n = pino_format_u64_buf(cases[i].value, buf);
    CHECK(n == strlen(cases[i].text));
    CHECK(n <= 20 && buf[n] == '\0' && buf[n + 1] == '?');
    CHECK(memcmp(buf, cases[i].text, strlen(cases[i].text) + 1) == 0);
    test_format_inline(pino_u64_to_str(cases[i].value), cases[i].text);
  }

  /* Cross-check pair emission against single-digit extraction. */
  uint64_t state = 1;
  for (int i = 0; i < 4096; i++) {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    uint64_t v = state;
    char buf[32], expected[21];
    char* start = expected + 20;
    *start = '\0';
    do {
      *--start = (char)('0' + v % 10);
      v /= 10;
    } while (v);
    size_t n = pino_format_u64_buf(state, buf);
    CHECK(n == strlen(start) && memcmp(buf, start, n + 1) == 0);
    test_format_inline(pino_u64_to_str(state), start);
  }
}

/* Multiply small integers in base 2^32. Six words leave room for a
 * 26-bit midpoint times 5^46 and the corresponding scaled decimal. */
typedef struct TestFormatInt {
  uint32_t words[6];
} TestFormatInt;

static void test_format_mul(TestFormatInt* v, uint32_t factor) {
  uint64_t carry = 0;
  for (int i = 0; i < 6; i++) {
    carry += (uint64_t)v->words[i] * factor;
    v->words[i] = (uint32_t)carry;
    carry >>= 32;
  }
  CHECK(carry == 0);
}

/* Compare c * 10^d to x. Adjacent binary32 values and their midpoints
 * fit exactly in binary64, even across a power-of-two boundary. Clear
 * both denominators before comparing, without parsing a decimal float. */
static int test_format_cmp(uint32_t c, int d, double x) {
  int e;
  double frac = frexp(x, &e);
  uint32_t m = (uint32_t)ldexp(frac, 26);
  e -= 26;
  CHECK(ldexp((double)m, e) == x);
  TestFormatInt a = {{c}}, b = {{m}};
  TestFormatInt* fives = d < 0 ? &b : &a;
  int n = abs(d);
  while (n >= 13) {
    test_format_mul(fives, 1220703125u);
    n -= 13;
  }
  uint32_t power = 1;
  for (int i = 0; i < n; i++) power *= 5;
  test_format_mul(fives, power);
  TestFormatInt* twos = d < e ? &b : &a;
  n = abs(d - e);
  while (n >= 31) {
    test_format_mul(twos, 1u << 31);
    n -= 31;
  }
  test_format_mul(twos, 1u << n);
  for (int i = 5; i >= 0; i--) {
    if (a.words[i] != b.words[i]) return a.words[i] > b.words[i] ? 1 : -1;
  }
  return 0;
}

static bool test_format_digit(char c) {
  return c >= '0' && c <= '9';
}

/* Check syntax and strip only the zeroes needed for fixed layout. */
static uint32_t test_format_coefficient(const char* text, int* exponent, int limit) {
  const char* p = text;
  uint64_t value = 0;
  while (test_format_digit(*p)) value = value * 10 + (*p++ - '0');
  int whole = (int)(p - text);
  CHECK(whole >= 1 && (whole == 1 || *text != '0'));
  int fraction = 0;
  if (*p == '.') {
    p++;
    while (test_format_digit(*p)) {
      value = value * 10 + (*p++ - '0');
      fraction++;
    }
    CHECK(fraction > 0 && (fraction == 1 || p[-1] != '0'));
  }
  int d = -fraction;
  bool scientific = *p == 'E';
  if (scientific) {
    CHECK(whole == 1 && *text != '0' && (fraction == 0 || p[-1] != '0'));
    if (strlen(p) != 4) {
      CHECK(false);
      return 0;
    }
    CHECK((p[1] == '+' || p[1] == '-') && test_format_digit(p[2]) && test_format_digit(p[3]));
    d += (p[1] == '-' ? -1 : 1) * (10 * (p[2] - '0') + p[3] - '0');
    p += 4;
  } else {
    CHECK(fraction > 0);
  }
  CHECK(*p == '\0' && value != 0);
  if (!value) return 0;
  while (value % 10 == 0) {
    value /= 10;
    d++;
  }
  int digits = 1;
  for (uint64_t v = value; v >= 10; v /= 10) digits++;
  int sci = d + digits - 1;
  CHECK(scientific == (sci < -4 || sci >= 17));
  CHECK(digits <= limit);
  *exponent = d;
  return (uint32_t)value;
}

static void test_format_interval(const char* text, int limit, bool even,
                                 double prev, double x, double next) {
  int d = 0;
  uint32_t c = test_format_coefficient(text, &d, limit);
  if (!c) return;
  double lo = (prev + x) / 2;
  double hi = (x + next) / 2;
  int lower = test_format_cmp(c, d, lo);
  int upper = test_format_cmp(c, d, hi);
  CHECK(lower > 0 || (even && lower == 0));
  CHECK(upper < 0 || (even && upper == 0));

  /* Every shorter candidate lies on the next coarser grid. If neither
   * neighbor fits, no point on that grid can round back to x. */
  if (c >= 10) {
    int down = test_format_cmp(c / 10, d + 1, lo);
    int up = test_format_cmp(c / 10 + 1, d + 1, hi);
    CHECK(down < 0 || (!even && down == 0));
    CHECK(up > 0 || (!even && up == 0));
  }

  /* When another candidate fits, compare x with the decimal midpoint.
   * A tie must select the even final digit. */
  /* Below a one-digit power of ten the previous candidate is 9 * 10^(d-1). */
  uint32_t base = c == 1 ? 10 : c;
  int place = c == 1 ? d - 1 : d;
  int left = test_format_cmp(base - 1, place, lo);
  if (left > 0 || (even && left == 0)) {
    int side = test_format_cmp(2 * base - 1, place, 2 * x);
    CHECK(side < 0 || (side == 0 && !(base & 1)));
  }
  int right = test_format_cmp(c + 1, d, hi);
  if (right < 0 || (even && right == 0)) {
    int side = test_format_cmp(2 * c + 1, d, 2 * x);
    CHECK(side > 0 || (side == 0 && !(c & 1)));
  }
}

static void test_format_half(void) {
  test_format_inline(pino_f16_to_str(1), "6E-08");
  test_format_inline(pino_f16_to_str(0x7bffu), "65500.0");
  for (unsigned raw = 0; raw < 65536u; raw++) {
    int before = g_failures;
    uint16_t h = (uint16_t)raw;
    bool neg = (h >> 15) != 0;
    unsigned mag = h & 0x7fffu;
    char buf[32];
    memset(buf, '?', sizeof buf);
    size_t n = pino_format_f16_buf(h, buf);
    CHECK(n <= 22 && buf[n] == '\0' && buf[n + 1] == '?');
    if (n > 22 || buf[n]) return;
    CHECK(strlen(buf) == n);
    test_format_inline(pino_f16_to_str(h), buf);
    if (mag >= 0x7c00u) {
      const char* expected = mag > 0x7c00u ? "NaN" : (neg ? "-Infinity" : "Infinity");
      CHECK(strcmp(buf, expected) == 0);
    } else {
      char* end;
      double parsed = strtod(buf, &end);
      CHECK(end == buf + n && pino_f64_to_f16(parsed) == h);
      CHECK((buf[0] == '-') == neg);
      if (mag == 0) {
        CHECK(strcmp(buf, neg ? "-0.0" : "0.0") == 0);
      } else {
        test_format_interval(buf + neg, 5, !(mag & 1), test_half_value(mag - 1),
                             test_half_value(mag), test_half_value(mag + 1));
      }
    }
    if (g_failures != before) {
      printf("binary16 0x%04x formatted as %s\n", raw, buf);
      return;
    }
  }
}

static void test_format_single(uint32_t bits, const char* expected) {
  int before = g_failures;
  float x = test_f32_from_bits(bits);
  uint32_t mag = bits & 0x7fffffffu;
  bool neg = bits >> 31;
  char buf[32];
  memset(buf, '?', sizeof buf);
  size_t n = pino_format_f32_buf(x, buf);
  CHECK(n <= 22 && buf[n] == '\0' && buf[n + 1] == '?');
  if (n > 22 || buf[n]) return;
  CHECK(strlen(buf) == n);
  if (expected) CHECK(strcmp(buf, expected) == 0);
  test_format_inline(pino_f32_to_str(x), buf);
  if (mag >= 0x7f800000u) {
    const char* special = mag > 0x7f800000u ? "NaN" : (neg ? "-Infinity" : "Infinity");
    CHECK(strcmp(buf, special) == 0);
  } else {
    char* end;
#if defined(__TINYC__) && defined(_WIN32)
    float parsed = (float)strtod(buf, &end);
#else
    float parsed = strtof(buf, &end);
#endif
    CHECK(end == buf + n && test_f32_bits(parsed) == bits);
    CHECK((buf[0] == '-') == neg);
    if (mag) {
      double next = mag == 0x7f7fffffu ? ldexp(1.0, 128) : test_f32_from_bits(mag + 1);
      test_format_interval(buf + neg, 9, !(mag & 1), test_f32_from_bits(mag - 1),
                           test_f32_from_bits(mag), next);
    }
  }
  if (g_failures != before) printf("binary32 0x%08x formatted as %s\n", (unsigned)bits, buf);
}

static void test_format_singles(void) {
  test_format_single(0, "0.0");
  test_format_single(0x80000000u, "-0.0");
  test_format_single(test_f32_bits(0.1f), "0.1");
  test_format_single(test_f32_bits(0.2f), "0.2");
  test_format_single(test_f32_bits(0.3f), "0.3");
  test_format_single(test_f32_bits(1.0f), "1.0");
  test_format_single(test_f32_bits(-42.5f), "-42.5");
  /* At this spacing either neighboring tenth rounds back. */
  test_format_single(test_f32_bits(2097152.25f), "2097152.2");
  test_format_single(test_f32_bits(2097152.75f), "2097152.8");
  test_format_single(test_f32_bits(1e-4f), "0.0001");
  test_format_single(test_f32_bits(1e-5f), "1E-05");
  test_format_single(test_f32_bits(1e15f), "1000000000000000.0");
  test_format_single(test_f32_bits(1e16f), "10000000000000000.0");
  test_format_single(test_f32_bits(-1e16f), "-10000000000000000.0"); /* AEGIS-A-02: 20 bytes */
  test_format_single(test_f32_bits(1e17f), "1E+17");
  test_format_single(1, "1E-45");
  test_format_single(2, "3E-45");
  test_format_single(0x007fffffu, "1.1754942E-38");
  test_format_single(test_f32_bits(FLT_MIN), "1.1754944E-38");
  test_format_single(test_f32_bits(FLT_MAX), "3.4028235E+38");
  test_format_single(0x7f800000u, "Infinity");
  test_format_single(0xff800000u, "-Infinity");
  test_format_single(0xffc00001u, "NaN");
  test_format_single(0x7f800001u, "NaN");

  /* Every normal exponent transition and all subnormal powers of two. */
  for (unsigned e = 1; e <= 254; e++) {
    uint32_t bits = e << 23;
    test_format_single(bits - 1, NULL);
    test_format_single(bits, NULL);
    test_format_single(bits + 1, NULL);
    test_format_single(bits + 0x400000u, NULL);
  }
  for (unsigned i = 0; i < 23; i++) {
    test_format_single((1u << i) - 1, NULL);
    test_format_single(1u << i, NULL);
    test_format_single((1u << i) + 1, NULL);
  }
  uint32_t state = 0x61c88647u;
  for (int i = 0; i < 20000; i++) {
    state = 1664525u * state + 1013904223u;
    test_format_single(state, NULL);
  }
}

static void test_numeric_format(void) {
  uint64_t allocs = pino_stat_alloc_count;
  uint64_t frees = pino_stat_dealloc_count;
  test_format_unsigned();
  test_format_half();
  test_format_singles();
  CHECK(pino_stat_alloc_count == allocs);
  CHECK(pino_stat_dealloc_count == frees);
}
