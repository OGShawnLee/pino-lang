/* Independent binary16 oracle and conversion boundary vectors. */
#include <math.h>

static uint32_t test_f32_bits(float x) {
  uint32_t bits;
  memcpy(&bits, &x, sizeof bits);
  return bits;
}

static uint64_t test_f64_bits(double x) {
  uint64_t bits;
  memcpy(&bits, &x, sizeof bits);
  return bits;
}

static float test_f32_from_bits(uint32_t bits) {
  float x;
  memcpy(&x, &bits, sizeof x);
  return x;
}

static double test_f64_from_bits(uint64_t bits) {
  double x;
  memcpy(&x, &bits, sizeof x);
  return x;
}

/* Exact mathematical value for a finite, nonnegative half. */
static double test_half_value(unsigned h) {
  int field = (int)(h / 1024u);
  if (!field) return ldexp((double)h, -24);
  return ldexp(1.0 + (double)(h % 1024u) / 1024.0, field - 15);
}

enum {
  NUM_I32 = 1, NUM_U32 = 2, NUM_I64 = 4, NUM_U64 = 8,
  NUM_SIGNED = NUM_I32 | NUM_I64, NUM_ALL = NUM_SIGNED | NUM_U32 | NUM_U64
};

/* Each row supplies the set of valid targets and exact signed and unsigned
 * results. Check that rejected conversions leave a sentinel undisturbed. */
#define CHECK_NUM_CASTS(src, input, valid, si, ui) do {                        \
  int32_t i32 = 37;                                                          \
  uint32_t u32 = 37;                                                         \
  int64_t i64 = 37;                                                          \
  uint64_t u64 = 37;                                                         \
  int mask = (valid);                                                        \
  int64_t s = (si);                                                          \
  uint64_t u = (ui);                                                         \
  CHECK(pino_##src##_to_i32_checked(input, &i32) == ((mask & NUM_I32) != 0)); \
  CHECK(pino_##src##_to_u32_checked(input, &u32) == ((mask & NUM_U32) != 0)); \
  CHECK(pino_##src##_to_i64_checked(input, &i64) == ((mask & NUM_I64) != 0)); \
  CHECK(pino_##src##_to_u64_checked(input, &u64) == ((mask & NUM_U64) != 0)); \
  CHECK(i32 == ((mask & NUM_I32) ? s : 37));                                 \
  CHECK(u32 == ((mask & NUM_U32) ? u : 37));                                 \
  CHECK(i64 == ((mask & NUM_I64) ? s : 37));                                 \
  CHECK(u64 == ((mask & NUM_U64) ? u : 37));                                 \
} while (0)

static void test_half_encodings(void) {
  unsigned nan_count = 0;
  for (unsigned raw = 0; raw < 65536u; raw++) {
    uint16_t h = (uint16_t)raw;
    unsigned mag = raw & 0x7fffu;
    bool negative = (raw & 0x8000u) != 0;
    bool nan_value = mag > 0x7c00u;
    uint16_t canonical = nan_value ? 0x7e00u : h;
    float f = pino_f16_to_f32(h);
    double d = pino_f16_to_f64(h);
    uint32_t expected32;
    uint64_t expected64;
    int valid = 0;
    int32_t integer = 0;
    if (nan_value) {
      nan_count++;
      expected32 = 0x7fc00000u;
      expected64 = 0x7ff8000000000000ULL;
    } else if (mag == 0x7c00u) {
      expected32 = negative ? 0xff800000u : 0x7f800000u;
      expected64 = negative ? 0xfff0000000000000ULL : 0x7ff0000000000000ULL;
    } else {
      double exact = test_half_value(mag);
      if (negative) exact = -exact;
      expected32 = test_f32_bits((float)exact);
      expected64 = test_f64_bits(exact);
      integer = (int32_t)exact; /* All finite halves fit. */
      valid = integer < 0 ? NUM_SIGNED : NUM_ALL;
    }
    CHECK(test_f32_bits(f) == expected32);
    CHECK(test_f64_bits(d) == expected64);
    CHECK(pino_f32_to_f16(f) == canonical);
    CHECK(pino_f64_to_f16(d) == canonical);
    CHECK(pino_f16_hash_bits(h) == (mag ? canonical : 0u));
    CHECK(pino_f32_hash_bits(f) == (mag ? expected32 : 0u));
    CHECK(pino_f16_key_eq(h, canonical));
    CHECK(pino_f16_key_eq(h, (uint16_t)(h ^ 0x8000u)) == (nan_value || !mag));
    CHECK(pino_f32_key_eq(f, -f) == (nan_value || !mag));
    CHECK_NUM_CASTS(f16, h, valid, integer, (uint32_t)integer);
    CHECK_NUM_CASTS(f32, f, valid, integer, (uint32_t)integer);
    CHECK_NUM_CASTS(f64, d, valid, integer, (uint32_t)integer);
  }
  CHECK(nan_count == 2046);
}

static void test_half_midpoints(void) {
  /* The last pair uses the next power of two as the overflow endpoint.
   * Every midpoint is exact in both source formats. Incrementing/decrementing
   * the unsigned magnitude visits its two immediate source-format neighbors. */
  for (unsigned low = 0; low <= 0x7bffu; low++) {
    unsigned high = low + 1;
    unsigned even = (low & 1u) ? high : low;
    double midpoint = (test_half_value(low) + test_half_value(high)) / 2.0;
    uint64_t m64 = test_f64_bits(midpoint);
    uint32_t m32 = test_f32_bits((float)midpoint);
    for (unsigned sign = 0; sign <= 0x8000u; sign += 0x8000u) {
      uint64_t d = m64 | ((uint64_t)sign << 48);
      uint32_t f = m32 | ((uint32_t)sign << 16);
      CHECK(pino_f64_to_f16(test_f64_from_bits(d - 1)) == (sign | low));
      CHECK(pino_f64_to_f16(test_f64_from_bits(d)) == (sign | even));
      CHECK(pino_f64_to_f16(test_f64_from_bits(d + 1)) == (sign | high));
      CHECK(pino_f32_to_f16(test_f32_from_bits(f - 1)) == (sign | low));
      CHECK(pino_f32_to_f16(test_f32_from_bits(f)) == (sign | even));
      CHECK(pino_f32_to_f16(test_f32_from_bits(f + 1)) == (sign | high));
    }
  }
}

static void test_half_rounding(void) {
  double step = ldexp(1.0, -11);
  double epsilon = ldexp(1.0, -52);
  double tiny = ldexp(1.0, -25);
  CHECK(pino_f64_to_f16(1.0 + step - epsilon) == 0x3c00u);
  CHECK(pino_f64_to_f16(1.0 + step) == 0x3c00u);
  CHECK(pino_f64_to_f16(1.0 + step + epsilon) == 0x3c01u);
  CHECK(pino_f64_to_f16(1.0 + step + tiny) == 0x3c01u);
  CHECK(pino_f32_to_f16((float)(1.0 + step + tiny)) == 0x3c00u);
  CHECK(pino_f64_to_f16(1.0 + 3.0 * step - epsilon) == 0x3c01u);
  CHECK(pino_f64_to_f16(1.0 + 3.0 * step) == 0x3c02u);
  CHECK(pino_f64_to_f16(tiny) == 0);
  CHECK(pino_f64_to_f16(-tiny) == 0x8000u);
  CHECK(pino_f64_to_f16(tiny + epsilon) == 1);
  CHECK(pino_f64_to_f16(2.0 * tiny) == 1);
  CHECK(pino_f64_to_f16(ldexp(1.0, -14) - tiny) == 0x0400u);
  CHECK(pino_f64_to_f16(65504.0) == 0x7bffu);
  CHECK(pino_f64_to_f16(65519.999999) == 0x7bffu);
  CHECK(pino_f64_to_f16(65520.0) == 0x7c00u);
  CHECK(pino_f64_to_f16(-65520.0) == 0xfc00u);
  CHECK(pino_f64_to_f16(test_f64_from_bits(0x8000000000000001ULL)) == 0x8000u);
  CHECK(pino_f32_to_f16(test_f32_from_bits(1)) == 0);
  CHECK(pino_f64_to_f16(test_f64_from_bits(0xfff0000000000001ULL)) == 0x7e00u);
  CHECK(pino_f32_to_f16(test_f32_from_bits(0xff800001u)) == 0x7e00u);
}

static void test_numeric_integers(void) {
  for (int i = 0; i <= 65536; i++) {
    uint16_t h = pino_f64_to_f16((double)i);
    CHECK(pino_u64_to_f16((uint64_t)i) == h);
    CHECK(pino_i64_to_f16(i) == h);
    CHECK(pino_i64_to_f16(-i) == (i ? h | 0x8000u : 0u));
    CHECK(pino_u64_to_f32((uint64_t)i) == (float)i);
    CHECK(pino_u64_to_f64((uint64_t)i) == (double)i);
  }
  CHECK(pino_u64_to_f16(2049) == 0x6800u);
  CHECK(pino_u64_to_f16(2050) == 0x6801u);
  CHECK(pino_u64_to_f16(2051) == 0x6802u);
  CHECK(pino_u64_to_f16(65519) == 0x7bffu);
  CHECK(pino_u64_to_f16(65520) == 0x7c00u);
  CHECK(pino_i64_to_f16(INT64_MIN) == 0xfc00u);
  CHECK(pino_i64_to_f16(INT64_MAX) == 0x7c00u);
  CHECK(pino_u64_to_f16(UINT64_MAX) == 0x7c00u);
  CHECK(test_f32_bits(pino_u64_to_f32(UINT64_MAX)) == 0x5f800000u);
  CHECK(test_f64_bits(pino_u64_to_f64(UINT64_MAX)) == 0x43f0000000000000ULL);

  /* Probe even and odd ties at every exponent where integers lose bits.
   * One above an even tie catches double rounding through binary64. */
  for (int e = 24; e <= 63; e++) {
    uint64_t base = 1ULL << e;
    uint64_t half = 1ULL << (e - 24);
    uint32_t bits = (uint32_t)(e + 127) << 23;
    CHECK(test_f32_bits(pino_u64_to_f32(base + half - 1)) == bits);
    CHECK(test_f32_bits(pino_u64_to_f32(base + half)) == bits);
    CHECK(test_f32_bits(pino_u64_to_f32(base + half + 1)) == bits + 1);
    CHECK(test_f32_bits(pino_u64_to_f32(base + 3 * half - 1)) == bits + 1);
    CHECK(test_f32_bits(pino_u64_to_f32(base + 3 * half)) == bits + 2);
  }
  for (int e = 53; e <= 63; e++) {
    uint64_t base = 1ULL << e;
    uint64_t half = 1ULL << (e - 53);
    uint64_t bits = (uint64_t)(e + 1023) << 52;
    CHECK(test_f64_bits(pino_u64_to_f64(base + half - 1)) == bits);
    CHECK(test_f64_bits(pino_u64_to_f64(base + half)) == bits);
    CHECK(test_f64_bits(pino_u64_to_f64(base + half + 1)) == bits + 1);
    CHECK(test_f64_bits(pino_u64_to_f64(base + 3 * half - 1)) == bits + 1);
    CHECK(test_f64_bits(pino_u64_to_f64(base + 3 * half)) == bits + 2);
  }
}

static void test_numeric_checked(void) {
  const int positive32 = NUM_U32 | NUM_I64 | NUM_U64;
  const int positive64 = NUM_I64 | NUM_U64;
  const uint64_t high = 1ULL << 63;
  CHECK_NUM_CASTS(f64, -0.999999, NUM_ALL, 0, 0);
  CHECK_NUM_CASTS(f64, -1.0, NUM_SIGNED, -1, 0);
  CHECK_NUM_CASTS(f64, -2147483649.0, NUM_I64, -2147483649LL, 0);
  CHECK_NUM_CASTS(f64, -2147483648.9999995, NUM_SIGNED, INT32_MIN, 0);
  CHECK_NUM_CASTS(f64, -2147483648.0, NUM_SIGNED, INT32_MIN, 0);
  CHECK_NUM_CASTS(f64, 2147483647.0, NUM_ALL, INT32_MAX, INT32_MAX);
  CHECK_NUM_CASTS(f64, 2147483647.75, NUM_ALL, INT32_MAX, INT32_MAX);
  CHECK_NUM_CASTS(f64, 2147483648.0, positive32, 2147483648LL, 2147483648u);
  CHECK_NUM_CASTS(f64, 4294967295.0, positive32, UINT32_MAX, UINT32_MAX);
  CHECK_NUM_CASTS(f64, 4294967295.75, positive32, UINT32_MAX, UINT32_MAX);
  CHECK_NUM_CASTS(f64, 4294967296.0, positive64, 4294967296LL, 4294967296ULL);
  double d63 = ldexp(1.0, 63);
  double d64 = ldexp(1.0, 64);
  CHECK_NUM_CASTS(f64, -d63 - 2048.0, 0, 0, 0);
  CHECK_NUM_CASTS(f64, -d63, NUM_I64, INT64_MIN, 0);
  CHECK_NUM_CASTS(f64, d63 - 1024.0, positive64, INT64_MAX - 1023, high - 1024);
  CHECK_NUM_CASTS(f64, d63, NUM_U64, 0, high);
  CHECK_NUM_CASTS(f64, d64 - 2048.0, NUM_U64, 0, UINT64_MAX - 2047);
  CHECK_NUM_CASTS(f64, d64, 0, 0, 0);
  CHECK_NUM_CASTS(f64, test_f64_from_bits(0xfff8000000000001ULL), 0, 0, 0);

  /* Immediate binary32 neighbors of the same integer cutoffs. */
  CHECK_NUM_CASTS(f32, -0.999999f, NUM_ALL, 0, 0);
  CHECK_NUM_CASTS(f32, -1.0f, NUM_SIGNED, -1, 0);
  CHECK_NUM_CASTS(f32, -2147483904.0f, NUM_I64, -2147483904LL, 0);
  CHECK_NUM_CASTS(f32, -2147483648.0f, NUM_SIGNED, INT32_MIN, 0);
  CHECK_NUM_CASTS(f32, 2147483520.0f, NUM_ALL, 2147483520, 2147483520);
  CHECK_NUM_CASTS(f32, 2147483648.0f, positive32, 2147483648LL, 2147483648u);
  CHECK_NUM_CASTS(f32, 4294967040.0f, positive32, 4294967040LL, 4294967040u);
  CHECK_NUM_CASTS(f32, 4294967296.0f, positive64, 4294967296LL, 4294967296ULL);
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0xdf000001u), 0, 0, 0);
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0xdf000000u), NUM_I64, INT64_MIN, 0);
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0x5effffffu), positive64,
                  INT64_MAX - ((1LL << 39) - 1), high - (1ULL << 39));
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0x5f000000u), NUM_U64, 0, high);
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0x5f7fffffu), NUM_U64, 0,
                  UINT64_MAX - ((1ULL << 40) - 1));
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0x5f800000u), 0, 0, 0);
  CHECK_NUM_CASTS(f32, test_f32_from_bits(0xffc00001u), 0, 0, 0);
}

#undef CHECK_NUM_CASTS

static void test_numeric_arithmetic(void) {
  float inf = test_f32_from_bits(0x7f800000u);
  float nan_a = test_f32_from_bits(0xffc00123u);
  float nan_b = test_f32_from_bits(0x7fc45678u);
  CHECK(pino_f32_floordiv(7.0f, 3.0f) == 2.0f);
  CHECK(pino_f32_floordiv(-7.0f, 3.0f) == -3.0f);
  CHECK(pino_f32_floordiv(7.0f, -3.0f) == -3.0f);
  CHECK(pino_f32_floordiv(-7.0f, -3.0f) == 2.0f);
  CHECK(pino_f32_floordiv(1.0f, 0.1f) == 10.0f);
  CHECK(pino_f32_rem(7.0f, 3.0f) == 1.0f);
  CHECK(pino_f32_rem(-7.0f, 3.0f) == 2.0f);
  CHECK(pino_f32_rem(7.0f, -3.0f) == -2.0f);
  CHECK(pino_f32_rem(-7.0f, -3.0f) == -1.0f);
  CHECK(pino_f32_rem(-7.25f, 3.0f) == 1.75f);
  CHECK(test_f32_bits(pino_f32_rem(6.0f, -3.0f)) == 0x80000000u);
  CHECK(test_f32_bits(pino_f32_rem(-6.0f, 3.0f)) == 0);
  CHECK(test_f32_bits(pino_f32_rem(0.0f, -2.0f)) == 0x80000000u);
  CHECK(test_f32_bits(pino_f32_rem(-0.0f, 2.0f)) == 0);
  CHECK(pino_f32_key_eq(pino_f32_rem(inf, 2.0f), nan_a));
  CHECK(pino_f32_key_eq(pino_f32_rem(-inf, -2.0f), nan_a));
  CHECK(pino_f32_key_eq(pino_f32_rem(nan_a, 2.0f), nan_b));
  CHECK(pino_f32_key_eq(pino_f32_rem(1.0f, nan_a), nan_b));
  CHECK(pino_f32_hash_bits(nan_a) == 0x7fc00000u);
  CHECK(pino_f32_hash_bits(nan_b) == 0x7fc00000u);
  CHECK(pino_f32_key_eq(nan_a, nan_b));
  CHECK(!pino_f32_key_eq(nan_a, inf));
  CHECK(!pino_f32_key_eq(1.0f, 1.5f));
  CHECK(pino_f32_key_eq(inf, inf));
  CHECK(pino_f16_key_eq(0xffffu, 0x7c01u));
  CHECK(!pino_f16_key_eq(0x7c00u, 0x7c01u));
  CHECK(!pino_f16_key_eq(0x3c00u, 0x3c01u));
}

static void test_numeric_half_and_convert(void) {
  test_half_encodings();
  test_half_midpoints();
  test_half_rounding();
  test_numeric_integers();
  test_numeric_checked();
  test_numeric_arithmetic();
}
