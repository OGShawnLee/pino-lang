/* Arena-allocated AST pool and escape/class/group regex parser helpers for pino_regex.c. */

/* ------------------------------------------------------------------------- */
/* Arena-allocated AST and Parser                                             */
/* ------------------------------------------------------------------------- */

typedef enum AstKind {
  AST_EMPTY = 0,
  AST_LITERAL = 1,
  AST_ANY = 2,
  AST_CLASS = 3,
  AST_ASSERT = 4,
  AST_CONCAT = 5,
  AST_ALT = 6,
  AST_REPEAT = 7
} AstKind;

typedef struct AstNode {
  uint8_t kind;
  uint8_t flag;  /* fold_case / dot_all / greedy / assert_kind */
  int32_t val;   /* rune / class_idx / min / child_start */
  int32_t val2;  /* max / child_count */
  int32_t child; /* repeat child node id */
  uint32_t est_insts;   /* upper bound on compiled NFA instructions */
  uint32_t est_classes; /* upper bound on copied character classes */
} AstNode;

typedef struct AstPool {
  AstNode* nodes;
  size_t node_len;
  size_t node_cap;

  int32_t* children;
  size_t child_len;
  size_t child_cap;

  ReCharClass* classes;
  size_t class_len;
  size_t class_cap;

  int32_t depth; /* parser group nesting depth */
} AstPool;

static void ast_init(AstPool* a) {
  memset(a, 0, sizeof(*a));
}

static void ast_free(AstPool* a) {
  for (size_t i = 0; i < a->class_len; i++) {
    cc_free(&a->classes[i]);
  }
  if (a->classes != NULL) {
    pino_dealloc(pino_cur_alloc, a->classes, a->class_cap * sizeof(ReCharClass));
  }
  if (a->children != NULL) {
    pino_dealloc(pino_cur_alloc, a->children, a->child_cap * sizeof(int32_t));
  }
  if (a->nodes != NULL) {
    pino_dealloc(pino_cur_alloc, a->nodes, a->node_cap * sizeof(AstNode));
  }
  memset(a, 0, sizeof(*a));
}

static int32_t ast_new_node(AstPool* a, AstNode node) {
  if (a->node_len >= (size_t)INT32_MAX) {
    pino_panic_cstr_at("Regex AST exceeds size limit.", PINO_HERE);
  }
  if (a->node_len == a->node_cap) {
    size_t old_cap = a->node_cap;
    size_t new_cap = old_cap == 0 ? 32 : old_cap * 2;
    if (old_cap == 0) {
      a->nodes = (AstNode*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(AstNode), "re ast nodes");
    } else {
      a->nodes = (AstNode*)PINO_REALLOC(pino_cur_alloc, a->nodes, old_cap * sizeof(AstNode),
                                        new_cap * sizeof(AstNode), "re ast nodes");
    }
    a->node_cap = new_cap;
  }
  int32_t id = (int32_t)a->node_len;
  a->nodes[a->node_len++] = node;
  return id;
}

static int32_t ast_add_class(AstPool* a, ReCharClass cc) {
  if (a->class_len >= (size_t)INT32_MAX) {
    pino_panic_cstr_at("Regex AST exceeds class limit.", PINO_HERE);
  }
  if (a->class_len == a->class_cap) {
    size_t old_cap = a->class_cap;
    size_t new_cap = old_cap == 0 ? 8 : old_cap * 2;
    if (old_cap == 0) {
      a->classes = (ReCharClass*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(ReCharClass), "re ast classes");
    } else {
      a->classes = (ReCharClass*)PINO_REALLOC(pino_cur_alloc, a->classes, old_cap * sizeof(ReCharClass),
                                              new_cap * sizeof(ReCharClass), "re ast classes");
    }
    a->class_cap = new_cap;
  }
  int32_t id = (int32_t)a->class_len;
  a->classes[a->class_len++] = cc;
  return id;
}

static int32_t ast_alloc_children(AstPool* a, const int32_t* items, size_t count) {
  if (count > (size_t)INT32_MAX || a->child_len > (size_t)INT32_MAX - count) {
    pino_panic_cstr_at("Regex AST exceeds child limit.", PINO_HERE);
  }
  if (a->child_len + count > a->child_cap) {
    size_t old_cap = a->child_cap;
    size_t new_cap = old_cap == 0 ? 32 : old_cap * 2;
    while (new_cap < a->child_len + count) {
      new_cap *= 2;
    }
    if (old_cap == 0) {
      a->children = (int32_t*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(int32_t), "re ast children");
    } else {
      a->children = (int32_t*)PINO_REALLOC(pino_cur_alloc, a->children, old_cap * sizeof(int32_t),
                                           new_cap * sizeof(int32_t), "re ast children");
    }
    a->child_cap = new_cap;
  }
  int32_t start = (int32_t)a->child_len;
  memcpy(a->children + a->child_len, items, count * sizeof(int32_t));
  a->child_len += count;
  return start;
}

typedef struct ReParser {
  const char* src;
  size_t len;
  size_t pos;
  AstPool* ast;
  bool has_err;
  char* err_buf;
  size_t err_cap;
} ReParser;

static void set_error_reason(ReParser* p, const char* reason_fmt, ...) {
  if (p->has_err) {
    return;
  }
  p->has_err = true;
  if (p->err_buf == NULL || p->err_cap == 0) {
    return;
  }
  char reason[256];
  va_list ap;
  va_start(ap, reason_fmt);
  vsnprintf(reason, sizeof(reason), reason_fmt, ap);
  va_end(ap);

  snprintf(p->err_buf, p->err_cap, "Invalid pattern '%.*s': %s.", (int)p->len, p->src, reason);
}

static void format_rune_utf8(int32_t rune, char out[8]) {
  int n = pino_utf8_encode(rune, out);
  out[n] = '\0';
}

static int32_t parser_read_rune(ReParser* p) {
  int w = 0;
  int32_t r = pino_utf8_decode(p->src + p->pos, p->src + p->len, &w);
  p->pos += (size_t)w;
  return r;
}

static int hex_digit(unsigned char c) {
  if (c >= '0' && c <= '9') {
    return (int)(c - '0');
  }
  if (c >= 'a' && c <= 'f') {
    return (int)(c - 'a' + 10);
  }
  if (c >= 'A' && c <= 'F') {
    return (int)(c - 'A' + 10);
  }
  return -1;
}

static int32_t parse_hex_escape(ReParser* p) {
  if (p->pos < p->len && p->src[p->pos] == '{') {
    p->pos++;
    int32_t value = 0;
    int digits = 0;
    while (p->pos < p->len && p->src[p->pos] != '}') {
      int d = hex_digit((unsigned char)p->src[p->pos]);
      if (d < 0) {
        set_error_reason(p, "invalid escape '\\x'");
        return 0;
      }
      p->pos++;
      digits++;
      if (value <= PINO_RE_MAX_RUNE) {
        value = (value << 4) | d;
      }
    }
    if (p->pos >= p->len || p->src[p->pos] != '}' || digits == 0 || value > PINO_RE_MAX_RUNE ||
        (value >= 0xD800 && value <= 0xDFFF)) {
      set_error_reason(p, "invalid escape '\\x'");
      return 0;
    }
    p->pos++;
    return value;
  }

  if (p->pos + 2 > p->len) {
    set_error_reason(p, "invalid escape '\\x'");
    return 0;
  }
  int hi = hex_digit((unsigned char)p->src[p->pos]);
  int lo = hex_digit((unsigned char)p->src[p->pos + 1]);
  if (hi < 0 || lo < 0) {
    set_error_reason(p, "invalid escape '\\x'");
    return 0;
  }
  p->pos += 2;
  return (hi << 4) | lo;
}

static int32_t parse_single_escape_rune(ReParser* p, int32_t r) {
  switch (r) {
    case 'n':
      return '\n';
    case 't':
      return '\t';
    case 'r':
      return '\r';
    case 'f':
      return '\f';
    case 'v':
      return '\v';
    case '0':
      return '\0';
    case 'x':
      return parse_hex_escape(p);
    case '\\':
    case '.':
    case '+':
    case '*':
    case '?':
    case '(':
    case ')':
    case '[':
    case ']':
    case '{':
    case '}':
    case '^':
    case '$':
    case '|':
    case '-':
      return r;
    default: {
      char buf[8];
      format_rune_utf8(r, buf);
      set_error_reason(p, "invalid escape '\\%s'", buf);
      return 0;
    }
  }
}

static bool parse_class_item(ReParser* p, bool* is_shorthand_out, int32_t* rune_out, int32_t* shorthand_ch_out) {
  if (p->src[p->pos] == '\\') {
    p->pos++;
    if (p->pos >= p->len) {
      set_error_reason(p, "invalid escape '\\'");
      return false;
    }
    int32_t r = parser_read_rune(p);
    if (r == 'd' || r == 'D' || r == 'w' || r == 'W' || r == 's' || r == 'S') {
      *is_shorthand_out = true;
      *shorthand_ch_out = r;
      *rune_out = 0;
      return true;
    }
    int32_t esc = parse_single_escape_rune(p, r);
    if (p->has_err) {
      return false;
    }
    *is_shorthand_out = false;
    *rune_out = esc;
    *shorthand_ch_out = 0;
    return true;
  }
  *is_shorthand_out = false;
  *rune_out = parser_read_rune(p);
  *shorthand_ch_out = 0;
  return true;
}

static int32_t parse_char_class(ReParser* p, uint32_t flags) {
  p->pos++; /* consume '[' */
  if (p->pos >= p->len) {
    set_error_reason(p, "missing ]");
    return -1;
  }
  bool negate = false;
  if (p->src[p->pos] == '^') {
    negate = true;
    p->pos++;
  }
  bool fold = (flags & RE_FLAG_I) != 0;
  RangeVec ranges = {NULL, 0, 0};
  bool first = true;

  while (p->pos < p->len) {
    if (!first && p->src[p->pos] == ']') {
      p->pos++;
      ReCharClass cc = cc_build(&ranges, negate);
      rv_free(&ranges);
      int32_t cid = ast_add_class(p->ast, cc);
      AstNode n = {AST_CLASS, 0, cid, 0, -1, 1u, 1u};
      return ast_new_node(p->ast, n);
    }
    first = false;

    bool is_short = false;
    int32_t r1 = 0;
    int32_t short_ch = 0;
    if (!parse_class_item(p, &is_short, &r1, &short_ch)) {
      rv_free(&ranges);
      return -1;
    }
    if (is_short) {
      rv_add_shorthand(&ranges, short_ch);
      continue;
    }

    if (p->pos < p->len && p->src[p->pos] == '-' && p->pos + 1 < p->len && p->src[p->pos + 1] != ']') {
      p->pos++; /* consume '-' */
      bool end_short = false;
      int32_t r2 = 0;
      int32_t end_short_ch = 0;
      if (!parse_class_item(p, &end_short, &r2, &end_short_ch)) {
        rv_free(&ranges);
        return -1;
      }
      if (end_short) {
        char b1[8];
        format_rune_utf8(r1, b1);
        set_error_reason(p, "invalid character range %s-\\", b1);
        rv_free(&ranges);
        return -1;
      }
      if (r1 > r2) {
        char b1[8], b2[8];
        format_rune_utf8(r1, b1);
        format_rune_utf8(r2, b2);
        set_error_reason(p, "invalid character range %s-%s", b1, b2);
        rv_free(&ranges);
        return -1;
      }
      if (fold) {
        rv_add_folded_range(&ranges, r1, r2);
      } else {
        rv_push(&ranges, r1, r2);
      }
    } else if (fold) {
      rv_add_folded_range(&ranges, r1, r1);
    } else {
      rv_push(&ranges, r1, r1);
    }
  }

  rv_free(&ranges);
  set_error_reason(p, "missing ]");
  return -1;
}

static bool try_parse_count(const char* s, size_t len, size_t* idx, int32_t* out) {
  int32_t v = 0;
  size_t start = *idx;
  while (*idx < len && s[*idx] >= '0' && s[*idx] <= '9') {
    int32_t d = (int32_t)(s[*idx] - '0');
    if (v <= PINO_RE_MAX_REPEAT) {
      v = v * 10 + d;
    }
    (*idx)++;
  }
  *out = v;
  return *idx > start;
}

static bool parse_brace_quantifier(ReParser* p, int32_t* min_out, int32_t* max_out,
                                   const char** raw_ptr, size_t* raw_len) {
  p->pos++; /* consume '{' */
  size_t start = p->pos;
  size_t close = p->len;
  for (size_t i = p->pos; i < p->len; i++) {
    if (p->src[i] == '}') {
      close = i;
      break;
    }
  }
  if (close == p->len) {
    set_error_reason(p, "invalid repetition count {%.*s}", (int)(p->len - start), p->src + start);
    return false;
  }
  const char* inner = p->src + start;
  size_t ilen = close - start;
  p->pos = close + 1;
  *raw_ptr = inner;
  *raw_len = ilen;

  if (ilen == 0) {
    set_error_reason(p, "invalid repetition count {}");
    return false;
  }

  size_t idx = 0;
  int32_t min_v = 0;
  int32_t max_v = 0;
  if (!try_parse_count(inner, ilen, &idx, &min_v)) {
    set_error_reason(p, "invalid repetition count {%.*s}", (int)ilen, inner);
    return false;
  }

  if (idx == ilen) {
    if (min_v > PINO_RE_MAX_REPEAT) {
      set_error_reason(p, "repetition count above 1000");
      return false;
    }
    max_v = min_v;
  } else if (inner[idx] == ',') {
    idx++;
    if (idx == ilen) {
      if (min_v > PINO_RE_MAX_REPEAT) {
        set_error_reason(p, "repetition count above 1000");
        return false;
      }
      max_v = -1;
    } else {
      if (!try_parse_count(inner, ilen, &idx, &max_v) || idx != ilen) {
        set_error_reason(p, "invalid repetition count {%.*s}", (int)ilen, inner);
        return false;
      }
      if (min_v > PINO_RE_MAX_REPEAT || max_v > PINO_RE_MAX_REPEAT) {
        set_error_reason(p, "repetition count above 1000");
        return false;
      }
      if (min_v > max_v) {
        set_error_reason(p, "invalid repetition count {%.*s}", (int)ilen, inner);
        return false;
      }
    }
  } else {
    set_error_reason(p, "invalid repetition count {%.*s}", (int)ilen, inner);
    return false;
  }

  *min_out = min_v;
  *max_out = max_v;
  return true;
}

static int32_t parse_alt(ReParser* p, uint32_t* flags, bool inside_group);

/* Returns node id >= 0 for a group node, -2 for a flag-only directive, -1 on error. */
static int32_t parse_group(ReParser* p, uint32_t* flags) {
  p->pos++; /* consume '(' */
  if (p->pos >= p->len) {
    set_error_reason(p, "missing )");
    return -1;
  }
  if (p->src[p->pos] != '?') {
    if (p->ast->depth >= PINO_RE_MAX_DEPTH) {
      set_error_reason(p, "pattern nesting depth above %d", PINO_RE_MAX_DEPTH);
      return -1;
    }
    uint32_t saved = *flags;
    p->ast->depth++;
    int32_t inner = parse_alt(p, flags, true);
    p->ast->depth--;
    if (p->has_err) {
      return -1;
    }
    if (p->pos >= p->len || p->src[p->pos] != ')') {
      set_error_reason(p, "missing )");
      return -1;
    }
    p->pos++;
    *flags = saved;
    return inner;
  }

  p->pos++; /* consume '?' */
  if (p->pos >= p->len) {
    set_error_reason(p, "missing )");
    return -1;
  }

  char next = p->src[p->pos];
  if (next == '=') {
    set_error_reason(p, "lookaround like '(?=' isn't supported; Pino's regex always runs in linear time");
    return -1;
  }
  if (next == '!') {
    set_error_reason(p, "lookaround like '(?!' isn't supported; Pino's regex always runs in linear time");
    return -1;
  }
  if (next == '<' && p->pos + 1 < p->len) {
    char after = p->src[p->pos + 1];
    if (after == '=') {
      set_error_reason(p, "lookaround like '(?<=' isn't supported; Pino's regex always runs in linear time");
      return -1;
    }
    if (after == '!') {
      set_error_reason(p, "lookaround like '(?<!' isn't supported; Pino's regex always runs in linear time");
      return -1;
    }
  }

  if (next == ':') {
    if (p->ast->depth >= PINO_RE_MAX_DEPTH) {
      set_error_reason(p, "pattern nesting depth above %d", PINO_RE_MAX_DEPTH);
      return -1;
    }
    p->pos++;
    uint32_t saved = *flags;
    p->ast->depth++;
    int32_t inner = parse_alt(p, flags, true);
    p->ast->depth--;
    if (p->has_err) {
      return -1;
    }
    if (p->pos >= p->len || p->src[p->pos] != ')') {
      set_error_reason(p, "missing )");
      return -1;
    }
    p->pos++;
    *flags = saved;
    return inner;
  }

  uint32_t add = 0;
  uint32_t clear = 0;
  bool negating = false;
  bool seen_any = false;
  bool seen_after_dash = false;

  while (p->pos < p->len) {
    int32_t r = parser_read_rune(p);
    if (r == ')') {
      if (!seen_any || (negating && !seen_after_dash)) {
        set_error_reason(p, "unknown flag ')'");
        return -1;
      }
      *flags = (*flags | add) & ~clear;
      return -2;
    }
    if (r == ':') {
      if (!seen_any || (negating && !seen_after_dash)) {
        set_error_reason(p, "unknown flag ':'");
        return -1;
      }
      if (p->ast->depth >= PINO_RE_MAX_DEPTH) {
        set_error_reason(p, "pattern nesting depth above %d", PINO_RE_MAX_DEPTH);
        return -1;
      }
      uint32_t saved = *flags;
      *flags = (*flags | add) & ~clear;
      p->ast->depth++;
      int32_t inner = parse_alt(p, flags, true);
      p->ast->depth--;
      if (p->has_err) {
        return -1;
      }
      if (p->pos >= p->len || p->src[p->pos] != ')') {
        set_error_reason(p, "missing )");
        return -1;
      }
      p->pos++;
      *flags = saved;
      return inner;
    }
    if (r == '-') {
      if (negating) {
        set_error_reason(p, "unknown flag '-'");
        return -1;
      }
      negating = true;
      continue;
    }
    uint32_t bit = 0;
    if (r == 'i') {
      bit = RE_FLAG_I;
    } else if (r == 'm') {
      bit = RE_FLAG_M;
    } else if (r == 's') {
      bit = RE_FLAG_S;
    } else {
      char buf[8];
      format_rune_utf8(r, buf);
      set_error_reason(p, "unknown flag '%s'", buf);
      return -1;
    }
    if (negating) {
      clear |= bit;
      add &= ~bit;
      seen_after_dash = true;
    } else {
      add |= bit;
      clear &= ~bit;
    }
    seen_any = true;
  }

  set_error_reason(p, "missing )");
  return -1;
}

static int32_t parse_escape_atom(ReParser* p, uint32_t flags) {
  p->pos++; /* consume '\' */
  if (p->pos >= p->len) {
    set_error_reason(p, "invalid escape '\\'");
    return -1;
  }
  int32_t r = parser_read_rune(p);
  if (r >= '1' && r <= '9') {
    set_error_reason(p, "backreferences like '\\%c' aren't supported; Pino's regex always runs in linear time", (char)r);
    return -1;
  }
  if (r == 'b' || r == 'B' || r == 'A' || r == 'z') {
    uint8_t ak = (r == 'b')   ? RE_ASSERT_WORD_BOUNDARY
                 : (r == 'B') ? RE_ASSERT_NOT_WORD_BOUNDARY
                 : (r == 'A') ? RE_ASSERT_TEXT_START
                              : RE_ASSERT_TEXT_END;
    AstNode n = {AST_ASSERT, ak, 0, 0, -1, 1u, 0u};
    return ast_new_node(p->ast, n);
  }
  if (r == 'd' || r == 'D' || r == 'w' || r == 'W' || r == 's' || r == 'S') {
    RangeVec rv = {NULL, 0, 0};
    rv_add_shorthand(&rv, r);
    ReCharClass cc = cc_build(&rv, false);
    rv_free(&rv);
    int32_t cid = ast_add_class(p->ast, cc);
    AstNode n = {AST_CLASS, 0, cid, 0, -1, 1u, 1u};
    return ast_new_node(p->ast, n);
  }
  int32_t esc = parse_single_escape_rune(p, r);
  if (p->has_err) {
    return -1;
  }
  bool fold = (flags & RE_FLAG_I) != 0;
  AstNode n = {AST_LITERAL, fold ? 1u : 0u, fold ? pino_casefold_canonical(esc) : esc, 0, -1, 1u, 0u};
  return ast_new_node(p->ast, n);
}
