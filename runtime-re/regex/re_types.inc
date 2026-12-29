/* Internal types, constants, UTF-8/ASCII helpers, and character class builders for pino_regex.c. */

/* ------------------------------------------------------------------------- */
/* Constants and basic types                                                  */
/* ------------------------------------------------------------------------- */

#define PINO_RE_MAX_RUNE 0x10FFFF
#define PINO_RE_MAX_REPEAT 1000
#define PINO_RE_MAX_DEPTH 128
#define PINO_RE_MAX_INSTS 65536
#define PINO_RE_MAX_CLASSES 4096
#define PINO_DFA_MAX_STATES 1024
#define PINO_DFA_HASH_INIT_CAP 64u /* power of two; doubles when load > 50% */
#define PINO_DFA_UNKNOWN (-1)
#define PINO_DFA_DEAD (-2)
#define PINO_DFA_RESET_BIT 0x40000000
#define PINO_DFA_STATE_MASK 0x3FFFFFFF

enum {
  RE_FLAG_I = 1u << 0,
  RE_FLAG_M = 1u << 1,
  RE_FLAG_S = 1u << 2
};

enum {
  RE_ASSERT_TEXT_START = 1u << 0,
  RE_ASSERT_TEXT_END = 1u << 1,
  RE_ASSERT_LINE_START = 1u << 2,
  RE_ASSERT_LINE_END = 1u << 3,
  RE_ASSERT_WORD_BOUNDARY = 1u << 4,
  RE_ASSERT_NOT_WORD_BOUNDARY = 1u << 5
};

typedef struct ReRange {
  int32_t lo;
  int32_t hi;
} ReRange;

typedef struct ReCharClass {
  uint64_t ascii_lo;
  uint64_t ascii_hi;
  ReRange* ranges;
  size_t len;
} ReCharClass;

typedef enum ReInstOp {
  INST_RUNE = 0,
  INST_RUNE_FOLD = 1,
  INST_ANY = 2,
  INST_ANY_NL = 3,
  INST_CLASS = 4,
  INST_ASSERT = 5,
  INST_SPLIT = 6,
  INST_JUMP = 7,
  INST_MATCH = 8
} ReInstOp;

typedef struct ReInst {
  uint8_t op;
  int32_t arg;
  int32_t out2;
} ReInst;

typedef struct ReDfaState {
  int32_t pc_off;
  int32_t nfa_count;
  uint32_t hash;
} ReDfaState;

/* Scratch belongs to each invocation, including concurrent matches. */
enum { RE_STACK_INST = 256 };

typedef struct ReDfa {
#ifdef PINO_THREADS
  const PinoThreadState* owner;
#endif
  bool anchored;
  int32_t num_classes;
  int32_t state_count;
  int32_t state_cap;
  ReDfaState* states;
  uint8_t* is_match;
  int32_t* trans; /* [state_cap * num_classes] */
  int32_t* pc_slab;
  size_t pc_len;
  size_t pc_cap;
  int32_t* hash_slots;
  uint32_t hash_cap; /* power of two */
} ReDfa;

typedef struct ReAsciiRun {
  uint8_t first_lut[256];
  uint8_t cont_lut[256];
  bool need_cont;
} ReAsciiRun;

struct PinoReProg {
  ReAsciiRun* ascii_run;
  ReInst* insts;
  size_t inst_len;
  size_t inst_cap;

  ReCharClass* classes;
  size_t class_len;
  size_t class_cap;

  char* literal_prefix;
  size_t literal_prefix_len;
  bool is_exact_literal;
  bool is_anchored_start;
  bool has_asserts;
  bool can_use_dfa;
  bool is_unambiguous_greedy;

  uint64_t start_ascii_lo;
  uint64_t start_ascii_hi;
  int32_t inner_byte; /* -1 unless a required separator follows an ASCII class run */

  uint8_t ascii_byte_class[128];
  int32_t ascii_class_rep[128];
  int32_t num_ascii_classes;

  ReDfa* unanchored_dfa;
  ReDfa* anchored_dfa;
};

/* ------------------------------------------------------------------------- */
/* UTF-8 and ASCII helpers                                                    */
/* ------------------------------------------------------------------------- */

static inline bool re_is_ascii_word(int32_t r) {
  return (r >= '0' && r <= '9') || (r >= 'A' && r <= 'Z') || (r >= 'a' && r <= 'z') || r == '_';
}

static int32_t re_decode_before(const char* bytes, size_t pos) {
  if (pos == 0) {
    return -1;
  }
  unsigned char prev = (unsigned char)bytes[pos - 1];
  if (prev < 0x80u) {
    return (int32_t)prev;
  }
  size_t start = pos - 1;
  size_t limit = pos > 4 ? pos - 4 : 0;
  while (start > limit && (((unsigned char)bytes[start]) & 0xC0u) == 0x80u) {
    start--;
  }
  int w = 0;
  int32_t r = pino_utf8_decode(bytes + start, bytes + pos, &w);
  return (start + (size_t)w == pos) ? r : 0xFFFD;
}

size_t pino_re_next_rune_pos(const char* text, size_t text_len, size_t pos) {
  if (pos >= text_len) {
    return text_len;
  }
  int w = 0;
  (void)pino_utf8_decode(text + pos, text + text_len, &w);
  return pos + (size_t)w;
}

/* ------------------------------------------------------------------------- */
/* Character class helpers                                                    */
/* ------------------------------------------------------------------------- */

static inline bool ascii_mask_contains(uint64_t lo, uint64_t hi, unsigned b) {
  return (((b < 64 ? lo : hi) >> (b & 63u)) & 1ULL) != 0;
}

static inline bool cc_matches_ascii(const ReCharClass* cc, int32_t b) {
  return ascii_mask_contains(cc->ascii_lo, cc->ascii_hi, (unsigned)b);
}

static bool cc_matches(const ReCharClass* cc, int32_t rune) {
  if (rune >= 0 && rune < 128) {
    return cc_matches_ascii(cc, rune);
  }
  size_t lo = 0;
  size_t hi = cc->len;
  while (lo < hi) {
    size_t mid = lo + ((hi - lo) >> 1);
    if (rune < cc->ranges[mid].lo) {
      hi = mid;
    } else if (rune > cc->ranges[mid].hi) {
      lo = mid + 1;
    } else {
      return true;
    }
  }
  return false;
}

static void cc_compute_ascii_mask(ReCharClass* cc) {
  uint64_t lo = 0;
  uint64_t hi = 0;
  for (size_t i = 0; i < cc->len; i++) {
    if (cc->ranges[i].lo >= 128) {
      break;
    }
    int32_t end = cc->ranges[i].hi < 127 ? cc->ranges[i].hi : 127;
    for (int32_t c = cc->ranges[i].lo; c <= end; c++) {
      if (c < 64) {
        lo |= 1ULL << (unsigned)c;
      } else {
        hi |= 1ULL << (unsigned)(c - 64);
      }
    }
  }
  cc->ascii_lo = lo;
  cc->ascii_hi = hi;
}

static bool cc_intersects(const ReCharClass* a, const ReCharClass* b) {
  if ((a->ascii_lo & b->ascii_lo) != 0 || (a->ascii_hi & b->ascii_hi) != 0) {
    return true;
  }
  size_t i = 0;
  size_t j = 0;
  while (i < a->len && j < b->len) {
    if (a->ranges[i].hi < b->ranges[j].lo) {
      i++;
    } else if (b->ranges[j].hi < a->ranges[i].lo) {
      j++;
    } else {
      return true;
    }
  }
  return false;
}

static void cc_free(ReCharClass* cc) {
  if (cc->ranges != NULL) {
    pino_dealloc(pino_cur_alloc, cc->ranges, cc->len * sizeof(ReRange));
    cc->ranges = NULL;
    cc->len = 0;
  }
}

typedef struct RangeVec {
  ReRange* data;
  size_t len;
  size_t cap;
} RangeVec;

static void rv_push(RangeVec* v, int32_t lo, int32_t hi) {
  if (v->len == v->cap) {
    size_t old_cap = v->cap;
    size_t new_cap = old_cap == 0 ? 16 : old_cap * 2;
    if (old_cap == 0) {
      v->data = (ReRange*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(ReRange), "re ranges");
    } else {
      v->data = (ReRange*)PINO_REALLOC(pino_cur_alloc, v->data, old_cap * sizeof(ReRange),
                                       new_cap * sizeof(ReRange), "re ranges");
    }
    v->cap = new_cap;
  }
  v->data[v->len].lo = lo;
  v->data[v->len].hi = hi;
  v->len++;
}

static void rv_free(RangeVec* v) {
  if (v->data != NULL) {
    pino_dealloc(pino_cur_alloc, v->data, v->cap * sizeof(ReRange));
    v->data = NULL;
    v->len = 0;
    v->cap = 0;
  }
}

static int range_cmp(const void* a, const void* b) {
  const ReRange* ra = (const ReRange*)a;
  const ReRange* rb = (const ReRange*)b;
  if (ra->lo != rb->lo) {
    return ra->lo < rb->lo ? -1 : 1;
  }
  if (ra->hi != rb->hi) {
    return ra->hi < rb->hi ? -1 : 1;
  }
  return 0;
}

static ReCharClass cc_build(RangeVec* raw, bool negate) {
  ReCharClass cc;
  cc.ascii_lo = 0;
  cc.ascii_hi = 0;
  cc.ranges = NULL;
  cc.len = 0;

  if (raw->len > 0) {
    qsort(raw->data, raw->len, sizeof(ReRange), range_cmp);
    size_t out = 0;
    for (size_t i = 1; i < raw->len; i++) {
      if (raw->data[i].lo <= raw->data[out].hi + 1) {
        if (raw->data[i].hi > raw->data[out].hi) {
          raw->data[out].hi = raw->data[i].hi;
        }
      } else {
        out++;
        raw->data[out] = raw->data[i];
      }
    }
    size_t merged_len = out + 1;
    if (!negate) {
      cc.ranges = (ReRange*)PINO_ALLOC(pino_cur_alloc, merged_len * sizeof(ReRange), "re cc");
      memcpy(cc.ranges, raw->data, merged_len * sizeof(ReRange));
      cc.len = merged_len;
    } else {
      RangeVec inv = {NULL, 0, 0};
      int32_t cur = 0;
      for (size_t i = 0; i < merged_len; i++) {
        if (cur < raw->data[i].lo) {
          rv_push(&inv, cur, raw->data[i].lo - 1);
        }
        if (raw->data[i].hi >= PINO_RE_MAX_RUNE) {
          cur = PINO_RE_MAX_RUNE + 1;
          break;
        }
        cur = raw->data[i].hi + 1;
      }
      if (cur <= PINO_RE_MAX_RUNE) {
        rv_push(&inv, cur, PINO_RE_MAX_RUNE);
      }
      if (inv.len > 0) {
        cc.ranges = (ReRange*)PINO_ALLOC(pino_cur_alloc, inv.len * sizeof(ReRange), "re cc");
        memcpy(cc.ranges, inv.data, inv.len * sizeof(ReRange));
        cc.len = inv.len;
      }
      rv_free(&inv);
    }
  } else if (negate) {
    cc.ranges = (ReRange*)PINO_ALLOC(pino_cur_alloc, sizeof(ReRange), "re cc");
    cc.ranges[0].lo = 0;
    cc.ranges[0].hi = PINO_RE_MAX_RUNE;
    cc.len = 1;
  }

  cc_compute_ascii_mask(&cc);
  return cc;
}

static void rv_add_folded_range(RangeVec* target, int32_t lo, int32_t hi) {
  rv_push(target, lo, hi);

  size_t left = 0;
  size_t right = PINO_CF_ORBIT_LEN;
  while (left < right) {
    size_t mid = left + ((right - left) >> 1);
    if (pino_cf_orbit[mid].hi < lo) {
      left = mid + 1;
    } else {
      right = mid;
    }
  }

  for (size_t idx = left; idx < PINO_CF_ORBIT_LEN && pino_cf_orbit[idx].lo <= hi; idx++) {
    const PinoFoldRun* run = &pino_cf_orbit[idx];
    int32_t start = lo > run->lo ? lo : run->lo;
    int32_t end = hi < run->hi ? hi : run->hi;
    if (run->stride == 1u) {
      rv_push(target, start + run->delta, end + run->delta);
      for (int32_t r = start; r <= end; r++) {
        int32_t n1 = pino_casefold_next(r);
        int32_t n2 = pino_casefold_next(n1);
        if (n2 != r) {
          int32_t cur = n2;
          while (cur != r) {
            rv_push(target, cur, cur);
            cur = pino_casefold_next(cur);
          }
        }
      }
    } else {
      if (((start - run->lo) & 1) != 0) {
        start++;
      }
      for (int32_t r = start; r <= end; r += 2) {
        int32_t cur = pino_casefold_next(r);
        while (cur != r) {
          rv_push(target, cur, cur);
          cur = pino_casefold_next(cur);
        }
      }
    }
  }
}

static void rv_add_shorthand(RangeVec* v, int32_t ch) {
  RangeVec tmp = {NULL, 0, 0};
  bool negate = false;
  switch (ch) {
    case 'd':
      rv_push(v, '0', '9');
      return;
    case 'D':
      rv_push(&tmp, '0', '9');
      negate = true;
      break;
    case 'w':
      rv_push(v, '0', '9');
      rv_push(v, 'A', 'Z');
      rv_push(v, '_', '_');
      rv_push(v, 'a', 'z');
      return;
    case 'W':
      rv_push(&tmp, '0', '9');
      rv_push(&tmp, 'A', 'Z');
      rv_push(&tmp, '_', '_');
      rv_push(&tmp, 'a', 'z');
      negate = true;
      break;
    case 's':
      rv_push(v, '\t', '\n');
      rv_push(v, '\f', '\r');
      rv_push(v, ' ', ' ');
      return;
    case 'S':
      rv_push(&tmp, '\t', '\n');
      rv_push(&tmp, '\f', '\r');
      rv_push(&tmp, ' ', ' ');
      negate = true;
      break;
    default:
      return;
  }
  ReCharClass cc = cc_build(&tmp, negate);
  rv_free(&tmp);
  for (size_t i = 0; i < cc.len; i++) {
    rv_push(v, cc.ranges[i].lo, cc.ranges[i].hi);
  }
  cc_free(&cc);
}
