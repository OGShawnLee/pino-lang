/* Snapshot-isolated OS tasks and bounded channels (D-198).
 * Define PINO_THREADS consistently in the program and every runtime unit. */
#ifndef PINO_THREADS_H
#define PINO_THREADS_H

#include "pino_rt.h"

#ifdef PINO_THREADS
typedef struct PinoTask PinoTask;
typedef struct PinoChannel PinoChannel;

typedef void (*PinoTaskEntry)(void* ctx, void* out_result, PinoString* out_panic);
typedef void (*PinoPacketDrop)(void* slot);

/* Task results and channel slots are owned snapshot packets, never pointers
 * into a local heap. Copying the slot moves ownership. Drop callbacks receive
 * the slot address, and run only for successful results/items left unclaimed.
 * The entry takes ctx on successful start. It writes either a result or an
 * owned, nonempty diagnostic. Ordinary pino_panic_at remains process-fatal. */
PinoTask* pino_task_spawn(PinoTaskEntry entry, void* ctx, size_t result_size, PinoPacketDrop drop_result);
void pino_task_retain(PinoTask* task);
void pino_task_release(PinoTask* task);
/* Join once, then release the handle. False transfers the diagnostic to
 * out_panic. Passing NULL discards the corresponding output. */
bool pino_task_join(PinoTask* task, void* out_result, PinoString* out_panic);

/* Hold one pin per wrapper throughout any operation, including waits.
 * A failed send leaves ownership with the caller. Receive returns false
 * only after close and drain. Close is idempotent. */
PinoChannel* pino_chan_new(int64_t capacity, size_t elem_size, PinoPacketDrop drop_elem);
void pino_chan_retain(PinoChannel* ch);
void pino_chan_release(PinoChannel* ch);
bool pino_chan_send(PinoChannel* ch, const void* elem);
/* Internal enqueue snapshot. A rejected send reports false. */
bool pino_chan_send_ex(PinoChannel* ch, const void* elem, bool* now_full);
bool pino_chan_recv(PinoChannel* ch, void* out_elem);
/* Non-blocking and timed receives: return 1 (received), 0 (empty/timed out,
 * still open), or -1 (empty & closed). timeout_ms <= 0 never blocks. */
int32_t pino_chan_try_recv(PinoChannel* ch, void* out);
int32_t pino_chan_recv_timeout(PinoChannel* ch, void* out, int64_t timeout_ms);
void pino_chan_close(PinoChannel* ch);
#ifdef PINO_TEST_THREADS
size_t pino_chan_waiter_count(PinoChannel* ch);
#endif

/* A string packet copies just the visible bytes. Pack borrows the local
 * value. Unpack consumes the packet and creates a fresh local value. */
typedef struct PinoStringPacket PinoStringPacket;
PinoStringPacket* pino_pack_string(PinoString value);
PinoString pino_unpack_string(PinoStringPacket* packet);
void pino_drop_string_packet(void* slot);

/* Atomically writes line + '\n' to stderr and flushes under an OS mutex.
 * Borrows line. */
void pino_eprint_line_sync(PinoString line);

/* Runtime internals. Main initializes lazily before the first spawn. */
/* Fallible variants leave ctx/slots with the caller on startup failure. */
PinoTask* pino_task_try_spawn(PinoTaskEntry entry, void* ctx, size_t result_size, PinoPacketDrop drop_result);
PinoChannel* pino_chan_try_new(int64_t capacity, size_t elem_size, PinoPacketDrop drop_elem);
/* For a single producer: wait once, then recheck the space predicate.
 * Zero milliseconds just samples it. No slot is reserved. */
bool pino_chan_wait_space(PinoChannel* ch, int timeout_ms);
void pino_thread_run(void (*run)(void*), void* arg, PinoThreadCounts* counts);
void* pino_packet_alloc(size_t size);
void pino_packet_free(void* ptr, size_t size);
#endif
#endif
