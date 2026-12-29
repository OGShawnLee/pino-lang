/* Bit transfers and unsigned significand packing shared with half.inc. */
static uint32_t pino_num_f32_bits(float x) {
  uint32_t bits;
  memcpy(&bits, &x, sizeof bits);
  return bits;
}

static uint64_t pino_num_f64_bits(double x) {
  uint64_t bits;
  memcpy(&bits, &x, sizeof bits);
  return bits;
}

static float pino_num_f32(uint32_t bits) {
  float x;
  memcpy(&x, &bits, sizeof x);
  return x;
}

static double pino_num_f64(uint64_t bits) {
  double x;
  memcpy(&x, &bits, sizeof x);
  return x;
}

/* Pack sig * 2^(exponent - top), where top indexes sig's leading one.
 * For subnormals keep the exponent at the minimum normal value and
 * discard the extra low bits in the SAME rounding step. */
static uint64_t pino_num_pack(uint64_t sig, int top, int exponent, int fraction, int bias) {
  if (exponent > bias) return (uint64_t)(2 * bias + 1) << fraction;
  if (exponent < -bias - fraction) return 0; /* Below half the least subnormal. */

  int biased = exponent + bias;
  int shift = top - fraction;
  if (biased < 1) {
    shift += 1 - biased;
    biased = 1;
  }
  if (shift > 0) {
    /* At most 53 places for float inputs, 53 for integers (63 - 10). */
    uint64_t halfway = 1ULL << (shift - 1);
    uint64_t tail = sig & ((1ULL << shift) - 1);
    sig >>= shift;
    if (tail > halfway || (tail == halfway && (sig & 1))) sig++;
  } else {
    sig <<= -shift; /* At most fraction bits. */
  }
  /* Include the leading one in the sum. A carry increments the exponent,
   * even across the subnormal/normal and finite/infinity boundaries. */
  return ((uint64_t)(biased - 1) << fraction) + sig;
}

static uint64_t pino_num_pack_integer(uint64_t v, int fraction, int bias) {
  if (!v) return 0;
  int top = 0;
  for (int step = 32; step != 0; step /= 2) {
    if (v >> (top + step)) top += step;
  }
  return pino_num_pack(v, top, top, fraction, bias);
}

uint16_t pino_u64_to_f16(uint64_t v) {
  if (v >= 65520ULL) return 0x7C00u;
  return (uint16_t)pino_num_pack_integer(v, 10, 15);
}

uint16_t pino_i64_to_f16(int64_t v) {
  if (v >= 0) return pino_u64_to_f16((uint64_t)v);
  return (uint16_t)(0x8000u | pino_u64_to_f16(0ULL - (uint64_t)v));
}

float pino_u64_to_f32(uint64_t v) {
  return pino_num_f32((uint32_t)pino_num_pack_integer(v, 23, 127));
}

double pino_u64_to_f64(uint64_t v) {
  return pino_num_f64(pino_num_pack_integer(v, 52, 1023));
}

/* Decode the truncated magnitude before applying sign or destination limits.
 * An exponent of 64 or more also catches infinities and NaNs. */
static bool pino_num_truncate(double x, uint64_t* magnitude, bool* negative) {
  uint64_t bits = pino_num_f64_bits(x);
  int exponent = (int)((bits >> 52) & 0x7ffu) - 1023;
  if (exponent >= 64) return false;
  *negative = (bits >> 63) != 0;
  if (exponent < 0) {
    *magnitude = 0;
    return true;
  }
  uint64_t sig = (bits & 0xfffffffffffffULL) | (1ULL << 52);
  *magnitude = exponent < 52 ? sig >> (52 - exponent) : sig << (exponent - 52);
  return true;
}

bool pino_f64_to_i64_checked(double x, int64_t* out) {
  uint64_t magnitude;
  bool negative;
  if (!pino_num_truncate(x, &magnitude, &negative)) return false;
  if (negative && magnitude == (1ULL << 63)) {
    *out = INT64_MIN;
    return true;
  }
  if (magnitude > INT64_MAX) return false;
  *out = negative ? -(int64_t)magnitude : (int64_t)magnitude;
  return true;
}

bool pino_f64_to_u64_checked(double x, uint64_t* out) {
  uint64_t magnitude;
  bool negative;
  if (!pino_num_truncate(x, &magnitude, &negative) || (negative && magnitude)) return false;
  *out = magnitude;
  return true;
}

bool pino_f64_to_i32_checked(double x, int32_t* out) {
  int64_t v;
  if (!pino_f64_to_i64_checked(x, &v) || v < INT32_MIN || v > INT32_MAX) return false;
  *out = (int32_t)v;
  return true;
}

bool pino_f64_to_u32_checked(double x, uint32_t* out) {
  uint64_t v;
  if (!pino_f64_to_u64_checked(x, &v) || v > UINT32_MAX) return false;
  *out = (uint32_t)v;
  return true;
}

/* Both smaller source formats widen exactly. */
bool pino_f32_to_i32_checked(float x, int32_t* out) {
  return pino_f64_to_i32_checked(x, out);
}

bool pino_f32_to_u32_checked(float x, uint32_t* out) {
  return pino_f64_to_u32_checked(x, out);
}

bool pino_f32_to_i64_checked(float x, int64_t* out) {
  return pino_f64_to_i64_checked(x, out);
}

bool pino_f32_to_u64_checked(float x, uint64_t* out) {
  return pino_f64_to_u64_checked(x, out);
}

bool pino_f16_to_i32_checked(uint16_t h, int32_t* out) {
  return pino_f64_to_i32_checked(pino_f16_to_f64(h), out);
}

bool pino_f16_to_u32_checked(uint16_t h, uint32_t* out) {
  return pino_f64_to_u32_checked(pino_f16_to_f64(h), out);
}

bool pino_f16_to_i64_checked(uint16_t h, int64_t* out) {
  return pino_f64_to_i64_checked(pino_f16_to_f64(h), out);
}

bool pino_f16_to_u64_checked(uint16_t h, uint64_t* out) {
  return pino_f64_to_u64_checked(pino_f16_to_f64(h), out);
}

float pino_f32_floordiv(float a, float b) {
  float quotient = a / b;
#if defined(__TINYC__) && defined(_WIN32)
  /* TCC's Win64 import library lacks floorf and fmodf. Widen only after
   * rounding the quotient to float, so floor sees the same value. */
  return (float)floor(quotient);
#else
  return floorf(quotient);
#endif
}

float pino_f32_rem(float a, float b) {
#if defined(__TINYC__) && defined(_WIN32)
  /* The exact truncating remainder of two binary32 values fits binary32. */
  float r = (float)fmod(a, b);
#else
  float r = fmodf(a, b);
#endif
  if (r != 0.0f && ((r < 0.0f) != (b < 0.0f))) r += b;
  if (r == 0.0f) return pino_num_f32(pino_num_f32_bits(b) & 0x80000000u);
  return r;
}

uint64_t pino_f32_hash_bits(float x) {
  uint32_t bits = pino_num_f32_bits(x);
  uint32_t magnitude = bits & 0x7fffffffu;
  if (magnitude == 0) return 0;
  return magnitude > 0x7f800000u ? 0x7fc00000u : bits;
}

bool pino_f32_key_eq(float a, float b) {
  return pino_f32_hash_bits(a) == pino_f32_hash_bits(b);
}
