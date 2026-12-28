/* Strict RFC 3629 UTF-8 validation and iterative RFC 8259 JSON parser. */
/* Included from pino_json.c as a single C99 translation unit. */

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
 * Returns true if any byte in `word` is < 0x20, >= 0x80, '"', or '\\'.
 */
static inline bool json_word_has_special_or_non_ascii(uint64_t word) {
  const uint64_t lo = 0x0101010101010101ull;
  const uint64_t hi = 0x8080808080808080ull;
  if ((word & hi) != 0u) {
    return true;
  }
  uint64_t ctrl = (word - 0x2020202020202020ull) & hi;
  uint64_t q = word ^ 0x2222222222222222ull;
  uint64_t quote = (q - lo) & ~q & hi;
  uint64_t s = word ^ 0x5C5C5C5C5C5C5C5Cull;
  uint64_t slash = (s - lo) & ~s & hi;
  return (ctrl | quote | slash) != 0u;
}

/*
 * 1 for bytes valid directly inside a JSON string without escaping or UTF-8
 * validation (0x20..0x7F excluding '"' (0x22) and '\\' (0x5C)); 0 otherwise.
 */
static const uint8_t k_json_plain_ascii[256] = {
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x00..0x0F */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x10..0x1F */
  1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x20..0x2F ('"'=0) */
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x30..0x3F */
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x40..0x4F */
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, /* 0x50..0x5F ('\\'=0) */
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x60..0x6F */
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /* 0x70..0x7F */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x80..0x8F */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0x90..0x9F */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0xA0..0xAF */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0xB0..0xBF */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0xC0..0xCF */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0xD0..0xDF */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0xE0..0xEF */
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, /* 0xF0..0xFF */
};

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
    if (p->len - p->pos >= 8u) {
      size_t run_start = p->pos;
      while (p->pos + 8u <= p->len) {
        uint64_t word = 0u;
        memcpy(&word, p->data + p->pos, 8u);
        if (json_word_has_special_or_non_ascii(word)) {
          break;
        }
        p->pos += 8u;
      }
      if (escaped && p->pos > run_start) {
        if (!parser_scratch_append(p, p->data + run_start, p->pos - run_start)) {
          return false;
        }
      }
      if (p->pos >= p->len) {
        break;
      }
    }
    /* Scan 1..7-byte plain-ASCII tail with a branchless table lookup for both paths. */
    {
      size_t tail_start = p->pos;
      while (p->pos < p->len && k_json_plain_ascii[(unsigned char)p->data[p->pos]]) {
        p->pos++;
      }
      if (escaped && p->pos > tail_start &&
          !parser_scratch_append(p, p->data + tail_start, p->pos - tail_start)) {
        return false;
      }
      if (p->pos >= p->len) {
        break;
      }
    }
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
