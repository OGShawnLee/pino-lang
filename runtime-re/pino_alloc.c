/*
 * pino_alloc.c - default allocator and the -DPINO_DEBUG_RC debug mode
 * (design 056 sections 4.3 and 4.5).
 *
 * Debug mode layout of every allocation (64-byte prefix keeps the payload
 * 16-byte aligned):
 *
 *   [ PinoDebugNode ........ padding ][ payload ... ]
 *     ^ block returned by a->alloc      ^ pointer handed to the caller
 *
 * Freed blocks are poisoned with 0xDD, get magic 0xDEADFACE, and wait in a
 * small quarantine ring before the memory is really released, so a use after
 * free or a double free is reported instead of silently reading reused memory.
 */
#include "pino_rt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
#define PINO_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define PINO_HAS_ASAN 1
#endif
#endif

#if !defined(PINO_DEBUG_RC) && !defined(PINO_HAS_ASAN)
#define PINO_USE_FREELIST 1
#endif

#ifdef PINO_USE_FREELIST
#define PINO_FL_CLASSES 6
#define PINO_FL_SLAB_BYTES 8192u
#define PINO_FL_HDR_BYTES 64u
#define PINO_FL_MAX_IDLE_SLABS 2u
#endif
#ifdef PINO_DEBUG_RC
#define PINO_DEBUG_QUARANTINE 256
#endif

#ifndef PINO_THREADS
PinoFrame* pino_frame_top = NULL;
#endif
bool pino_test_mode = false;

#ifdef PINO_THREADS
#include "pino_threads.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static DWORD pino_tls_key;
#ifdef PINO_STATS
static CRITICAL_SECTION pino_stats_mutex;
#define STATS_LOCK() EnterCriticalSection(&pino_stats_mutex)
#define STATS_UNLOCK() LeaveCriticalSection(&pino_stats_mutex)
#endif
#else
#include <pthread.h>
static pthread_key_t pino_tls_key;
#ifdef PINO_STATS
static pthread_mutex_t pino_stats_mutex = PTHREAD_MUTEX_INITIALIZER;
#define STATS_LOCK() pthread_mutex_lock(&pino_stats_mutex)
#define STATS_UNLOCK() pthread_mutex_unlock(&pino_stats_mutex)
#endif
#endif

typedef struct PinoLocalHeap {
  PinoThreadState state;
#ifdef PINO_USE_FREELIST
  struct PinoFlSlab* partial[PINO_FL_CLASSES];
  struct PinoFlSlab* idle[PINO_FL_CLASSES];
  size_t idle_count[PINO_FL_CLASSES], live_slabs;
#endif
#ifdef PINO_DEBUG_RC
  struct PinoDebugNode* head;
  int64_t live_count;
  bool aborting;
  struct PinoDebugNode* quarantine[PINO_DEBUG_QUARANTINE];
  int quarantine_next;
#endif
} PinoLocalHeap;

static PinoLocalHeap pino_main_heap;
static bool pino_tls_ready;

static void pino_main_finish(void);

static void pino_set_heap(PinoLocalHeap* heap) {
#ifdef _WIN32
  if (!TlsSetValue(pino_tls_key, heap)) abort();
#else
  if (pthread_setspecific(pino_tls_key, heap) != 0) abort();
#endif
}

/* Only main can be running until spawn has forced initialization. The key
 * and the initialized flag are then immutable until all workers are joined. */
static PinoLocalHeap* pino_local_heap(void) {
  if (!pino_tls_ready) {
#ifdef _WIN32
    pino_tls_key = TlsAlloc();
    if (pino_tls_key == TLS_OUT_OF_INDEXES) abort();
#ifdef PINO_STATS
    InitializeCriticalSection(&pino_stats_mutex);
#endif
#else
    if (pthread_key_create(&pino_tls_key, NULL) != 0) abort();
#endif
    pino_main_heap.state.alloc = &pino_sys_alloc;
    pino_set_heap(&pino_main_heap);
    if (atexit(pino_main_finish) != 0) abort();
    pino_tls_ready = true;
  }
#ifdef _WIN32
  return TlsGetValue(pino_tls_key);
#else
  return pthread_getspecific(pino_tls_key);
#endif
}

PinoThreadState* pino_thread_state(void) { return &pino_local_heap()->state; }
#else
uint64_t pino_stat_alloc_count = 0;
uint64_t pino_stat_dealloc_count = 0;
uint64_t pino_stat_alloc_bytes = 0;

#ifdef PINO_STATS
uint64_t pino_stat_realloc_count = 0;
uint64_t pino_stat_rc_inc_count = 0;
uint64_t pino_stat_rc_dec_count = 0;

static bool g_stats_registered = false;
#endif
#endif

#ifdef PINO_STATS
uint64_t pino_stat_live_bytes = 0;
uint64_t pino_stat_peak_live_bytes = 0;

static void pino_stats_report(void) {
  fflush(stdout);
  fprintf(stderr,
          "PINO_STATS allocs=%llu reallocs=%llu frees=%llu alloc_bytes=%llu peak_live_bytes=%llu rc_inc=%llu rc_dec=%llu\n",
          (unsigned long long)pino_stat_alloc_count, (unsigned long long)pino_stat_realloc_count,
          (unsigned long long)pino_stat_dealloc_count, (unsigned long long)pino_stat_alloc_bytes,
          (unsigned long long)pino_stat_peak_live_bytes, (unsigned long long)pino_stat_rc_inc_count,
          (unsigned long long)pino_stat_rc_dec_count);
  fflush(stderr);
}

#ifndef PINO_THREADS
static void stats_registered_once(void) {
  if (!g_stats_registered) {
    g_stats_registered = true;
    atexit(pino_stats_report);
  }
}
#endif

static void stats_on_alloc(size_t size) {
#ifdef PINO_THREADS
  STATS_LOCK();
#else
  stats_registered_once();
#endif
  pino_stat_live_bytes += (uint64_t)size;
  if (pino_stat_live_bytes > pino_stat_peak_live_bytes) {
    pino_stat_peak_live_bytes = pino_stat_live_bytes;
  }
#ifdef PINO_THREADS
  STATS_UNLOCK();
#endif
}

static void stats_on_dealloc(size_t size) {
#ifdef PINO_THREADS
  STATS_LOCK();
#endif
  if ((uint64_t)size <= pino_stat_live_bytes) {
    pino_stat_live_bytes -= (uint64_t)size;
  } else {
    pino_stat_live_bytes = 0;
  }
#ifdef PINO_THREADS
  STATS_UNLOCK();
#endif
}
#endif

static void pino_out_of_memory(size_t size) {
  fflush(stdout);
  fprintf(stderr, "Out of memory: the program could not allocate %llu bytes.\n", (unsigned long long)size);
#ifdef PINO_THREADS
  fflush(stderr);
  _exit(101);
#else
  exit(101);
#endif
}

/*
 * Small-object size-classed free-list allocator (design 056 section 9.2, ticket 068).
 * Active in non-debug, non-ASan builds so -DPINO_DEBUG_RC keeps direct malloc/free +
 * 0xDD poisoning + quarantine and ASan keeps full per-object redzones & leak checking.
 */
#ifdef PINO_USE_FREELIST
enum {
  PINO_FL_STATE_FULL = 0,
  PINO_FL_STATE_PARTIAL = 1,
  PINO_FL_STATE_IDLE = 2
};

typedef struct PinoFlNode {
  struct PinoFlNode* next;
} PinoFlNode;

typedef struct PinoFlSlab {
  void* raw_base;
  PinoFlNode* free_head;
  struct PinoFlSlab* prev;
  struct PinoFlSlab* next;
  uint32_t used_count;
  uint32_t capacity;
  uint32_t cls;
  uint32_t state;
} PinoFlSlab;

typedef char pino_assert_fl_slab_fits[(sizeof(PinoFlSlab) <= PINO_FL_HDR_BYTES) ? 1 : -1];

static const size_t pino_fl_class_sizes[PINO_FL_CLASSES] = {16u, 32u, 48u, 64u, 96u, 128u};
#ifdef PINO_THREADS
#define pino_fl_partial (pino_local_heap()->partial)
#define pino_fl_idle (pino_local_heap()->idle)
#define pino_fl_idle_count (pino_local_heap()->idle_count)
#define pino_fl_live_slabs (pino_local_heap()->live_slabs)
#else
static PinoFlSlab* pino_fl_partial[PINO_FL_CLASSES];
static PinoFlSlab* pino_fl_idle[PINO_FL_CLASSES];
static size_t pino_fl_idle_count[PINO_FL_CLASSES];
static size_t pino_fl_live_slabs = 0;
#endif

size_t pino_fl_live_slab_count(void);
size_t pino_fl_live_slab_count(void) { return pino_fl_live_slabs; }

static int pino_fl_class_for(size_t size) {
  if (size <= 64u) {
    if (size <= 16u) return 0;
    if (size <= 32u) return 1;
    if (size <= 48u) return 2;
    return 3;
  }
  if (size <= 96u) return 4;
  if (size <= 128u) return 5;
  return -1;
}

static void pino_fl_list_push(PinoFlSlab** head, PinoFlSlab* slab) {
  slab->prev = NULL;
  slab->next = *head;
  if (*head != NULL) {
    (*head)->prev = slab;
  }
  *head = slab;
}

static void pino_fl_list_remove(PinoFlSlab** head, PinoFlSlab* slab) {
  if (slab->prev != NULL) {
    slab->prev->next = slab->next;
  } else {
    *head = slab->next;
  }
  if (slab->next != NULL) {
    slab->next->prev = slab->prev;
  }
  slab->prev = NULL;
  slab->next = NULL;
}

/* Portable C99 aligned slab allocation (works identically under GCC, Clang, and TCC 0.9.27). */
static PinoFlSlab* pino_fl_alloc_slab_mem(void) {
  void* raw = malloc(PINO_FL_SLAB_BYTES + PINO_FL_SLAB_BYTES - 1u);
  if (raw == NULL) {
    pino_out_of_memory(PINO_FL_SLAB_BYTES);
  }
  uintptr_t mask = (uintptr_t)(PINO_FL_SLAB_BYTES - 1u);
  uintptr_t aligned = ((uintptr_t)raw + mask) & ~mask;
  PinoFlSlab* slab = (PinoFlSlab*)(void*)aligned;
  slab->raw_base = raw;
  return slab;
}

static void pino_fl_free_slab_mem(PinoFlSlab* slab) { free(slab->raw_base); }

#ifdef PINO_THREADS
static void* pino_fl_alloc_slow(PinoLocalHeap* heap, int cls) {
  PinoFlSlab** fl_partial = heap->partial;
  PinoFlSlab** fl_idle = heap->idle;
  size_t* fl_idle_count = heap->idle_count;
#define FL_LIVE_SLABS heap->live_slabs
#else
static void* pino_fl_alloc_slow(int cls) {
  PinoFlSlab** fl_partial = pino_fl_partial;
  PinoFlSlab** fl_idle = pino_fl_idle;
  size_t* fl_idle_count = pino_fl_idle_count;
#define FL_LIVE_SLABS pino_fl_live_slabs
#endif
  PinoFlSlab* slab = fl_idle[cls];
  if (slab != NULL) {
    pino_fl_list_remove(&fl_idle[cls], slab);
    fl_idle_count[cls]--;
    PinoFlNode* node = slab->free_head;
    slab->free_head = node->next;
    slab->used_count = 1u;
    slab->state = PINO_FL_STATE_PARTIAL;
    pino_fl_list_push(&fl_partial[cls], slab);
    return (void*)node;
  }

  size_t slot_size = pino_fl_class_sizes[cls];
  size_t count = (PINO_FL_SLAB_BYTES - PINO_FL_HDR_BYTES) / slot_size;
  slab = pino_fl_alloc_slab_mem();
  FL_LIVE_SLABS++;

  unsigned char* base = (unsigned char*)(void*)slab + PINO_FL_HDR_BYTES;
  /* Carve slots 1..count-1 in contiguous forward order for cache locality; return slot 0. */
  PinoFlNode* head = (PinoFlNode*)(void*)(base + slot_size);
  PinoFlNode* cur = head;
  for (size_t i = 2; i < count; i++) {
    PinoFlNode* next = (PinoFlNode*)(void*)(base + i * slot_size);
    cur->next = next;
    cur = next;
  }
  cur->next = NULL;

  slab->free_head = head;
  slab->used_count = 1u;
  slab->capacity = (uint32_t)count;
  slab->cls = (uint32_t)cls;
  slab->state = PINO_FL_STATE_PARTIAL;
  pino_fl_list_push(&fl_partial[cls], slab);
  return (void*)base;
#undef FL_LIVE_SLABS
}

static void* sys_alloc_small(
#ifdef PINO_THREADS
    PinoLocalHeap* heap,
#endif
    int cls) {
#ifdef PINO_THREADS
  PinoFlSlab** fl_partial = heap->partial;
#else
  PinoFlSlab** fl_partial = pino_fl_partial;
#endif
  PinoFlSlab* slab = fl_partial[cls];
  if (slab != NULL) {
    PinoFlNode* node = slab->free_head;
    PinoFlNode* next = node->next;
    slab->free_head = next;
    slab->used_count++;
    if (next == NULL) {
      PinoFlSlab* after = slab->next;
      fl_partial[cls] = after;
      if (after != NULL) {
        after->prev = NULL;
      }
      slab->next = NULL;
      slab->prev = NULL;
      slab->state = PINO_FL_STATE_FULL;
    }
    return (void*)node;
  }
#ifdef PINO_THREADS
  return pino_fl_alloc_slow(heap, cls);
#else
  return pino_fl_alloc_slow(cls);
#endif
}

static void* sys_alloc(void* ctx, size_t size) {
  (void)ctx;
  size_t eff = size == 0 ? 1u : size;
  int cls = pino_fl_class_for(eff);
  if (cls >= 0) {
#ifdef PINO_THREADS
    return sys_alloc_small(pino_local_heap(), cls);
#else
    return sys_alloc_small(cls);
#endif
  }
  void* p = malloc(eff);
  if (p == NULL) {
    pino_out_of_memory(size);
  }
  return p;
}

static void sys_dealloc_small(
#ifdef PINO_THREADS
    PinoLocalHeap* heap,
#endif
    void* ptr, int cls) {
#ifdef PINO_THREADS
  PinoFlSlab** fl_partial = heap->partial;
  PinoFlSlab** fl_idle = heap->idle;
  size_t* fl_idle_count = heap->idle_count;
#define FL_LIVE_SLABS heap->live_slabs
#else
  PinoFlSlab** fl_partial = pino_fl_partial;
  PinoFlSlab** fl_idle = pino_fl_idle;
  size_t* fl_idle_count = pino_fl_idle_count;
#define FL_LIVE_SLABS pino_fl_live_slabs
#endif
  PinoFlSlab* slab = (PinoFlSlab*)(void*)((uintptr_t)ptr & ~(uintptr_t)(PINO_FL_SLAB_BYTES - 1u));
  PinoFlNode* node = (PinoFlNode*)ptr;
  node->next = slab->free_head;
  slab->free_head = node;
  uint32_t used = --slab->used_count;
  if (slab->state == PINO_FL_STATE_FULL) {
    slab->state = PINO_FL_STATE_PARTIAL;
    pino_fl_list_push(&fl_partial[cls], slab);
    return;
  }
  if (used == 0u) {
    pino_fl_list_remove(&fl_partial[cls], slab);
    if (fl_idle_count[cls] < PINO_FL_MAX_IDLE_SLABS) {
      slab->state = PINO_FL_STATE_IDLE;
      pino_fl_list_push(&fl_idle[cls], slab);
      fl_idle_count[cls]++;
    } else {
      FL_LIVE_SLABS--;
      pino_fl_free_slab_mem(slab);
    }
  }
#undef FL_LIVE_SLABS
}

static void sys_dealloc(void* ctx, void* ptr, size_t size) {
  (void)ctx;
  if (ptr == NULL) {
    return;
  }
  size_t eff = size == 0 ? 1u : size;
  int cls = pino_fl_class_for(eff);
  if (cls >= 0) {
#ifdef PINO_THREADS
    sys_dealloc_small(pino_local_heap(), ptr, cls);
#else
    sys_dealloc_small(ptr, cls);
#endif
    return;
  }
  free(ptr);
}

#ifdef PINO_THREADS
static void* sys_realloc_local(PinoLocalHeap* heap, void* ptr, size_t old_size, size_t new_size) {
  size_t eff_old = old_size == 0 ? 1u : old_size;
  size_t eff_new = new_size == 0 ? 1u : new_size;
  int old_cls = pino_fl_class_for(eff_old);
  int new_cls = pino_fl_class_for(eff_new);
  if (old_cls >= 0 && old_cls == new_cls) {
    return ptr;
  }
  if (old_cls < 0 && new_cls < 0) {
    void* p = realloc(ptr, eff_new);
    if (p == NULL) {
      pino_out_of_memory(new_size);
    }
    return p;
  }
  void* q;
  if (new_cls >= 0) {
    q = sys_alloc_small(heap, new_cls);
  } else {
    q = malloc(eff_new);
    if (q == NULL) {
      pino_out_of_memory(new_size);
    }
  }
  size_t copy_n = old_size < new_size ? old_size : new_size;
  if (copy_n > 0) {
    memcpy(q, ptr, copy_n);
  }
  if (old_cls >= 0) {
    sys_dealloc_small(heap, ptr, old_cls);
  } else {
    free(ptr);
  }
  return q;
}
#endif

static void* sys_realloc(void* ctx, void* ptr, size_t old_size, size_t new_size) {
  if (ptr == NULL) {
    return sys_alloc(ctx, new_size);
  }
#ifdef PINO_THREADS
  (void)ctx;
  return sys_realloc_local(pino_local_heap(), ptr, old_size, new_size);
#else
  size_t eff_old = old_size == 0 ? 1u : old_size;
  size_t eff_new = new_size == 0 ? 1u : new_size;
  int old_cls = pino_fl_class_for(eff_old);
  int new_cls = pino_fl_class_for(eff_new);
  if (old_cls >= 0 && old_cls == new_cls) {
    return ptr;
  }
  if (old_cls < 0 && new_cls < 0) {
    void* p = realloc(ptr, eff_new);
    if (p == NULL) {
      pino_out_of_memory(new_size);
    }
    return p;
  }
  void* q = sys_alloc(ctx, eff_new);
  size_t copy_n = old_size < new_size ? old_size : new_size;
  if (copy_n > 0) {
    memcpy(q, ptr, copy_n);
  }
  sys_dealloc(ctx, ptr, old_size);
  return q;
#endif
}
#else
static void* sys_alloc(void* ctx, size_t size) {
  (void)ctx;
  void* p = malloc(size == 0 ? 1 : size);
  if (p == NULL) {
    pino_out_of_memory(size);
  }
  return p;
}

static void* sys_realloc(void* ctx, void* ptr, size_t old_size, size_t new_size) {
  (void)ctx;
  (void)old_size;
  void* p = realloc(ptr, new_size == 0 ? 1 : new_size);
  if (p == NULL) {
    pino_out_of_memory(new_size);
  }
  return p;
}

static void sys_dealloc(void* ctx, void* ptr, size_t size) {
  (void)ctx;
  (void)size;
  free(ptr);
}
#endif

PinoAlloc pino_sys_alloc = {sys_alloc, sys_realloc, sys_dealloc, NULL};
#ifndef PINO_THREADS
PinoAlloc* pino_cur_alloc = &pino_sys_alloc;
#else
/* Process storage for packets and controls, never a local slab. A packet can
 * be allocated and freed by different threads, so only totals span joins. */
void* pino_packet_alloc(size_t size) {
  void* ptr = malloc(size);
  if (ptr != NULL) {
    PinoThreadState* ts = pino_thread_state();
    ts->counts.allocs++;
    ts->counts.bytes += size;
#ifdef PINO_DEBUG_RC
    ts->counts.packets++;
#endif
#ifdef PINO_STATS
    stats_on_alloc(size);
#endif
  }
  return ptr;
}

void pino_packet_free(void* ptr, size_t size) {
  if (ptr == NULL) return;
  PinoThreadState* ts = pino_thread_state();
  ts->counts.frees++;
#ifdef PINO_DEBUG_RC
  ts->counts.packets--;
#endif
#ifdef PINO_STATS
  stats_on_dealloc(size);
#else
  (void)size;
#endif
  free(ptr);
}
#endif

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
