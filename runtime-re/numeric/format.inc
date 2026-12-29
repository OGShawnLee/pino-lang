/* Decimal text for the optional numeric widths. Both float formats use
 * the same Ryu interval reduction, with two extra bits for midpoints. */
static const char pino_num_pairs[] =
    "0001020304050607080910111213141516171819"
    "2021222324252627282930313233343536373839"
    "4041424344454647484950515253545556575859"
    "6061626364656667686970717273747576777879"
    "8081828384858687888990919293949596979899";

static char* pino_num_digits(uint64_t v, char* end) {
  while (v >= 100) {
    uint64_t q = v / 100;
    end -= 2;
    memcpy(end, pino_num_pairs + 2 * (v - q * 100), 2);
    v = q;
  }
  if (v < 10) {
    *--end = (char)('0' + v);
  } else {
    end -= 2;
    memcpy(end, pino_num_pairs + 2 * v, 2);
  }
  return end;
}

size_t pino_format_u64_buf(uint64_t v, char buf[32]) {
  char digits[20];
  char* start = pino_num_digits(v, digits + 20);
  size_t len = (size_t)(digits + 20 - start);
  memcpy(buf, start, len);
  buf[len] = '\0';
  return len;
}

/* For d = -46..30, ceil(2^k / 10^d), k = 63 + ceil(log2(10^d)).
 * Round upward so an exact integral product never falls below its floor.
 * To verify the precision for each e, sum floor(m * 2^e / 10^d) over
 * 0 <= m < 2^27. The sum is unchanged with the rounded multiplier, so
 * no term increases. This covers both endpoints and twice the center. */
static const uint64_t pino_num_scale[77] = {
  0xe0352f62a19e306fULL, 0xb35dbf821ae4f38cULL, 0x8f7e32ce7bea5c70ULL,
  0xe596b7b0c643c71aULL, 0xb7abc627050305aeULL, 0x92efd1b8d0cf37bfULL,
  0xeb194f8e1ae525feULL, 0xbc143fa4e250eb32ULL, 0x96769950b50d88f5ULL,
  0xf0bdc21abb48db21ULL, 0xc097ce7bc90715b4ULL, 0x9a130b963a6c115dULL,
  0xf684df56c3e01bc7ULL, 0xc5371912364ce306ULL, 0x9dc5ada82b70b59eULL,
  0xfc6f7c4045812297ULL, 0xc9f2c9cd04674edfULL, 0xa18f07d736b90be6ULL,
  0x813f3978f8940985ULL, 0xcecb8f27f4200f3aULL, 0xa56fa5b99019a5c8ULL,
  0x84595161401484a0ULL, 0xd3c21bcecceda100ULL, 0xa968163f0a57b400ULL,
  0x878678326eac9000ULL, 0xd8d726b7177a8000ULL, 0xad78ebc5ac620000ULL,
  0x8ac7230489e80000ULL, 0xde0b6b3a76400000ULL, 0xb1a2bc2ec5000000ULL,
  0x8e1bc9bf04000000ULL, 0xe35fa931a0000000ULL, 0xb5e620f480000000ULL,
  0x9184e72a00000000ULL, 0xe8d4a51000000000ULL, 0xba43b74000000000ULL,
  0x9502f90000000000ULL, 0xee6b280000000000ULL, 0xbebc200000000000ULL,
  0x9896800000000000ULL, 0xf424000000000000ULL, 0xc350000000000000ULL,
  0x9c40000000000000ULL, 0xfa00000000000000ULL, 0xc800000000000000ULL,
  0xa000000000000000ULL, 0x8000000000000000ULL, 0xcccccccccccccccdULL,
  0xa3d70a3d70a3d70bULL, 0x83126e978d4fdf3cULL, 0xd1b71758e219652cULL,
  0xa7c5ac471b478424ULL, 0x8637bd05af6c69b6ULL, 0xd6bf94d5e57a42bdULL,
  0xabcc77118461cefdULL, 0x89705f4136b4a598ULL, 0xdbe6fecebdedd5bfULL,
  0xafebff0bcb24aaffULL, 0x8cbccc096f5088ccULL, 0xe12e13424bb40e14ULL,
  0xb424dc35095cd810ULL, 0x901d7cf73ab0acdaULL, 0xe69594bec44de15cULL,
  0xb877aa3236a4b44aULL, 0x9392ee8e921d5d08ULL, 0xec1e4a7db69561a6ULL,
  0xbce5086492111aebULL, 0x971da05074da7befULL, 0xf1c90080baf72cb2ULL,
  0xc16d9a0095928a28ULL, 0x9abe14cd44753b53ULL, 0xf79687aed3eec552ULL,
  0xc612062576589ddbULL, 0x9e74d1b791e07e49ULL, 0xfd87b5f28300ca0eULL,
  0xcad2f7f5359a3b3fULL, 0xa2425ff75e14fc32ULL,
};

/* floor(m * factor / 2^shift), with m < 2^27 and shift in [60, 63]. */
static uint32_t pino_num_mul_shift(uint32_t m, uint64_t factor, int shift) {
  uint64_t low = (uint64_t)m * (uint32_t)factor;
  uint64_t high = m * (factor >> 32) + (low >> 32);
  return (uint32_t)(high >> (shift - 32));
}

/* Test whether m * 2^e / 10^d is integral. After cancellation the only
 * possible denominator is a power of two or a power of five. */
static bool pino_num_exact(uint32_t m, int e, int d) {
  if (d > 0) {
    static const uint32_t pow5[] = {
      1, 5, 25, 125, 625, 3125, 15625, 78125, 390625, 1953125, 9765625, 48828125
    };
    return d <= 11 && m % pow5[d] == 0;
  }
  int bits = d - e;
  return bits <= 0 || (bits < 27 && (m & ((1u << bits) - 1)) == 0);
}

/* Input is sig * 2^(e+2). A normal power of two above the smallest
 * normal has half the usual gap to its predecessor. */
static uint32_t pino_num_shortest(uint32_t sig, int e, bool narrow, int* exponent) {
  uint32_t mv = sig * 4;
  uint32_t mm = mv - (narrow ? 1 : 2);
  uint32_t mp = mv + 2;
  bool even = (sig & 1) == 0;

  /* d = floor(log10(2^e)). C99 division truncates toward zero, so
   * compensate for negative floors and positive ceilings explicitly. */
  int d = (e * 78913 - (e < 0 ? 262143 : 0)) / 262144;
  int k = 63 + (d * 217706 + (d > 0 ? 65535 : 0)) / 65536;
  uint64_t factor = pino_num_scale[d + 46];
  int shift = k - e;

  /* One quarter ULP spans [1, 10) scaled units. Convert the binary
   * rounding interval into an inclusive range of decimal integers.
   * Exact midpoints belong to the even binary significand. */
  uint32_t lo = pino_num_mul_shift(mm, factor, shift);
  uint32_t hi = pino_num_mul_shift(mp, factor, shift);
  if (!even || !pino_num_exact(mm, e, d)) lo++;
  if (!even && pino_num_exact(mp, e, d)) hi--;

  /* Retain a guard bit and remember any nonzero remainder. Dividing
   * twice the center by ten preserves the guard at each coarser scale. */
  uint32_t twice = pino_num_mul_shift(2 * mv, factor, shift);
  bool sticky = !pino_num_exact(2 * mv, e, d);
  while ((lo + 9) / 10 <= hi / 10) {
    lo = (lo + 9) / 10;
    hi /= 10;
    sticky = sticky || twice % 10 != 0;
    twice /= 10;
    d++;
  }
  *exponent = d;
  uint32_t nearest = twice / 2;
  if ((twice & 1) && (sticky || (nearest & 1))) nearest++;
  if (nearest < lo) return lo;
  return nearest > hi ? hi : nearest;
}

/* TYPE-20 uses the exponent of the shortest decimal. The largest fixed
 * form needs a sign, 17 digits and ".0". Scientific exponents fit a pair. */
static char* pino_num_decimal(char* p, uint32_t value, int exponent) {
  char digits[9];
  char* start = pino_num_digits(value, digits + 9);
  int n = (int)(digits + 9 - start);
  int sci = exponent + n - 1;
  if (sci < -4 || sci >= 17) {
    *p++ = start[0];
    if (n > 1) {
      *p++ = '.';
      memcpy(p, start + 1, (size_t)(n - 1));
      p += n - 1;
    }
    *p++ = 'E';
    *p++ = sci < 0 ? '-' : '+';
    memcpy(p, pino_num_pairs + 2 * (sci < 0 ? -sci : sci), 2);
    return p + 2;
  }
  if (sci < 0) {
    *p++ = '0';
    *p++ = '.';
    for (int i = -1; i > sci; i--) *p++ = '0';
    memcpy(p, start, (size_t)n);
    return p + n;
  }
  if (exponent >= 0) {
    memcpy(p, start, (size_t)n);
    p += n;
    for (int i = 0; i < exponent; i++) *p++ = '0';
    *p++ = '.';
    *p++ = '0';
    return p;
  }
  int whole = sci + 1;
  memcpy(p, start, (size_t)whole);
  p[whole] = '.';
  memcpy(p + whole + 1, start + whole, (size_t)(n - whole));
  return p + n + 1;
}

static size_t pino_num_format_float(bool negative, int field, uint32_t fraction,
                                    int width, int bias, char* buf) {
  char* p = buf;
  if (field == 2 * bias + 1 && fraction) {
    memcpy(buf, "NaN", 4);
    return 3;
  }
  if (negative) *p++ = '-';
  if (field == 2 * bias + 1) {
    memcpy(p, "Infinity", 8);
    p += 8;
  } else if (!field && !fraction) {
    memcpy(p, "0.0", 3);
    p += 3;
  } else {
    uint32_t sig = field ? (1u << width) | fraction : fraction;
    int e = (field ? field : 1) - bias - width - 2;
    int exponent;
    uint32_t value = pino_num_shortest(sig, e, field > 1 && !fraction, &exponent);
    p = pino_num_decimal(p, value, exponent);
  }
  *p = '\0';
  return (size_t)(p - buf);
}

size_t pino_format_f32_buf(float x, char buf[32]) {
  uint32_t bits = pino_num_f32_bits(x);
  return pino_num_format_float(bits >> 31, (bits >> 23) & 255, bits & 0x7fffffu, 23, 127, buf);
}

size_t pino_format_f16_buf(uint16_t h, char buf[32]) {
  return pino_num_format_float(h >> 15, (h >> 10) & 31, h & 1023, 10, 15, buf);
}

PinoString pino_u64_to_str(uint64_t v) {
  char digits[20];
  char* start = pino_num_digits(v, digits + 20);
  size_t len = (size_t)(digits + 20 - start);
  if (len <= PINO_STR_INLINE_MAX) return pino_str_make_inline_ascii(start, len);
  PinoStrBuf* b = pino_strbuf_alloc((int64_t)len);
  memcpy(b->data, start, len);
  return pino_strbuf_seal_ascii(b, (int64_t)len);
}

PinoString pino_f32_to_str(float x) {
  char buf[32];
  size_t len = pino_format_f32_buf(x, buf);
  if (len <= PINO_STR_INLINE_MAX) return pino_str_make_inline_ascii(buf, len);
  PinoStrBuf* b = pino_strbuf_alloc((int64_t)len);
  memcpy(b->data, buf, len);
  return pino_strbuf_seal_ascii(b, (int64_t)len);
}

PinoString pino_f16_to_str(uint16_t h) {
  char buf[32];
  size_t len = pino_format_f16_buf(h, buf);
  return pino_str_make_inline_ascii(buf, len);
}
