/* Default allocator state, TLS/stats, OOM, 6-class slab freelist, and packet storage. */
/* Included from pino_alloc.c as a single C99 translation unit. */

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
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__TINYC__)
#define PINO_HEAP_TLS_CACHE 1
__extension__ static __thread PinoLocalHeap* pino_tls_cached_heap = NULL;
#endif

static void pino_main_finish(void);

static void pino_set_heap(PinoLocalHeap* heap) {
#ifdef _WIN32
  if (!TlsSetValue(pino_tls_key, heap)) abort();
#else
  if (pthread_setspecific(pino_tls_key, heap) != 0) abort();
#endif
#ifdef PINO_HEAP_TLS_CACHE
  /* pino_thread_run also comes through here with NULL before its stack unwinds. */
  pino_tls_cached_heap = heap;
#endif
}

/* Only main can be running until spawn has forced initialization. The key
 * and the initialized flag are then immutable until all workers are joined. */
static PinoLocalHeap* pino_local_heap(void) {
#ifdef PINO_HEAP_TLS_CACHE
  if (pino_tls_cached_heap != NULL) return pino_tls_cached_heap;
#endif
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
    return &pino_main_heap;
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
  uint32_t bump_used;
  uint32_t slot_size;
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
  } else {
    slab = pino_fl_alloc_slab_mem();
    FL_LIVE_SLABS++;
    slab->cls = (uint32_t)cls;
    slab->slot_size = (uint32_t)pino_fl_class_sizes[cls];
    slab->capacity = (PINO_FL_SLAB_BYTES - PINO_FL_HDR_BYTES) / slab->slot_size;
  }

  /* Fresh and drained slabs both start at slot zero. Leave untouched pages cold. */
  slab->free_head = NULL;
  slab->bump_used = 1u;
  slab->used_count = 1u;
  slab->state = PINO_FL_STATE_PARTIAL;
  pino_fl_list_push(&fl_partial[cls], slab);
  return (unsigned char*)slab + PINO_FL_HDR_BYTES;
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
    if (node != NULL) {
      slab->free_head = node->next;
    } else {
      unsigned char* base = (unsigned char*)slab + PINO_FL_HDR_BYTES;
      node = (PinoFlNode*)(void*)(base + (size_t)slab->bump_used++ * slab->slot_size);
    }
    /* used_count = bump_used - free list length. Full requires both sources exhausted. */
    if (++slab->used_count == slab->capacity) {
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
