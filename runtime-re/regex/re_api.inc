/* Public low-level pino_re_* C API and PinoRegex runtime entry points. */

/* ------------------------------------------------------------------------- */
/* Public low-level C API (pino_re_*)                                         */
/* ------------------------------------------------------------------------- */

PinoReProg* pino_re_compile(const char* pat, size_t pat_len, char* err_buf, size_t err_cap) {
  AstPool ast;
  ast_init(&ast);

  ReParser parser;
  parser.src = pat != NULL ? pat : "";
  parser.len = pat_len;
  parser.pos = 0;
  parser.ast = &ast;
  parser.has_err = false;
  parser.err_buf = err_buf;
  parser.err_cap = err_cap;

  uint32_t flags = 0;
  int32_t root = parse_alt(&parser, &flags, false);
  if (!parser.has_err && parser.pos < parser.len) {
    set_error_reason(&parser, "unexpected )");
  }
  if (parser.has_err) {
    ast_free(&ast);
    return NULL;
  }

  root = ast_simplify(&ast, root);

  PinoReProg* prog = (PinoReProg*)PINO_ALLOC(pino_cur_alloc, sizeof(PinoReProg), "re prog");
  memset(prog, 0, sizeof(*prog));
  prog->inner_byte = -1;

  prog->ascii_run = compile_ascii_run(&ast, root);
  if (prog->ascii_run) {
    ast_free(&ast);
    return prog; /* Immutable tables replace both the NFA and lazy DFA caches. */
  }

  extract_literal_prefix(&ast, root, prog);
  prog->is_anchored_start = ast_is_anchored_start(&ast, root);
  bool unambiguous = ast_is_unambiguous_greedy(&ast, root);

  compile_node(&ast, root, prog);
  prog_emit(prog, (ReInst){(uint8_t)INST_MATCH, 0, 0});

  prog->can_use_dfa = !prog->has_asserts && prog->inst_len <= 4096;
  prog->is_unambiguous_greedy = unambiguous && !prog->has_asserts;

  if (prog->can_use_dfa && !prog->is_exact_literal) {
    compute_ascii_byte_classes(prog);
    prog->unanchored_dfa = dfa_create(prog, false);
    compute_search_filters(prog, &ast, root);
    if (prog->is_unambiguous_greedy) {
      prog->anchored_dfa = dfa_create(prog, true);
    }
  }

  ast_free(&ast);
  return prog;
}

void pino_re_free(PinoReProg* prog) {
  if (prog == NULL) {
    return;
  }
  if (prog->ascii_run) {
    pino_dealloc(pino_cur_alloc, prog->ascii_run, sizeof *prog->ascii_run);
  }
  dfa_free(prog->unanchored_dfa);
  dfa_free(prog->anchored_dfa);
  if (prog->literal_prefix != NULL) {
    pino_dealloc(pino_cur_alloc, prog->literal_prefix, prog->literal_prefix_len);
  }
  for (size_t i = 0; i < prog->class_len; i++) {
    cc_free(&prog->classes[i]);
  }
  if (prog->classes != NULL) {
    pino_dealloc(pino_cur_alloc, prog->classes, prog->class_cap * sizeof(ReCharClass));
  }
  if (prog->insts != NULL) {
    pino_dealloc(pino_cur_alloc, prog->insts, prog->inst_cap * sizeof(ReInst));
  }
  pino_dealloc(pino_cur_alloc, prog, sizeof(PinoReProg));
}

bool pino_re_is_anchored_start(const PinoReProg* prog) { return prog->is_anchored_start; }

#ifdef PINO_THREADS
static bool re_find_from_ts(PinoReProg* prog, const char* text, size_t text_len, size_t from_pos,
                            size_t* start_out, size_t* end_out, const PinoThreadState* ts);
#endif

bool pino_re_has_match(PinoReProg* prog, const char* text, size_t text_len) {
  if (prog->ascii_run) return find_ascii_run(prog->ascii_run, text, text_len, 0, false, NULL, NULL);
  if (prog->is_exact_literal) {
    size_t pos = 0;
    return find_literal_bytes(text, text_len, 0, prog->literal_prefix, prog->literal_prefix_len, &pos);
  }
  if (prog->is_anchored_start) {
    return run_pike_vm(prog, text, text_len, 0, true, NULL, NULL);
  }
#ifdef PINO_THREADS
  const PinoThreadState* ts = pino_thread_state();
  if (dfa_available(prog->unanchored_dfa, ts)) {
#else
  if (dfa_available(prog->unanchored_dfa)) {
#endif
    size_t from = 0, window, end;
    if (prog->inner_byte >= 0 && !find_inner_start(prog, text, text_len, &from)) {
      return false;
    }
    int dfa_res = dfa_scan_for_match_ascii(prog, prog->unanchored_dfa, text, text_len, from, &window, &end);
    if (dfa_res >= 0) {
      return dfa_res != 0;
    }
    return run_pike_vm(prog, text, text_len, window, false, NULL, NULL);
  }
#ifdef PINO_THREADS
  return re_find_from_ts(prog, text, text_len, 0, NULL, NULL, ts);
#else
  return pino_re_find_from(prog, text, text_len, 0, NULL, NULL);
#endif
}

bool pino_re_match_prefix(PinoReProg* prog, const char* text, size_t text_len, size_t* end_out) {
  if (prog->ascii_run) return find_ascii_run(prog->ascii_run, text, text_len, 0, true, NULL, end_out);
  if (prog->is_exact_literal) {
    if (text_len >= prog->literal_prefix_len &&
        memcmp(text, prog->literal_prefix, prog->literal_prefix_len) == 0) {
      if (end_out != NULL) {
        *end_out = prog->literal_prefix_len;
      }
      return true;
    }
    return false;
  }
  if (prog->literal_prefix_len > 0 &&
      (text_len < prog->literal_prefix_len || memcmp(text, prog->literal_prefix, prog->literal_prefix_len) != 0)) {
    return false;
  }
#ifdef PINO_THREADS
  const PinoThreadState* ts = pino_thread_state();
  if (dfa_available(prog->anchored_dfa, ts)) {
#else
  if (dfa_available(prog->anchored_dfa)) {
#endif
    size_t end = 0;
    int r = dfa_anchored_longest_ascii(prog, prog->anchored_dfa, text, text_len, 0, &end);
    if (r >= 0) {
      if (r == 1 && end_out != NULL) {
        *end_out = end;
      }
      return r == 1;
    }
  }
  return run_pike_vm(prog, text, text_len, 0, true, NULL, end_out);
}

bool pino_re_find(PinoReProg* prog, const char* text, size_t text_len, size_t* start_out, size_t* end_out) {
  return pino_re_find_from(prog, text, text_len, 0, start_out, end_out);
}

#ifdef PINO_THREADS
static bool re_find_from_ts(PinoReProg* prog, const char* text, size_t text_len, size_t from_pos,
                            size_t* start_out, size_t* end_out, const PinoThreadState* ts) {
#else
bool pino_re_find_from(PinoReProg* prog, const char* text, size_t text_len, size_t from_pos,
                       size_t* start_out, size_t* end_out) {
  if (prog->ascii_run) return find_ascii_run(prog->ascii_run, text, text_len, from_pos, false, start_out, end_out);
#endif
  if (prog->is_exact_literal) {
    size_t pos = 0;
    if (find_literal_bytes(text, text_len, from_pos, prog->literal_prefix, prog->literal_prefix_len, &pos)) {
      if (start_out != NULL) {
        *start_out = pos;
      }
      if (end_out != NULL) {
        *end_out = pos + prog->literal_prefix_len;
      }
      return true;
    }
    return false;
  }

  if (prog->is_anchored_start) {
    if (from_pos > 0) {
      return false;
    }
    return run_pike_vm(prog, text, text_len, 0, true, start_out, end_out);
  }

#ifdef PINO_THREADS
  bool has_unanchored_dfa = dfa_available(prog->unanchored_dfa, ts);
  bool has_anchored_dfa = dfa_available(prog->anchored_dfa, ts);
#else
  bool has_unanchored_dfa = dfa_available(prog->unanchored_dfa);
  bool has_anchored_dfa = dfa_available(prog->anchored_dfa);
#endif

  if (prog->literal_prefix_len > 0 || prog->inner_byte >= 0) {
    if (prog->inner_byte >= 0) {
      if (!find_inner_start(prog, text, text_len, &from_pos)) {
        return false;
      }
    } else if (!find_literal_bytes(text, text_len, from_pos, prog->literal_prefix, prog->literal_prefix_len, &from_pos)) {
      return false;
    }
    /* Try at most one anchored scan. On failure keep all overlapping
     * candidates in one unanchored search, even for an unbounded suffix. */
    if (has_anchored_dfa) {
      size_t end;
      int r = dfa_anchored_longest_ascii(prog, prog->anchored_dfa, text, text_len, from_pos, &end);
      if (r == 1) {
        if (start_out != NULL) {
          *start_out = from_pos;
        }
        if (end_out != NULL) {
          *end_out = end;
        }
        return true;
      }
    }
    return run_pike_vm(prog, text, text_len, from_pos, false, start_out, end_out);
  }

  if (has_unanchored_dfa) {
    size_t window_start = from_pos;
    size_t first_match_end = from_pos;
    int status = dfa_scan_for_match_ascii(prog, prog->unanchored_dfa, text, text_len, from_pos,
                                          &window_start, &first_match_end);
    if (status == 0) {
      return false;
    }
    if (status == 1) {
      if (has_anchored_dfa && first_match_end > 0 && window_start == first_match_end - 1) {
        size_t end = 0;
        int r = dfa_anchored_longest_ascii(prog, prog->anchored_dfa, text, text_len, window_start, &end);
        if (r == 1) {
          if (start_out != NULL) {
            *start_out = window_start;
          }
          if (end_out != NULL) {
            *end_out = end;
          }
          return true;
        }
      }
      return run_pike_vm(prog, text, text_len, window_start, false, start_out, end_out);
    }
    return run_pike_vm(prog, text, text_len, window_start, false, start_out, end_out);
  }

  return run_pike_vm(prog, text, text_len, from_pos, false, start_out, end_out);
}

#ifdef PINO_THREADS
bool pino_re_find_from(PinoReProg* prog, const char* text, size_t text_len, size_t from_pos,
                       size_t* start_out, size_t* end_out) {
  if (prog->ascii_run) return find_ascii_run(prog->ascii_run, text, text_len, from_pos, false, start_out, end_out);
  return re_find_from_ts(prog, text, text_len, from_pos, start_out, end_out, pino_thread_state());
}
#endif

/* Keep the DFA ownership check tied to the calling thread for the entire
 * scan. Immutable ASCII runs don't need thread-local state at all. */
typedef struct ReScan {
  PinoReProg* prog;
#ifdef PINO_THREADS
  const PinoThreadState* ts;
#endif
} ReScan;

static ReScan re_scan_init(PinoReProg* prog) {
  ReScan scan;
  scan.prog = prog;
#ifdef PINO_THREADS
  scan.ts = prog->ascii_run ? NULL : pino_thread_state();
#endif
  return scan;
}

static inline bool re_scan_find(const ReScan* scan, const char* text, size_t len, size_t pos,
                                size_t* start, size_t* end) {
#ifdef PINO_THREADS
  const ReAsciiRun* run = scan->prog->ascii_run;
  if (run) return find_ascii_run(run, text, len, pos, false, start, end);
  return re_find_from_ts(scan->prog, text, len, pos, start, end, scan->ts);
#else
  return pino_re_find_from(scan->prog, text, len, pos, start, end);
#endif
}

/* ------------------------------------------------------------------------- */
/* Pino runtime entry points (pino_rt.h)                                      */
/* ------------------------------------------------------------------------- */

static size_t re_strbuf_size(int64_t cap) { return sizeof(PinoStrBuf) + (size_t)cap + 1; }

PinoRegex* pino_regex_compile(PinoString pattern, PinoLoc loc) {
  const char* pat_data = pino_str_data(&pattern);
  int64_t pat_len = pino_str_len(&pattern);
  size_t err_cap = (size_t)pat_len + 256;
  char* err_buf = (char*)PINO_ALLOC(pino_cur_alloc, err_cap, "regex error msg");
  err_buf[0] = '\0';

  PinoReProg* prog = pino_re_compile(pat_data, (size_t)pat_len, err_buf, err_cap);
  if (prog == NULL) {
    PinoString msg = pino_str_from_bytes(err_buf, (int64_t)strlen(err_buf));
    pino_dealloc(pino_cur_alloc, err_buf, err_cap);
    pino_panic_at(msg, loc);
  }
  pino_dealloc(pino_cur_alloc, err_buf, err_cap);

  PinoRegex* r = (PinoRegex*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(PinoRegex), 0, 0, "regex");
  r->pattern = pino_str_to_owned(pattern);
  r->prog = prog;
  return r;
}

void pino_regex_release(PinoRegex* r) {
  if (r == NULL || !pino_rc_dec(&r->hdr)) {
    return;
  }
  pino_str_release(r->pattern);
  pino_re_free(r->prog);
  pino_dealloc(pino_cur_alloc, r, sizeof(PinoRegex));
}

PinoString pino_regex_pattern(const PinoRegex* r) { return pino_str_retain(r->pattern); }

bool pino_regex_has_match(const PinoRegex* r, PinoString text) {
  return pino_re_has_match(r->prog, pino_str_data(&text), (size_t)pino_str_len(&text));
}

PinoString pino_regex_match_prefix(const PinoRegex* r, PinoString text) {
  size_t end = 0;
  if (pino_re_match_prefix(r->prog, pino_str_data(&text), (size_t)pino_str_len(&text), &end)) {
    return pino_str_slice_from(&text, 0, (int64_t)end);
  }
  return PINO_STR_EMPTY;
}

PinoString pino_regex_find(const PinoRegex* r, PinoString text) {
  size_t start = 0;
  size_t end = 0;
  if (pino_re_find(r->prog, pino_str_data(&text), (size_t)pino_str_len(&text), &start, &end)) {
    return pino_str_slice_from(&text, (int64_t)start, (int64_t)(end - start));
  }
  return PINO_STR_EMPTY;
}

static int64_t regex_scan_all(const PinoRegex* r, const PinoString* text, PinoVec_string** out) {
  ReScan scan = re_scan_init(r->prog);
  const char* text_data = pino_str_data(text);
  size_t text_len = (size_t)pino_str_len(text);
  int64_t count = 0;
  size_t pos = 0;
  size_t prev_match_end = 0;

  while (pos <= text_len) {
    size_t m_start = 0;
    size_t m_end = 0;
    if (!re_scan_find(&scan, text_data, text_len, pos, &m_start, &m_end)) {
      break;
    }
    if (m_start == m_end && count != 0 && m_start == prev_match_end) {
      if (pos >= text_len) {
        break;
      }
      pos = pino_re_next_rune_pos(text_data, text_len, pos);
      continue;
    }

    if (out != NULL) {
      size_t len = m_end - m_start;
      PinoString match;
      if (len <= PINO_STR_INLINE_MAX) {
        match = pino_str_make_inline(text_data + m_start, len);
      } else {
        match = pino_str_slice_from(text, (int64_t)m_start, (int64_t)len);
      }
      if (count == 0) {
        *out = pino_vec_string_new(16);
      }
      PinoVec_string* v = *out;
      if (v->len == v->cap) {
        pino_vec_string_push(out, match); /* reuse the vector's doubling policy */
      } else {
        v->data[v->len++] = match;
      }
    }
    count++;
    prev_match_end = m_end;

    if (m_end > m_start) {
      pos = m_end;
    } else {
      if (m_end >= text_len) {
        break;
      }
      pos = pino_re_next_rune_pos(text_data, text_len, m_end);
    }

    if (pino_re_is_anchored_start(r->prog)) {
      break;
    }
  }
  return count;
}

int64_t pino_regex_count(PinoRegex* re, PinoString text) {
  const ReAsciiRun* run = re->prog->ascii_run;
  if (!run) return regex_scan_all(re, &text, NULL);
  return re_ascii_run_count(run, pino_str_data(&text), (size_t)pino_str_len(&text));
}

PinoVec_string* pino_regex_find_all(const PinoRegex* r, PinoString text) {
  PinoVec_string* v = &pino_vec_string_empty;
  const ReAsciiRun* run = r->prog->ascii_run;
  if (!run) {
    regex_scan_all(r, &text, &v);
    return v;
  }
  const char* data = pino_str_data(&text);
  size_t len = (size_t)pino_str_len(&text);
  int64_t count = re_ascii_run_count(run, data, len);
  if (count == 0) return v;
  if ((uint64_t)count > SIZE_MAX / sizeof(PinoString)) pino_panic_cstr_at("The vector is too long.", PINO_HERE);
  v = pino_vec_string_new(count);
  size_t start, end = 0;
  while (v->len < count && find_ascii_run(run, data, len, end, false, &start, &end)) {
    size_t n = end - start;
    v->data[v->len++] = n <= PINO_STR_INLINE_MAX
        ? pino_str_make_inline_ascii(data + start, n)
        : pino_str_slice_from(&text, (int64_t)start, (int64_t)n);
  }
  return v;
}

typedef struct ReOutBuf {
  PinoStrBuf* buf;
  int64_t len;
  int64_t hint_cap;
  char inl[PINO_STR_INLINE_CAP];
  unsigned char or_all;
} ReOutBuf;

static void re_out_append(ReOutBuf* b, const char* p, int64_t n, bool src_ascii) {
  if (n <= 0) {
    return;
  }
  if (b->buf == NULL) {
    if ((uint64_t)b->len <= PINO_STR_INLINE_MAX && (uint64_t)n <= PINO_STR_INLINE_MAX - (uint64_t)b->len) {
      if (src_ascii) {
        memcpy(b->inl + b->len, p, (size_t)n);
      } else {
        unsigned char or_acc = b->or_all;
        for (int64_t i = 0; i < n; i++) {
          unsigned char c = (unsigned char)p[i];
          b->inl[b->len + i] = (char)c;
          or_acc |= c;
        }
        b->or_all = or_acc;
      }
      b->len += n;
      return;
    }
    int64_t need = b->len + n;
    int64_t cap = need + 16;
    if (b->hint_cap > cap) {
      cap = b->hint_cap;
    }
    b->buf = pino_strbuf_alloc(cap);
    if (b->len > 0) {
      memcpy(b->buf->data, b->inl, (size_t)b->len);
    }
  } else if (b->len + n > b->buf->cap) {
    int64_t cap = b->buf->cap;
    int64_t new_cap = cap * 2;
    if (new_cap < b->len + n) {
      new_cap = b->len + n;
    }
    b->buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, b->buf, re_strbuf_size(cap),
                                       re_strbuf_size(new_cap), "string buffer");
    b->buf->cap = new_cap;
  }
  if (src_ascii || (b->or_all & 0x80u) != 0u) {
    memcpy(b->buf->data + b->len, p, (size_t)n);
  } else {
    memcpy(b->buf->data + b->len, p, (size_t)n);
    int64_t i = 0;
    uint64_t hi_acc = 0u;
    while (i + 8 <= n) {
      uint64_t word = 0u;
      memcpy(&word, p + i, 8u);
      hi_acc |= word & 0x8080808080808080ull;
      if (hi_acc != 0u) {
        b->or_all |= 0x80u;
        break;
      }
      i += 8;
    }
    if (hi_acc == 0u) {
      unsigned char or_acc = b->or_all;
      for (; i < n; i++) {
        or_acc |= (unsigned char)p[i];
      }
      b->or_all = or_acc;
    }
  }
  b->len += n;
}

/* Replacement bytes are literal. ASCII runs never match empty, so both
 * passes can advance directly to the end of each greedy match. */
static PinoString re_ascii_run_replace(const ReAsciiRun* run, const PinoString* text, const PinoString* repl) {
  const char* data = pino_str_data(text);
  size_t len = (size_t)pino_str_len(text);
  size_t start, end = 0, matched = 0, count = 0;
  while (find_ascii_run(run, data, len, end, false, &start, &end)) {
    matched += end - start;
    count++;
  }
  if (!count) return pino_str_retain(*text);

  size_t kept = len - matched;
  size_t width = (size_t)pino_str_len(repl);
  if (width > ((size_t)PINO_STR_MAX_BYTES - kept) / count) {
    pino_panic_cstr_at("The string is too long.", PINO_HERE);
  }
  size_t total = kept + count * width;
  if (!total) return PINO_STR_EMPTY;
  const char* replacement = pino_str_data(repl);
  char inl[PINO_STR_INLINE_CAP];
  PinoStrBuf* buf = total > PINO_STR_INLINE_MAX ? pino_strbuf_alloc((int64_t)total) : NULL;
  char* dst = buf ? buf->data : inl;
  size_t pos = 0;
  while (find_ascii_run(run, data, len, pos, false, &start, &end)) {
    if (start > pos) {
      memcpy(dst, data + pos, start - pos);
      dst += start - pos;
    }
    if (width) {
      memcpy(dst, replacement, width);
      dst += width;
    }
    pos = end;
  }
  if (pos < len) memcpy(dst, data + pos, len - pos);
  if (!buf) return pino_str_make_inline(inl, total);
  if (pino_str_is_ascii(text) && pino_str_is_ascii(repl)) return pino_strbuf_seal_ascii(buf, (int64_t)total);
  return pino_strbuf_seal(buf, (int64_t)total);
}

PinoString pino_regex_replace(const PinoRegex* r, PinoString text, PinoString repl) {
  if (r->prog->ascii_run) return re_ascii_run_replace(r->prog->ascii_run, &text, &repl);
  ReScan scan = re_scan_init(r->prog);
  const char* text_data = pino_str_data(&text);
  int64_t text_byte_len = pino_str_len(&text);
  size_t text_len = (size_t)text_byte_len;
  const char* repl_data = pino_str_data(&repl);
  int64_t repl_len = pino_str_len(&repl);
  bool text_ascii = pino_str_is_ascii(&text);
  bool repl_ascii = pino_str_is_ascii(&repl);
  size_t pos = 0;
  size_t copy_from = 0;
  bool has_prev_end = false;
  size_t prev_match_end = 0;
  bool any_match = false;
  ReOutBuf out;
  out.buf = NULL;
  out.len = 0;
  out.hint_cap = text_byte_len + repl_len + 16;
  out.or_all = 0u;

  while (pos <= text_len) {
    size_t m_start = 0;
    size_t m_end = 0;
    if (!re_scan_find(&scan, text_data, text_len, pos, &m_start, &m_end)) {
      break;
    }
    if (m_start == m_end && has_prev_end && m_start == prev_match_end) {
      if (pos >= text_len) {
        break;
      }
      pos = pino_re_next_rune_pos(text_data, text_len, pos);
      continue;
    }

    if (!any_match) {
      any_match = true;
    }
    re_out_append(&out, text_data + copy_from, (int64_t)(m_start - copy_from), text_ascii);
    re_out_append(&out, repl_data, repl_len, repl_ascii);
    copy_from = m_end;
    has_prev_end = true;
    prev_match_end = m_end;

    if (m_end > m_start) {
      pos = m_end;
    } else {
      if (m_end >= text_len) {
        break;
      }
      pos = pino_re_next_rune_pos(text_data, text_len, m_end);
    }

    if (pino_re_is_anchored_start(r->prog)) {
      break;
    }
  }

  if (!any_match) {
    return pino_str_retain(text);
  }
  re_out_append(&out, text_data + copy_from, (int64_t)(text_len - copy_from), text_ascii);
  if (out.len == 0) {
    if (out.buf != NULL) {
      pino_str_release(pino_strbuf_seal_ascii(out.buf, 0));
    }
    return PINO_STR_EMPTY;
  }
  if (out.buf == NULL) {
    if ((out.or_all & 0x80u) == 0u) {
      return pino_str_make_inline_ascii(out.inl, (size_t)out.len);
    }
    return pino_str_make_inline(out.inl, (size_t)out.len);
  }
  if ((uint64_t)out.len <= PINO_STR_INLINE_MAX) {
    PinoString inl = (out.or_all & 0x80u) == 0u
                         ? pino_str_make_inline_ascii(out.buf->data, (size_t)out.len)
                         : pino_str_make_inline(out.buf->data, (size_t)out.len);
    pino_str_release(pino_strbuf_seal_ascii(out.buf, 0));
    return inl;
  }
  if ((out.or_all & 0x80u) == 0u) {
    return pino_strbuf_seal_ascii(out.buf, out.len);
  }
  return pino_strbuf_seal(out.buf, out.len);
}
