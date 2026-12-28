/* OS tasks and bounded snapshot queues (D-198). */
#if defined(PINO_THREADS) && !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pino_threads.h"

#ifdef PINO_THREADS
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static CRITICAL_SECTION pino_stderr_mutex;
static volatile long pino_stderr_mutex_state = 0; /* 0=uninit, 1=initializing, 2=ready */
static void pino_stderr_mutex_init(void) {
  for (;;) {
    long cur = InterlockedCompareExchange(&pino_stderr_mutex_state, 0, 0);
    if (cur == 2) return;
    if (cur == 0 && InterlockedCompareExchange(&pino_stderr_mutex_state, 1, 0) == 0) {
      InitializeCriticalSection(&pino_stderr_mutex);
      InterlockedExchange(&pino_stderr_mutex_state, 2);
      return;
    }
    Sleep(0);
  }
}
#else
#include <errno.h>
#include <pthread.h>
#include <time.h>
static pthread_mutex_t pino_stderr_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

void pino_eprint_line_sync(PinoString line) {
#ifdef _WIN32
  pino_stderr_mutex_init();
  EnterCriticalSection(&pino_stderr_mutex);
#else
  pthread_mutex_lock(&pino_stderr_mutex);
#endif
  int64_t len = pino_str_len(&line);
  if (len > 0) {
    fwrite(pino_str_data(&line), 1, (size_t)len, stderr);
  }
  fputc('\n', stderr);
  fflush(stderr);
#ifdef _WIN32
  LeaveCriticalSection(&pino_stderr_mutex);
#else
  pthread_mutex_unlock(&pino_stderr_mutex);
#endif
}

struct PinoStringPacket {
  size_t len;
  char bytes[];
};

PinoStringPacket* pino_pack_string(PinoString value) {
  uint64_t len = (uint64_t)pino_str_len(&value);
  PinoStringPacket* packet = NULL;
  if (len <= SIZE_MAX - sizeof *packet) packet = pino_packet_alloc(sizeof *packet + (size_t)len);
  if (packet == NULL) pino_panic_cstr_at("Could not copy a string.", PINO_HERE);
  packet->len = (size_t)len;
  memcpy(packet->bytes, pino_str_data(&value), packet->len);
  return packet;
}

void pino_drop_string_packet(void* slot) {
  PinoStringPacket* packet = *(PinoStringPacket**)slot;
  pino_packet_free(packet, sizeof *packet + packet->len);
}

PinoString pino_unpack_string(PinoStringPacket* packet) {
  PinoString value = pino_str_from_bytes(packet->bytes, (int64_t)packet->len);
  pino_drop_string_packet(&packet);
  return value;
}

#define PINO_TASK_INLINE_BYTES 64u

/* A live external pin protects the entire worker invocation: the last
 * release waits before freeing anything, even if the worker hasn't started. */
struct PinoTask {
  int32_t refs, joined;
#ifdef _WIN32
  HANDLE thread;
#else
  pthread_t thread;
#endif
  PinoTaskEntry entry;
  void* ctx;
  void* result;
  size_t size;
  PinoPacketDrop drop;
  PinoStringPacket* panic;
  PinoThreadCounts counts;
  union {
    uint64_t align;
    unsigned char bytes[PINO_TASK_INLINE_BYTES];
  } inline_result;
};

static void task_invoke(void* arg) {
  PinoTask* task = arg;
  PinoString panic = PINO_STR_EMPTY;
  task->entry(task->ctx, task->result, &panic);
  if (pino_str_len(&panic) != 0) task->panic = pino_pack_string(panic);
  pino_str_release(panic);
}

#ifdef _WIN32
static DWORD WINAPI task_start(void* arg) {
#else
static void* task_start(void* arg) {
#endif
  PinoTask* task = arg;
  pino_thread_run(task_invoke, task, &task->counts);
  return 0;
}

PinoTask* pino_task_try_spawn(PinoTaskEntry entry, void* ctx, size_t result_size, PinoPacketDrop drop_result) {
  /* Publish the TLS key and Windows' lazy precise clock before any worker
   * can call pino_time (including through automatic RNG seeding). */
  (void)pino_thread_state();
#ifdef _WIN32
  (void)pino_time();
  pino_stderr_mutex_init();
#endif
  PinoTask* task = pino_packet_alloc(sizeof *task);
  if (task != NULL) {
    task->refs = 1;
    task->joined = 0;
    task->entry = entry;
    task->ctx = ctx;
    task->size = result_size;
    task->drop = drop_result;
    task->panic = NULL;
    task->result = result_size == 0 ? NULL
                 : result_size <= sizeof task->inline_result.bytes ? (void*)task->inline_result.bytes
                 : pino_packet_alloc(result_size);
    if (result_size <= sizeof task->inline_result.bytes || task->result != NULL) {
#ifdef _WIN32
      task->thread = CreateThread(NULL, 0, task_start, task, 0, NULL);
      if (task->thread != NULL) return task;
#else
      if (pthread_create(&task->thread, NULL, task_start, task) == 0) return task;
#endif
    }
    if (result_size > sizeof task->inline_result.bytes) {
      pino_packet_free(task->result, result_size);
    }
    pino_packet_free(task, sizeof *task);
  }
  return NULL;
}

PinoTask* pino_task_spawn(PinoTaskEntry entry, void* ctx, size_t result_size, PinoPacketDrop drop_result) {
  PinoTask* task = pino_task_try_spawn(entry, ctx, result_size, drop_result);
  if (!task) pino_panic_cstr_at("Could not start a task.", PINO_HERE);
  return task;
}

bool pino_task_join(PinoTask* task, void* out_result, PinoString* out_panic) {
  if (pino_atomic_add_fetch(&task->joined, 1) != 1) {
    pino_panic_cstr_at("This task was already joined.", PINO_HERE);
  }
#ifdef _WIN32
  if (WaitForSingleObject(task->thread, INFINITE) != WAIT_OBJECT_0) abort();
  CloseHandle(task->thread);
#else
  if (pthread_join(task->thread, NULL) != 0) abort();
#endif
  /* The OS join publishes both the packet and the worker's final totals. */
  PinoThreadCounts* counts = &pino_thread_state()->counts;
  counts->allocs += task->counts.allocs;
  counts->frees += task->counts.frees;
  counts->bytes += task->counts.bytes;
#ifdef PINO_DEBUG_RC
  counts->packets += task->counts.packets;
#endif
#ifdef PINO_STATS
  counts->reallocs += task->counts.reallocs;
  counts->inc += task->counts.inc;
  counts->dec += task->counts.dec;
#endif
  bool ok = task->panic == NULL;
  if (out_panic != NULL) *out_panic = PINO_STR_EMPTY;
  if (!ok) {
    if (out_panic != NULL) *out_panic = pino_unpack_string(task->panic);
    else pino_drop_string_packet(&task->panic);
  } else if (out_result != NULL && task->size != 0) {
    memcpy(out_result, task->result, task->size);
  } else if (task->drop != NULL) {
    task->drop(task->result);
  }
  if (task->size > sizeof task->inline_result.bytes) {
    pino_packet_free(task->result, task->size);
  }
  return ok;
}

void pino_task_retain(PinoTask* task) { pino_atomic_add_fetch(&task->refs, 1); }

void pino_task_release(PinoTask* task) {
  if (pino_atomic_add_fetch(&task->refs, -1) != 0) return;
  if (pino_atomic_add_fetch(&task->joined, 0) == 0) pino_task_join(task, NULL, NULL);
  pino_packet_free(task, sizeof *task);
}

struct PinoChannel {
  int32_t refs;
  bool closed;
  size_t capacity, size, head, tail, count;
  unsigned char* slots;
  PinoPacketDrop drop;
#ifdef PINO_TEST_THREADS
  size_t waiters;
#endif
#ifdef _WIN32
  CRITICAL_SECTION lock;
  HANDLE not_empty, not_full;
#else
  pthread_mutex_t lock;
  pthread_cond_t not_empty, not_full;
#endif
};

#ifdef _WIN32
/* TCC's kernel32.def lacks condition variables. These manual-reset events
 * mirror the two predicates under the lock. No wake can be lost between
 * unlocking and waiting: only a competing operation can undo readiness. */
static bool chan_init(PinoChannel* ch) {
  (void)pino_monotonic_ms();
  ch->not_empty = CreateEventA(NULL, TRUE, FALSE, NULL);
  if (!ch->not_empty) return false;
  ch->not_full = CreateEventA(NULL, TRUE, TRUE, NULL);
  if (!ch->not_full) {
    CloseHandle(ch->not_empty);
    return false;
  }
  InitializeCriticalSection(&ch->lock);
  return true;
}

static void chan_destroy(PinoChannel* ch) {
  DeleteCriticalSection(&ch->lock);
  CloseHandle(ch->not_empty);
  CloseHandle(ch->not_full);
}

static void chan_lock(PinoChannel* ch) { EnterCriticalSection(&ch->lock); }
static void chan_unlock(PinoChannel* ch) { LeaveCriticalSection(&ch->lock); }

static void chan_wait_event(PinoChannel* ch, HANDLE event) {
  chan_unlock(ch);
  if (WaitForSingleObject(event, INFINITE) != WAIT_OBJECT_0) abort();
  chan_lock(ch);
}

static void chan_changed(PinoChannel* ch, bool sent) {
  if (ch->closed) {
    SetEvent(ch->not_empty);
    SetEvent(ch->not_full);
  } else if (sent) {
    if (ch->count == 1) SetEvent(ch->not_empty);
    if (ch->count == ch->capacity) ResetEvent(ch->not_full);
  } else {
    if (ch->count == ch->capacity - 1) SetEvent(ch->not_full);
    if (ch->count == 0) ResetEvent(ch->not_empty);
  }
}
#else
static bool init_space_condition(pthread_cond_t* cond) {
#ifdef __linux__
  pthread_condattr_t attr;
  if (pthread_condattr_init(&attr) != 0) return false;
  bool ok = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0 && pthread_cond_init(cond, &attr) == 0;
  pthread_condattr_destroy(&attr);
  return ok;
#else
  return pthread_cond_init(cond, NULL) == 0;
#endif
}

static bool chan_init(PinoChannel* ch) {
  if (pthread_mutex_init(&ch->lock, NULL) != 0) return false;
  if (init_space_condition(&ch->not_empty)) {
    if (init_space_condition(&ch->not_full)) return true;
    pthread_cond_destroy(&ch->not_empty);
  }
  pthread_mutex_destroy(&ch->lock);
  return false;
}

static void chan_destroy(PinoChannel* ch) {
  pthread_cond_destroy(&ch->not_empty);
  pthread_cond_destroy(&ch->not_full);
  pthread_mutex_destroy(&ch->lock);
}

static void chan_lock(PinoChannel* ch) { pthread_mutex_lock(&ch->lock); }
static void chan_unlock(PinoChannel* ch) { pthread_mutex_unlock(&ch->lock); }

static void chan_changed(PinoChannel* ch, bool sent) {
  if (ch->closed) {
    pthread_cond_broadcast(&ch->not_empty);
    pthread_cond_broadcast(&ch->not_full);
  } else {
    pthread_cond_signal(sent ? &ch->not_empty : &ch->not_full);
  }
}
#endif

#ifdef PINO_TEST_THREADS
size_t pino_chan_waiter_count(PinoChannel* ch) {
  chan_lock(ch);
  size_t count = ch->waiters;
  chan_unlock(ch);
  return count;
}
#endif

static void chan_wait(PinoChannel* ch, bool sending) {
#ifdef PINO_TEST_THREADS
  ch->waiters++;
#endif
#ifdef _WIN32
  chan_wait_event(ch, sending ? ch->not_full : ch->not_empty);
#else
  pthread_cond_wait(sending ? &ch->not_full : &ch->not_empty, &ch->lock);
#endif
#ifdef PINO_TEST_THREADS
  ch->waiters--;
#endif
}

bool pino_chan_wait_space(PinoChannel* ch, int timeout_ms) {
  chan_lock(ch);
  if (!ch->closed && ch->count == ch->capacity && timeout_ms > 0) {
#ifdef _WIN32
    chan_unlock(ch);
    DWORD status = WaitForSingleObject(ch->not_full, (DWORD)timeout_ms);
    if (status != WAIT_OBJECT_0 && status != WAIT_TIMEOUT) abort();
    chan_lock(ch);
#else
    struct timespec until;
#ifdef __linux__
    clock_gettime(CLOCK_MONOTONIC, &until);
#else
    clock_gettime(CLOCK_REALTIME, &until);
#endif
    until.tv_sec += timeout_ms / 1000;
    until.tv_nsec += (timeout_ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) {
      until.tv_sec++;
      until.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&ch->not_full, &ch->lock, &until);
#endif
  }
  bool space = !ch->closed && ch->count < ch->capacity;
  chan_unlock(ch);
  return space;
}

PinoChannel* pino_chan_try_new(int64_t capacity, size_t elem_size, PinoPacketDrop drop_elem) {
  if (capacity > 0 && elem_size != 0 && (uint64_t)capacity <= SIZE_MAX / elem_size) {
    PinoChannel* ch = pino_packet_alloc(sizeof *ch);
    if (ch != NULL) {
      ch->refs = 1;
      ch->closed = false;
#ifdef PINO_TEST_THREADS
      ch->waiters = 0;
#endif
      ch->capacity = (size_t)capacity;
      ch->size = elem_size;
      ch->head = ch->tail = ch->count = 0;
      ch->drop = drop_elem;
      ch->slots = pino_packet_alloc(ch->capacity * elem_size);
      if (ch->slots != NULL && chan_init(ch)) return ch;
      pino_packet_free(ch->slots, ch->capacity * elem_size);
      pino_packet_free(ch, sizeof *ch);
    }
  }
  return NULL;
}

PinoChannel* pino_chan_new(int64_t capacity, size_t elem_size, PinoPacketDrop drop_elem) {
  PinoChannel* ch = pino_chan_try_new(capacity, elem_size, drop_elem);
  if (!ch) pino_panic_cstr_at("Channel capacity must be positive and fit in memory.", PINO_HERE);
  return ch;
}

void pino_chan_retain(PinoChannel* ch) { pino_atomic_add_fetch(&ch->refs, 1); }

void pino_chan_release(PinoChannel* ch) {
  if (pino_atomic_add_fetch(&ch->refs, -1) != 0) return;
  /* Every waiter owns a pin, so final cleanup needs no lock. */
  if (ch->drop != NULL) {
    while (ch->count != 0) {
      ch->drop(ch->slots + ch->head * ch->size);
      if (++ch->head == ch->capacity) ch->head = 0;
      ch->count--;
    }
  }
  chan_destroy(ch);
  pino_packet_free(ch->slots, ch->capacity * ch->size);
  pino_packet_free(ch, sizeof *ch);
}

bool pino_chan_send(PinoChannel* ch, const void* elem) {
  return pino_chan_send_ex(ch, elem, NULL);
}

bool pino_chan_send_ex(PinoChannel* ch, const void* elem, bool* now_full) {
  chan_lock(ch);
  while (!ch->closed && ch->count == ch->capacity) chan_wait(ch, true);
  bool sent = !ch->closed;
  if (sent) {
    memcpy(ch->slots + ch->tail * ch->size, elem, ch->size);
    if (++ch->tail == ch->capacity) ch->tail = 0;
    ch->count++;
    chan_changed(ch, true);
  }
  if (now_full) *now_full = sent && ch->count == ch->capacity;
  chan_unlock(ch);
  return sent;
}

bool pino_chan_recv(PinoChannel* ch, void* out_elem) {
  chan_lock(ch);
  while (!ch->closed && ch->count == 0) chan_wait(ch, false);
  bool received = ch->count != 0;
  if (received) {
    memcpy(out_elem, ch->slots + ch->head * ch->size, ch->size);
    if (++ch->head == ch->capacity) ch->head = 0;
    ch->count--;
    chan_changed(ch, false);
  }
  chan_unlock(ch);
  return received;
}

int32_t pino_chan_try_recv(PinoChannel* ch, void* out) {
  chan_lock(ch);
  int32_t status = 0;
  if (ch->count != 0) {
    memcpy(out, ch->slots + ch->head * ch->size, ch->size);
    if (++ch->head == ch->capacity) ch->head = 0;
    ch->count--;
    chan_changed(ch, false);
    status = 1;
  } else if (ch->closed) {
    status = -1;
  }
  chan_unlock(ch);
  return status;
}

int32_t pino_chan_recv_timeout(PinoChannel* ch, void* out, int64_t timeout_ms) {
  if (timeout_ms <= 0) return pino_chan_try_recv(ch, out);
  chan_lock(ch);
  if (!ch->closed && ch->count == 0) {
#ifdef _WIN32
    int64_t now = pino_monotonic_ms();
    int64_t max_add = INT64_MAX - now;
    int64_t deadline = timeout_ms >= max_add ? INT64_MAX : now + timeout_ms;
    while (!ch->closed && ch->count == 0) {
      int64_t rem = deadline - now;
      if (rem <= 0) break;
      DWORD wait_ms = rem > (int64_t)0x7FFFFFFEu ? (DWORD)0x7FFFFFFEu : (DWORD)rem;
#ifdef PINO_TEST_THREADS
      ch->waiters++;
#endif
      chan_unlock(ch);
      DWORD res = WaitForSingleObject(ch->not_empty, wait_ms);
      if (res != WAIT_OBJECT_0 && res != WAIT_TIMEOUT) abort();
      chan_lock(ch);
#ifdef PINO_TEST_THREADS
      ch->waiters--;
#endif
      if (!ch->closed && ch->count == 0) {
        now = pino_monotonic_ms();
      }
    }
#else
    struct timespec until;
#ifdef __linux__
    clock_gettime(CLOCK_MONOTONIC, &until);
#else
    clock_gettime(CLOCK_REALTIME, &until);
#endif
    /* Cap to ~10 years to avoid time_t overflow on extreme timeout values. */
    int64_t clamped = timeout_ms > 315360000000LL ? 315360000000LL : timeout_ms;
    until.tv_sec += (time_t)(clamped / 1000);
    until.tv_nsec += (long)((clamped % 1000) * 1000000LL);
    if (until.tv_nsec >= 1000000000L) {
      until.tv_sec++;
      until.tv_nsec -= 1000000000L;
    }
    while (!ch->closed && ch->count == 0) {
#ifdef PINO_TEST_THREADS
      ch->waiters++;
#endif
      int rc = pthread_cond_timedwait(&ch->not_empty, &ch->lock, &until);
#ifdef PINO_TEST_THREADS
      ch->waiters--;
#endif
      if (rc == ETIMEDOUT) break;
      if (rc != 0) abort();
    }
#endif
  }
  int32_t status = 0;
  if (ch->count != 0) {
    memcpy(out, ch->slots + ch->head * ch->size, ch->size);
    if (++ch->head == ch->capacity) ch->head = 0;
    ch->count--;
    chan_changed(ch, false);
    status = 1;
  } else if (ch->closed) {
    status = -1;
  }
  chan_unlock(ch);
  return status;
}

void pino_chan_close(PinoChannel* ch) {
  chan_lock(ch);
  if (!ch->closed) {
    ch->closed = true;
    chan_changed(ch, false);
  }
  chan_unlock(ch);
}
#endif
