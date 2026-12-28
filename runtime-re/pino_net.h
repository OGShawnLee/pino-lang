/* Blocking IPv4 TCP (D-195, D-197). Socket types and OS headers stay private. */
#ifndef PINO_NET_H
#define PINO_NET_H

#include "pino_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PinoTcpListener PinoTcpListener;
typedef struct PinoTcpStream PinoTcpStream;

/* Arguments are borrowed. Success has err_kind == 0 and an owned payload.
 * Failure has PINO_IOERR_PERMISSION_DENIED or PINO_IOERR_GREMLIN and an
 * owned err_msg. Release strings with pino_str_release. */
typedef struct PinoNetResult {
  int32_t err_kind;
  PinoString err_msg;
} PinoNetResult;

typedef struct PinoTcpListenerResult {
  int32_t err_kind;
  PinoString err_msg;
  PinoTcpListener* value;
} PinoTcpListenerResult;

typedef struct PinoTcpStreamResult {
  int32_t err_kind;
  PinoString err_msg;
  PinoTcpStream* value;
} PinoTcpStreamResult;

typedef struct PinoNetAddrResult {
  int32_t err_kind;
  PinoString err_msg;
  PinoString value;
} PinoNetAddrResult;

typedef struct PinoNetReadResult {
  int32_t err_kind;
  PinoString err_msg;
  uint8_t* data; /* Free with pino_dealloc(pino_cur_alloc, data, (size_t)len). */
  int64_t len;   /* On success, NULL data and zero length mean orderly EOF. */
} PinoNetReadResult;

typedef struct PinoReadIntoResult {
  bool ok;
  int64_t n;         /* Bytes read into dst; 0 on orderly EOF. */
  int32_t err_tag;   /* 0 on success; PINO_IOERR_PERMISSION_DENIED or PINO_IOERR_GREMLIN on failure. */
  PinoString err_msg;
} PinoReadIntoResult;

PinoTcpListenerResult pino_net_listen(PinoString addr);
PinoTcpStreamResult pino_net_connect(PinoString addr);

PinoNetAddrResult pino_tcp_listener_local_addr(PinoTcpListener* listener);
PinoTcpStreamResult pino_tcp_listener_accept(PinoTcpListener* listener);
void pino_tcp_listener_close(PinoTcpListener* listener);
PinoTcpListener* pino_tcp_listener_retain(PinoTcpListener* listener);
void pino_tcp_listener_release(PinoTcpListener* listener);

PinoNetReadResult pino_tcp_stream_read(PinoTcpStream* stream, int64_t max_bytes);
/* Read directly into caller-owned dst[0..cap) with zero intermediate heap allocation.
 * On success ok is true, err_tag is 0, and n == 0 means orderly EOF. */
PinoReadIntoResult pino_tcp_stream_read_into(PinoTcpStream* stream, uint8_t* dst, int64_t cap);
PinoNetResult pino_tcp_stream_write(PinoTcpStream* stream, const uint8_t* data, int64_t len);
void pino_tcp_stream_close(PinoTcpStream* stream);
PinoTcpStream* pino_tcp_stream_retain(PinoTcpStream* stream);
void pino_tcp_stream_release(PinoTcpStream* stream);

/* HTTP shares one absolute monotonic deadline across all fragments of a phase. */
#define PINO_NET_TIMEOUT_MS 30000
int64_t pino_net_now_ms(void);
/* Receive into caller-owned storage. On success *count is zero only at EOF. */
PinoNetResult pino_tcp_stream_receive(PinoTcpStream* stream, uint8_t* data, size_t cap,
                                      int64_t deadline_ms, size_t* count);
/* Receive into caller-owned storage with a lazy relative timeout.
 * On success *count is zero only at EOF. */
PinoNetResult pino_tcp_stream_receive_timeout(PinoTcpStream* stream, uint8_t* dst, int64_t cap,
                                              int64_t timeout_ms, int64_t* count);
PinoNetReadResult pino_tcp_stream_read_deadline(PinoTcpStream* stream, int64_t max_bytes, int64_t deadline_ms);
PinoNetResult pino_tcp_stream_write_deadline(PinoTcpStream* stream, const uint8_t* data, int64_t len,
                                             int64_t deadline_ms);

#ifdef PINO_THREADS
/* Pool internals. Move a valid slot exactly once. No heap pointer crosses
 * threads. An accept poll timeout succeeds with handle == UINTPTR_MAX. */
typedef struct PinoNetRaw {
  uintptr_t handle;
  int64_t accepted_ms;
} PinoNetRaw;
PinoNetResult pino_net_accept_raw(PinoTcpListener* listener, int64_t deadline_ms, PinoNetRaw* out);
PinoTcpStream* pino_net_adopt_raw(PinoNetRaw* raw);
void pino_net_close_raw(PinoNetRaw* raw);
/* Updates the unsent suffix even on timeout so polling cannot resend bytes. */
PinoNetResult pino_net_write_progress(PinoTcpStream* stream, const uint8_t** data, int64_t* len, int64_t deadline_ms);
/* Relative budget starts on the first short or blocked send. */
PinoNetResult pino_net_write_progress_timeout(PinoTcpStream* stream, const uint8_t** data, size_t* left,
                                              int64_t timeout_ms);
/* Also report the lazy start time so subsequent polls keep the original budget. */
PinoNetResult pino_net_write_progress_poll(PinoTcpStream* stream, const uint8_t** data, size_t* left,
                                           int64_t timeout_ms, int64_t* started_ms);
#ifdef PINO_TEST_HTTP
int32_t pino_net_test_accept_count(void);
int32_t pino_net_test_open_sockets(void);
#endif
#endif

#ifdef __cplusplus
}
#endif
#endif /* PINO_NET_H */
