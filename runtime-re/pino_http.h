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
#endif
