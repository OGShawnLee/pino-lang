/* Release allocator wrappers, -DPINO_DEBUG_RC live/quarantine tracker, and thread flush. */
/* Included from pino_alloc.c as a single C99 translation unit. */

#ifndef PINO_DEBUG_RC
/* ------------------------------------------------------------------------- */
/* Release mode: thin wrappers                                                */
/* ------------------------------------------------------------------------- */

void* pino_alloc_at(PinoAlloc* a, size_t size, const char* type_name, const char* file, int line) {
  (void)type_name;
  (void)file;
  (void)line;
#ifdef PINO_THREADS
  PinoLocalHeap* heap = pino_local_heap();
  heap->state.counts.allocs++;
  heap->state.counts.bytes += size;
#ifdef PINO_STATS
  stats_on_alloc(size);
#endif
  if (a == &pino_sys_alloc) {
#ifdef PINO_USE_FREELIST
    size_t eff = size == 0 ? 1u : size;
    int cls = pino_fl_class_for(eff);
    if (cls >= 0) {
      return sys_alloc_small(heap, cls);
    }
#endif
    void* p = malloc(size == 0 ? 1u : size);
    if (p == NULL) {
      pino_out_of_memory(size);
    }
    return p;
  }
  return a->alloc(a->ctx, size);
#else
  pino_stat_alloc_count++;
  pino_stat_alloc_bytes += size;
#ifdef PINO_STATS
  stats_on_alloc(size);
#endif
  if (a == &pino_sys_alloc) return sys_alloc(NULL, size);
  return a->alloc(a->ctx, size);
#endif
}

void* pino_realloc_at(PinoAlloc* a, void* p, size_t old_size, size_t new_size, const char* type_name,
                      const char* file, int line) {
  (void)type_name;
  (void)file;
  (void)line;
  if (p == NULL) {
    return pino_alloc_at(a, new_size, type_name, file, line);
  }
#ifdef PINO_THREADS
  PinoLocalHeap* heap = pino_local_heap();
  if (new_size > old_size) {
    heap->state.counts.bytes += new_size - old_size;
  }
#ifdef PINO_STATS
  heap->state.counts.reallocs++;
  if (new_size >= old_size) stats_on_alloc(new_size - old_size);
  else stats_on_dealloc(old_size - new_size);
#endif
  if (a == &pino_sys_alloc) {
#ifdef PINO_USE_FREELIST
    return sys_realloc_local(heap, p, old_size, new_size);
#else
    void* np = realloc(p, new_size == 0 ? 1u : new_size);
    if (np == NULL) {
      pino_out_of_memory(new_size);
    }
    return np;
#endif
  }
  return a->realloc(a->ctx, p, old_size, new_size);
#else
  if (new_size > old_size) {
    pino_stat_alloc_bytes += new_size - old_size;
  }
#ifdef PINO_STATS
  stats_registered_once();
  pino_stat_realloc_count++;
  if (new_size >= old_size) {
    pino_stat_live_bytes += (uint64_t)(new_size - old_size);
    if (pino_stat_live_bytes > pino_stat_peak_live_bytes) {
      pino_stat_peak_live_bytes = pino_stat_live_bytes;
    }
  } else {
    stats_on_dealloc(old_size - new_size);
  }
#endif
  if (a == &pino_sys_alloc) return sys_realloc(NULL, p, old_size, new_size);
  return a->realloc(a->ctx, p, old_size, new_size);
#endif
}

void pino_dealloc(PinoAlloc* a, void* p, size_t size) {
  if (p == NULL) {
    return;
  }
#ifdef PINO_THREADS
  PinoLocalHeap* heap = pino_local_heap();
  heap->state.counts.frees++;
#ifdef PINO_STATS
  stats_on_dealloc(size);
#endif
  if (a == &pino_sys_alloc) {
#ifdef PINO_USE_FREELIST
    size_t eff = size == 0 ? 1u : size;
    int cls = pino_fl_class_for(eff);
    if (cls >= 0) {
      sys_dealloc_small(heap, p, cls);
      return;
    }
#endif
    free(p);
    return;
  }
  a->dealloc(a->ctx, p, size);
#else
  pino_stat_dealloc_count++;
#ifdef PINO_STATS
  stats_on_dealloc(size);
#endif
  if (a == &pino_sys_alloc) {
    sys_dealloc(NULL, p, size);
    return;
  }
  a->dealloc(a->ctx, p, size);
#endif
}

void* pino_rc_alloc_at(PinoAlloc* a, size_t size, uint16_t type_id, uint16_t flags, const char* type_name,
                       const char* file, int line) {
  PinoRcHeader* h = (PinoRcHeader*)pino_alloc_at(a, size, type_name, file, line);
  h->rc = 1;
  h->flags = flags;
  h->type_id = type_id;
  return h;
}

void pino_rc_mark_cycle_candidate(PinoRcHeader* h) { h->flags |= PINO_FLAG_CYCLE_CANDIDATE; }

#else
/* ------------------------------------------------------------------------- */
/* -DPINO_DEBUG_RC: live list, magic checks, poisoning, leak report           */
/* ------------------------------------------------------------------------- */

#define PINO_DEBUG_MAGIC 0x50494E4Fu
#define PINO_DEBUG_FREED_MAGIC 0xDEADFACEu
#define PINO_DEBUG_PREFIX 64
#define PINO_DEBUG_ALLOC_FILL 0xCD
#define PINO_DEBUG_POISON 0xDD

typedef struct PinoDebugNode {
  uint32_t magic;
  uint32_t is_rc_object;
  struct PinoDebugNode* prev;
  struct PinoDebugNode* next;
  const char* type_name;
  const char* file;
  PinoAlloc* alloc;
  size_t size;
  int32_t line;
  bool cycle_candidate;
} PinoDebugNode;

typedef char pino_assert_debug_node_fits[(sizeof(PinoDebugNode) <= PINO_DEBUG_PREFIX) ? 1 : -1];

#ifdef PINO_THREADS
#define g_live_head (pino_local_heap()->head)
#define g_live_count (pino_local_heap()->live_count)
#define g_aborting (pino_local_heap()->aborting)
#define g_quarantine (pino_local_heap()->quarantine)
#define g_quarantine_next (pino_local_heap()->quarantine_next)
#else
static PinoDebugNode* g_live_head = NULL;
static int64_t g_live_count = 0;
static bool g_report_registered = false;
static bool g_aborting = false;
static PinoDebugNode* g_quarantine[PINO_DEBUG_QUARANTINE];
static int g_quarantine_next = 0;
#endif

static PinoDebugNode* node_of(const void* payload) {
  return (PinoDebugNode*)((char*)payload - PINO_DEBUG_PREFIX);
}

static void* payload_of(PinoDebugNode* n) { return (char*)n + PINO_DEBUG_PREFIX; }

static void debug_fatal(const char* what, const void* payload, const char* op) {
  g_aborting = true;
  fflush(stdout);
  fprintf(stderr, "Memory error in %s: %s (object at %p).\n", op, what, payload);
  if (pino_frame_top != NULL) {
    fprintf(stderr, "  while running '%s'.\n", pino_frame_top->name);
  }
  fflush(stderr);
#ifdef PINO_THREADS
  _exit(103);
#else
  exit(103);
#endif
}

/* GCC 16 diagnoses a prefix before static singletons after unity inlining,
 * even though the immortal guard below excludes those objects. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline))
#endif
void pino_debug_check_rc(const PinoRcHeader* h, const char* op) {
  /* Immortal singletons and arena objects are not tracked here. */
  if (h->rc == PINO_RC_IMMORTAL || h->rc == PINO_RC_ARENA) {
    return;
  }
  const PinoDebugNode* n = node_of(h);
  if (n->magic == PINO_DEBUG_FREED_MAGIC) {
    debug_fatal("this object was already freed (use after free or double release)", h, op);
  }
  if (n->magic != PINO_DEBUG_MAGIC) {
    debug_fatal("this is not a live runtime object (bad pointer or corrupted header)", h, op);
  }
}

#ifndef PINO_THREADS
static void report_registered_once(void);
#endif

void* pino_alloc_at(PinoAlloc* a, size_t size, const char* type_name, const char* file, int line) {
#ifdef PINO_THREADS
  PinoLocalHeap* heap = pino_local_heap();
  heap->state.counts.allocs++;
  heap->state.counts.bytes += size;
#else
  report_registered_once();
  pino_stat_alloc_count++;
  pino_stat_alloc_bytes += size;
#endif
#ifdef PINO_STATS
  stats_on_alloc(size);
#endif
  PinoDebugNode* n = (PinoDebugNode*)a->alloc(a->ctx, PINO_DEBUG_PREFIX + size);
  memset(n, 0, PINO_DEBUG_PREFIX);
  n->magic = PINO_DEBUG_MAGIC;
  n->type_name = type_name != NULL ? type_name : "memory block";
  n->file = file != NULL ? file : "?";
  n->line = line;
  n->size = size;
  n->alloc = a;
  n->prev = NULL;
#ifdef PINO_THREADS
  n->next = heap->head;
  if (heap->head != NULL) {
    heap->head->prev = n;
  }
  heap->head = n;
  heap->live_count++;
#else
  n->next = g_live_head;
  if (g_live_head != NULL) {
    g_live_head->prev = n;
  }
  g_live_head = n;
  g_live_count++;
#endif
  void* p = payload_of(n);
  memset(p, PINO_DEBUG_ALLOC_FILL, size);
  return p;
}

#ifndef PINO_THREADS
static void unlink_node(PinoDebugNode* n) {
  if (n->prev != NULL) {
    n->prev->next = n->next;
  } else {
    g_live_head = n->next;
  }
  if (n->next != NULL) {
    n->next->prev = n->prev;
  }
  n->prev = NULL;
  n->next = NULL;
  g_live_count--;
}
#endif

void pino_dealloc(PinoAlloc* a, void* p, size_t size) {
  (void)a;
  if (p == NULL) {
    return;
  }
  PinoDebugNode* n = node_of(p);
  if (n->magic == PINO_DEBUG_FREED_MAGIC) {
    debug_fatal("this memory was already freed (double free)", p, "pino_dealloc");
  }
  if (n->magic != PINO_DEBUG_MAGIC) {
    debug_fatal("this memory was not allocated by the runtime allocator", p, "pino_dealloc");
  }
  if (n->size != size) {
    debug_fatal("the size given when freeing does not match the size allocated", p, "pino_dealloc");
  }
#ifdef PINO_THREADS
  PinoLocalHeap* heap = pino_local_heap();
  heap->state.counts.frees++;
#ifdef PINO_STATS
  stats_on_dealloc(size);
#endif
  if (n->prev != NULL) {
    n->prev->next = n->next;
  } else {
    heap->head = n->next;
  }
  if (n->next != NULL) {
    n->next->prev = n->prev;
  }
  n->prev = NULL;
  n->next = NULL;
  heap->live_count--;
  n->magic = PINO_DEBUG_FREED_MAGIC;
  memset(p, PINO_DEBUG_POISON, n->size);
  /* Quarantine: really release the oldest block once the ring is full. */
  PinoDebugNode* old = heap->quarantine[heap->quarantine_next];
  if (old != NULL) {
    old->alloc->dealloc(old->alloc->ctx, old, PINO_DEBUG_PREFIX + old->size);
  }
  heap->quarantine[heap->quarantine_next] = n;
  heap->quarantine_next = (heap->quarantine_next + 1) % PINO_DEBUG_QUARANTINE;
#else
  pino_stat_dealloc_count++;
#ifdef PINO_STATS
  stats_on_dealloc(size);
#endif
  unlink_node(n);
  n->magic = PINO_DEBUG_FREED_MAGIC;
  memset(p, PINO_DEBUG_POISON, n->size);
  /* Quarantine: really release the oldest block once the ring is full. */
  PinoDebugNode* old = g_quarantine[g_quarantine_next];
  if (old != NULL) {
    old->alloc->dealloc(old->alloc->ctx, old, PINO_DEBUG_PREFIX + old->size);
  }
  g_quarantine[g_quarantine_next] = n;
  g_quarantine_next = (g_quarantine_next + 1) % PINO_DEBUG_QUARANTINE;
#endif
}

void* pino_realloc_at(PinoAlloc* a, void* p, size_t old_size, size_t new_size, const char* type_name,
                      const char* file, int line) {
  if (p == NULL) {
    return pino_alloc_at(a, new_size, type_name, file, line);
  }
#ifdef PINO_STATS
  pino_stat_realloc_count++;
#endif
  PinoDebugNode* n = node_of(p);
  void* q = pino_alloc_at(a, new_size, n->type_name, n->file, n->line);
  PinoDebugNode* qn = node_of(q);
  qn->is_rc_object = n->is_rc_object;
  qn->cycle_candidate = n->cycle_candidate;
  (void)type_name;
  (void)file;
  (void)line;
  memcpy(q, p, old_size < new_size ? old_size : new_size);
  pino_dealloc(a, p, old_size);
  return q;
}

void* pino_rc_alloc_at(PinoAlloc* a, size_t size, uint16_t type_id, uint16_t flags, const char* type_name,
                       const char* file, int line) {
  PinoRcHeader* h = (PinoRcHeader*)pino_alloc_at(a, size, type_name, file, line);
  h->rc = 1;
  h->flags = flags;
  h->type_id = type_id;
  PinoDebugNode* n = node_of(h);
  n->is_rc_object = 1;
  n->cycle_candidate = (flags & PINO_FLAG_CYCLE_CANDIDATE) != 0;
  return h;
}

void pino_rc_mark_cycle_candidate(PinoRcHeader* h) {
  h->flags |= PINO_FLAG_CYCLE_CANDIDATE;
  if (h->rc != PINO_RC_IMMORTAL && h->rc != PINO_RC_ARENA) {
    node_of(h)->cycle_candidate = true;
  }
}

int64_t pino_debug_live_count(void) { return g_live_count; }

int64_t pino_debug_leak_count(int64_t* cycle_leaks_out) {
  int64_t leaks = 0;
  int64_t cycles = 0;
  for (PinoDebugNode* n = g_live_head; n != NULL; n = n->next) {
    if (n->cycle_candidate) {
      cycles++;
    } else {
      leaks++;
    }
  }
  if (cycle_leaks_out != NULL) {
    *cycle_leaks_out = cycles;
  }
  return leaks;
}

void pino_debug_leak_report(void) {
  if (g_aborting || pino_test_mode) {
    return;
  }
  int64_t cycles = 0;
  int64_t leaks = pino_debug_leak_count(&cycles);
  if (leaks == 0 && cycles == 0) {
    return;
  }
  fflush(stdout);
  for (PinoDebugNode* n = g_live_head; n != NULL; n = n->next) {
    const char* tag = n->cycle_candidate ? "CYCLE-LEAK" : "LEAK";
    if (n->is_rc_object) {
      const PinoRcHeader* h = (const PinoRcHeader*)payload_of(n);
      fprintf(stderr, "%s: %s rc=%d allocated at %s:%d (%llu bytes)\n", tag, n->type_name, (int)h->rc, n->file,
              (int)n->line, (unsigned long long)n->size);
    } else {
      fprintf(stderr, "%s: %s allocated at %s:%d (%llu bytes)\n", tag, n->type_name, n->file, (int)n->line,
              (unsigned long long)n->size);
    }
  }
  fprintf(stderr, "%lld memory leak(s) and %lld closure-cycle leak(s) were found at exit.\n", (long long)leaks,
          (long long)cycles);
  fflush(stderr);
  const char* fail = getenv("PINO_FAIL_ON_LEAK");
  if (leaks > 0 && fail != NULL && strcmp(fail, "1") == 0) {
    fflush(stdout);
    _exit(102);
  }
}

static const char* pino_test_leak_display_name(const char* raw) {
  if (raw == NULL) {
    return "object";
  }
  if (strcmp(raw, "string buffer") == 0) {
    return "string";
  }
  if (strcmp(raw, "vector of strings") == 0) {
    return "[]string";
  }
  return raw;
}

void pino_debug_test_leak_report(void) {
  if (g_aborting || g_live_head == NULL) {
    return;
  }
  /* Walk to the tail so leaked objects are reported in allocation order (oldest first). */
  PinoDebugNode* tail = g_live_head;
  while (tail->next != NULL) {
    tail = tail->next;
  }
  fflush(stdout);
  for (PinoDebugNode* n = tail; n != NULL; n = n->prev) {
    if (!n->is_rc_object) {
      continue;
    }
    fprintf(stderr, "\x1fPINO_TEST_LEAK\t%s\n", pino_test_leak_display_name(n->type_name));
  }
  fflush(stderr);
}

void pino_debug_reset_leaks(void) {
  PinoDebugNode* cur = g_live_head;
  g_live_head = NULL;
  g_live_count = 0;
  while (cur != NULL) {
    PinoDebugNode* next = cur->next;
    pino_stat_dealloc_count++;
#ifdef PINO_STATS
    stats_on_dealloc(cur->size);
#endif
    cur->alloc->dealloc(cur->alloc->ctx, cur, PINO_DEBUG_PREFIX + cur->size);
    cur = next;
  }
  for (int i = 0; i < PINO_DEBUG_QUARANTINE; i++) {
    PinoDebugNode* old = g_quarantine[i];
    if (old != NULL) {
      old->alloc->dealloc(old->alloc->ctx, old, PINO_DEBUG_PREFIX + old->size);
      g_quarantine[i] = NULL;
    }
  }
  g_quarantine_next = 0;
}

#ifndef PINO_THREADS
static void report_registered_once(void) {
  if (!g_report_registered) {
    g_report_registered = true;
    atexit(pino_debug_leak_report);
  }
}
#endif
#endif /* PINO_DEBUG_RC */

#ifdef PINO_THREADS
static void pino_flush_heap(void) {
#ifdef PINO_DEBUG_RC
  pino_debug_leak_report();
  pino_debug_reset_leaks();
#elif defined(PINO_USE_FREELIST)
  /* All local objects must be dropped before handoff. No packet can keep
   * even a partially occupied slab alive after the owner exits. */
  PinoLocalHeap* heap = pino_local_heap();
  for (int cls = 0; cls < PINO_FL_CLASSES; cls++) {
    while (heap->idle[cls] != NULL) {
      PinoFlSlab* slab = heap->idle[cls];
      heap->idle[cls] = slab->next;
      heap->idle_count[cls]--;
      heap->live_slabs--;
      pino_fl_free_slab_mem(slab);
    }
  }
#ifdef PINO_TEST_THREADS
  if (heap->live_slabs != 0) abort();
#endif
#endif
}

void pino_thread_run(void (*run)(void*), void* arg, PinoThreadCounts* counts) {
  PinoLocalHeap heap = {0};
  heap.state.alloc = &pino_sys_alloc;
  heap.state.worker = true;
  pino_set_heap(&heap);
  run(arg);
  pino_flush_heap();
  *counts = heap.state.counts;
  pino_set_heap(NULL);
}

static void pino_main_finish(void) {
#ifdef PINO_STATS
  pino_stats_report();
#endif
#ifdef PINO_DEBUG_RC
  /* Unlike local RC objects, packets can be freed by a different worker.
   * Only the main thread has a complete count after every join. */
  int64_t packets = pino_thread_state()->counts.packets;
  if (packets != 0 && !pino_test_mode) {
    fprintf(stderr, "LEAK: %lld task or channel allocation(s) remain at exit.\n", (long long)packets);
    fflush(stderr);
    const char* fail = getenv("PINO_FAIL_ON_LEAK");
    if (fail != NULL && strcmp(fail, "1") == 0) _exit(102);
  }
#endif
  pino_flush_heap();
#ifdef _WIN32
#ifdef PINO_STATS
  DeleteCriticalSection(&pino_stats_mutex);
#endif
  TlsFree(pino_tls_key);
#else
  pthread_key_delete(pino_tls_key);
#endif
}
#endif
