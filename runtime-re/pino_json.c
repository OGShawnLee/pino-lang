/*
 * pino_json.c - strict RFC 8259 / D-196 UTF-8 JSON parser and streaming writer
 * (ticket 139).
 *
 * Key invariants:
 *   - Length-bounded scanning: never reads past `data + len`.
 *   - Explicit bounded container stack (`PINO_JSON_MAX_DEPTH == 64`), zero recursion.
 *   - Strict RFC 3629 UTF-8 validation and UTF-16 surrogate pair combining.
 *   - Locale-invariant, exact IEEE-754 binary64 round-to-nearest-even number parser
 *     (Clinger fast path + stack-allocated multiprecision fallback; never calls strtod).
 *   - Exact pino_alloc / pino_dealloc accounting on every path (`allocs == frees`).
 */
#include "pino_json.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef char pino_json_assert_f64_is_8[(sizeof(double) == 8) ? 1 : -1];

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

  /* Exact multiprecision conversion: (num / den) * 2^shift2. */
  PinoJsonBigInt num;
  PinoJsonBigInt den;
  bigint_from_decimal(&num, digits, ndigits);
  bigint_set_u32(&den, 1u);

  int e10 = (int)exp10;
  if (e10 > 0) {
    bigint_mul_pow5(&num, e10);
  } else if (e10 < 0) {
    bigint_mul_pow5(&den, -e10);
  }

  int shift2 = e10;
  int nb = bigint_bit_len(&num);
  int db = bigint_bit_len(&den);
  int e2 = (nb - db) + shift2 - 53;
  if (e2 < -1074) {
    e2 = -1074;
  }

  int exp_diff = shift2 - e2;
  if (exp_diff > 0) {
    bigint_shl(&num, exp_diff);
  } else if (exp_diff < 0) {
    bigint_shl(&den, -exp_diff);
  }

  PinoJsonBigInt den53 = den;
  bigint_shl(&den53, 53);
  while (bigint_cmp(&num, &den53) >= 0) {
    bigint_shl1(&den);
    bigint_shl1(&den53);
    e2++;
  }

  PinoJsonBigInt den52 = den53;
  bigint_shr1(&den52);
  while (e2 > -1074 && bigint_cmp(&num, &den52) < 0) {
    bigint_shl1(&num);
    e2--;
  }

  /* Extract 53-bit quotient q = floor(num / den) and exact remainder in num. */
  uint64_t q = 0u;
  for (int bit = 52; bit >= 0; bit--) {
    if (bigint_cmp(&num, &den52) >= 0) {
      bigint_sub(&num, &den52);
      q |= (uint64_t)1u << bit;
    }
    if (bit > 0) {
      bigint_shr1(&den52);
    }
  }

  /* Round to nearest, ties to even: compare 2 * rem against den (now in den52). */
  bigint_shl1(&num);
  int cmp = bigint_cmp(&num, &den52);
  if (cmp > 0 || (cmp == 0 && (q & 1u) != 0u)) {
    q++;
  }
  if (q == ((uint64_t)1u << 53)) {
    q >>= 1;
    e2++;
  }
  if (e2 > 971) {
    return false; /* overflow to +/-Infinity */
  }

  uint64_t ieee_exp;
  if (e2 == -1074 && q < ((uint64_t)1u << 52)) {
    ieee_exp = 0u; /* subnormal or zero */
  } else {
    ieee_exp = (uint64_t)(e2 + 1075);
  }
  uint64_t bits =
      ((uint64_t)(neg ? 1u : 0u) << 63) | (ieee_exp << 52) | (q & (uint64_t)0x000FFFFFFFFFFFFFULL);
  memcpy(out, &bits, sizeof bits);
  return true;
}

/* ------------------------------------------------------------------------- */
/* Strict UTF-8 validation & JSON parser                                      */
/* ------------------------------------------------------------------------- */

/* Validates one UTF-8 scalar at p[0..rem). Returns byte count (1..4) or 0 if invalid. */
static size_t json_validate_utf8_scalar(const unsigned char* p, size_t rem) {
  unsigned char b0 = p[0];
  if (b0 < 0x80u) {
    return 1u;
  }
  if (b0 >= 0xC2u && b0 <= 0xDFu) {
    if (rem >= 2u && (p[1] & 0xC0u) == 0x80u) {
      return 2u;
    }
    return 0u;
  }
  if (b0 == 0xE0u) {
    if (rem >= 3u && p[1] >= 0xA0u && p[1] <= 0xBFu && (p[2] & 0xC0u) == 0x80u) {
      return 3u;
    }
    return 0u;
  }
  if ((b0 >= 0xE1u && b0 <= 0xECu) || (b0 >= 0xEEu && b0 <= 0xEFu)) {
    if (rem >= 3u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
      return 3u;
    }
    return 0u;
  }
  if (b0 == 0xEDu) {
    if (rem >= 3u && p[1] >= 0x80u && p[1] <= 0x9Fu && (p[2] & 0xC0u) == 0x80u) {
      return 3u;
    }
    return 0u;
  }
  if (b0 == 0xF0u) {
    if (rem >= 4u && p[1] >= 0x90u && p[1] <= 0xBFu && (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
      return 4u;
    }
    return 0u;
  }
  if (b0 >= 0xF1u && b0 <= 0xF3u) {
    if (rem >= 4u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
      return 4u;
    }
    return 0u;
  }
  if (b0 == 0xF4u) {
    if (rem >= 4u && p[1] >= 0x80u && p[1] <= 0x8Fu && (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
      return 4u;
    }
    return 0u;
  }
  return 0u;
}

static bool json_is_ws(unsigned char c) { return c == 0x20u || c == 0x09u || c == 0x0Au || c == 0x0Du; }

static int json_hex_value(unsigned char c) {
  if (c >= '0' && c <= '9') return (int)(c - '0');
  if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
  return -1;
}

static bool json_parse_hex4(const char* p, uint32_t* out) {
  uint32_t v = 0u;
  for (int i = 0; i < 4; i++) {
    int d = json_hex_value((unsigned char)p[i]);
    if (d < 0) {
      return false;
    }
    v = (v << 4) | (uint32_t)d;
  }
  *out = v;
  return true;
}

typedef struct PinoJsonParser {
  const char* data;
  size_t len;
  size_t pos;
  char* scratch;
  size_t scratch_cap;
  size_t scratch_len;
} PinoJsonParser;

static bool parser_scratch_reserve(PinoJsonParser* p, size_t add) {
  if (add > SIZE_MAX - p->scratch_len) {
    return false;
  }
  size_t needed = p->scratch_len + add;
  if (needed <= p->scratch_cap) {
    return true;
  }
  size_t new_cap = p->scratch_cap < 64u ? 64u : p->scratch_cap;
  while (new_cap < needed) {
    if (new_cap > SIZE_MAX / 2u) {
      new_cap = needed;
      break;
    }
    new_cap *= 2u;
  }
  if (p->scratch == NULL) {
    p->scratch = (char*)PINO_ALLOC(pino_cur_alloc, new_cap, "json scratch buffer");
  } else {
    p->scratch =
        (char*)PINO_REALLOC(pino_cur_alloc, p->scratch, p->scratch_cap, new_cap, "json scratch buffer");
  }
  p->scratch_cap = new_cap;
  return true;
}

static bool parser_scratch_append(PinoJsonParser* p, const char* bytes, size_t n) {
  if (n == 0u) {
    return true;
  }
  if (!parser_scratch_reserve(p, n)) {
    return false;
  }
  memcpy(p->scratch + p->scratch_len, bytes, n);
  p->scratch_len += n;
  return true;
}

static bool parser_scratch_append_byte(PinoJsonParser* p, char c) {
  if (!parser_scratch_reserve(p, 1u)) {
    return false;
  }
  p->scratch[p->scratch_len++] = c;
  return true;
}

static void parser_skip_ws(PinoJsonParser* p) {
  while (p->pos < p->len && json_is_ws((unsigned char)p->data[p->pos])) {
    p->pos++;
  }
}

/*
 * Parses a JSON string starting at p->data[p->pos] == '"'.
 * On success, stores decoded UTF-8 slice in (*out_ptr, *out_len) (borrowing
 * either p->data directly when unescaped or p->scratch when escapes occurred).
 */
static bool parser_parse_string(PinoJsonParser* p, const char** out_ptr, size_t* out_len) {
  if (p->pos >= p->len || p->data[p->pos] != '"') {
    return false;
  }
  p->pos++; /* consume opening '"' */
  size_t start = p->pos;
  bool escaped = false;
  p->scratch_len = 0u;

  while (p->pos < p->len) {
    unsigned char c = (unsigned char)p->data[p->pos];
    if (c == '"') {
      if (!escaped) {
        *out_ptr = p->data + start;
        *out_len = p->pos - start;
      } else {
        *out_ptr = p->scratch != NULL ? p->scratch : "";
        *out_len = p->scratch_len;
      }
      p->pos++; /* consume closing '"' */
      return true;
    }
    if (c < 0x20u) {
      return false; /* unescaped control character */
    }
    if (c == '\\') {
      if (!escaped) {
        escaped = true;
        if (!parser_scratch_append(p, p->data + start, p->pos - start)) {
          return false;
        }
      }
      p->pos++; /* consume '\\' */
      if (p->pos >= p->len) {
        return false;
      }
      char esc = p->data[p->pos++];
      switch (esc) {
        case '"':
          if (!parser_scratch_append_byte(p, '"')) return false;
          break;
        case '\\':
          if (!parser_scratch_append_byte(p, '\\')) return false;
          break;
        case '/':
          if (!parser_scratch_append_byte(p, '/')) return false;
          break;
        case 'b':
          if (!parser_scratch_append_byte(p, '\b')) return false;
          break;
        case 'f':
          if (!parser_scratch_append_byte(p, '\f')) return false;
          break;
        case 'n':
          if (!parser_scratch_append_byte(p, '\n')) return false;
          break;
        case 'r':
          if (!parser_scratch_append_byte(p, '\r')) return false;
          break;
        case 't':
          if (!parser_scratch_append_byte(p, '\t')) return false;
          break;
        case 'u': {
          if (p->len - p->pos < 4u) {
            return false;
          }
          uint32_t u1 = 0u;
          if (!json_parse_hex4(p->data + p->pos, &u1)) {
            return false;
          }
          p->pos += 4u;
          uint32_t cp = u1;
          if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
            return false; /* lone low surrogate */
          }
          if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
            if (p->len - p->pos < 6u || p->data[p->pos] != '\\' || p->data[p->pos + 1u] != 'u') {
              return false; /* lone high surrogate */
            }
            uint32_t u2 = 0u;
            if (!json_parse_hex4(p->data + p->pos + 2u, &u2) || u2 < 0xDC00u || u2 > 0xDFFFu) {
              return false; /* invalid or non-low-surrogate pair */
            }
            p->pos += 6u;
            cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
          }
          char enc[4];
          int n = pino_utf8_encode((int32_t)cp, enc);
          if (!parser_scratch_append(p, enc, (size_t)n)) {
            return false;
          }
          break;
        }
        default:
          return false;
      }
      continue;
    }
    if (c < 0x80u) {
      if (escaped && !parser_scratch_append_byte(p, (char)c)) {
        return false;
      }
      p->pos++;
      continue;
    }
    size_t ulen = json_validate_utf8_scalar((const unsigned char*)(p->data + p->pos), p->len - p->pos);
    if (ulen == 0u) {
      return false;
    }
    if (escaped && !parser_scratch_append(p, p->data + p->pos, ulen)) {
      return false;
    }
    p->pos += ulen;
  }

  return false; /* unterminated string */
}

static bool parser_parse_number(PinoJsonParser* p, double* out) {
  bool neg = false;
  if (p->pos < p->len && p->data[p->pos] == '-') {
    neg = true;
    p->pos++;
  }
  if (p->pos >= p->len) {
    return false;
  }

  uint8_t digits[PINO_JSON_MAX_SIG_DIGITS + 1];
  int ndigits = 0;
  bool truncated_nonzero = false;
  int64_t exp10 = 0;
  const int64_t k_exp_clamp = 1000000000LL;

  /* Integer part: '0' or [1-9][0-9]* */
  unsigned char c = (unsigned char)p->data[p->pos];
  if (c == '0') {
    p->pos++;
    /* Reject leading zeros such as 01 or -00 immediately. */
    if (p->pos < p->len && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') {
      return false;
    }
  } else if (c >= '1' && c <= '9') {
    while (p->pos < p->len && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') {
      uint8_t d = (uint8_t)(p->data[p->pos] - '0');
      p->pos++;
      if (ndigits < PINO_JSON_MAX_SIG_DIGITS) {
        digits[ndigits++] = d;
      } else {
        if (d != 0u) {
          truncated_nonzero = true;
        }
        if (exp10 < k_exp_clamp) {
          exp10++;
        }
      }
    }
  } else {
    return false;
  }

  /* Optional fractional part: '.' [0-9]+ */
  if (p->pos < p->len && p->data[p->pos] == '.') {
    p->pos++;
    if (p->pos >= p->len || p->data[p->pos] < '0' || p->data[p->pos] > '9') {
      return false; /* trailing dot without digits */
    }
    while (p->pos < p->len && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') {
      uint8_t d = (uint8_t)(p->data[p->pos] - '0');
      p->pos++;
      if (ndigits == 0) {
        if (d == 0u) {
          if (exp10 > -k_exp_clamp) {
            exp10--;
          }
        } else {
          digits[ndigits++] = d;
          if (exp10 > -k_exp_clamp) {
            exp10--;
          }
        }
      } else if (ndigits < PINO_JSON_MAX_SIG_DIGITS) {
        digits[ndigits++] = d;
        if (exp10 > -k_exp_clamp) {
          exp10--;
        }
      } else if (d != 0u) {
        truncated_nonzero = true;
      }
    }
  }

  /* Optional exponent part: ('e'|'E') ('+'|'-')? [0-9]+ */
  if (p->pos < p->len && (p->data[p->pos] == 'e' || p->data[p->pos] == 'E')) {
    p->pos++;
    bool exp_neg = false;
    if (p->pos < p->len && (p->data[p->pos] == '+' || p->data[p->pos] == '-')) {
      exp_neg = (p->data[p->pos] == '-');
      p->pos++;
    }
    if (p->pos >= p->len || p->data[p->pos] < '0' || p->data[p->pos] > '9') {
      return false; /* exponent without digits */
    }
    int64_t raw_exp = 0;
    while (p->pos < p->len && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') {
      if (raw_exp < k_exp_clamp) {
        raw_exp = raw_exp * 10 + (int64_t)(p->data[p->pos] - '0');
      }
      p->pos++;
    }
    if (exp_neg) {
      raw_exp = -raw_exp;
    }
    exp10 += raw_exp;
  }

  if (truncated_nonzero) {
    digits[ndigits++] = 1u;
    exp10--;
  } else {
    /* Trim insignificant trailing zeros so Clinger's fast path catches e.g. 1.000000000000000000. */
    while (ndigits > 0 && digits[ndigits - 1] == 0u) {
      ndigits--;
      exp10++;
    }
  }

  return decimal_to_f64_exact(neg, digits, ndigits, exp10, out);
}

enum {
  PINO_JSON_CONT_ARRAY = 0,
  PINO_JSON_CONT_OBJECT = 1
};

enum {
  PINO_JSON_EXPECT_VALUE = 0,
  PINO_JSON_EXPECT_ARRAY_FIRST,
  PINO_JSON_EXPECT_ARRAY_NEXT,
  PINO_JSON_EXPECT_OBJECT_FIRST,
  PINO_JSON_EXPECT_OBJECT_KEY,
  PINO_JSON_EXPECT_OBJECT_NEXT,
  PINO_JSON_EXPECT_EOF
};

static int after_value_state(const uint8_t* stack, int depth) {
  if (depth == 0) {
    return PINO_JSON_EXPECT_EOF;
  }
  return stack[depth - 1] == PINO_JSON_CONT_ARRAY ? PINO_JSON_EXPECT_ARRAY_NEXT : PINO_JSON_EXPECT_OBJECT_NEXT;
}

bool pino_json_parse_bytes(const char* data, size_t len, const PinoJsonCallbacks* cb, void* ctx) {
  if (len > 0u && data == NULL) {
    return false;
  }

  PinoJsonParser p;
  p.data = data;
  p.len = len;
  p.pos = 0u;
  p.scratch = NULL;
  p.scratch_cap = 0u;
  p.scratch_len = 0u;

  uint8_t stack[PINO_JSON_MAX_DEPTH];
  int depth = 0;
  int expect = PINO_JSON_EXPECT_VALUE;
  bool ok = false;

  for (;;) {
    parser_skip_ws(&p);
    if (expect == PINO_JSON_EXPECT_EOF) {
      ok = (p.pos == p.len);
      break;
    }
    if (p.pos >= p.len) {
      break;
    }

    if (expect == PINO_JSON_EXPECT_ARRAY_FIRST) {
      if (p.data[p.pos] == ']') {
        p.pos++;
        depth--;
        if (cb != NULL && cb->on_array_end != NULL && !cb->on_array_end(ctx)) {
          break;
        }
        expect = after_value_state(stack, depth);
        continue;
      }
      expect = PINO_JSON_EXPECT_VALUE;
    }

    if (expect == PINO_JSON_EXPECT_VALUE) {
      char c = p.data[p.pos];
      if (c == '[') {
        if (depth >= PINO_JSON_MAX_DEPTH) {
          break;
        }
        p.pos++;
        stack[depth++] = PINO_JSON_CONT_ARRAY;
        if (cb != NULL && cb->on_array_begin != NULL && !cb->on_array_begin(ctx)) {
          break;
        }
        expect = PINO_JSON_EXPECT_ARRAY_FIRST;
      } else if (c == '{') {
        if (depth >= PINO_JSON_MAX_DEPTH) {
          break;
        }
        p.pos++;
        stack[depth++] = PINO_JSON_CONT_OBJECT;
        if (cb != NULL && cb->on_object_begin != NULL && !cb->on_object_begin(ctx)) {
          break;
        }
        expect = PINO_JSON_EXPECT_OBJECT_FIRST;
      } else if (c == '"') {
        const char* sptr = NULL;
        size_t slen = 0u;
        if (!parser_parse_string(&p, &sptr, &slen)) {
          break;
        }
        if (cb != NULL && cb->on_string != NULL && !cb->on_string(ctx, sptr, slen)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else if (c == 't') {
        if (p.len - p.pos < 4u || memcmp(p.data + p.pos, "true", 4u) != 0) {
          break;
        }
        p.pos += 4u;
        if (cb != NULL && cb->on_bool != NULL && !cb->on_bool(ctx, true)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else if (c == 'f') {
        if (p.len - p.pos < 5u || memcmp(p.data + p.pos, "false", 5u) != 0) {
          break;
        }
        p.pos += 5u;
        if (cb != NULL && cb->on_bool != NULL && !cb->on_bool(ctx, false)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else if (c == 'n') {
        if (p.len - p.pos < 4u || memcmp(p.data + p.pos, "null", 4u) != 0) {
          break;
        }
        p.pos += 4u;
        if (cb != NULL && cb->on_null != NULL && !cb->on_null(ctx)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else if (c == '-' || (c >= '0' && c <= '9')) {
        double val = 0.0;
        if (!parser_parse_number(&p, &val)) {
          break;
        }
        if (cb != NULL && cb->on_number != NULL && !cb->on_number(ctx, val)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else {
        break;
      }
      continue;
    }

    if (expect == PINO_JSON_EXPECT_ARRAY_NEXT) {
      char c = p.data[p.pos];
      if (c == ',') {
        p.pos++;
        expect = PINO_JSON_EXPECT_VALUE;
      } else if (c == ']') {
        p.pos++;
        depth--;
        if (cb != NULL && cb->on_array_end != NULL && !cb->on_array_end(ctx)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else {
        break;
      }
      continue;
    }

    if (expect == PINO_JSON_EXPECT_OBJECT_FIRST) {
      if (p.data[p.pos] == '}') {
        p.pos++;
        depth--;
        if (cb != NULL && cb->on_object_end != NULL && !cb->on_object_end(ctx)) {
          break;
        }
        expect = after_value_state(stack, depth);
        continue;
      }
      expect = PINO_JSON_EXPECT_OBJECT_KEY;
    }

    if (expect == PINO_JSON_EXPECT_OBJECT_KEY) {
      if (p.data[p.pos] != '"') {
        break;
      }
      const char* kptr = NULL;
      size_t klen = 0u;
      if (!parser_parse_string(&p, &kptr, &klen)) {
        break;
      }
      parser_skip_ws(&p);
      if (p.pos >= p.len || p.data[p.pos] != ':') {
        break;
      }
      p.pos++; /* consume ':' */
      if (cb != NULL && cb->on_object_key != NULL && !cb->on_object_key(ctx, kptr, klen)) {
        break;
      }
      expect = PINO_JSON_EXPECT_VALUE;
      continue;
    }

    if (expect == PINO_JSON_EXPECT_OBJECT_NEXT) {
      char c = p.data[p.pos];
      if (c == ',') {
        p.pos++;
        expect = PINO_JSON_EXPECT_OBJECT_KEY;
      } else if (c == '}') {
        p.pos++;
        depth--;
        if (cb != NULL && cb->on_object_end != NULL && !cb->on_object_end(ctx)) {
          break;
        }
        expect = after_value_state(stack, depth);
      } else {
        break;
      }
      continue;
    }

    break;
  }

  if (p.scratch != NULL) {
    pino_dealloc(pino_cur_alloc, p.scratch, p.scratch_cap);
  }
  return ok;
}

bool pino_json_parse_str(PinoString text, const PinoJsonCallbacks* cb, void* ctx) {
  int64_t slen = pino_str_len(&text);
  if (slen < 0) {
    return false;
  }
  return pino_json_parse_bytes(pino_str_data(&text), (size_t)slen, cb, ctx);
}

/* ------------------------------------------------------------------------- */
/* Streaming compact UTF-8 JSON writer                                        */
/* ------------------------------------------------------------------------- */

static size_t json_strbuf_total_size(int64_t cap) { return sizeof(PinoStrBuf) + (size_t)cap + 1u; }

void pino_json_writer_init(PinoJsonWriter* w) {
  w->buf = NULL;
  w->len = 0u;
  w->inline_buf[0] = '\0';
}

void pino_json_writer_free(PinoJsonWriter* w) {
  if (w->buf != NULL) {
    if (pino_rc_dec(&w->buf->hdr)) {
      pino_str_free_buf(w->buf);
    }
    w->buf = NULL;
  }
  w->len = 0u;
}

PinoString pino_json_writer_finish(PinoJsonWriter* w) {
  size_t n = w->len;
  w->len = 0u;
  if (w->buf != NULL) {
    PinoStrBuf* b = w->buf;
    w->buf = NULL;
    return pino_strbuf_seal(b, (int64_t)n);
  }
  return pino_str_from_bytes(w->inline_buf, (int64_t)n);
}

static bool writer_reserve(PinoJsonWriter* w, size_t add) {
  size_t max_payload = SIZE_MAX - sizeof(PinoStrBuf) - 1u;
  if ((uint64_t)max_payload > (uint64_t)INT64_MAX) {
    max_payload = (size_t)INT64_MAX;
  }
  if (add > max_payload || w->len > max_payload - add) {
    return false;
  }
  size_t needed = w->len + add;
  if (w->buf == NULL) {
    if (needed <= PINO_STR_INLINE_MAX) {
      return true;
    }
    size_t cap = 64u;
    while (cap < needed) {
      if (cap > max_payload / 2u) {
        cap = needed;
        break;
      }
      cap *= 2u;
    }
    PinoStrBuf* b = pino_strbuf_alloc((int64_t)cap);
    if (w->len > 0u) {
      memcpy(b->data, w->inline_buf, w->len);
    }
    w->buf = b;
    return true;
  }

  size_t cur_cap = (size_t)w->buf->cap;
  if (needed <= cur_cap) {
    return true;
  }
  size_t new_cap = cur_cap < 64u ? 64u : cur_cap;
  while (new_cap < needed) {
    if (new_cap > max_payload / 2u) {
      new_cap = needed;
      break;
    }
    new_cap *= 2u;
  }
  w->buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, w->buf, json_strbuf_total_size(w->buf->cap),
                                     json_strbuf_total_size((int64_t)new_cap), "string buffer");
  w->buf->cap = (int64_t)new_cap;
  return true;
}

static bool writer_append_bytes(PinoJsonWriter* w, const char* bytes, size_t n) {
  if (n == 0u) {
    return true;
  }
  if (!writer_reserve(w, n)) {
    return false;
  }
  char* dst = w->buf != NULL ? w->buf->data : w->inline_buf;
  memcpy(dst + w->len, bytes, n);
  w->len += n;
  return true;
}

bool pino_json_write_char(PinoJsonWriter* w, char c) {
  if (!writer_reserve(w, 1u)) {
    return false;
  }
  char* dst = w->buf != NULL ? w->buf->data : w->inline_buf;
  dst[w->len++] = c;
  return true;
}

bool pino_json_write_null(PinoJsonWriter* w) { return writer_append_bytes(w, "null", 4u); }

bool pino_json_write_bool(PinoJsonWriter* w, bool value) {
  return value ? writer_append_bytes(w, "true", 4u) : writer_append_bytes(w, "false", 5u);
}

/* Formats a finite double into `out` matching pino_f64_to_str byte-for-byte. */
static size_t json_format_f64(double v, char out[64]) {
  uint64_t bits = 0;
  memcpy(&bits, &v, sizeof bits);
  bool neg = (bits >> 63) != 0;
  if (v == 0.0) {
    if (neg) {
      memcpy(out, "-0.0", 4u);
      return 4u;
    }
    memcpy(out, "0.0", 3u);
    return 3u;
  }

  double av = neg ? -v : v;
  char ebuf[64];
  int e_len = 0;
  for (int prec = 1; prec <= 17; prec++) {
    e_len = snprintf(ebuf, sizeof ebuf, "%.*e", prec - 1, av);
    if (prec == 17 || strtod(ebuf, NULL) == av) {
      break;
    }
  }
  if (e_len <= 0) {
    memcpy(out, "0.0", 3u);
    return 3u;
  }
  if (e_len >= (int)sizeof ebuf) {
    e_len = (int)sizeof ebuf - 1;
  }

  char digits[32];
  int ndigits = 0;
  int i = 0;
  while (i < e_len && ebuf[i] != 'e' && ebuf[i] != 'E') {
    if (ebuf[i] >= '0' && ebuf[i] <= '9' && ndigits < (int)sizeof digits) {
      digits[ndigits++] = ebuf[i];
    }
    i++;
  }
  while (ndigits > 1 && digits[ndigits - 1] == '0') {
    ndigits--;
  }

  int exp10 = 0;
  if (i < e_len && (ebuf[i] == 'e' || ebuf[i] == 'E')) {
    exp10 = atoi(ebuf + i + 1);
  }

  size_t pos = 0u;
  if (neg) {
    out[pos++] = '-';
  }

  if (exp10 < -4 || exp10 >= 17) {
    out[pos++] = digits[0];
    if (ndigits > 1) {
      out[pos++] = '.';
      memcpy(out + pos, digits + 1, (size_t)(ndigits - 1));
      pos += (size_t)(ndigits - 1);
    }
    out[pos++] = 'E';
    out[pos++] = exp10 < 0 ? '-' : '+';
    int abs_exp = exp10 < 0 ? -exp10 : exp10;
    if (abs_exp >= 100) {
      out[pos++] = (char)('0' + (abs_exp / 100));
      out[pos++] = (char)('0' + ((abs_exp / 10) % 10));
      out[pos++] = (char)('0' + (abs_exp % 10));
    } else {
      out[pos++] = (char)('0' + (abs_exp / 10));
      out[pos++] = (char)('0' + (abs_exp % 10));
    }
  } else if (exp10 < 0) {
    out[pos++] = '0';
    out[pos++] = '.';
    for (int z = 0; z < -exp10 - 1; z++) {
      out[pos++] = '0';
    }
    memcpy(out + pos, digits, (size_t)ndigits);
    pos += (size_t)ndigits;
  } else {
    int int_digits = exp10 + 1;
    if (ndigits <= int_digits) {
      memcpy(out + pos, digits, (size_t)ndigits);
      pos += (size_t)ndigits;
      for (int z = ndigits; z < int_digits; z++) {
        out[pos++] = '0';
      }
      out[pos++] = '.';
      out[pos++] = '0';
    } else {
      memcpy(out + pos, digits, (size_t)int_digits);
      pos += (size_t)int_digits;
      out[pos++] = '.';
      memcpy(out + pos, digits + int_digits, (size_t)(ndigits - int_digits));
      pos += (size_t)(ndigits - int_digits);
    }
  }
  return pos;
}

bool pino_json_write_number(PinoJsonWriter* w, double value) {
  if (!json_is_finite(value)) {
    return false;
  }
  char buf[64];
  size_t n = json_format_f64(value, buf);
  return writer_append_bytes(w, buf, n);
}

bool pino_json_write_string(PinoJsonWriter* w, const char* utf8, size_t len) {
  static const char k_hex[] = "0123456789abcdef";
  if (len > 0u && utf8 == NULL) {
    return false;
  }
  if (!pino_json_write_char(w, '"')) {
    return false;
  }

  size_t run_start = 0u;
  for (size_t i = 0u; i < len; i++) {
    unsigned char c = (unsigned char)utf8[i];
    if (c >= 0x20u && c != '"' && c != '\\') {
      continue;
    }
    if (i > run_start) {
      if (!writer_append_bytes(w, utf8 + run_start, i - run_start)) {
        return false;
      }
    }
    switch (c) {
      case '"':
        if (!writer_append_bytes(w, "\\\"", 2u)) return false;
        break;
      case '\\':
        if (!writer_append_bytes(w, "\\\\", 2u)) return false;
        break;
      case '\b':
        if (!writer_append_bytes(w, "\\b", 2u)) return false;
        break;
      case '\f':
        if (!writer_append_bytes(w, "\\f", 2u)) return false;
        break;
      case '\n':
        if (!writer_append_bytes(w, "\\n", 2u)) return false;
        break;
      case '\r':
        if (!writer_append_bytes(w, "\\r", 2u)) return false;
        break;
      case '\t':
        if (!writer_append_bytes(w, "\\t", 2u)) return false;
        break;
      default: {
        char esc[6];
        esc[0] = '\\';
        esc[1] = 'u';
        esc[2] = '0';
        esc[3] = '0';
        esc[4] = k_hex[(c >> 4) & 0x0Fu];
        esc[5] = k_hex[c & 0x0Fu];
        if (!writer_append_bytes(w, esc, 6u)) return false;
        break;
      }
    }
    run_start = i + 1u;
  }

  if (len > run_start) {
    if (!writer_append_bytes(w, utf8 + run_start, len - run_start)) {
      return false;
    }
  }
  return pino_json_write_char(w, '"');
}

bool pino_json_write_pino_str(PinoJsonWriter* w, PinoString s) {
  int64_t slen = pino_str_len(&s);
  if (slen < 0) {
    return false;
  }
  return pino_json_write_string(w, pino_str_data(&s), (size_t)slen);
}
