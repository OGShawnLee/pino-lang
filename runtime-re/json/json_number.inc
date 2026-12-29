/* IEEE-754 binary64 helpers and exact locale-invariant decimal parser. */
/* Included from pino_json.c as a single C99 translation unit. */

/* ------------------------------------------------------------------------- */
/* IEEE-754 binary64 helpers and exact locale-invariant decimal parser        */
/* ------------------------------------------------------------------------- */

static bool json_is_finite(double v) {
  uint64_t bits = 0;
  memcpy(&bits, &v, sizeof bits);
  return ((bits >> 52) & 0x7FFu) != 0x7FFu;
}

static double json_signed_zero(bool neg) {
  uint64_t bits = neg ? ((uint64_t)1u << 63) : 0u;
  double v = 0.0;
  memcpy(&v, &bits, sizeof bits);
  return v;
}

/* Exact powers of 10 in binary64: 10^0 .. 10^22 (5^22 < 2^53). */
static const double k_pow10_exact[23] = {
    1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
    1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22,
};

/*
 * Stack-allocated unsigned big integer for exact decimal-to-binary64 rounding
 * outside Clinger's fast path. 769 decimal digits + 5^1093 + 53-bit shift fits
 * within ~82 limbs (2624 bits); 128 limbs (4096 bits) provides wide headroom.
 */
#define PINO_JSON_BIGINT_MAX_LIMBS 128
#define PINO_JSON_MAX_SIG_DIGITS 768

typedef struct PinoJsonBigInt {
  uint32_t limbs[PINO_JSON_BIGINT_MAX_LIMBS];
  int len; /* number of active limbs; 0 represents zero */
} PinoJsonBigInt;

static void bigint_set_u32(PinoJsonBigInt* a, uint32_t v) {
  if (v == 0u) {
    a->len = 0;
  } else {
    a->limbs[0] = v;
    a->len = 1;
  }
}

static void bigint_trim(PinoJsonBigInt* a) {
  while (a->len > 0 && a->limbs[a->len - 1] == 0u) {
    a->len--;
  }
}

static void bigint_mul_add_u32(PinoJsonBigInt* a, uint32_t mul, uint32_t add) {
  uint64_t carry = (uint64_t)add;
  for (int i = 0; i < a->len; i++) {
    uint64_t prod = (uint64_t)a->limbs[i] * (uint64_t)mul + carry;
    a->limbs[i] = (uint32_t)prod;
    carry = prod >> 32;
  }
  if (carry != 0u && a->len < PINO_JSON_BIGINT_MAX_LIMBS) {
    a->limbs[a->len++] = (uint32_t)carry;
  }
}

static void bigint_mul_pow5(PinoJsonBigInt* a, int exp5) {
  static const uint32_t k_pow5_small[14] = {
      1u,        5u,         25u,        125u,        625u,        3125u,        15625u,
      78125u,    390625u,    1953125u,   9765625u,    48828125u,   244140625u,   1220703125u,
  };
  while (exp5 >= 13) {
    bigint_mul_add_u32(a, k_pow5_small[13], 0u);
    exp5 -= 13;
  }
  if (exp5 > 0) {
    bigint_mul_add_u32(a, k_pow5_small[exp5], 0u);
  }
}

static void bigint_shl(PinoJsonBigInt* a, int shift) {
  if (a->len == 0 || shift <= 0) {
    return;
  }
  int word_shift = shift / 32;
  int bit_shift = shift % 32;
  int old_len = a->len;
  int new_len = old_len + word_shift + (bit_shift > 0 ? 1 : 0);
  if (new_len > PINO_JSON_BIGINT_MAX_LIMBS) {
    new_len = PINO_JSON_BIGINT_MAX_LIMBS;
  }
  if (bit_shift == 0) {
    for (int i = new_len - 1; i >= word_shift; i--) {
      a->limbs[i] = a->limbs[i - word_shift];
    }
  } else {
    uint32_t carry = 0u;
    for (int i = old_len - 1; i >= 0; i--) {
      uint32_t cur = a->limbs[i];
      int dst_hi = i + word_shift + 1;
      if (dst_hi < PINO_JSON_BIGINT_MAX_LIMBS) {
        a->limbs[dst_hi] = (i == old_len - 1) ? (cur >> (32 - bit_shift)) : (carry | (cur >> (32 - bit_shift)));
      }
      carry = cur << bit_shift;
    }
    if (word_shift < PINO_JSON_BIGINT_MAX_LIMBS) {
      a->limbs[word_shift] = carry;
    }
  }
  for (int i = 0; i < word_shift && i < PINO_JSON_BIGINT_MAX_LIMBS; i++) {
    a->limbs[i] = 0u;
  }
  a->len = new_len;
  bigint_trim(a);
}

static void bigint_shl1(PinoJsonBigInt* a) {
  uint32_t carry = 0u;
  for (int i = 0; i < a->len; i++) {
    uint32_t next_carry = a->limbs[i] >> 31;
    a->limbs[i] = (a->limbs[i] << 1) | carry;
    carry = next_carry;
  }
  if (carry != 0u && a->len < PINO_JSON_BIGINT_MAX_LIMBS) {
    a->limbs[a->len++] = carry;
  }
}

static void bigint_shr1(PinoJsonBigInt* a) {
  uint32_t carry = 0u;
  for (int i = a->len - 1; i >= 0; i--) {
    uint32_t next_carry = a->limbs[i] & 1u;
    a->limbs[i] = (a->limbs[i] >> 1) | (carry << 31);
    carry = next_carry;
  }
  bigint_trim(a);
}

static int bigint_bit_len(const PinoJsonBigInt* a) {
  if (a->len == 0) {
    return 0;
  }
  uint32_t top = a->limbs[a->len - 1];
  int bits = (a->len - 1) * 32;
  while (top != 0u) {
    bits++;
    top >>= 1;
  }
  return bits;
}

static int bigint_cmp(const PinoJsonBigInt* a, const PinoJsonBigInt* b) {
  if (a->len != b->len) {
    return a->len < b->len ? -1 : 1;
  }
  for (int i = a->len - 1; i >= 0; i--) {
    if (a->limbs[i] != b->limbs[i]) {
      return a->limbs[i] < b->limbs[i] ? -1 : 1;
    }
  }
  return 0;
}

/* Precondition: a >= b. */
static void bigint_sub(PinoJsonBigInt* a, const PinoJsonBigInt* b) {
  uint64_t borrow = 0u;
  for (int i = 0; i < a->len; i++) {
    uint64_t av = (uint64_t)a->limbs[i];
    uint64_t bv = i < b->len ? (uint64_t)b->limbs[i] : 0u;
    uint64_t sub = bv + borrow;
    if (av >= sub) {
      a->limbs[i] = (uint32_t)(av - sub);
      borrow = 0u;
    } else {
      a->limbs[i] = (uint32_t)((((uint64_t)1u << 32) + av) - sub);
      borrow = 1u;
    }
  }
  bigint_trim(a);
}

static void bigint_from_decimal(PinoJsonBigInt* a, const uint8_t* digits, int ndigits) {
  static const uint32_t k_pow10_u32[10] = {
      1u, 10u, 100u, 1000u, 10000u, 100000u, 1000000u, 10000000u, 100000000u, 1000000000u,
  };
  bigint_set_u32(a, 0u);
  int i = 0;
  while (i < ndigits) {
    int chunk_len = ndigits - i;
    if (chunk_len > 9) {
      chunk_len = 9;
    }
    uint32_t chunk = 0u;
    for (int j = 0; j < chunk_len; j++) {
      chunk = chunk * 10u + (uint32_t)digits[i + j];
    }
    bigint_mul_add_u32(a, k_pow10_u32[chunk_len], chunk);
    i += chunk_len;
  }
}

/* The caller bounds the decimal exponent and supplies nonzero digits.
 * For these IEEE formats the normal exponent range is [1 - bias, bias].
 * Precision includes the implicit bit. The result excludes the sign bit. */
static bool json_decimal_magnitude(const uint8_t* digits, int ndigits, int e10,
                                   int precision, int bias, uint64_t* magnitude);

/* Converts validated decimal digits[0..ndigits) * 10^exp10 to exact binary64. */
static bool decimal_to_f64_exact(bool neg, const uint8_t* digits, int ndigits, int64_t exp10, double* out) {
  if (ndigits == 0) {
    *out = json_signed_zero(neg);
    return true;
  }

  /* Scientific exponent: value is d.ddd... * 10^sci_exp (1 <= d <= 9). */
  int64_t sci_exp = exp10 + (int64_t)(ndigits - 1);
  if (sci_exp > 308) {
    return false; /* guaranteed overflow to +/-Infinity */
  }
  if (sci_exp < -325) {
    *out = json_signed_zero(neg); /* guaranteed underflow to +/-0.0 */
    return true;
  }

  /* Clinger's exact fast path: <= 15 digits (exact in binary64) and |exp10| <= 22. */
  if (ndigits <= 15 && exp10 >= -22 && exp10 <= 22) {
    uint64_t sig = 0u;
    for (int i = 0; i < ndigits; i++) {
      sig = sig * 10u + (uint64_t)digits[i];
    }
    double v = (exp10 >= 0) ? ((double)sig * k_pow10_exact[exp10]) : ((double)sig / k_pow10_exact[-exp10]);
    *out = neg ? -v : v;
    return true;
  }

  uint64_t bits;
  if (!json_decimal_magnitude(digits, ndigits, (int)exp10, 53, 1023, &bits)) {
    return false;
  }
  if (neg) bits |= (uint64_t)1u << 63;
  memcpy(out, &bits, sizeof bits);
  return true;
}

static bool json_decimal_magnitude(const uint8_t* digits, int ndigits, int e10,
                                   int precision, int bias, uint64_t* magnitude) {
  /* Exact multiprecision conversion: (num / den) * 2^e10. */
  PinoJsonBigInt num;
  PinoJsonBigInt den;
  bigint_from_decimal(&num, digits, ndigits);
  bigint_set_u32(&den, 1u);

  if (e10 > 0) {
    bigint_mul_pow5(&num, e10);
  } else if (e10 < 0) {
    bigint_mul_pow5(&den, -e10);
  }

  const int fraction = precision - 1;
  const int min_e2 = 1 - bias - fraction;
  const int max_e2 = bias - fraction;
  int nb = bigint_bit_len(&num);
  int db = bigint_bit_len(&den);
  int e2 = (nb - db) + e10 - precision;
  if (e2 < min_e2) {
    e2 = min_e2;
  }

  int exp_diff = e10 - e2;
  if (exp_diff > 0) {
    bigint_shl(&num, exp_diff);
  } else if (exp_diff < 0) {
    bigint_shl(&den, -exp_diff);
  }

  /* Normalize, then walk the shifted divisor down to the units bit. */
  bigint_shl(&den, precision);
  while (bigint_cmp(&num, &den) >= 0) {
    bigint_shl1(&den);
    e2++;
  }

  bigint_shr1(&den);
  while (e2 > min_e2 && bigint_cmp(&num, &den) < 0) {
    bigint_shl1(&num);
    e2--;
  }

  /* Extract the quotient q and leave the exact remainder in num. */
  uint64_t q = 0u;
  for (int bit = fraction; bit >= 0; bit--) {
    if (bigint_cmp(&num, &den) >= 0) {
      bigint_sub(&num, &den);
      q |= (uint64_t)1u << bit;
    }
    if (bit > 0) {
      bigint_shr1(&den);
    }
  }

  /* Round to nearest, ties to even. */
  bigint_shl1(&num);
  int cmp = bigint_cmp(&num, &den);
  if (cmp > 0 || (cmp == 0 && (q & 1u) != 0u)) {
    q++;
  }
  if (q == ((uint64_t)1u << precision)) {
    q >>= 1;
    e2++;
  }
  if (e2 > max_e2) {
    return false; /* overflow to +/-Infinity */
  }

  /* A normal q contributes the low unit of the biased exponent through
   * its implicit bit. At min_e2 a subnormal q already is the encoding. */
  *magnitude = ((uint64_t)(e2 - min_e2) << fraction) + q;
  return true;
}
