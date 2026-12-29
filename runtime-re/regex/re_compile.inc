/* AST simplification, static analysis, Thompson NFA compiler, and ASCII byte classes. */

/* ------------------------------------------------------------------------- */
/* AST Simplification and Static Analysis                                     */
/* ------------------------------------------------------------------------- */

static int32_t ast_simplify(AstPool* a, int32_t id) {
  AstNode n = a->nodes[id];
  if (n.kind == AST_CONCAT) {
    Int32Vec flat = {NULL, 0, 0};
    for (int32_t i = 0; i < n.val2; i++) {
      int32_t cid = ast_simplify(a, a->children[n.val + i]);
      AstNode cn = a->nodes[cid];
      if (cn.kind == AST_EMPTY) {
        continue;
      }
      if (cn.kind == AST_CONCAT) {
        for (int32_t j = 0; j < cn.val2; j++) {
          iv_push(&flat, a->children[cn.val + j]);
        }
      } else {
        iv_push(&flat, cid);
      }
    }
    int32_t res;
    if (flat.len == 0) {
      AstNode e = {AST_EMPTY, 0, 0, 0, -1, 0u, 0u};
      res = ast_new_node(a, e);
    } else if (flat.len == 1) {
      res = flat.data[0];
    } else {
      int32_t st = ast_alloc_children(a, flat.data, flat.len);
      AstNode cat = {AST_CONCAT, 0, st, (int32_t)flat.len, -1, 0u, 0u};
      res = ast_new_node(a, cat);
    }
    iv_free(&flat);
    return res;
  }
  if (n.kind == AST_ALT) {
    Int32Vec flat = {NULL, 0, 0};
    for (int32_t i = 0; i < n.val2; i++) {
      int32_t bid = ast_simplify(a, a->children[n.val + i]);
      AstNode bn = a->nodes[bid];
      if (bn.kind == AST_ALT) {
        for (int32_t j = 0; j < bn.val2; j++) {
          iv_push(&flat, a->children[bn.val + j]);
        }
      } else {
        iv_push(&flat, bid);
      }
    }
    int32_t res;
    if (flat.len == 1) {
      res = flat.data[0];
    } else {
      int32_t st = ast_alloc_children(a, flat.data, flat.len);
      AstNode alt = {AST_ALT, 0, st, (int32_t)flat.len, -1, 0u, 0u};
      res = ast_new_node(a, alt);
    }
    iv_free(&flat);
    return res;
  }
  if (n.kind == AST_REPEAT) {
    int32_t ch = ast_simplify(a, n.child);
    if (n.val2 == 0) {
      AstNode e = {AST_EMPTY, 0, 0, 0, -1, 0u, 0u};
      return ast_new_node(a, e);
    }
    if (n.val == 1 && n.val2 == 1) {
      return ch;
    }
    AstNode rep = {AST_REPEAT, n.flag, n.val, n.val2, ch, n.est_insts, n.est_classes};
    return ast_new_node(a, rep);
  }
  return id;
}

static bool ast_ascii_atom(const AstPool* a, const AstNode* atom) {
  if (atom->kind == AST_LITERAL) return !atom->flag && (unsigned)atom->val < 128;
  if (atom->kind != AST_CLASS) return false;
  const ReCharClass* cc = &a->classes[atom->val];
  return cc->len && cc->ranges[cc->len - 1].hi < 128;
}

static void fill_ascii_lut(const AstPool* a, const AstNode* atom, uint8_t lut[256]) {
  memset(lut, 0, 256);
  if (atom->kind == AST_LITERAL) {
    lut[atom->val] = 1;
    return;
  }
  const ReCharClass* cc = &a->classes[atom->val];
  for (size_t i = 0; i < cc->len; i++) {
    ReRange r = cc->ranges[i];
    memset(lut + r.lo, 1, (size_t)(r.hi - r.lo + 1));
  }
}

/* Match the entire simplified expression: C+, F C* or F C+. A bare
 * C* can match empty and must keep the normal rune advancement rules. */
static ReAsciiRun* compile_ascii_run(const AstPool* a, int32_t root) {
  const AstNode* rep = &a->nodes[root];
  const AstNode* first = NULL;
  if (rep->kind == AST_CONCAT && rep->val2 == 2) {
    first = &a->nodes[a->children[rep->val]];
    rep = &a->nodes[a->children[rep->val + 1]];
  }
  if (rep->kind != AST_REPEAT || !rep->flag || rep->val2 >= 0 || rep->val > 1) return NULL;
  if (!first && rep->val != 1) return NULL;
  const AstNode* cont = &a->nodes[rep->child];
  if (!ast_ascii_atom(a, cont) || (first && !ast_ascii_atom(a, first))) return NULL;

  ReAsciiRun* run = PINO_ALLOC(pino_cur_alloc, sizeof *run, "re ASCII run");
  run->need_cont = first && rep->val == 1;
  fill_ascii_lut(a, first ? first : cont, run->first_lut);
  fill_ascii_lut(a, cont, run->cont_lut);
  return run;
}

static bool ast_is_anchored_start(const AstPool* a, int32_t id) {
  const AstNode* n = &a->nodes[id];
  switch (n->kind) {
    case AST_ASSERT:
      return n->flag == RE_ASSERT_TEXT_START;
    case AST_CONCAT:
      return n->val2 > 0 && ast_is_anchored_start(a, a->children[n->val]);
    case AST_ALT:
      if (n->val2 <= 0) {
        return false;
      }
      for (int32_t i = 0; i < n->val2; i++) {
        if (!ast_is_anchored_start(a, a->children[n->val + i])) {
          return false;
        }
      }
      return true;
    case AST_REPEAT:
      return n->val > 0 && ast_is_anchored_start(a, n->child);
    default:
      return false;
  }
}

static bool ast_can_match_empty(const AstPool* a, int32_t id) {
  const AstNode* n = &a->nodes[id];
  switch (n->kind) {
    case AST_EMPTY:
    case AST_ASSERT:
      return true;
    case AST_LITERAL:
    case AST_ANY:
    case AST_CLASS:
      return false;
    case AST_CONCAT:
      for (int32_t i = 0; i < n->val2; i++) {
        if (!ast_can_match_empty(a, a->children[n->val + i])) {
          return false;
        }
      }
      return true;
    case AST_ALT:
      for (int32_t i = 0; i < n->val2; i++) {
        if (ast_can_match_empty(a, a->children[n->val + i])) {
          return true;
        }
      }
      return false;
    case AST_REPEAT:
      return n->val == 0 || ast_can_match_empty(a, n->child);
    default:
      return true;
  }
}

static bool ast_is_single_rune(const AstPool* a, int32_t id) {
  uint8_t k = a->nodes[id].kind;
  return k == AST_LITERAL || k == AST_ANY || k == AST_CLASS;
}

static ReCharClass ast_single_to_cc(const AstPool* a, int32_t id) {
  const AstNode* n = &a->nodes[id];
  RangeVec rv = {NULL, 0, 0};
  if (n->kind == AST_LITERAL) {
    if (n->flag) {
      rv_add_folded_range(&rv, n->val, n->val);
    } else {
      rv_push(&rv, n->val, n->val);
    }
  } else if (n->kind == AST_ANY) {
    if (n->flag) {
      rv_push(&rv, 0, PINO_RE_MAX_RUNE);
    } else {
      rv_push(&rv, 0, '\n' - 1);
      rv_push(&rv, '\n' + 1, PINO_RE_MAX_RUNE);
    }
  } else if (n->kind == AST_CLASS) {
    const ReCharClass* src = &a->classes[n->val];
    for (size_t i = 0; i < src->len; i++) {
      rv_push(&rv, src->ranges[i].lo, src->ranges[i].hi);
    }
  }
  ReCharClass cc = cc_build(&rv, false);
  rv_free(&rv);
  return cc;
}

static bool ast_try_first_cc(const AstPool* a, int32_t id, ReCharClass* out);

static bool ast_try_suffix_first_cc(const AstPool* a, const int32_t* items, int32_t start, int32_t count,
                                    ReCharClass* out) {
  RangeVec rv = {NULL, 0, 0};
  for (int32_t i = start; i < count; i++) {
    ReCharClass fc;
    if (!ast_try_first_cc(a, items[i], &fc)) {
      rv_free(&rv);
      return false;
    }
    for (size_t j = 0; j < fc.len; j++) {
      rv_push(&rv, fc.ranges[j].lo, fc.ranges[j].hi);
    }
    cc_free(&fc);
    if (!ast_can_match_empty(a, items[i])) {
      break;
    }
  }
  if (rv.len == 0) {
    rv_free(&rv);
    return false;
  }
  *out = cc_build(&rv, false);
  rv_free(&rv);
  return true;
}

static bool ast_try_first_cc(const AstPool* a, int32_t id, ReCharClass* out) {
  const AstNode* n = &a->nodes[id];
  if (ast_is_single_rune(a, id)) {
    *out = ast_single_to_cc(a, id);
    return true;
  }
  if (n->kind == AST_CONCAT) {
    return ast_try_suffix_first_cc(a, a->children + n->val, 0, n->val2, out);
  }
  if (n->kind == AST_REPEAT) {
    return ast_try_first_cc(a, n->child, out);
  }
  if (n->kind == AST_ALT) {
    RangeVec rv = {NULL, 0, 0};
    for (int32_t i = 0; i < n->val2; i++) {
      ReCharClass fc;
      if (!ast_try_first_cc(a, a->children[n->val + i], &fc)) {
        rv_free(&rv);
        return false;
      }
      for (size_t j = 0; j < fc.len; j++) {
        rv_push(&rv, fc.ranges[j].lo, fc.ranges[j].hi);
      }
      cc_free(&fc);
    }
    *out = cc_build(&rv, false);
    rv_free(&rv);
    return true;
  }
  return false;
}

static bool ast_is_unambiguous_greedy(const AstPool* a, int32_t id) {
  const AstNode* n = &a->nodes[id];
  switch (n->kind) {
    case AST_EMPTY:
    case AST_LITERAL:
    case AST_ANY:
    case AST_CLASS:
      return true;
    case AST_ASSERT:
      return false;
    case AST_REPEAT:
      return n->flag != 0 && ast_is_single_rune(a, n->child);
    case AST_CONCAT: {
      const int32_t* items = a->children + n->val;
      for (int32_t i = 0; i < n->val2; i++) {
        int32_t item_id = items[i];
        const AstNode* it = &a->nodes[item_id];
        bool is_last = (i == n->val2 - 1);
        if (ast_is_single_rune(a, item_id)) {
          continue;
        }
        if (it->kind == AST_REPEAT) {
          if (!it->flag) {
            return false;
          }
          if (it->val == it->val2 && ast_is_unambiguous_greedy(a, it->child)) {
            continue;
          }
          if (is_last) {
            if (ast_is_single_rune(a, it->child)) {
              continue;
            }
            if (it->val == 0 && it->val2 == 1 && !ast_can_match_empty(a, it->child) &&
                ast_is_unambiguous_greedy(a, it->child)) {
              continue;
            }
            return false;
          }
          if (!ast_is_single_rune(a, it->child)) {
            return false;
          }
          ReCharClass rep_cc = ast_single_to_cc(a, it->child);
          ReCharClass next_cc;
          bool ok = ast_try_suffix_first_cc(a, items, i + 1, n->val2, &next_cc);
          bool hit = ok && cc_intersects(&rep_cc, &next_cc);
          cc_free(&rep_cc);
          if (ok) {
            cc_free(&next_cc);
          }
          if (!ok || hit) {
            return false;
          }
          continue;
        }
        if (is_last && ast_is_unambiguous_greedy(a, item_id)) {
          continue;
        }
        return false;
      }
      return true;
    }
    case AST_ALT: {
      if (n->val2 <= 0) {
        return false;
      }
      ReCharClass* firsts = (ReCharClass*)PINO_ALLOC(pino_cur_alloc, (size_t)n->val2 * sizeof(ReCharClass), "re firsts");
      int32_t filled = 0;
      bool ok = true;
      for (int32_t i = 0; i < n->val2; i++) {
        int32_t bid = a->children[n->val + i];
        if (ast_can_match_empty(a, bid) || !ast_is_unambiguous_greedy(a, bid)) {
          ok = false;
          break;
        }
        if (!ast_try_first_cc(a, bid, &firsts[filled])) {
          ok = false;
          break;
        }
        for (int32_t j = 0; j < filled; j++) {
          if (cc_intersects(&firsts[j], &firsts[filled])) {
            ok = false;
            break;
          }
        }
        filled++;
        if (!ok) {
          break;
        }
      }
      for (int32_t i = 0; i < filled; i++) {
        cc_free(&firsts[i]);
      }
      pino_dealloc(pino_cur_alloc, firsts, (size_t)n->val2 * sizeof(ReCharClass));
      return ok;
    }
    default:
      return false;
  }
}

static void extract_literal_prefix(const AstPool* a, int32_t root, PinoReProg* prog) {
  const AstNode* n = &a->nodes[root];
  if (n->kind == AST_LITERAL && !n->flag) {
    char buf[4];
    int nb = pino_utf8_encode(n->val, buf);
    prog->literal_prefix = (char*)PINO_ALLOC(pino_cur_alloc, (size_t)nb, "re prefix");
    memcpy(prog->literal_prefix, buf, (size_t)nb);
    prog->literal_prefix_len = (size_t)nb;
    prog->is_exact_literal = true;
    return;
  }
  if (n->kind != AST_CONCAT) {
    return;
  }
  size_t lit_count = 0;
  size_t total_bytes = 0;
  for (int32_t i = 0; i < n->val2; i++) {
    const AstNode* it = &a->nodes[a->children[n->val + i]];
    if (it->kind == AST_LITERAL && !it->flag) {
      char buf[4];
      total_bytes += (size_t)pino_utf8_encode(it->val, buf);
      lit_count++;
    } else {
      break;
    }
  }
  if (total_bytes == 0) {
    return;
  }
  prog->literal_prefix = (char*)PINO_ALLOC(pino_cur_alloc, total_bytes, "re prefix");
  size_t off = 0;
  for (size_t i = 0; i < lit_count; i++) {
    const AstNode* it = &a->nodes[a->children[n->val + (int32_t)i]];
    off += (size_t)pino_utf8_encode(it->val, prog->literal_prefix + off);
  }
  prog->literal_prefix_len = total_bytes;
  prog->is_exact_literal = (lit_count == (size_t)n->val2);
}

/* ------------------------------------------------------------------------- */
/* Thompson NFA Compiler                                                      */
/* ------------------------------------------------------------------------- */

static int32_t prog_emit(PinoReProg* prog, ReInst inst) {
  if (prog->inst_len >= (size_t)PINO_RE_MAX_INSTS) {
    pino_panic_cstr_at("Regex program exceeds size limit.", PINO_HERE);
  }
  if (prog->inst_len == prog->inst_cap) {
    size_t old_cap = prog->inst_cap;
    size_t new_cap = old_cap == 0 ? 32 : old_cap * 2;
    if (old_cap == 0) {
      prog->insts = (ReInst*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(ReInst), "re insts");
    } else {
      prog->insts = (ReInst*)PINO_REALLOC(pino_cur_alloc, prog->insts, old_cap * sizeof(ReInst),
                                          new_cap * sizeof(ReInst), "re insts");
    }
    prog->inst_cap = new_cap;
  }
  int32_t pc = (int32_t)prog->inst_len;
  prog->insts[prog->inst_len++] = inst;
  return pc;
}

static int32_t prog_add_class_copy(PinoReProg* prog, const ReCharClass* src) {
  if (prog->class_len >= (size_t)PINO_RE_MAX_CLASSES) {
    pino_panic_cstr_at("Regex program exceeds class limit.", PINO_HERE);
  }
  if (prog->class_len == prog->class_cap) {
    size_t old_cap = prog->class_cap;
    size_t new_cap = old_cap == 0 ? 8 : old_cap * 2;
    if (old_cap == 0) {
      prog->classes = (ReCharClass*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(ReCharClass), "re classes");
    } else {
      prog->classes = (ReCharClass*)PINO_REALLOC(pino_cur_alloc, prog->classes, old_cap * sizeof(ReCharClass),
                                                 new_cap * sizeof(ReCharClass), "re classes");
    }
    prog->class_cap = new_cap;
  }
  ReCharClass copy = *src;
  if (src->len > 0) {
    copy.ranges = (ReRange*)PINO_ALLOC(pino_cur_alloc, src->len * sizeof(ReRange), "re cc copy");
    memcpy(copy.ranges, src->ranges, src->len * sizeof(ReRange));
  } else {
    copy.ranges = NULL;
  }
  int32_t id = (int32_t)prog->class_len;
  prog->classes[prog->class_len++] = copy;
  return id;
}

static void compile_node(const AstPool* a, int32_t id, PinoReProg* prog) {
  const AstNode* n = &a->nodes[id];
  switch (n->kind) {
    case AST_EMPTY:
      break;
    case AST_LITERAL: {
      ReInst ins = {n->flag ? (uint8_t)INST_RUNE_FOLD : (uint8_t)INST_RUNE, n->val, 0};
      prog_emit(prog, ins);
      break;
    }
    case AST_ANY: {
      ReInst ins = {n->flag ? (uint8_t)INST_ANY_NL : (uint8_t)INST_ANY, 0, 0};
      prog_emit(prog, ins);
      break;
    }
    case AST_CLASS: {
      int32_t cid = prog_add_class_copy(prog, &a->classes[n->val]);
      ReInst ins = {(uint8_t)INST_CLASS, cid, 0};
      prog_emit(prog, ins);
      break;
    }
    case AST_ASSERT: {
      prog->has_asserts = true;
      ReInst ins = {(uint8_t)INST_ASSERT, (int32_t)n->flag, 0};
      prog_emit(prog, ins);
      break;
    }
    case AST_CONCAT:
      for (int32_t i = 0; i < n->val2; i++) {
        compile_node(a, a->children[n->val + i], prog);
      }
      break;
    case AST_ALT: {
      int32_t count = n->val2;
      int32_t* fixups = (int32_t*)PINO_ALLOC(pino_cur_alloc, (size_t)(count - 1) * sizeof(int32_t), "re fixups");
      for (int32_t i = 0; i < count - 1; i++) {
        int32_t split_pc = prog_emit(prog, (ReInst){(uint8_t)INST_SPLIT, 0, 0});
        prog->insts[split_pc].arg = split_pc + 1;
        compile_node(a, a->children[n->val + i], prog);
        fixups[i] = prog_emit(prog, (ReInst){(uint8_t)INST_JUMP, 0, 0});
        prog->insts[split_pc].out2 = (int32_t)prog->inst_len;
      }
      compile_node(a, a->children[n->val + count - 1], prog);
      int32_t end_pc = (int32_t)prog->inst_len;
      for (int32_t i = 0; i < count - 1; i++) {
        prog->insts[fixups[i]].arg = end_pc;
      }
      pino_dealloc(pino_cur_alloc, fixups, (size_t)(count - 1) * sizeof(int32_t));
      break;
    }
    case AST_REPEAT: {
      bool greedy = n->flag != 0;
      for (int32_t i = 0; i < n->val; i++) {
        compile_node(a, n->child, prog);
      }
      if (n->val2 < 0) {
        int32_t split_pc = prog_emit(prog, (ReInst){(uint8_t)INST_SPLIT, 0, 0});
        int32_t body_pc = (int32_t)prog->inst_len;
        compile_node(a, n->child, prog);
        prog_emit(prog, (ReInst){(uint8_t)INST_JUMP, split_pc, 0});
        int32_t end_pc = (int32_t)prog->inst_len;
        prog->insts[split_pc].arg = greedy ? body_pc : end_pc;
        prog->insts[split_pc].out2 = greedy ? end_pc : body_pc;
      } else {
        int32_t opt = n->val2 - n->val;
        for (int32_t i = 0; i < opt; i++) {
          int32_t split_pc = prog_emit(prog, (ReInst){(uint8_t)INST_SPLIT, 0, 0});
          int32_t body_pc = (int32_t)prog->inst_len;
          compile_node(a, n->child, prog);
          int32_t end_pc = (int32_t)prog->inst_len;
          prog->insts[split_pc].arg = greedy ? body_pc : end_pc;
          prog->insts[split_pc].out2 = greedy ? end_pc : body_pc;
        }
      }
      break;
    }
  }
}

static void refine_ascii_classes(uint8_t cls[128], int32_t* num_classes, uint64_t mask_lo, uint64_t mask_hi) {
  if ((mask_lo == 0 && mask_hi == 0) || (mask_lo == UINT64_MAX && mask_hi == UINT64_MAX)) {
    return;
  }
  uint8_t flags[128];
  memset(flags, 0, sizeof(flags));
  for (int b = 0; b < 128; b++) {
    bool m = b < 64 ? (((mask_lo >> (unsigned)b) & 1ULL) != 0) : (((mask_hi >> (unsigned)(b - 64)) & 1ULL) != 0);
    flags[cls[b]] |= m ? 1u : 2u;
  }
  int32_t split_map[128];
  int32_t cur_n = *num_classes;
  for (int32_t c = 0; c < cur_n; c++) {
    if (flags[c] == 3u) {
      split_map[c] = (*num_classes)++;
    } else {
      split_map[c] = -1;
    }
  }
  for (int b = 0; b < 128; b++) {
    int32_t nc = split_map[cls[b]];
    if (nc >= 0) {
      bool m = b < 64 ? (((mask_lo >> (unsigned)b) & 1ULL) != 0) : (((mask_hi >> (unsigned)(b - 64)) & 1ULL) != 0);
      if (m) {
        cls[b] = (uint8_t)nc;
      }
    }
  }
}

static void compute_ascii_byte_classes(PinoReProg* prog) {
  memset(prog->ascii_byte_class, 0, 128);
  int32_t num_classes = 1;
  for (size_t i = 0; i < prog->inst_len; i++) {
    const ReInst* ins = &prog->insts[i];
    if (ins->op == INST_RUNE && ins->arg >= 0 && ins->arg < 128) {
      if (ins->arg < 64) {
        refine_ascii_classes(prog->ascii_byte_class, &num_classes, 1ULL << (unsigned)ins->arg, 0);
      } else {
        refine_ascii_classes(prog->ascii_byte_class, &num_classes, 0, 1ULL << (unsigned)(ins->arg - 64));
      }
    } else if (ins->op == INST_RUNE_FOLD && ins->arg >= 0 && ins->arg < 128) {
      uint64_t lo = 0, hi = 0;
      if (ins->arg < 64) {
        lo |= 1ULL << (unsigned)ins->arg;
      } else {
        hi |= 1ULL << (unsigned)(ins->arg - 64);
      }
      if (ins->arg >= 'a' && ins->arg <= 'z') {
        hi |= 1ULL << (unsigned)(ins->arg - 32 - 64);
      }
      refine_ascii_classes(prog->ascii_byte_class, &num_classes, lo, hi);
    } else if (ins->op == INST_ANY) {
      refine_ascii_classes(prog->ascii_byte_class, &num_classes, 1ULL << (unsigned)'\n', 0);
    } else if (ins->op == INST_CLASS) {
      const ReCharClass* cc = &prog->classes[ins->arg];
      refine_ascii_classes(prog->ascii_byte_class, &num_classes, cc->ascii_lo, cc->ascii_hi);
    }
  }
  prog->num_ascii_classes = num_classes;
  for (int32_t c = 0; c < num_classes; c++) {
    prog->ascii_class_rep[c] = -1;
  }
  for (int b = 0; b < 128; b++) {
    uint8_t c = prog->ascii_byte_class[b];
    if (prog->ascii_class_rep[c] < 0) {
      prog->ascii_class_rep[c] = b;
    }
  }
}
