/* Int32Vec helper and concat/alternation regex parser routines for pino_regex.c. */

typedef struct Int32Vec {
  int32_t* data;
  size_t len;
  size_t cap;
} Int32Vec;

static void iv_push(Int32Vec* v, int32_t x) {
  if (v->len == v->cap) {
    size_t old_cap = v->cap;
    size_t new_cap = old_cap == 0 ? 16 : old_cap * 2;
    if (old_cap == 0) {
      v->data = (int32_t*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(int32_t), "re iv");
    } else {
      v->data = (int32_t*)PINO_REALLOC(pino_cur_alloc, v->data, old_cap * sizeof(int32_t),
                                       new_cap * sizeof(int32_t), "re iv");
    }
    v->cap = new_cap;
  }
  v->data[v->len++] = x;
}

static void iv_free(Int32Vec* v) {
  if (v->data != NULL) {
    pino_dealloc(pino_cur_alloc, v->data, v->cap * sizeof(int32_t));
    v->data = NULL;
    v->len = 0;
    v->cap = 0;
  }
}

static int32_t parse_concat(ReParser* p, uint32_t* flags, bool inside_group) {
  Int32Vec items = {NULL, 0, 0};
  bool can_repeat = false;
  bool last_was_repeat = false;
  bool last_lazy_set = false;

  while (p->pos < p->len) {
    char b = p->src[p->pos];
    if (b == '|') {
      break;
    }
    if (b == ')') {
      if (inside_group) {
        break;
      }
      set_error_reason(p, "unexpected )");
      iv_free(&items);
      return -1;
    }

    if (b == '*' || b == '+' || b == '?') {
      p->pos++;
      if (b == '?' && last_was_repeat && !last_lazy_set) {
        int32_t prev_id = items.data[items.len - 1];
        p->ast->nodes[prev_id].flag = 0u; /* greedy = false */
        last_lazy_set = true;
        continue;
      }
      if (!can_repeat || last_was_repeat) {
        set_error_reason(p, "nothing to repeat before '%c'", b);
        iv_free(&items);
        return -1;
      }
      int32_t min_v = (b == '+') ? 1 : 0;
      int32_t max_v = (b == '?') ? 1 : -1;
      AstNode rep = {AST_REPEAT, 1u, min_v, max_v, items.data[items.len - 1]};
      items.data[items.len - 1] = ast_new_node(p->ast, rep);
      last_was_repeat = true;
      last_lazy_set = false;
      continue;
    }

    if (b == '{') {
      int32_t min_v = 0, max_v = 0;
      const char* raw_ptr = NULL;
      size_t raw_len = 0;
      if (!parse_brace_quantifier(p, &min_v, &max_v, &raw_ptr, &raw_len)) {
        iv_free(&items);
        return -1;
      }
      if (!can_repeat || last_was_repeat) {
        set_error_reason(p, "nothing to repeat before '{%.*s}'", (int)raw_len, raw_ptr);
        iv_free(&items);
        return -1;
      }
      AstNode rep = {AST_REPEAT, 1u, min_v, max_v, items.data[items.len - 1]};
      items.data[items.len - 1] = ast_new_node(p->ast, rep);
      last_was_repeat = true;
      last_lazy_set = false;
      continue;
    }

    if (b == '(') {
      int32_t g = parse_group(p, flags);
      if (p->has_err) {
        iv_free(&items);
        return -1;
      }
      if (g == -2) {
        can_repeat = false;
        last_was_repeat = false;
        last_lazy_set = false;
      } else {
        iv_push(&items, g);
        can_repeat = true;
        last_was_repeat = false;
        last_lazy_set = false;
      }
      continue;
    }

    if (b == '[') {
      int32_t cc = parse_char_class(p, *flags);
      if (p->has_err) {
        iv_free(&items);
        return -1;
      }
      iv_push(&items, cc);
      can_repeat = true;
      last_was_repeat = false;
      last_lazy_set = false;
      continue;
    }

    if (b == '.') {
      p->pos++;
      AstNode n = {AST_ANY, ((*flags & RE_FLAG_S) != 0) ? 1u : 0u, 0, 0, -1};
      iv_push(&items, ast_new_node(p->ast, n));
      can_repeat = true;
      last_was_repeat = false;
      last_lazy_set = false;
      continue;
    }

    if (b == '^') {
      p->pos++;
      uint8_t ak = ((*flags & RE_FLAG_M) != 0) ? RE_ASSERT_LINE_START : RE_ASSERT_TEXT_START;
      AstNode n = {AST_ASSERT, ak, 0, 0, -1};
      iv_push(&items, ast_new_node(p->ast, n));
      can_repeat = true;
      last_was_repeat = false;
      last_lazy_set = false;
      continue;
    }

    if (b == '$') {
      p->pos++;
      uint8_t ak = ((*flags & RE_FLAG_M) != 0) ? RE_ASSERT_LINE_END : RE_ASSERT_TEXT_END;
      AstNode n = {AST_ASSERT, ak, 0, 0, -1};
      iv_push(&items, ast_new_node(p->ast, n));
      can_repeat = true;
      last_was_repeat = false;
      last_lazy_set = false;
      continue;
    }

    if (b == '\\') {
      int32_t e = parse_escape_atom(p, *flags);
      if (p->has_err) {
        iv_free(&items);
        return -1;
      }
      iv_push(&items, e);
      can_repeat = true;
      last_was_repeat = false;
      last_lazy_set = false;
      continue;
    }

    int32_t r = parser_read_rune(p);
    bool fold = (*flags & RE_FLAG_I) != 0;
    AstNode n = {AST_LITERAL, fold ? 1u : 0u, fold ? pino_casefold_canonical(r) : r, 0, -1};
    iv_push(&items, ast_new_node(p->ast, n));
    can_repeat = true;
    last_was_repeat = false;
    last_lazy_set = false;
  }

  int32_t res;
  if (items.len == 0) {
    AstNode empty = {AST_EMPTY, 0, 0, 0, -1};
    res = ast_new_node(p->ast, empty);
  } else if (items.len == 1) {
    res = items.data[0];
  } else {
    int32_t start = ast_alloc_children(p->ast, items.data, items.len);
    AstNode cat = {AST_CONCAT, 0, start, (int32_t)items.len, -1};
    res = ast_new_node(p->ast, cat);
  }
  iv_free(&items);
  return res;
}

static int32_t parse_alt(ReParser* p, uint32_t* flags, bool inside_group) {
  int32_t first = parse_concat(p, flags, inside_group);
  if (p->has_err) {
    return -1;
  }
  if (p->pos >= p->len || p->src[p->pos] != '|') {
    return first;
  }
  Int32Vec branches = {NULL, 0, 0};
  iv_push(&branches, first);
  while (p->pos < p->len && p->src[p->pos] == '|') {
    p->pos++;
    int32_t br = parse_concat(p, flags, inside_group);
    if (p->has_err) {
      iv_free(&branches);
      return -1;
    }
    iv_push(&branches, br);
  }
  int32_t start = ast_alloc_children(p->ast, branches.data, branches.len);
  AstNode alt = {AST_ALT, 0, start, (int32_t)branches.len, -1};
  int32_t res = ast_new_node(p->ast, alt);
  iv_free(&branches);
  return res;
}
