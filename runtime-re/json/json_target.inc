/* D-208 typed JSON number spans. Included by pino_json.c under PINO_NUMERIC. */
#include "../pino_numeric.h"

typedef char pino_json_assert_f32_is_4[(sizeof(float) == 4) ? 1 : -1];

/* Parse the unsigned magnitude only. A minus sign is consumed solely by
 * the signed entry point, so even -0 fails for unsigned destinations. */
bool pino_json_parse_u64_span(const char* src, size_t len, uint64_t* out) {
  if (!src || !out || !len || len > 20 || (len > 1 && src[0] == '0')) return false;
  uint64_t acc = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned digit = (unsigned)(src[i] - '0');
    if (digit > 9 || acc > (UINT64_MAX - digit) / 10) return false;
    acc = acc * 10 + digit;
  }
  *out = acc;
  return true;
}

bool pino_json_parse_u32_span(const char* src, size_t len, uint32_t* out) {
  uint64_t v;
  if (!out || !pino_json_parse_u64_span(src, len, &v) || v > UINT32_MAX) return false;
  *out = (uint32_t)v;
  return true;
}

bool pino_json_parse_i32_span(const char* src, size_t len, int32_t* out) {
  if (!src || !out || !len) return false;
  bool neg = src[0] == '-';
  uint64_t v;
  if (!pino_json_parse_u64_span(src + neg, len - neg, &v)) return false;
  if (v > (uint64_t)INT32_MAX + neg) return false;
  *out = (int32_t)(neg ? -(int64_t)v : (int64_t)v);
  return true;
}

static bool json_target_digit(char c) {
  return c >= '0' && c <= '9';
}

/* Every positive binary32 midpoint is an odd integer below 2^25 times
 * a power of two with exponent >= -150. Even (2^25 - 1) * 5^150 has
 * only 113 decimal digits. Binary16 needs fewer. Beyond that prefix a
 * nonzero tail can break a tie, but cannot cross another midpoint. */
#define PINO_JSON_TARGET_DIGITS 113

static bool json_target_float(const char* src, size_t len, bool half, uint32_t* bits) {
  if (!src || !len) return false;
  bool neg = src[0] == '-';
  size_t pos = neg;
  if (pos == len || !json_target_digit(src[pos])) return false;
  if (src[pos] == '0' && pos + 1 < len && json_target_digit(src[pos + 1])) return false;

  uint8_t digits[PINO_JSON_TARGET_DIGITS + 1];
  int n = 0;
  bool sticky = false;
  int64_t exp10 = 0;
  /* Leave headroom to combine the decimal point offset and exponent
   * before testing the range, even when a long run of zeros cancels. */
  const int64_t limit = INT64_MAX / 4;
  bool fraction = false;
  for (;;) {
    do {
      uint8_t d = (uint8_t)(src[pos++] - '0');
      if (n < PINO_JSON_TARGET_DIGITS) {
        if (fraction && exp10 > -limit) exp10--;
        if (n || d) digits[n++] = d;
      } else {
        if (!fraction && exp10 < limit) exp10++;
        if (d) sticky = true;
      }
    } while (pos < len && json_target_digit(src[pos]));
    if (fraction || pos == len || src[pos] != '.') break;
    fraction = true;
    pos++;
    if (pos == len || !json_target_digit(src[pos])) return false;
  }

  uint32_t sign = neg ? (half ? 0x8000u : 0x80000000u) : 0u;
  /* The complete integer fits in uint64_t before rounding. Check this
   * before consuming any exponent, including an explicit e0. */
  if (pos == len && !fraction && n <= 19) {
    uint64_t value = 0;
    for (int i = 0; i < n; i++) value = value * 10 + digits[i];
    if (half) {
      if (value >= 65520u) return false;
      *bits = sign | pino_u64_to_f16(value);
    } else {
      float f = pino_u64_to_f32(value);
      memcpy(bits, &f, sizeof f);
      *bits |= sign;
    }
    return true;
  }

  if (pos < len && (src[pos] == 'e' || src[pos] == 'E')) {
    pos++;
    bool negative_exp = pos < len && src[pos] == '-';
    if (pos < len && (negative_exp || src[pos] == '+')) pos++;
    if (pos == len || !json_target_digit(src[pos])) return false;
    int64_t exponent = 0;
    do {
      int d = src[pos++] - '0';
      exponent = exponent > (limit - d) / 10 ? limit : exponent * 10 + d;
    } while (pos < len && json_target_digit(src[pos]));
    exp10 += negative_exp ? -exponent : exponent;
  }
  if (pos != len) return false;

  int64_t sci_exp = exp10 + n - 1;
  if (!n || sci_exp < (half ? -8 : -46)) {
    *bits = sign;
    return true;
  }
  if (sci_exp > (half ? 4 : 38)) return false;
  if (sticky) {
    digits[n++] = 1;
    exp10--;
  } else {
    while (digits[n - 1] == 0) {
      n--;
      exp10++;
    }
  }

  uint64_t mag;
  if (!json_decimal_magnitude(digits, n, (int)exp10, half ? 11 : 24, half ? 15 : 127, &mag)) {
    return false;
  }
  *bits = sign | (uint32_t)mag;
  return true;
}

bool pino_json_parse_f32_span(const char* src, size_t len, float* out) {
  uint32_t bits;
  if (!out || !json_target_float(src, len, false, &bits)) return false;
  memcpy(out, &bits, sizeof bits);
  return true;
}

bool pino_json_parse_f16_span(const char* src, size_t len, uint16_t* out) {
  uint32_t bits;
  if (!out || !json_target_float(src, len, true, &bits)) return false;
  *out = (uint16_t)bits;
  return true;
}
