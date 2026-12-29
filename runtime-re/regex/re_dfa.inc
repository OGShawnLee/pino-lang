/* ASCII byte-class lazy DFA, search prefilters, and inner-start scanning. */

/* ------------------------------------------------------------------------- */
/* ASCII Byte-Class Lazy DFA                                                  */
/* ------------------------------------------------------------------------- */

static uint32_t hash_pcs(const int32_t* pcs, int32_t count) {
  uint32_t h = 2166136261u;
  for (int32_t i = 0; i < count; i++) {
    h ^= (uint32_t)pcs[i];
    h *= 16777619u;
  }
  return h;
}

static int int32_cmp(const void* a, const void* b) {
  int32_t x = *(const int32_t*)a;
  int32_t y = *(const int32_t*)b;
  return (x > y) - (x < y);
}

static int32_t dfa_epsilon_closure(const PinoReProg* prog, const int32_t* seeds, int32_t seed_count,
                                   int32_t* out_pcs, bool* is_match_out) {
  size_t ninst = prog->inst_len;
  bool small = prog->inst_len <= RE_STACK_INST;
  uint8_t local_seen[RE_STACK_INST];
  uint8_t* seen = small ? local_seen :
      PINO_ALLOC(pino_cur_alloc, ninst, "re dfa seen");
  int32_t local_stack[RE_STACK_INST];
  int32_t* stack = small ? local_stack :
      PINO_ALLOC(pino_cur_alloc, ninst * sizeof(int32_t), "re dfa stack");
  memset(seen, 0, ninst);

  int32_t sp = 0;
  for (int32_t i = 0; i < seed_count; i++) {
    stack[sp++] = seeds[i];
  }
  int32_t count = 0;
  bool is_match = false;
  while (sp > 0) {
    int32_t pc = stack[--sp];
    if (seen[pc]) {
      continue;
    }
    seen[pc] = 1u;
    const ReInst* ins = &prog->insts[pc];
    if (ins->op == INST_JUMP) {
      stack[sp++] = ins->arg;
    } else if (ins->op == INST_SPLIT) {
      stack[sp++] = ins->out2;
      stack[sp++] = ins->arg;
    } else if (ins->op == INST_MATCH) {
      is_match = true;
    } else {
      out_pcs[count++] = pc;
    }
  }
  if (!small) {
    pino_dealloc(pino_cur_alloc, stack, ninst * sizeof(int32_t));
    pino_dealloc(pino_cur_alloc, seen, ninst);
  }

  if (count > 1) {
    if (count <= 32) {
      for (int32_t i = 1; i < count; i++) {
        int32_t key = out_pcs[i];
        int32_t j = i - 1;
        while (j >= 0 && out_pcs[j] > key) {
          out_pcs[j + 1] = out_pcs[j];
          j--;
        }
        out_pcs[j + 1] = key;
      }
    } else {
      qsort(out_pcs, (size_t)count, sizeof(int32_t), int32_cmp);
    }
  }
  *is_match_out = is_match;
  return count;
}

static void dfa_rehash(ReDfa* dfa, uint32_t new_cap) {
  int32_t* new_slots = (int32_t*)PINO_ALLOC(pino_cur_alloc, (size_t)new_cap * sizeof(int32_t), "re dfa hash");
  for (uint32_t i = 0; i < new_cap; i++) {
    new_slots[i] = -1;
  }
  uint32_t mask = new_cap - 1u;
  for (int32_t sid = 0; sid < dfa->state_count; sid++) {
    uint32_t slot = dfa->states[sid].hash & mask;
    while (new_slots[slot] >= 0) {
      slot = (slot + 1u) & mask;
    }
    new_slots[slot] = sid;
  }
  pino_dealloc(pino_cur_alloc, dfa->hash_slots, (size_t)dfa->hash_cap * sizeof(int32_t));
  dfa->hash_slots = new_slots;
  dfa->hash_cap = new_cap;
}

static int32_t dfa_get_or_add_state(ReDfa* dfa, const int32_t* sorted_pcs, int32_t count, bool is_match) {
  uint32_t h = hash_pcs(sorted_pcs, count);
  uint32_t mask = dfa->hash_cap - 1u;
  uint32_t slot = h & mask;
  while (dfa->hash_slots[slot] >= 0) {
    int32_t sid = dfa->hash_slots[slot];
    const ReDfaState* st = &dfa->states[sid];
    if (st->hash == h && st->nfa_count == count &&
        (count == 0 || memcmp(dfa->pc_slab + st->pc_off, sorted_pcs, (size_t)count * sizeof(int32_t)) == 0) &&
        (dfa->is_match[sid] != 0) == is_match) {
      return sid;
    }
    slot = (slot + 1u) & mask;
  }

  if (dfa->state_count >= PINO_DFA_MAX_STATES) {
    return -1;
  }
  if ((uint32_t)(dfa->state_count + 1) * 2u > dfa->hash_cap) {
    dfa_rehash(dfa, dfa->hash_cap * 2u);
    mask = dfa->hash_cap - 1u;
    slot = h & mask;
    while (dfa->hash_slots[slot] >= 0) {
      slot = (slot + 1u) & mask;
    }
  }
  if (dfa->state_count == dfa->state_cap) {
    int32_t old_cap = dfa->state_cap;
    int32_t new_cap = old_cap * 2;
    if (new_cap > PINO_DFA_MAX_STATES) {
      new_cap = PINO_DFA_MAX_STATES;
    }
    dfa->states = (ReDfaState*)PINO_REALLOC(pino_cur_alloc, dfa->states, (size_t)old_cap * sizeof(ReDfaState),
                                            (size_t)new_cap * sizeof(ReDfaState), "re dfa states");
    dfa->is_match = (uint8_t*)PINO_REALLOC(pino_cur_alloc, dfa->is_match, (size_t)old_cap, (size_t)new_cap,
                                           "re dfa match");
    size_t old_t = (size_t)old_cap * (size_t)dfa->num_classes;
    size_t new_t = (size_t)new_cap * (size_t)dfa->num_classes;
    dfa->trans = (int32_t*)PINO_REALLOC(pino_cur_alloc, dfa->trans, old_t * sizeof(int32_t),
                                        new_t * sizeof(int32_t), "re dfa trans");
    for (size_t i = old_t; i < new_t; i++) {
      dfa->trans[i] = PINO_DFA_UNKNOWN;
    }
    dfa->state_cap = new_cap;
  }

  int32_t id = dfa->state_count++;
  int32_t pc_off = (int32_t)dfa->pc_len;
  if (count > 0) {
    size_t need = dfa->pc_len + (size_t)count;
    if (need > dfa->pc_cap) {
      size_t old_cap = dfa->pc_cap;
      size_t new_cap = old_cap < 128u ? 128u : old_cap;
      while (new_cap < need) {
        new_cap *= 2u;
      }
      if (old_cap == 0u) {
        dfa->pc_slab = (int32_t*)PINO_ALLOC(pino_cur_alloc, new_cap * sizeof(int32_t), "re dfa pc slab");
      } else {
        dfa->pc_slab = (int32_t*)PINO_REALLOC(pino_cur_alloc, dfa->pc_slab, old_cap * sizeof(int32_t),
                                              new_cap * sizeof(int32_t), "re dfa pc slab");
      }
      dfa->pc_cap = new_cap;
    }
    memcpy(dfa->pc_slab + pc_off, sorted_pcs, (size_t)count * sizeof(int32_t));
    dfa->pc_len = need;
  }
  dfa->states[id].pc_off = pc_off;
  dfa->states[id].nfa_count = count;
  dfa->states[id].hash = h;
  dfa->is_match[id] = is_match ? 1u : 0u;
  dfa->hash_slots[slot] = id;
  return id;
}

static ReDfa* dfa_create(const PinoReProg* prog, bool anchored) {
  ReDfa* dfa = (ReDfa*)PINO_ALLOC(pino_cur_alloc, sizeof(ReDfa), "re dfa");
#ifdef PINO_THREADS
  dfa->owner = pino_thread_state();
#endif
  dfa->anchored = anchored;
  dfa->num_classes = prog->num_ascii_classes;
  dfa->state_count = 0;
  dfa->state_cap = 32;
  dfa->states = (ReDfaState*)PINO_ALLOC(pino_cur_alloc, (size_t)dfa->state_cap * sizeof(ReDfaState), "re dfa states");
  dfa->is_match = (uint8_t*)PINO_ALLOC(pino_cur_alloc, (size_t)dfa->state_cap, "re dfa match");
  size_t tlen = (size_t)dfa->state_cap * (size_t)dfa->num_classes;
  dfa->trans = (int32_t*)PINO_ALLOC(pino_cur_alloc, tlen * sizeof(int32_t), "re dfa trans");
  dfa->pc_slab = NULL;
  dfa->pc_len = 0u;
  dfa->pc_cap = 0u;
  dfa->hash_cap = PINO_DFA_HASH_INIT_CAP;
  dfa->hash_slots = (int32_t*)PINO_ALLOC(pino_cur_alloc, (size_t)dfa->hash_cap * sizeof(int32_t), "re dfa hash");
  for (size_t i = 0; i < tlen; i++) {
    dfa->trans[i] = PINO_DFA_UNKNOWN;
  }
  for (uint32_t i = 0; i < dfa->hash_cap; i++) {
    dfa->hash_slots[i] = -1;
  }

  int32_t seed = 0;
  bool small = prog->inst_len <= RE_STACK_INST;
  int32_t local_pcs[RE_STACK_INST];
  int32_t* pcs = small ? local_pcs :
      PINO_ALLOC(pino_cur_alloc, prog->inst_len * sizeof(int32_t), "re dfa init pcs");
  bool is_match = false;
  int32_t n = dfa_epsilon_closure(prog, &seed, 1, pcs, &is_match);
  (void)dfa_get_or_add_state(dfa, pcs, n, is_match);
  if (!small) pino_dealloc(pino_cur_alloc, pcs, prog->inst_len * sizeof(int32_t));
  return dfa;
}

static void dfa_free(ReDfa* dfa) {
  if (dfa == NULL) {
    return;
  }
  if (dfa->hash_slots != NULL) {
    pino_dealloc(pino_cur_alloc, dfa->hash_slots, (size_t)dfa->hash_cap * sizeof(int32_t));
  }
  if (dfa->pc_slab != NULL) {
    pino_dealloc(pino_cur_alloc, dfa->pc_slab, dfa->pc_cap * sizeof(int32_t));
  }
  pino_dealloc(pino_cur_alloc, dfa->states, (size_t)dfa->state_cap * sizeof(ReDfaState));
  pino_dealloc(pino_cur_alloc, dfa->is_match, (size_t)dfa->state_cap);
  pino_dealloc(pino_cur_alloc, dfa->trans, (size_t)dfa->state_cap * (size_t)dfa->num_classes * sizeof(int32_t));
  pino_dealloc(pino_cur_alloc, dfa, sizeof(ReDfa));
}

static int32_t dfa_compute_trans(const PinoReProg* prog, ReDfa* dfa, int32_t state_id, int32_t byte_cls) {
  if (dfa->state_count >= PINO_DFA_MAX_STATES) {
    return PINO_DFA_UNKNOWN;
  }
  const ReDfaState* st = &dfa->states[state_id];
  const int32_t* st_pcs = st->nfa_count > 0 ? (dfa->pc_slab + st->pc_off) : NULL;
  int32_t rep = prog->ascii_class_rep[byte_cls];
  int32_t rep_fold = (rep >= 'A' && rep <= 'Z') ? (rep + 32) : rep;

  size_t max_seeds = (size_t)st->nfa_count + 1;
  bool small = prog->inst_len <= RE_STACK_INST;
  int32_t local_seeds[RE_STACK_INST + 1];
  int32_t* seeds = small ? local_seeds :
      PINO_ALLOC(pino_cur_alloc, max_seeds * sizeof(int32_t), "re dfa seeds");
  int32_t sc = 0;

  for (int32_t i = 0; i < st->nfa_count; i++) {
    int32_t pc = st_pcs[i];
    const ReInst* ins = &prog->insts[pc];
    bool ok = false;
    switch (ins->op) {
      case INST_RUNE:
        ok = (rep == ins->arg);
        break;
      case INST_RUNE_FOLD:
        ok = (rep_fold == ins->arg);
        break;
      case INST_ANY:
        ok = (rep != '\n');
        break;
      case INST_ANY_NL:
        ok = true;
        break;
      case INST_CLASS:
        ok = cc_matches_ascii(&prog->classes[ins->arg], rep);
        break;
      default:
        break;
    }
    if (ok) {
      seeds[sc++] = pc + 1;
    }
  }

  size_t t_idx = (size_t)state_id * (size_t)dfa->num_classes + (size_t)byte_cls;
  if (sc == 0) {
    if (!small) pino_dealloc(pino_cur_alloc, seeds, max_seeds * sizeof(int32_t));
    int32_t res = dfa->anchored ? PINO_DFA_DEAD : PINO_DFA_RESET_BIT;
    dfa->trans[t_idx] = res;
    return res;
  }
  if (!dfa->anchored) {
    seeds[sc++] = 0;
  }

  int32_t local_pcs[RE_STACK_INST];
  int32_t* pcs = small ? local_pcs :
      PINO_ALLOC(pino_cur_alloc, prog->inst_len * sizeof(int32_t), "re dfa next pcs");
  bool is_match = false;
  int32_t n = dfa_epsilon_closure(prog, seeds, sc, pcs, &is_match);
  if (!small) pino_dealloc(pino_cur_alloc, seeds, max_seeds * sizeof(int32_t));

  int32_t next_id = dfa_get_or_add_state(dfa, pcs, n, is_match);
  if (!small) pino_dealloc(pino_cur_alloc, pcs, prog->inst_len * sizeof(int32_t));
  if (next_id < 0) {
    return PINO_DFA_UNKNOWN;
  }
  dfa->trans[t_idx] = next_id;
  return next_id;
}

/* State zero's epsilon closure already contains every possible first instruction,
 * including alternatives and the successors of optional prefixes. Publish a mask
 * only when every one consumes ASCII and the closure cannot accept empty. */
static void compute_search_filters(PinoReProg* prog, const AstPool* a, int32_t root) {
  const ReDfa* dfa = prog->unanchored_dfa;
  if (dfa->is_match[0] || prog->literal_prefix_len != 0) {
    return;
  }
  const ReDfaState* start = &dfa->states[0];
  const int32_t* start_pcs = start->nfa_count > 0 ? (dfa->pc_slab + start->pc_off) : NULL;
  uint64_t lo = 0, hi = 0;
  for (int32_t i = 0; i < start->nfa_count; i++) {
    const ReInst* ins = &prog->insts[start_pcs[i]];
    if (ins->op == INST_CLASS) {
      const ReCharClass* cc = &prog->classes[ins->arg];
      if (cc->len && cc->ranges[cc->len - 1].hi >= 128) {
        return;
      }
      lo |= cc->ascii_lo;
      hi |= cc->ascii_hi;
    } else if (ins->op == INST_RUNE && ins->arg < 128) {
      if (ins->arg < 64) {
        lo |= 1ULL << ins->arg;
      } else {
        hi |= 1ULL << (ins->arg - 64);
      }
    } else {
      return;
    }
  }
  prog->start_ascii_lo = lo;
  prog->start_ascii_hi = hi;

  /* Only C+ followed by an exact ASCII byte outside C gives us this bound.
   * A separator in an optional group or alternative need not occur at all. */
  const AstNode* cat = &a->nodes[root];
  if (cat->kind != AST_CONCAT || cat->val2 < 2) {
    return;
  }
  const AstNode* run = &a->nodes[a->children[cat->val]];
  const AstNode* sep = &a->nodes[a->children[cat->val + 1]];
  if (run->kind == AST_REPEAT && run->val == 1 && run->val2 < 0 && a->nodes[run->child].kind == AST_CLASS &&
      sep->kind == AST_LITERAL && !sep->flag && sep->val < 128 && !ascii_mask_contains(lo, hi, (unsigned)sep->val)) {
    prog->inner_byte = sep->val;
  }
}

/* Every possible match starts in the C run just before its separator. Runs
 * are disjoint because the separator isn't in C. Reject empty runs and stop
 * at the first viable run, never retrying the suffix for each separator. */
static bool find_inner_start(const PinoReProg* prog, const char* text, size_t len, size_t* pos) {
  size_t scan = *pos;
  while (scan < len) {
    const char* hit = (const char*)memchr(text + scan, prog->inner_byte, len - scan);
    if (hit == NULL) {
      return false;
    }
    size_t end = (size_t)(hit - text);
    size_t start = end;
    while (start > scan) {
      unsigned char b = (unsigned char)text[start - 1];
      if (b >= 128 || !ascii_mask_contains(prog->start_ascii_lo, prog->start_ascii_hi, b)) {
        break;
      }
      start--;
    }
    if (start < end) {
      *pos = start;
      return true;
    }
    scan = end + 1;
  }
  return false;
}

/* All UTF-8 lead and continuation bytes map to zero in both tables.
 * A failed required continuation can itself start the next candidate. */
static inline bool find_ascii_run(const ReAsciiRun* run, const char* text, size_t len, size_t pos,
                                  bool anchored, size_t* start_out, size_t* end_out) {
  const unsigned char* bytes = (const unsigned char*)text;
  while (pos < len) {
    if (!run->first_lut[bytes[pos]]) {
      if (anchored) return false;
      pos++;
      continue;
    }
    size_t start = pos++;
    if (run->need_cont && (pos == len || !run->cont_lut[bytes[pos]])) {
      if (anchored) return false;
      continue;
    }
    if (start_out) *start_out = start;
    if (end_out) {
      while (pos < len && run->cont_lut[bytes[pos]]) pos++;
      *end_out = pos;
    }
    return true;
  }
  return false;
}

/* C+ and F C*: both tables hold 0/1. A greedy continuation wins
 * over a new start, including when the two classes only partly overlap. */
static inline unsigned re_ascii_run_step(const ReAsciiRun* run, unsigned c, unsigned* active) {
  unsigned continued = *active & run->cont_lut[c];
  *active = continued | run->first_lut[c];
  return *active - continued;
}

static int64_t re_ascii_run_count(const ReAsciiRun* run, const char* text, size_t len) {
  const unsigned char* bytes = (const unsigned char*)text;
  const uint8_t* first = run->first_lut;
  const uint8_t* cont = run->cont_lut;
  size_t pos = 0;
  int64_t count = 0;
  if (run->need_cont) {
    /* F C+ needs a second byte. A failed lookahead consumes only F. */
    while (len - pos >= 2) {
      if (!first[bytes[pos++]] || !cont[bytes[pos]]) continue;
      count++;
      do { pos++; } while (pos < len && cont[bytes[pos]]);
    }
    return count;
  }

  unsigned active = 0;
  while (len - pos >= 8) {
    uint64_t word;
    memcpy(&word, bytes + pos, 8);
    /* High bytes cannot match. Spaces can only be skipped if they
     * cannot start a run, and may still extend the previous one. */
    if ((word & 0x8080808080808080ull) == 0x8080808080808080ull) {
      active = 0;
    } else if (word == 0x2020202020202020ull && !first[' ']) {
      active &= cont[' '];
    } else {
      for (size_t i = pos; i < pos + 8; i++) count += re_ascii_run_step(run, bytes[i], &active);
    }
    pos += 8;
  }
  for (; pos < len; pos++) count += re_ascii_run_step(run, bytes[pos], &active);
  return count;
}

/* Lazy transitions can resize the cache and retain allocations. Only the
 * compiling thread may use its local heap for these. Other callers use Pike. */
#ifdef PINO_THREADS
static inline bool dfa_available(const ReDfa* dfa, const PinoThreadState* ts) {
  return dfa != NULL && dfa->owner == ts;
}
#else
static inline bool dfa_available(const ReDfa* dfa) {
  return dfa != NULL;
}
#endif

static int dfa_scan_for_match_ascii(const PinoReProg* prog, ReDfa* dfa, const char* text, size_t text_len,
                                    size_t from_pos, size_t* window_start, size_t* first_match_end) {
  *window_start = from_pos;
  *first_match_end = from_pos;
  if (dfa->is_match[0]) {
    return 1;
  }
  const uint8_t* bc = prog->ascii_byte_class;
  int32_t* trans = dfa->trans;
  uint8_t* is_match = dfa->is_match;
  size_t stride = (size_t)dfa->num_classes;
  int32_t state = 0;
  uint64_t lo = prog->start_ascii_lo, hi = prog->start_ascii_hi;

  for (size_t i = from_pos; i < text_len; i++) {
    unsigned char b = (unsigned char)text[i];
    if (state == 0 && (lo | hi) != 0) {
      /* Returning to state zero alone doesn't kill earlier starts (a*b).
       * Only a byte outside the mask proves every active thread died. */
      while (b >= 128 || !ascii_mask_contains(lo, hi, b)) {
        if (++i == text_len) {
          return 0;
        }
        b = (unsigned char)text[i];
        *window_start = i;
      }
    }
    if (b >= 0x80u) {
      return -1;
    }
    int32_t cls = (int32_t)bc[b];
    int32_t next = trans[(size_t)state * stride + (size_t)cls];
    if (next == PINO_DFA_UNKNOWN) {
      next = dfa_compute_trans(prog, dfa, state, cls);
      if (next == PINO_DFA_UNKNOWN) {
        return -1;
      }
      trans = dfa->trans;
      is_match = dfa->is_match;
    }
    if ((next & PINO_DFA_RESET_BIT) != 0) {
      *window_start = i + 1;
    }
    state = next & PINO_DFA_STATE_MASK;
    if (is_match[state]) {
      *first_match_end = i + 1;
      return 1;
    }
  }
  return 0;
}


/* Returns 1 on match (*end_out set), 0 on definitive no match, -1 to fall back to Pike VM. */
static int dfa_anchored_longest_ascii(const PinoReProg* prog, ReDfa* dfa, const char* text, size_t text_len,
                                      size_t start_pos, size_t* end_out) {
  const uint8_t* bc = prog->ascii_byte_class;
  int32_t* trans = dfa->trans;
  uint8_t* is_match = dfa->is_match;
  size_t stride = (size_t)dfa->num_classes;
  int32_t state = 0;
  bool found = is_match[0] != 0;
  size_t best_end = start_pos;

  for (size_t i = start_pos; i < text_len; i++) {
    unsigned char b = (unsigned char)text[i];
    if (b >= 0x80u) {
      return -1;
    }
    int32_t cls = (int32_t)bc[b];
    int32_t next = trans[(size_t)state * stride + (size_t)cls];
    if (next == PINO_DFA_UNKNOWN) {
      next = dfa_compute_trans(prog, dfa, state, cls);
      if (next == PINO_DFA_UNKNOWN) {
        return -1;
      }
      trans = dfa->trans;
      is_match = dfa->is_match;
    }
    if (next == PINO_DFA_DEAD) {
      if (found) {
        *end_out = best_end;
        return 1;
      }
      return 0;
    }
    state = next & PINO_DFA_STATE_MASK;
    if (is_match[state]) {
      found = true;
      best_end = i + 1;
    }
  }

  if (found) {
    *end_out = best_end;
    return 1;
  }
  return 0;
}
