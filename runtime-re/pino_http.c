/* D-197, D-202: bounded HTTP/1.1 exchanges. No implicit redirects or content decoding. */
#if defined(PINO_THREADS) && !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "pino_http.h"

#include <stdio.h>
#include <string.h>

#ifdef PINO_THREADS
#include "pino_threads.h"
#include <signal.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#if defined(PINO_TEST_ENCODING) || defined(PINO_HTTP_UUID)
#include "pino_encoding.h"
#endif
#endif
#endif

#define LINE_LIMIT 8192
#define HEADER_LIMIT 32768
#define BODY_LIMIT 1048576
#define INVALID_REQUEST "Invalid HTTP request."
#define INVALID_RESPONSE "Invalid HTTP response."
#define FAIL(s) ((PinoNetResult){PINO_IOERR_GREMLIN, PINO_STR_LIT(s)})
#define OK ((PinoNetResult){0, PINO_STR_EMPTY})

static bool utf8(const char* p, size_t len) {
  const char* end = p + len;
  while (p < end) {
    int used;
    if (pino_utf8_decode(p, end, &used) == 0xfffd && used == 1) return false;
    p += used;
  }
  return true;
}

static bool field_text(const char* p, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if ((unsigned char)p[i] < 32 || p[i] == 127) return false;
  }
  return utf8(p, len);
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool named(const char* p, size_t n, const char* name) {
  if (n != strlen(name)) return false;
  for (size_t i = 0; i < n; i++) if (lower(p[i]) != name[i]) return false;
  return true;
}

static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool alnum_ascii(char c) { return digit(c) || (lower(c) >= 'a' && lower(c) <= 'z'); }
static bool http_hex_digit(char c) { return digit(c) || (lower(c) >= 'a' && lower(c) <= 'f'); }

static bool token(const char* p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (!alnum_ascii(p[i]) && (!p[i] || !strchr("!#$%&'*+-.^_~|`", p[i]))) return false;
  }
  return n != 0;
}

static bool authority(const char* p, size_t n) {
  size_t i = 0;
  while (i < n && p[i] != ':') {
    size_t start = i;
    if (!alnum_ascii(p[i])) return false;
    while (i < n && (alnum_ascii(p[i]) || p[i] == '-')) i++;
    if (i - start > 63 || p[i - 1] == '-') return false;
    if (i < n && p[i] == '.') i++;
    else break;
  }
  if (!i || i > 254) return false;
  if (i == n) return true;
  if (p[i++] != ':') return false;
  int port = 0;
  for (; i < n; i++) {
    if (!digit(p[i])) return false;
    port = port * 10 + p[i] - '0';
    if (port > 65535) return false;
  }
  return port != 0;
}

static bool target(const char* p, size_t n) {
  if (!n || *p != '/') return false;
  for (size_t i = 1; i < n; i++) {
    if (p[i] == '%') {
      if (i + 2 >= n || !http_hex_digit(p[i + 1]) || !http_hex_digit(p[i + 2])) return false;
      i += 2;
    } else if (!alnum_ascii(p[i]) && (!p[i] || !strchr("-._~!$&'()*+,;=:@/?", p[i]))) return false;
  }
  return true;
}

static bool method_ok(const char* p, size_t n) {
  switch (n) {
    case 3: return !memcmp(p, "GET", 3) || !memcmp(p, "PUT", 3);
    case 4: return !memcmp(p, "POST", 4) || !memcmp(p, "HEAD", 4);
    case 5: return !memcmp(p, "PATCH", 5);
    case 6: return !memcmp(p, "DELETE", 6);
    case 7: return !memcmp(p, "OPTIONS", 7);
    default: return false;
  }
}

static bool head_request(PinoString method) { return pino_str_eq(method, PINO_STR_LIT("HEAD")); }
static bool no_body(int64_t status) { return status == 204 || status == 304; }

/* Construct the header block separately so even invalid user fields cannot
 * grow the output beyond the cap. Allocate only the bytes sent on the wire. */
static bool append(char* block, size_t* used, const char* bytes, size_t n) {
  if (n > HEADER_LIMIT - *used) return false;
  memcpy(block + *used, bytes, n);
  *used += n;
  return true;
}

static bool format_headers(char* block, size_t* size, const char* host, size_t host_len, bool omit_length,
                           bool keep_alive, const PinoHttpHeader* headers, int64_t count, PinoString body) {
  char length[32];
  size_t used = 0, len = (size_t)pino_str_len(&body);
  int reserved = 1 + (host != NULL) + !omit_length;
  if (count < 0 || count > PINO_HTTP_MAX_HEADERS - reserved || len > BODY_LIMIT ||
      (omit_length && len) || !utf8(pino_str_data(&body), len)) return false;
  if (host && (!append(block, &used, "Host: ", 6) || !append(block, &used, host, host_len) ||
               !append(block, &used, "\r\n", 2))) return false;
  const char* connection = "Connection: close\r\n";
  size_t connection_len = 19;
#ifdef PINO_THREADS
  if (keep_alive) {
    connection = "Connection: keep-alive\r\n";
    connection_len = 24;
  }
#else
  (void)keep_alive;
#endif
  if (!append(block, &used, connection, connection_len)) return false;
  if (!omit_length) {
    int n = snprintf(length, sizeof length, "Content-Length: %d\r\n", (int)len);
    if (n < 0 || !append(block, &used, length, (size_t)n)) return false;
  }
  for (int i = 0; i < count; i++) {
    const char* name = pino_str_data(&headers[i].name);
    const char* value = pino_str_data(&headers[i].value);
    size_t n = (size_t)pino_str_len(&headers[i].name), v = (size_t)pino_str_len(&headers[i].value);
    if (n > HEADER_LIMIT || v > HEADER_LIMIT || !token(name, n) || !field_text(value, v) ||
        named(name, n, "host") || named(name, n, "connection") || named(name, n, "content-length") ||
        named(name, n, "transfer-encoding") || !append(block, &used, name, n) ||
        !append(block, &used, ": ", 2) || !append(block, &used, value, v) || !append(block, &used, "\r\n", 2)) return false;
  }
  if (!append(block, &used, "\r\n", 2)) return false;
  *size = used;
  return true;
}

static bool encode(const char* line, size_t line_len, const char* host, size_t host_len, bool omit_length, bool head,
                   const PinoHttpHeader* headers, int64_t count, PinoString body, PinoString* wire) {
  char block[HEADER_LIMIT];
  size_t used, len = head ? 0 : (size_t)pino_str_len(&body);
  if (!format_headers(block, &used, host, host_len, omit_length, false, headers, count, body)) return false;
  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)(line_len + used + len));
  memcpy(buf->data, line, line_len);
  memcpy(buf->data + line_len, block, used);
  if (len) memcpy(buf->data + line_len + used, pino_str_data(&body), len);
  *wire = pino_strbuf_seal(buf, buf->cap);
  return true;
}

PinoNetResult pino_http_encode_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                       int64_t count, PinoString body, PinoString* address, PinoString* wire) {
  const char* p = pino_str_data(&url);
  const char* verb = pino_str_data(&method);
  size_t n = (size_t)pino_str_len(&url), m = (size_t)pino_str_len(&method);
  if (n < 8 || n > HEADER_LIMIT + LINE_LIMIT || !named(p, 7, "http://") || !method_ok(verb, m)) return FAIL(INVALID_REQUEST);
  if (head_request(method) && pino_str_len(&body)) return FAIL(INVALID_REQUEST);
  size_t k = 7;
  while (k < n && p[k] != '/' && p[k] != '?') k++;
  const char* host = p + 7;
  size_t h = k - 7;
  if (!authority(host, h)) return FAIL(INVALID_REQUEST);
  char line[LINE_LIMIT + 2];
  size_t path = m + 1, slash = k == n || p[k] == '?', t = slash + n - k;
  if (path + t + 9 > LINE_LIMIT) return FAIL(INVALID_REQUEST);
  memcpy(line, verb, m);
  line[m] = ' ';
  if (slash) line[path] = '/';
  memcpy(line + path + slash, p + k, n - k);
  if (!target(line + path, t)) return FAIL(INVALID_REQUEST);
  memcpy(line + path + t, " HTTP/1.1\r\n", 11);
  if (!encode(line, path + t + 11, host, h, false, false, headers, count, body, wire)) return FAIL(INVALID_REQUEST);
  if (memchr(host, ':', h)) *address = pino_str_from_bytes(host, (int64_t)h);
  else {
    char addr[257];
    memcpy(addr, host, h);
    memcpy(addr + h, ":80", 3);
    *address = pino_str_from_bytes(addr, (int64_t)h + 3);
  }
  return OK;
}

static const char* reason_phrase(int status) {
  switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Entity";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return "";
  }
}

static PinoNetResult encode_response(int64_t status, const PinoHttpHeader* headers, int64_t count,
                                     PinoString body, bool head, PinoString* wire) {
  if (status < 200 || status > 599) return FAIL(INVALID_RESPONSE);
  if (!count && !pino_str_len(&body)) {
#define EMPTY_REPLY(code, reason) \
    case code: \
      *wire = PINO_STR_LIT("HTTP/1.1 " #code " " reason "\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"); \
      return OK
    switch ((int)status) {
      EMPTY_REPLY(400, "Bad Request");
      EMPTY_REPLY(408, "Request Timeout");
      EMPTY_REPLY(413, "Payload Too Large");
      EMPTY_REPLY(431, "Request Header Fields Too Large");
      EMPTY_REPLY(500, "Internal Server Error");
      EMPTY_REPLY(501, "Not Implemented");
    }
#undef EMPTY_REPLY
  }
  char line[64];
  int n = snprintf(line, sizeof line, "HTTP/1.1 %d %s\r\n", (int)status, reason_phrase((int)status));
  if (n < 0 || (size_t)n >= sizeof line ||
      !encode(line, (size_t)n, NULL, 0, no_body(status), head, headers, count, body, wire))
    return FAIL(INVALID_RESPONSE);
  return OK;
}

PinoNetResult pino_http_encode_response(int64_t status, const PinoHttpHeader* headers, int64_t count,
                                        PinoString body, PinoString* wire) {
  return encode_response(status, headers, count, body, false, wire);
}

void pino_http_release(PinoHttpMessage* msg) {
  pino_str_release(msg->method);
  pino_str_release(msg->target);
  pino_str_release(msg->body);
  for (int i = 0; i < msg->count; i++) {
    pino_str_release(msg->headers[i].name);
    pino_str_release(msg->headers[i].value);
  }
}

typedef PinoHttpReader HttpReader;

static PinoNetResult refill(HttpReader* in) {
  in->pos = 0;
  return in->read(in->context, in->bytes, sizeof in->bytes, in->deadline, &in->end);
}

static bool start_line(PinoHttpMessage* msg, bool request, const char* p, size_t n, int* rejection) {
  if (!request) {
    if (n < 13 || memcmp(p, "HTTP/1.1 ", 9) || p[9] < '2' || p[9] > '5' ||
        !digit(p[10]) || !digit(p[11]) || p[12] != ' ' || !field_text(p + 13, n - 13)) return false;
    msg->status = (p[9] - '0') * 100 + (p[10] - '0') * 10 + p[11] - '0';
    return true;
  }
  const char* space = memchr(p, ' ', n);
  if (!space || n < 12 || memcmp(p + n - 9, " HTTP/1.1", 9)) return false;
  size_t m = (size_t)(space - p);
  if (m + 10 >= n || !token(p, m) || !target(space + 1, n - m - 10)) return false;
  if (!method_ok(p, m)) {
    *rejection = 501;
    return false;
  }
  msg->method = pino_str_from_bytes(p, (int64_t)m);
  msg->target = pino_str_from_bytes(space + 1, (int64_t)(n - m - 10));
  return true;
}

typedef enum HttpFrame { HTTP_REQUEST, HTTP_RESPONSE, HTTP_HEAD_RESPONSE } HttpFrame;

static bool header(PinoHttpMessage* msg, char* p, size_t n, HttpFrame frame, bool* host, int* length, int* rejection) {
  char* colon = memchr(p, ':', n);
  if (!colon || !token(p, (size_t)(colon - p))) return false;
  size_t k = (size_t)(colon - p);
  for (size_t i = 0; i < k; i++) p[i] = lower(p[i]);
  const char* value = colon + 1;
  const char* end = p + n;
  while (value < end && *value == ' ') value++;
  while (value < end && end[-1] == ' ') end--;
  size_t v = (size_t)(end - value);
  if (!field_text(value, v)) return false;
  if (named(p, k, "transfer-encoding")) {
    *rejection = 501;
    return false;
  }
  if (frame == HTTP_REQUEST && named(p, k, "host")) {
    if (*host || !authority(value, v)) return false;
    *host = true;
  }
  if (named(p, k, "content-length")) {
    if (*length >= 0 || !v) return false;
    uint64_t bytes = 0;
    for (size_t i = 0; i < v; i++) {
      if (!digit(value[i])) return false;
      unsigned d = (unsigned)(value[i] - '0');
      if (bytes > (UINT64_MAX - d) / 10) return false;
      bytes = bytes * 10 + d;
      if (frame != HTTP_HEAD_RESPONSE && bytes > BODY_LIMIT) {
        *rejection = 413;
        return false;
      }
    }
    /* HEAD advertises representation size, not bytes to allocate or read. */
    *length = frame == HTTP_HEAD_RESPONSE ? 0 : (int)bytes;
  }
  PinoHttpHeader* h = &msg->headers[msg->count++];
  h->name = pino_str_from_bytes(p, (int64_t)k);
  h->value = pino_str_from_bytes(value, (int64_t)v);
  return true;
}

static PinoNetResult read_body(HttpReader* in, int length, PinoHttpMessage* msg, PinoNetResult invalid) {
  size_t used = 0, cap = length < 0 ? sizeof in->bytes : (size_t)length;
  if (!cap) return OK;
  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)cap);
  while (length < 0 || used < cap) {
    if (in->pos == in->end) {
      PinoNetResult r = refill(in);
      if (r.err_kind) {
        pino_str_free_buf(buf);
        return r;
      }
      if (!in->end) break;
    }
    size_t n = in->end - in->pos;
    if (length >= 0 && n > cap - used) n = cap - used;
    if (used + n > BODY_LIMIT) {
      pino_str_free_buf(buf);
      return invalid;
    }
    if (used + n > cap) {
      size_t next = cap * 2;
      if (next > BODY_LIMIT) next = BODY_LIMIT;
      buf = PINO_REALLOC(pino_cur_alloc, buf, sizeof *buf + cap + 1,
                         sizeof *buf + next + 1, "string buffer");
      cap = next;
      buf->cap = (int64_t)cap;
    }
    memcpy(buf->data + used, in->bytes + in->pos, n);
    used += n;
    in->pos += n;
  }
  if ((length >= 0 && used != cap) || !utf8(buf->data, used)) {
    pino_str_free_buf(buf);
    return invalid;
  }
  msg->body = pino_strbuf_seal(buf, (int64_t)used);
  return OK;
}

static PinoNetResult decode(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg, int* rejection) {
  bool request = frame == HTTP_REQUEST;
  PinoNetResult invalid = request ? FAIL(INVALID_REQUEST) : FAIL(INVALID_RESPONSE);
  char line[HEADER_LIMIT];
  int length = -1;
  bool first = true, host = false, cr = false;
  size_t n = 0, total = 0;
  for (;;) {
    if (in->pos == in->end) {
      PinoNetResult r = refill(in);
      if (r.err_kind) return r;
      if (!in->end) return invalid;
    }
    char c = (char)in->bytes[in->pos++];
    if (!first && ++total > HEADER_LIMIT) {
      *rejection = 431;
      return invalid;
    }
    if (!cr) {
      if (c == '\r') cr = true;
      else {
        if (c == '\n' || (first && n == LINE_LIMIT)) return invalid;
        line[n++] = c;
      }
      continue;
    }
    if (c != '\n') return invalid;
    if (first) {
      if (!start_line(msg, request, line, n, rejection)) return invalid;
      first = false;
    } else if (!n) break;
    else if (msg->count == PINO_HTTP_MAX_HEADERS) {
      *rejection = 431;
      return invalid;
    } else if (!header(msg, line, n, frame, &host, &length, rejection)) return invalid;
    n = 0;
    cr = false;
  }
  if (request && !host) return invalid;
  if (frame == HTTP_HEAD_RESPONSE || (request && length < 0) || no_body(msg->status)) return OK;
  return read_body(in, length, msg, invalid);
}

static PinoNetResult read_frame(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg, int* rejection) {
  *rejection = 400;
  memset(msg, 0, sizeof *msg);
  PinoNetResult r = decode(in, frame, msg, rejection);
  if (r.err_kind) {
    pino_http_release(msg);
    if (pino_str_eq(r.err_msg, PINO_STR_LIT("The connection timed out."))) *rejection = 408;
  }
  return r;
}

static PinoNetResult decode_frame(PinoHttpRead read, void* context, HttpFrame frame, PinoHttpMessage* msg, int* rejection) {
  HttpReader in = {read, context, pino_net_now_ms() + PINO_NET_TIMEOUT_MS, {0}, 0, 0};
  return read_frame(&in, frame, msg, rejection);
}

PinoNetResult pino_http_decode(PinoHttpRead read, void* context, bool request, PinoHttpMessage* msg, int* rejection) {
  return decode_frame(read, context, request ? HTTP_REQUEST : HTTP_RESPONSE, msg, rejection);
}

static PinoNetResult receive(void* stream, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  return pino_tcp_stream_receive(stream, data, cap, deadline, count);
}

/* PinoRcHeader is the first member of PinoTcpStream (pino_net.c). Reserve a
 * stream-local flag for the pending reply: generated writers receive only
 * the stream and response fields, and handlers can nest other exchanges. */
#define HTTP_PENDING_HEAD (1u << 15)

PinoNetResult pino_http_read_request(PinoTcpStream* stream, PinoHttpMessage* msg, int* rejection) {
  PinoRcHeader* hdr = (PinoRcHeader*)stream;
  hdr->flags &= ~HTTP_PENDING_HEAD;
  PinoNetResult r = pino_http_decode(receive, stream, true, msg, rejection);
  if (!r.err_kind && head_request(msg->method)) hdr->flags |= HTTP_PENDING_HEAD;
  return r;
}

void pino_http_write_response(PinoTcpStream* stream, int64_t status, const PinoHttpHeader* headers,
                              int64_t count, PinoString body) {
  PinoString wire;
  PinoRcHeader* hdr = (PinoRcHeader*)stream;
  bool head = (hdr->flags & HTTP_PENDING_HEAD) != 0;
  hdr->flags &= ~HTTP_PENDING_HEAD;
  PinoNetResult r = encode_response(status, headers, count, body, head, &wire);
  if (r.err_kind) {
    pino_str_release(r.err_msg);
    r = pino_http_encode_response(500, NULL, 0, PINO_STR_EMPTY, &wire);
    if (r.err_kind) {
      pino_str_release(r.err_msg);
      return;
    }
  }
  r = pino_tcp_stream_write(stream, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
  pino_str_release(wire);
  pino_str_release(r.err_msg);
}

bool pino_http_receive_request(PinoTcpStream* stream, PinoHttpMessage* msg) {
  int rejection;
  PinoNetResult r = pino_http_read_request(stream, msg, &rejection);
  if (!r.err_kind) return true;
  pino_str_release(r.err_msg);
  pino_http_write_response(stream, rejection, NULL, 0, PINO_STR_EMPTY);
  return false;
}

PinoNetResult pino_http_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                int64_t count, PinoString body, PinoHttpMessage* response) {
  PinoString addr, wire;
  PinoNetResult r = pino_http_encode_request(method, url, headers, count, body, &addr, &wire);
  if (r.err_kind) return r;
  PinoTcpStreamResult conn = pino_net_connect(addr);
  pino_str_release(addr);
  if (conn.err_kind) {
    pino_str_release(wire);
    return (PinoNetResult){conn.err_kind, conn.err_msg};
  }
  r = pino_tcp_stream_write(conn.value, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
  pino_str_release(wire);
  if (!r.err_kind) {
    int ignored;
    HttpFrame frame = head_request(method) ? HTTP_HEAD_RESPONSE : HTTP_RESPONSE;
    r = decode_frame(receive, conn.value, frame, response, &ignored);
  }
  pino_tcp_stream_release(conn.value);
  return r;
}

PinoNetResult pino_http_get(PinoString url, PinoHttpMessage* response) {
  return pino_http_request(PINO_STR_LIT("GET"), url, NULL, 0, PINO_STR_EMPTY, response);
}

#ifdef PINO_THREADS
#define HTTP_POLL_MS 50

static bool http_stopped(const volatile int* flag) {
  if (!flag) return false;
#ifdef __TINYC__
  /* Aligned int loads are atomic on x86. Keep subsequent reads after it. */
  int value;
  __asm__ __volatile__("movl %1, %0" : "=r"(value) : "m"(*flag) : "memory");
  return value != 0;
#else
  return __atomic_load_n(flag, __ATOMIC_ACQUIRE) != 0;
#endif
}

static bool http_timeout(PinoNetResult r) {
  return r.err_kind && pino_str_eq(r.err_msg, PINO_STR_LIT("The connection timed out."));
}

static PinoNetResult conn_read(void* ctx, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  PinoHttpConn* conn = ctx;
  for (;;) {
    if (http_stopped(conn->stop)) {
      *count = 0;
      return OK;
    }
    int64_t until = pino_net_now_ms() + conn->poll_ms;
    if (!conn->stop || until > deadline) until = deadline;
    PinoNetResult r = pino_tcp_stream_receive(conn->stream, data, cap, until, count);
    if (until == deadline || !http_timeout(r)) return r;
    pino_str_release(r.err_msg);
  }
}

void pino_http_conn_init(PinoHttpConn* conn, PinoTcpStream* stream, int64_t accepted_ms) {
  conn->reader.read = conn_read;
  conn->reader.context = conn;
  conn->reader.pos = conn->reader.end = 0;
  conn->stream = stream;
  conn->accepted_ms = accepted_ms;
  conn->first = true;
}

static bool connection_close(const PinoHttpMessage* req) {
  for (int i = 0; i < req->count; i++) {
    const PinoHttpHeader* h = &req->headers[i];
    if (!pino_str_eq(h->name, PINO_STR_LIT("connection"))) continue;
    const char* p = pino_str_data(&h->value);
    size_t n = (size_t)pino_str_len(&h->value), start = 0;
    while (start < n) {
      size_t end = start;
      while (end < n && p[end] != ',') end++;
      size_t next = end + 1;
      while (start < end && p[start] == ' ') start++;
      while (end > start && p[end - 1] == ' ') end--;
      if (named(p + start, end - start, "close")) return true;
      start = next;
    }
  }
  return false;
}

bool pino_http_conn_receive(PinoHttpConn* conn, int64_t idle_ms, int64_t read_ms, int64_t stop_poll_ms,
                            const volatile int* stop_flag, PinoHttpMessage* req, bool* keep_alive, int* status) {
  HttpReader* in = &conn->reader;
  *status = 0;
  *keep_alive = false;
  if (http_stopped(stop_flag)) return false;
  conn->stop = stop_flag;
  conn->poll_ms = stop_poll_ms > 0 && stop_poll_ms <= 100 ? stop_poll_ms : HTTP_POLL_MS;
  if (idle_ms <= 0 || idle_ms > PINO_NET_TIMEOUT_MS || read_ms <= 0 || read_ms > PINO_NET_TIMEOUT_MS) return false;

  /* Only the first read includes queue time. On reuse, buffered input or
   * the first byte ends idle time and starts a single new phase deadline. */
  if (conn->first) in->deadline = conn->accepted_ms + read_ms;
  else in->deadline = pino_net_now_ms() + idle_ms;
  if (in->pos == in->end) {
    PinoNetResult first = refill(in);
    if (first.err_kind || !in->end) {
      if (conn->first && http_timeout(first) && !http_stopped(stop_flag)) *status = 408;
      pino_str_release(first.err_msg);
      return false;
    }
  }
  if (!conn->first) in->deadline = pino_net_now_ms() + read_ms;
  conn->first = false;
  int rejection;
  PinoNetResult r = read_frame(in, HTTP_REQUEST, req, &rejection);
  if (r.err_kind) {
    if (!http_stopped(stop_flag)) *status = rejection;
    pino_str_release(r.err_msg);
    return false;
  }
  if (http_stopped(stop_flag)) {
    pino_http_release(req);
    return false;
  }
  *keep_alive = !connection_close(req);
  return true;
}

typedef struct HttpDrain {
  int active;
  int64_t deadline; /* Published before the owner sets active. */
} HttpDrain;

static bool http_send(PinoTcpStream* stream, const char* bytes, int64_t len, int64_t deadline,
                      const HttpDrain* drain) {
  const uint8_t* data = (const uint8_t*)bytes;
  while (len) {
    int64_t until = deadline;
    if (drain) {
      if (http_stopped(&drain->active)) {
        if (deadline > drain->deadline) deadline = drain->deadline;
        until = deadline;
      } else {
        int64_t poll = pino_net_now_ms() + HTTP_POLL_MS;
        if (until > poll) until = poll;
      }
    }
    PinoNetResult r = pino_net_write_progress(stream, &data, &len, until);
    if (!r.err_kind) return true;
    bool retry = until < deadline && http_timeout(r);
    pino_str_release(r.err_msg);
    if (!retry) return false;
  }
  return true;
}

/* Validate everything before the first write. A failed send may have sent
 * a prefix, so only validation failures can be replaced with a 500. */
static bool write_borrowed(PinoTcpStream* stream, const PinoHttpResponse* resp, bool head,
                           bool keep_alive, int64_t deadline, const HttpDrain* drain) {
  char block[64 + HEADER_LIMIT];
  size_t used;
  int n = -1;
  if (resp->status >= 200 && resp->status <= 599 && (!resp->count || resp->headers)) {
    n = snprintf(block, 64, "HTTP/1.1 %d %s\r\n", (int)resp->status, reason_phrase((int)resp->status));
  }
  if (n < 0 || n >= 64 || !format_headers(block + n, &used, NULL, 0, no_body(resp->status), keep_alive,
                                          resp->headers, resp->count, resp->body)) {
    PinoString wire;
    PinoNetResult r = pino_http_encode_response(500, NULL, 0, PINO_STR_EMPTY, &wire);
    if (!r.err_kind) {
      http_send(stream, pino_str_data(&wire), pino_str_len(&wire), deadline, drain);
      pino_str_release(wire);
    }
    pino_str_release(r.err_msg);
    return false;
  }
  used += (size_t)n;
  int64_t body_len = head ? 0 : pino_str_len(&resp->body);
  /* Bound the copy even though the header scratch space is much larger. */
  if (body_len > 0 && used < 4096 && (uint64_t)body_len <= 4096 - used) {
    memcpy(block + used, pino_str_data(&resp->body), (size_t)body_len);
    used += (size_t)body_len;
    body_len = 0;
  }
  if (!http_send(stream, block, (int64_t)used, deadline, drain)) return false;
  return !body_len || http_send(stream, pino_str_data(&resp->body), body_len, deadline, drain);
}

bool pino_http_write_response_ex(PinoTcpStream* stream, const PinoHttpResponse* response, bool head,
                                 bool keep_alive, int64_t deadline_ms) {
  return write_borrowed(stream, response, head, keep_alive, deadline_ms, NULL);
}

/* Handler state has process lifetime. A late console callback must never
 * dereference a returned pool frame. Only one owner installs handlers. */
static int32_t pool_owners;
static volatile sig_atomic_t pool_signal;

static void http_signal(int sig) {
  (void)sig;
#ifdef __TINYC__
  pool_signal = 1;
#else
  __atomic_store_n(&pool_signal, 1, __ATOMIC_RELEASE);
#endif
}

#ifdef _WIN32
static BOOL WINAPI http_console(DWORD event) {
  if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && event != CTRL_CLOSE_EVENT &&
      event != CTRL_LOGOFF_EVENT && event != CTRL_SHUTDOWN_EVENT) return FALSE;
  http_signal(0);
  return TRUE;
}

typedef struct HttpSignals {
  void (*interrupt)(int);
  void (*terminate)(int);
} HttpSignals;

static bool install_signals(HttpSignals* saved) {
  saved->interrupt = signal(SIGINT, http_signal);
  if (saved->interrupt == SIG_ERR) return false;
  saved->terminate = signal(SIGTERM, http_signal);
  if (saved->terminate != SIG_ERR) {
    if (SetConsoleCtrlHandler(http_console, TRUE)) return true;
    signal(SIGTERM, saved->terminate);
  }
  signal(SIGINT, saved->interrupt);
  return false;
}

static void restore_signals(HttpSignals* saved) {
  SetConsoleCtrlHandler(http_console, FALSE);
  signal(SIGTERM, saved->terminate);
  signal(SIGINT, saved->interrupt);
}
#else
typedef struct HttpSignals {
  struct sigaction interrupt, terminate;
} HttpSignals;

static bool install_signals(HttpSignals* saved) {
  struct sigaction action = {0};
  action.sa_handler = http_signal;
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGINT, &action, &saved->interrupt) != 0) return false;
  if (sigaction(SIGTERM, &action, &saved->terminate) == 0) return true;
  sigaction(SIGINT, &saved->interrupt, NULL);
  return false;
}

static void restore_signals(HttpSignals* saved) {
  sigaction(SIGTERM, &saved->terminate, NULL);
  sigaction(SIGINT, &saved->interrupt, NULL);
}
#endif

typedef struct HttpPool {
  PinoHttpPoolOptions options;
  PinoHttpPoolCallbacks callbacks;
  int64_t factory_id;
  const volatile int* stop;
  PinoChannel* queue;
  volatile int32_t queue_full;
  PinoChannel* ready;
  HttpDrain drain;
} HttpPool;

typedef struct HttpStartup {
  int32_t kind;
  PinoStringPacket* message;
} HttpStartup;

static bool pool_stopping(HttpPool* pool) {
  return http_stopped(&pool->drain.active) || http_stopped(pool->stop) || http_stopped(&pool_signal);
}

static void serve_peer(HttpPool* pool, void* ctx, PinoNetRaw* raw) {
  PinoTcpStream* stream = pino_net_adopt_raw(raw);
  PinoHttpConn conn;
  pino_http_conn_init(&conn, stream, raw->accepted_ms);
  const PinoHttpPoolOptions* o = &pool->options;
  for (int64_t left = o->max_keepalive_requests; left > 0 && !pool_stopping(pool); left--) {
    PinoHttpMessage req;
    bool reuse;
    int rejection;
    if (!pino_http_conn_receive(&conn, o->idle_timeout_ms, o->read_timeout_ms, HTTP_POLL_MS,
                                &pool->drain.active, &req, &reuse, &rejection)) {
      if (rejection && !pool_stopping(pool)) {
        PinoHttpResponse error = {rejection, NULL, 0, PINO_STR_EMPTY};
        write_borrowed(stream, &error, false, false, pino_net_now_ms() + o->write_timeout_ms, &pool->drain);
      }
      break;
    }
    if (pool_stopping(pool)) {
      pino_http_release(&req);
      break;
    }
    PinoHttpResponse resp = {0};
    pool->callbacks.handle(ctx, &req, &resp);
    /* A dequeue can precede the owner's wakeup. Confirm pressure only
     * while the owner has marked the queue full. */
    reuse = reuse && left > 1 && !pool_stopping(pool) &&
            (!http_stopped(&pool->queue_full) || pino_chan_wait_space(pool->queue, 0));
    bool sent = write_borrowed(stream, &resp, head_request(req.method), reuse,
                               pino_net_now_ms() + o->write_timeout_ms, &pool->drain);
    if (pool->callbacks.finish) pool->callbacks.finish(ctx);
    pino_http_release(&req);
    if (!sent || !reuse) break;
  }
  pino_tcp_stream_release(stream);
}

static void pool_worker(void* arg, void* result, PinoString* panic) {
  (void)result;
  (void)panic;
  HttpPool* pool = arg;
  void* ctx = NULL;
  PinoNetResult made = pool->callbacks.make(pool->factory_id, &ctx);
  HttpStartup startup = {made.err_kind, NULL};
  if (made.err_kind) startup.message = pino_pack_string(made.err_msg);
  pino_str_release(made.err_msg);
  pino_chan_send(pool->ready, &startup);
  if (!made.err_kind) {
    PinoNetRaw raw;
    while (pino_chan_recv(pool->queue, &raw)) {
      if (pool_stopping(pool)) {
        pino_net_close_raw(&raw);
        break;
      }
      serve_peer(pool, ctx, &raw);
    }
  }
  if (!made.err_kind || ctx) pool->callbacks.drop(ctx);
}

static PinoNetResult run_pool(HttpPool* pool, PinoTcpListener* listener, PinoTask** tasks) {
  PinoNetResult result = OK;
  int64_t started = 0;
  for (; started < pool->options.workers; started++) {
    tasks[started] = pino_task_try_spawn(pool_worker, pool, 0, NULL);
    if (!tasks[started]) {
      result = FAIL("Could not start an HTTP worker.");
      break;
    }
  }
  /* One packet per started task, even if a later start failed. The queue
   * remains empty until every worker has published a successful factory. */
  for (int64_t i = 0; i < started; i++) {
    HttpStartup startup;
    pino_chan_recv(pool->ready, &startup);
    if (startup.kind) {
      if (result.err_kind) pino_drop_string_packet(&startup.message);
      else result = (PinoNetResult){startup.kind, pino_unpack_string(startup.message)};
    }
  }
  if (!result.err_kind && !pool_stopping(pool) && pool->callbacks.ready) {
    PinoNetAddrResult addr = pino_tcp_listener_local_addr(listener);
    if (addr.err_kind) result = (PinoNetResult){addr.err_kind, addr.err_msg};
    else {
      pool->callbacks.ready(addr.value);
      pino_str_release(addr.value);
    }
  }
  while (!result.err_kind && !pool_stopping(pool)) {
    PinoNetRaw raw;
    result = pino_net_accept_raw(listener, pino_net_now_ms() + HTTP_POLL_MS, &raw);
    if (result.err_kind || raw.handle == UINTPTR_MAX) continue;
    bool now_full;
    if (pool_stopping(pool) || !pino_chan_send_ex(pool->queue, &raw, &now_full)) {
      pino_net_close_raw(&raw);
      break;
    }
    /* Only this producer can fill the initially empty FIFO. Reserve space
     * for the next accept and publish only transitions into/out of pressure. */
    if (now_full) {
      pino_atomic_add_fetch(&pool->queue_full, 1);
      while (!pool_stopping(pool) && !pino_chan_wait_space(pool->queue, HTTP_POLL_MS)) {}
      pino_atomic_add_fetch(&pool->queue_full, -1);
    }
  }
  pool->drain.deadline = pino_net_now_ms() + pool->options.drain_timeout_ms;
  pino_atomic_add_fetch(&pool->drain.active, 1);
  pino_tcp_listener_close(listener);
  pino_chan_close(pool->queue);
  PinoNetRaw raw;
  while (pino_chan_recv(pool->queue, &raw)) pino_net_close_raw(&raw);
  for (int64_t i = 0; i < started; i++) {
    pino_task_join(tasks[i], NULL, NULL);
    pino_task_release(tasks[i]);
  }
  return result;
}

static bool valid_phase(int64_t ms) { return ms > 0 && ms <= PINO_NET_TIMEOUT_MS; }

PinoNetResult pino_http_serve_pool(PinoString address, const PinoHttpPoolOptions* o,
                                   const PinoHttpPoolCallbacks* callbacks, int64_t factory_id,
                                   const volatile int* stop_flag) {
  if (!o || !callbacks || !callbacks->make || !callbacks->handle || !callbacks->drop ||
      o->workers <= 0 || (uint64_t)o->workers > SIZE_MAX / sizeof(PinoTask*) ||
      (uint64_t)o->workers > SIZE_MAX / sizeof(HttpStartup) || o->queue_capacity <= 0 ||
      (uint64_t)o->queue_capacity > SIZE_MAX / sizeof(PinoNetRaw) || o->max_keepalive_requests <= 0 ||
      !valid_phase(o->idle_timeout_ms) || !valid_phase(o->read_timeout_ms) ||
      !valid_phase(o->write_timeout_ms) || !valid_phase(o->drain_timeout_ms)) {
    return FAIL("Invalid HTTP pool options.");
  }
  if (pino_atomic_add_fetch(&pool_owners, 1) != 1) {
    pino_atomic_add_fetch(&pool_owners, -1);
    return FAIL("An HTTP pool is already running.");
  }
  pool_signal = 0;
  PinoTcpListenerResult bound = pino_net_listen(address);
  PinoNetResult result = {bound.err_kind, bound.err_msg};
  if (bound.value) {
    (void)pino_net_now_ms();
#if defined(_WIN32) && defined(PINO_ENCODING_H)
    /* Prime the optional UUID provider before concurrent first use on TCC. */
    pino_str_release(pino_uuid_v4());
#endif
    HttpPool pool = {0};
    pool.options = *o;
    pool.callbacks = *callbacks;
    pool.factory_id = factory_id;
    pool.stop = stop_flag;
    size_t bytes = (size_t)o->workers * sizeof(PinoTask*);
    PinoTask** tasks = pino_packet_alloc(bytes);
    pool.queue = pino_chan_try_new(o->queue_capacity, sizeof(PinoNetRaw), NULL);
    pool.ready = pino_chan_try_new(o->workers, sizeof(HttpStartup), NULL);
    HttpSignals saved;
    if (!tasks || !pool.queue || !pool.ready) result = FAIL("Could not allocate the HTTP pool.");
    else if (!install_signals(&saved)) result = FAIL("Could not install HTTP stop handlers.");
    else {
      result = run_pool(&pool, bound.value, tasks);
      restore_signals(&saved);
    }
    if (pool.ready) pino_chan_release(pool.ready);
    if (pool.queue) pino_chan_release(pool.queue);
    pino_packet_free(tasks, bytes);
    pino_tcp_listener_release(bound.value);
  }
  pino_atomic_add_fetch(&pool_owners, -1);
  return result;
}
#endif /* PINO_THREADS */
