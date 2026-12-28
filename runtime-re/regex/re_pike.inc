/* Pike VM leftmost-first matcher and literal substring fast path. */

/* ------------------------------------------------------------------------- */
/* Pike VM (Russ Cox 2009) — guaranteed O(M * N), exact leftmost-first       */
/* ------------------------------------------------------------------------- */

typedef struct PikeThread {
  int32_t pc;
  size_t start_pos;
} PikeThread;

static inline bool check_assert(uint32_t kind, size_t byte_pos, size_t text_len, int32_t prev_rune, int32_t cur_rune) {
  switch (kind) {
    case RE_ASSERT_TEXT_START:
      return byte_pos == 0;
    case RE_ASSERT_TEXT_END:
      return byte_pos == text_len;
    case RE_ASSERT_LINE_START:
      return byte_pos == 0 || prev_rune == '\n';
    case RE_ASSERT_LINE_END:
      return byte_pos == text_len || cur_rune == '\n';
    case RE_ASSERT_WORD_BOUNDARY:
      return re_is_ascii_word(prev_rune) != re_is_ascii_word(cur_rune);
    case RE_ASSERT_NOT_WORD_BOUNDARY:
      return re_is_ascii_word(prev_rune) == re_is_ascii_word(cur_rune);
    default:
      return false;
  }
}

static inline bool inst_matches_rune(const PinoReProg* prog, const ReInst* ins, int32_t rune) {
  switch (ins->op) {
    case INST_RUNE:
      return rune == ins->arg;
    case INST_RUNE_FOLD:
      return pino_casefold_canonical(rune) == ins->arg;
    case INST_ANY:
      return rune != '\n';
    case INST_ANY_NL:
      return true;
    case INST_CLASS:
      return cc_matches(&prog->classes[ins->arg], rune);
    default:
      return false;
  }
}

static void pike_add_thread(const PinoReProg* prog, PikeThread* list, size_t* count, uint32_t* visited,
                            int32_t* stack, uint32_t gen, int32_t start_pc, size_t start_pos, size_t byte_pos,
                            size_t text_len, int32_t prev_rune, int32_t cur_rune) {
  size_t sp = 0;
  stack[sp++] = start_pc;
  while (sp > 0) {
    int32_t pc = stack[--sp];
    if (visited[pc] == gen) {
      continue;
    }
    visited[pc] = gen;
    const ReInst* ins = &prog->insts[pc];
    if (ins->op == INST_JUMP) {
      stack[sp++] = ins->arg;
    } else if (ins->op == INST_SPLIT) {
      stack[sp++] = ins->out2;
      stack[sp++] = ins->arg;
    } else if (ins->op == INST_ASSERT) {
      if (check_assert((uint32_t)ins->arg, byte_pos, text_len, prev_rune, cur_rune)) {
        stack[sp++] = pc + 1;
      }
    } else {
      list[*count].pc = pc;
      list[*count].start_pos = start_pos;
      (*count)++;
    }
  }
}

static inline int32_t re_decode_rune(const char* text, size_t text_len, size_t pos, int* width_out) {
  if (pos >= text_len) {
    *width_out = 0;
    return -1;
  }
  unsigned char b = (unsigned char)text[pos];
  if (b < 0x80u) {
    *width_out = 1;
    return (int32_t)b;
  }
  return pino_utf8_decode(text + pos, text + text_len, width_out);
}

static bool run_pike_vm(const PinoReProg* prog, const char* text, size_t text_len, size_t from_pos, bool anchored,
                        size_t* start_out, size_t* end_out) {
  size_t ninst = prog->inst_len;
  bool small = prog->inst_len <= RE_STACK_INST;
  PikeThread local_clist[RE_STACK_INST];
  PikeThread* clist = small ? local_clist :
      PINO_ALLOC(pino_cur_alloc, ninst * sizeof(PikeThread), "re clist");
  PikeThread local_nlist[RE_STACK_INST];
  PikeThread* nlist = small ? local_nlist :
      PINO_ALLOC(pino_cur_alloc, ninst * sizeof(PikeThread), "re nlist");
  uint32_t local_visited[RE_STACK_INST];
  uint32_t* visited = small ? local_visited :
      PINO_ALLOC(pino_cur_alloc, ninst * sizeof(uint32_t), "re visited");
  int32_t local_stack[RE_STACK_INST];
  int32_t* stack = small ? local_stack :
      PINO_ALLOC(pino_cur_alloc, ninst * sizeof(int32_t), "re stack");
  memset(visited, 0, ninst * sizeof(uint32_t));

  size_t ccount = 0;
  uint32_t gen = 0;
  bool matched = false;
  size_t best_start = 0;
  size_t best_end = 0;

  bool has_asserts = prog->has_asserts;
  size_t byte_pos = from_pos;
  int32_t prev_rune = has_asserts ? re_decode_before(text, byte_pos) : -1;
  int width = 0;
  int32_t cur_rune = re_decode_rune(text, text_len, byte_pos, &width);

  for (;;) {
    if (!matched && (!anchored || byte_pos == from_pos)) {
      gen++;
      if (gen == 0) {
        memset(visited, 0, ninst * sizeof(uint32_t));
        gen = 1;
      }
      for (size_t i = 0; i < ccount; i++) {
        visited[clist[i].pc] = gen;
      }
      pike_add_thread(prog, clist, &ccount, visited, stack, gen, 0, byte_pos, byte_pos, text_len, prev_rune, cur_rune);
    }

    if (ccount == 0 && (matched || anchored || byte_pos >= text_len)) {
      break;
    }

    size_t next_byte_pos = byte_pos + (size_t)width;
    int next_width = 0;
    int32_t next_rune = has_asserts ? re_decode_rune(text, text_len, next_byte_pos, &next_width) : -1;

    gen++;
    if (gen == 0) {
      memset(visited, 0, ninst * sizeof(uint32_t));
      gen = 1;
    }
    size_t ncount = 0;

    for (size_t i = 0; i < ccount; i++) {
      PikeThread t = clist[i];
      const ReInst* ins = &prog->insts[t.pc];
      if (ins->op == INST_MATCH) {
        matched = true;
        best_start = t.start_pos;
        best_end = byte_pos;
        break;
      }
      if (cur_rune < 0) {
        continue;
      }
      if (inst_matches_rune(prog, ins, cur_rune)) {
        pike_add_thread(prog, nlist, &ncount, visited, stack, gen, t.pc + 1, t.start_pos, next_byte_pos, text_len,
                        cur_rune, next_rune);
      }
    }

    PikeThread* tmp = clist;
    clist = nlist;
    nlist = tmp;
    ccount = ncount;

    if (byte_pos >= text_len) {
      break;
    }
    if (ccount == 0 && (matched || anchored)) {
      break;
    }
    prev_rune = cur_rune;
    byte_pos = next_byte_pos;
    if (has_asserts) {
      cur_rune = next_rune;
      width = next_width;
    } else {
      cur_rune = re_decode_rune(text, text_len, byte_pos, &width);
    }
  }

  if (!small) {
    pino_dealloc(pino_cur_alloc, stack, ninst * sizeof(int32_t));
    pino_dealloc(pino_cur_alloc, visited, ninst * sizeof(uint32_t));
    pino_dealloc(pino_cur_alloc, nlist, ninst * sizeof(PikeThread));
    pino_dealloc(pino_cur_alloc, clist, ninst * sizeof(PikeThread));
  }

  if (matched) {
    if (start_out != NULL) {
      *start_out = best_start;
    }
    if (end_out != NULL) {
      *end_out = best_end;
    }
    return true;
  }
  return false;
}

/* ------------------------------------------------------------------------- */
/* Literal substring search (memchr + memcmp)                                 */
/* ------------------------------------------------------------------------- */

static bool find_literal_bytes(const char* text, size_t text_len, size_t from_pos,
                               const char* needle, size_t needle_len, size_t* pos_out) {
  if (needle_len == 0) {
    *pos_out = from_pos;
    return true;
  }
  if (from_pos > text_len || needle_len > text_len - from_pos) {
    return false;
  }
  unsigned char first = (unsigned char)needle[0];
  const char* p = text + from_pos;
  const char* end = text + text_len - needle_len + 1;
  while (p < end) {
    const char* hit = (const char*)memchr(p, (int)first, (size_t)(end - p));
    if (hit == NULL) {
      return false;
    }
    if (needle_len == 1 || memcmp(hit + 1, needle + 1, needle_len - 1) == 0) {
      *pos_out = (size_t)(hit - text);
      return true;
    }
    p = hit + 1;
  }
  return false;
}
