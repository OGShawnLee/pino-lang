/* D-197, D-202. Borrowed inputs. On success the caller owns each output string.
 * On failure only err_msg is owned. The codec never closes borrowed streams. */
#ifndef PINO_HTTP_H
#define PINO_HTTP_H
#include "pino_net.h"

#define PINO_HTTP_MAX_HEADERS 100
typedef struct PinoHttpHeader {
  PinoString name, value;
} PinoHttpHeader;

typedef struct PinoHttpMessage {
  PinoString method, target;
  int status;
  int count;
  PinoHttpHeader headers[PINO_HTTP_MAX_HEADERS];
  PinoString body;
} PinoHttpMessage;

void pino_http_release(PinoHttpMessage* msg);

PinoNetResult pino_http_encode_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                       int64_t count, PinoString body, PinoString* address, PinoString* wire);
PinoNetResult pino_http_encode_response(int64_t status, const PinoHttpHeader* headers, int64_t count,
                                        PinoString body, PinoString* wire);

/* The reader fills up to cap bytes, zero at EOF. For requests, rejection is
 * the HTTP error status to send if decoding fails. Standalone response
 * decoding assumes a body-bearing method. Use pino_http_request for HEAD. */
typedef PinoNetResult (*PinoHttpRead)(void* context, uint8_t* data, size_t cap, int64_t deadline, size_t* count);
PinoNetResult pino_http_decode(PinoHttpRead read, void* context, bool request, PinoHttpMessage* msg, int* rejection);
PinoNetResult pino_http_read_request(PinoTcpStream* stream, PinoHttpMessage* msg, int* rejection);

/* Server operations borrow the stream. Both request readers remember HEAD
 * until write_response on that stream, which advertises the validated body
 * length but sends only the headers. A rejected request is answered here
 * and returns false. Invalid responses become 500. A failed peer write never
 * terminates the listener or retries a partially sent response. */
bool pino_http_receive_request(PinoTcpStream* stream, PinoHttpMessage* msg);
void pino_http_write_response(PinoTcpStream* stream, int64_t status, const PinoHttpHeader* headers,
                              int64_t count, PinoString body);

/* HEAD requires an empty request body and returns after the response headers. */
PinoNetResult pino_http_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                int64_t count, PinoString body, PinoHttpMessage* response);
PinoNetResult pino_http_get(PinoString url, PinoHttpMessage* response);

typedef struct PinoHttpReader {
  PinoHttpRead read;
  void* context;
  int64_t deadline;
  uint8_t bytes[8192];
  size_t pos, end;
} PinoHttpReader;

#ifdef PINO_THREADS
typedef struct PinoHttpConn {
  PinoHttpReader reader;
  PinoTcpStream* stream;
  int64_t accepted_ms, poll_ms;
  const volatile int* stop;
  bool first;
  int64_t read_ms; /* Armed on the first refill after keep-alive idle. */
} PinoHttpConn;

/* The stream is borrowed throughout. On false, status zero means silent
 * close. Otherwise send the indicated error and close. Release successful
 * requests with pino_http_release. Publish stop flags atomically (0 -> 1). */
void pino_http_conn_init(PinoHttpConn* conn, PinoTcpStream* stream, int64_t accepted_ms);
bool pino_http_conn_receive(PinoHttpConn* conn, int64_t idle_ms, int64_t read_ms, int64_t stop_poll_ms,
                            const volatile int* stop_flag, PinoHttpMessage* req, bool* keep_alive, int* status);

typedef struct PinoHttpResponse {
  int64_t status;
  const PinoHttpHeader* headers;
  int64_t count;
  PinoString body;
} PinoHttpResponse;

/* Borrows the response through the last write. False means close (invalid
 * response replaced by 500, or write failure). Never retry a failed write. */
bool pino_http_write_response_ex(PinoTcpStream* stream, const PinoHttpResponse* response, bool head,
                                 bool keep_alive, int64_t deadline_ms);

typedef struct PinoHttpPoolOptions {
  int64_t workers, queue_capacity, max_keepalive_requests;
  int64_t idle_timeout_ms, read_timeout_ms, write_timeout_ms, drain_timeout_ms;
} PinoHttpPoolOptions;

#define PINO_HTTP_POOL_DEFAULTS {4, 64, 100, 5000, 30000, 30000, 30000}

/* The worker owns ctx. make returns an owned error on failure. drop runs
 * once per successful make and for any non-NULL partial context. handle
 * borrows req and supplies a borrowed response valid until finish, which
 * runs even on write failure. ready runs on the owner after all factories
 * succeed and borrows the bound address. finish and ready are optional. */
typedef struct PinoHttpPoolCallbacks {
  PinoNetResult (*make)(int64_t factory_id, void** ctx);
  void (*handle)(void* ctx, const PinoHttpMessage* req, PinoHttpResponse* response);
  void (*finish)(void* ctx);
  void (*drop)(void* ctx);
  void (*ready)(PinoString address);
} PinoHttpPoolCallbacks;

PinoNetResult pino_http_serve_pool(PinoString address, const PinoHttpPoolOptions* options,
                                   const PinoHttpPoolCallbacks* callbacks, int64_t factory_id,
                                   const volatile int* stop_flag);
#endif
#endif
