/* HTTP/1.1 framing, client/server loopback, and HEAD tests. */
/* Included under #ifdef PINO_TEST_HTTP from test_runtime.c. */

typedef struct HttpFixture {
  const char* p;
  size_t remaining, fragment;
  int64_t deadline;
} HttpFixture;

static PinoNetResult http_fragment(void* ctx, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  HttpFixture* f = ctx;
  if (!f->deadline) f->deadline = deadline;
  CHECK(f->deadline == deadline);
  size_t n = f->remaining < f->fragment ? f->remaining : f->fragment;
  if (n > cap) n = cap;
  memcpy(data, f->p, n);
  f->remaining -= n;
  f->p += n;
  *count = n;
  return (PinoNetResult){0, PINO_STR_EMPTY};
}

static void http_response(int status, const char* bytes, size_t n, const char* body, const char* headers) {
  for (int i = 0; i < 2; i++) {
    HttpFixture f = {bytes, n, i ? 8192u : 1u, 0};
    PinoHttpMessage msg;
    int rejection;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rejection);
    CHECK(r.err_kind == (status ? 0 : PINO_IOERR_GREMLIN));
    if (r.err_kind) {
      CHECK(str_is(r.err_msg, "Invalid HTTP response."));
      pino_str_release(r.err_msg);
      continue;
    }
    CHECK(msg.status == status && str_is(msg.body, body));
    char actual[512] = {0};
    size_t used = 0;
    for (int j = 0; j < msg.count; j++) {
      PinoHttpHeader h = msg.headers[j];
      int written = snprintf(actual + used, sizeof actual - used, "%.*s=%.*s|",
                             (int)pino_str_len(&h.name), pino_str_data(&h.name),
                             (int)pino_str_len(&h.value), pino_str_data(&h.value));
      if (written < 0 || (size_t)written >= sizeof actual - used) break;
      used += (size_t)written;
    }
    CHECK(!strcmp(actual, headers));
    pino_http_release(&msg);
  }
}

static void http_request_frame(const char* bytes, int expected) {
  HttpFixture f = {bytes, strlen(bytes), 1, 0};
  PinoHttpMessage msg;
  int rejection;
  PinoNetResult r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
  CHECK((r.err_kind ? rejection : 0) == expected);
  if (r.err_kind) pino_str_release(r.err_msg);
  else {
    CHECK(str_is(msg.method, "POST") && str_is(msg.target, "/?x=1") && str_is(msg.body, "h\xc3\xa9"));
    pino_http_release(&msg);
  }
}

/* Exercise both ends without a worker, including in the frozen C# harness.
 * Compare the complete wire through EOF so a stray HEAD body cannot hide
 * behind a client that correctly ignores it. Status zero expects rejection. */
static void http_exchange(PinoTcpListener* listener, PinoString url, PinoString method, PinoString body,
                          int status, PinoString reply, const char* expected) {
  PinoString addr, wire;
  PinoHttpHeader json = {LIT("Content-Type"), LIT("application/json")};
  PinoNetResult r = pino_http_encode_request(method, url, &json, pino_str_len(&body) != 0, body, &addr, &wire);
  CHECK((r.err_kind != 0) == (status == 0));
  if (r.err_kind) {
    CHECK(str_is(r.err_msg, "Invalid HTTP request."));
    pino_str_release(r.err_msg);
    if (status) return;
    PinoNetAddrResult local = pino_tcp_listener_local_addr(listener);
    CHECK(!local.err_kind);
    addr = local.value;
    wire = LIT("TRACE / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  }
  PinoTcpStreamResult client = pino_net_connect(addr);
  pino_str_release(addr);
  CHECK(!client.err_kind);
  if (!client.err_kind) {
    PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
    CHECK(!peer.err_kind);
    if (!peer.err_kind) {
      r = pino_tcp_stream_write(client.value, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
      CHECK(!r.err_kind);
      pino_str_release(r.err_msg);
      PinoHttpMessage msg;
      bool accepted = !r.err_kind && pino_http_receive_request(peer.value, &msg);
      CHECK(accepted == (status != 0));
      if (accepted) {
        CHECK(pino_str_eq(msg.method, method) && str_is(msg.target, "/items?x=1"));
        CHECK(pino_str_eq(msg.body, body));
        if (pino_str_len(&body)) {
          CHECK(msg.count == 4 && str_is(msg.headers[3].name, "content-type") &&
                str_is(msg.headers[3].value, "application/json"));
        }
        pino_http_release(&msg);
        PinoHttpHeader allow = {LIT("Allow"), LIT("GET, HEAD")};
        pino_http_write_response(peer.value, status, &allow, status == 405, reply);
      }
      pino_tcp_stream_release(peer.value);
      char buf[256];
      size_t used = 0;
      int64_t deadline = pino_net_now_ms() + 2000;
      while (used < sizeof buf) {
        size_t n = 0;
        r = pino_tcp_stream_receive(client.value, (uint8_t*)buf + used, sizeof buf - used, deadline, &n);
        CHECK(!r.err_kind);
        pino_str_release(r.err_msg);
        if (r.err_kind || !n) break;
        used += n;
      }
      CHECK(used == strlen(expected) && !memcmp(buf, expected, used));
    }
    pino_str_release(peer.err_msg);
    pino_tcp_stream_release(client.value);
  }
  pino_str_release(client.err_msg);
  pino_str_release(wire);
}

#ifdef PINO_TEST_THREADS
static void http_head_client(void* ctx, void* result, PinoString* panic) {
  PinoString url = pino_unpack_string(ctx);
  PinoHttpMessage msg;
  PinoNetResult r = pino_http_request(LIT("HEAD"), url, NULL, 0, PINO_STR_EMPTY, &msg);
  pino_str_release(url);
  if (r.err_kind) {
    *(bool*)result = false;
    if (!str_is(r.err_msg, "Invalid HTTP response.")) *panic = r.err_msg;
    else pino_str_release(r.err_msg);
    return;
  }
  *(bool*)result = true;
  if (msg.status != 200 || pino_str_len(&msg.body)) *panic = LIT("Unexpected HEAD response.");
  pino_http_release(&msg);
}

static void http_head_without_eof(PinoTcpListener* listener, PinoString url, const char* response, bool valid) {
  PinoTask* task = pino_task_spawn(http_head_client, pino_pack_string(url), sizeof(bool), NULL);
  PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
  CHECK(!peer.err_kind);
  if (!peer.err_kind) {
    PinoHttpMessage req;
    bool accepted = pino_http_receive_request(peer.value, &req);
    CHECK(accepted);
    if (accepted) {
      CHECK(str_is(req.method, "HEAD") && !pino_str_len(&req.body));
      pino_http_release(&req);
      PinoNetResult r = pino_tcp_stream_write(peer.value, (const uint8_t*)response, (int64_t)strlen(response));
      CHECK(!r.err_kind);
      pino_str_release(r.err_msg);
      /* The client must close first. Bound the wait even on a regression. */
      uint8_t byte;
      size_t n = 0;
      r = pino_tcp_stream_receive(peer.value, &byte, 1, pino_net_now_ms() + 2000, &n);
      CHECK(!r.err_kind && n == 0);
      pino_str_release(r.err_msg);
    }
    pino_tcp_stream_release(peer.value);
  }
  pino_str_release(peer.err_msg);
  bool success = false;
  CHECK(pino_task_join(task, &success, NULL) && success == valid);
  pino_task_release(task);
}
#endif

static void http_rest(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoTcpListenerResult bound = pino_net_listen(LIT("127.0.0.1:0"));
  CHECK(!bound.err_kind);
  if (bound.err_kind) {
    pino_str_release(bound.err_msg);
    return;
  }
  PinoNetAddrResult addr = pino_tcp_listener_local_addr(bound.value);
  CHECK(!addr.err_kind);
  if (!addr.err_kind) {
    PinoString parts[3] = {LIT("http://"), addr.value, LIT("/items?x=1")};
    PinoString url = pino_str_concat_n(parts, 3);
    PinoString json = LIT("{\"id\":42}");
    http_exchange(bound.value, url, LIT("PUT"), json, 201, json,
                  "HTTP/1.1 201 Created\r\nConnection: close\r\nContent-Length: 9\r\n\r\n{\"id\":42}");
    http_exchange(bound.value, url, LIT("PATCH"), json, 422, LIT("invalid"),
                  "HTTP/1.1 422 Unprocessable Entity\r\nConnection: close\r\nContent-Length: 7\r\n\r\ninvalid");
    http_exchange(bound.value, url, LIT("DELETE"), json, 204, PINO_STR_EMPTY,
                  "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
    http_exchange(bound.value, url, LIT("OPTIONS"), PINO_STR_EMPTY, 405, PINO_STR_EMPTY,
                  "HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\nContent-Length: 0\r\nAllow: GET, HEAD\r\n\r\n");
    http_exchange(bound.value, url, LIT("HEAD"), PINO_STR_EMPTY, 200, LIT("h\xc3\xa9"),
                  "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 3\r\n\r\n");
    http_exchange(bound.value, url, LIT("HEAD"), PINO_STR_EMPTY, 304, PINO_STR_EMPTY,
                  "HTTP/1.1 304 Not Modified\r\nConnection: close\r\n\r\n");
    http_exchange(bound.value, url, LIT("HEAD"), PINO_STR_EMPTY, 204, LIT("forbidden"),
                  "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    http_exchange(bound.value, url, LIT("GET"), PINO_STR_EMPTY, 429, LIT("later"),
                  "HTTP/1.1 429 Too Many Requests\r\nConnection: close\r\nContent-Length: 5\r\n\r\nlater");
    http_exchange(bound.value, url, LIT("POST"), json, 202, PINO_STR_EMPTY,
                  "HTTP/1.1 202 Accepted\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    http_exchange(bound.value, url, LIT("TRACE"), PINO_STR_EMPTY, 0, PINO_STR_EMPTY,
                  "HTTP/1.1 501 Not Implemented\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
#ifdef PINO_TEST_THREADS
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\n", true);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\n\r\n", true);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 1048577\r\n\r\n", true);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: +1\r\n\r\n", false);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\n", false);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\n", false);
#endif
    pino_str_release(url);
    pino_str_release(addr.value);
  }
  pino_str_release(addr.err_msg);
  pino_tcp_listener_release(bound.value);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}

static void test_http(void) {
  PinoString addr, wire;
  PinoHttpHeader fields[] = {{LIT("X-Test"), LIT("one")}, {LIT("X-Test"), LIT("two")}};
  PinoNetResult r;
  const int codes[] = {400, 408, 413, 431, 500, 501};
  const char* reasons[] = {"Bad Request", "Request Timeout", "Payload Too Large",
                           "Request Header Fields Too Large", "Internal Server Error", "Not Implemented"};
  for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
    char expected[128];
    snprintf(expected, sizeof expected, "HTTP/1.1 %d %s\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
             codes[i], reasons[i]);
    uint64_t before = pino_stat_alloc_count;
    r = pino_http_encode_response(codes[i], NULL, 0, PINO_STR_EMPTY, &wire);
    CHECK(!r.err_kind && str_is(wire, expected));
    CHECK(!pino_str_is_inline(&wire) && !wire.u.heap.owner && pino_stat_alloc_count == before);
    pino_str_release(wire);
  }
#define HTTP_GET(expected) \
  r = pino_http_encode_request(LIT("GET"), LIT("http://example.org"), NULL, 0, PINO_STR_EMPTY, &addr, &wire); \
  CHECK(!r.err_kind && str_is(addr, "example.org:80") && str_is(wire, expected)); \
  pino_str_release(addr); pino_str_release(wire);
#define HTTP_POST(expected) \
  r = pino_http_encode_request(LIT("POST"), LIT("http://example.org:8080?x=1"), fields, 2, LIT("h\xc3\xa9"), &addr, &wire); \
  CHECK(!r.err_kind && str_is(addr, "example.org:8080") && str_is(wire, expected)); \
  pino_str_release(addr); pino_str_release(wire); \
  http_request_frame(expected, 0);
#define HTTP_CASE(status, bytes, body, headers) http_response(status, bytes, sizeof(bytes) - 1, body, headers);
#include "../../conformance/stdlib-http/frames.inc"
#undef HTTP_CASE
#undef HTTP_POST
#undef HTTP_GET

  /* No Content-Length. Force multiple growth steps, then validate at EOF. */
  {
    const char prefix[] = "HTTP/1.1 200 OK\r\n\r\n";
    size_t limit = 1048576, header = sizeof prefix - 1;
    char* frame = malloc(header + limit + 2);
    CHECK(frame != NULL);
    if (frame) {
      memcpy(frame, prefix, header);
      char* body = frame + header;
      memset(body, 'x', limit);
      body[limit] = '\0';
      http_response(200, frame, header + limit, body, "");
      body[limit] = 'x';
      http_response(0, frame, header + limit + 1, "", "");
      body[limit - 1] = (char)0xc3;
      http_response(0, frame, header + limit, "", "");
      free(frame);
    }
  }

  http_request_frame("GET / HTTP/1.1\r\n\r\n", 400);
  http_request_frame("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400);
  http_request_frame("GET / HTTP/1.1\r\nHost: user@host\r\n\r\n", 400);
  http_request_frame("TRACE / HTTP/1.1\r\nHost: a\r\n\r\n", 501);
  http_request_frame("CONNECT / HTTP/1.1\r\nHost: a\r\n\r\n", 501);
  http_request_frame("put / HTTP/1.1\r\nHost: a\r\n\r\n", 501);
  http_request_frame("OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  r = pino_http_encode_request(LIT("HEAD"), LIT("http://a"), NULL, 0, LIT("x"), &addr, &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
  pino_str_release(r.err_msg);
  http_rest();
  http_request_frame("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1048577\r\n\r\n", 413);
  http_request_frame("GET / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n", 501);
  r = pino_http_encode_response(200, fields, 2, LIT("h\xc3\xa9"), &wire);
  CHECK(!r.err_kind);
  http_response(200, pino_str_data(&wire), (size_t)pino_str_len(&wire), "h\xc3\xa9",
                "connection=close|content-length=3|x-test=one|x-test=two|");
  pino_str_release(wire);
  {
    const struct { int code; const char* reason; } phrases[] = {
      {301, "Moved Permanently"}, {302, "Found"}, {307, "Temporary Redirect"}, {308, "Permanent Redirect"},
      {401, "Unauthorized"}, {403, "Forbidden"}, {404, "Not Found"}, {409, "Conflict"},
      {415, "Unsupported Media Type"}, {502, "Bad Gateway"}, {503, "Service Unavailable"},
      {504, "Gateway Timeout"}, {599, ""}
    };
    for (size_t i = 0; i < sizeof phrases / sizeof phrases[0]; i++) {
      char expected[128];
      snprintf(expected, sizeof expected, "HTTP/1.1 %d %s\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
               phrases[i].code, phrases[i].reason);
      r = pino_http_encode_response(phrases[i].code, NULL, 0, PINO_STR_EMPTY, &wire);
      CHECK(!r.err_kind && str_is(wire, expected));
      pino_str_release(wire);
    }
  }
  r = pino_http_encode_response(204, NULL, 0, LIT("forbidden"), &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN);
  pino_str_release(r.err_msg);
  fields[0].value = LIT("bad\r\nInjected: x");
  r = pino_http_encode_request(LIT("GET"), LIT("http://a"), fields, 1, PINO_STR_EMPTY, &addr, &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN);
  pino_str_release(r.err_msg);

  char* bytes = PINO_ALLOC(pino_cur_alloc, 1048600, "HTTP limits");
  const char* prefix = "HTTP/1.1 200 OK\r\n\r\n";
  size_t n = strlen(prefix);
  memcpy(bytes, prefix, n);
  memset(bytes + n, 'x', 1048577);
  for (int extra = 0; extra <= 1; extra++) {
    HttpFixture f = {bytes, n + 1048576 + extra, 8192, 0};
    PinoHttpMessage msg;
    int rejection;
    r = pino_http_decode(http_fragment, &f, false, &msg, &rejection);
    CHECK((r.err_kind != 0) == (extra != 0));
    if (r.err_kind) pino_str_release(r.err_msg);
    else {
      CHECK(pino_str_len(&msg.body) == 1048576);
      pino_http_release(&msg);
    }
  }
  strcpy(bytes, "GET / HTTP/1.1\r\nHost: a\r\n");
  for (int i = 0; i < 100; i++) strcat(bytes, "X: a\r\n");
  strcat(bytes, "\r\n");
  http_request_frame(bytes, 431);
  strcpy(bytes, "GET / HTTP/1.1\r\nHost: a\r\nX: ");
  n = strlen(bytes);
  memset(bytes + n, 'a', 32768);
  strcpy(bytes + n + 32768, "\r\n\r\n");
  http_request_frame(bytes, 431);
  pino_dealloc(pino_cur_alloc, bytes, 1048600);

  /* Perf pass 20: zero-alloc SSO read_body (buffered + fragmented), zero-alloc invalid UTF-8,
   * static status lines, uncommon status fallback, and stack Content-Length formatting. */
  {
    static const char sso_req[] =
        "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 20\r\n\r\n{\"amountCents\":1250}";
    size_t sso_len = sizeof sso_req - 1u;
    size_t frags[2] = {8192u, 58u}; /* full buffer vs split mid-body across 2 reads */
    for (int i = 0; i < 2; i++) {
      HttpFixture f = {sso_req, sso_len, frags[i], 0};
      PinoHttpMessage msg;
      int rejection = 0;
      uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
#ifdef PINO_STATS
      uint64_t l0 = pino_stat_live_bytes;
#endif
      r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
      CHECK(!r.err_kind && str_is(msg.body, "{\"amountCents\":1250}") && pino_str_is_inline(&msg.body));
      CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
#ifdef PINO_STATS
      CHECK(pino_stat_live_bytes == l0);
#endif
      pino_http_release(&msg);
    }

    static const char bad_sso[] =
        "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\n\r\n\xff\xfe\xfd\xfc";
    size_t bad_frags[2] = {8192u, 49u};
    for (int i = 0; i < 2; i++) {
      HttpFixture f = {bad_sso, sizeof bad_sso - 1u, bad_frags[i], 0};
      PinoHttpMessage msg;
      int rejection = 0;
      uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
      r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
      CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
      CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
      pino_str_release(r.err_msg);
    }

    /* Truncated <= 22 B body returns invalid with 0 heap allocs. */
    static const char trunc_sso[] =
        "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nabc";
    {
      HttpFixture f = {trunc_sso, sizeof trunc_sso - 1u, 49u, 0};
      PinoHttpMessage msg;
      int rejection = 0;
      uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
      r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
      CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
      CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
      pino_str_release(r.err_msg);
    }

    /* Invalid UTF-8 in buffered > 22 B body fails before allocating PinoStrBuf. */
    static const char bad_buf[] =
        "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 32\r\n\r\n"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xff";
    {
      HttpFixture f = {bad_buf, sizeof bad_buf - 1u, 8192u, 0};
      PinoHttpMessage msg;
      int rejection = 0;
      uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
      r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
      CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
      CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
      pino_str_release(r.err_msg);
    }

    /* Static status lines, uncommon status fallback (418), and Content-Length 0/20/100000. */
    const struct { int code; const char* line; bool omit_len; } status_cases[] = {
      {200, "HTTP/1.1 200 OK\r\n", false},
      {201, "HTTP/1.1 201 Created\r\n", false},
      {204, "HTTP/1.1 204 No Content\r\n", true},
      {404, "HTTP/1.1 404 Not Found\r\n", false},
      {500, "HTTP/1.1 500 Internal Server Error\r\n", false},
      {418, "HTTP/1.1 418 \r\n", false}
    };
    PinoString body20 = pino_str_from_bytes("{\"amountCents\":1250}", 20);
    PinoHttpHeader x_ok = {LIT("X"), LIT("1")};
    for (size_t i = 0; i < sizeof status_cases / sizeof status_cases[0]; i++) {
      PinoString b = status_cases[i].omit_len ? PINO_STR_EMPTY : body20;
      r = pino_http_encode_response(status_cases[i].code, &x_ok, 1, b, &wire);
      CHECK(!r.err_kind);
      char expected[256];
      if (status_cases[i].omit_len) {
        snprintf(expected, sizeof expected, "%sConnection: close\r\nX: 1\r\n\r\n", status_cases[i].line);
      } else {
        snprintf(expected, sizeof expected, "%sConnection: close\r\nContent-Length: 20\r\nX: 1\r\n\r\n{\"amountCents\":1250}",
                 status_cases[i].line);
      }
      CHECK(str_is(wire, expected));
      pino_str_release(wire);
    }
    pino_str_release(body20);

    /* Content-Length: 0 (with header to bypass EMPTY_REPLY) and Content-Length: 100000 (ASCII fast path). */
    r = pino_http_encode_response(200, &x_ok, 1, PINO_STR_EMPTY, &wire);
    CHECK(!r.err_kind && str_is(wire, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\nX: 1\r\n\r\n"));
    pino_str_release(wire);

    char* body100k_raw = PINO_ALLOC(pino_cur_alloc, 100000, "http 100k");
    memset(body100k_raw, 'z', 100000);
    PinoString body100k = pino_str_from_bytes(body100k_raw, 100000);
    pino_dealloc(pino_cur_alloc, body100k_raw, 100000);
    CHECK(pino_str_is_ascii(&body100k));
    r = pino_http_encode_response(200, NULL, 0, body100k, &wire);
    CHECK(!r.err_kind);
    static const char hdr100k[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 100000\r\n\r\n";
    CHECK(pino_str_len(&wire) == (int64_t)(sizeof hdr100k - 1u + 100000u));
    CHECK(!memcmp(pino_str_data(&wire), hdr100k, sizeof hdr100k - 1u));
    pino_str_release(wire);
    pino_str_release(body100k);

    /* Non-ASCII invalid UTF-8 response body is still rejected. */
    r = pino_http_encode_response(200, NULL, 0, LIT("\xff\xfe"), &wire);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
  }

  /* Perf pass 21: exhaustive 256-byte token/target LUT, single-pass field_text,
   * length-switched reserved headers, and bulk CRLF decode boundary tests. */
  {
    static const char tok_punct[] = "!#$%&'*+-.^_~|`";
    static const char tgt_punct[] = "-._~!$&'()*+,;=:@/?";
    for (int b = 0; b < 256; b++) {
      bool is_alnum = (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z');
      bool tok_ok = is_alnum || (b != 0 && strchr(tok_punct, b) != NULL);
      char hname[3] = {'X', (char)b, 'Y'};
      PinoHttpHeader h = {pino_str_from_bytes(hname, 3), LIT("v")};
      r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &h, 1, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == tok_ok);
      if (r.err_kind) pino_str_release(r.err_msg);
      else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(h.name);

      if (b != '%') {
        bool tgt_ok = is_alnum || (b != 0 && strchr(tgt_punct, b) != NULL);
        char urlbuf[12];
        memcpy(urlbuf, "http://a/", 9);
        urlbuf[9] = (char)b;
        urlbuf[10] = 'z';
        PinoString url = pino_str_from_bytes(urlbuf, 11);
        r = pino_http_encode_request(LIT("GET"), url, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
        CHECK((r.err_kind == 0) == tgt_ok);
        if (r.err_kind) pino_str_release(r.err_msg);
        else { pino_str_release(addr); pino_str_release(wire); }
        pino_str_release(url);
      }
    }
    /* Empty token and target percent-encoding boundaries. */
    PinoHttpHeader empty_h = {PINO_STR_EMPTY, LIT("v")};
    r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &empty_h, 1, PINO_STR_EMPTY, &addr, &wire);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);

    const struct { const char* url; bool ok; } pct_cases[] = {
      {"http://a/%09", true}, {"http://a/%af", true}, {"http://a/%AF", true},
      {"http://a/%0g", false}, {"http://a/%g0", false}, {"http://a/%0", false}, {"http://a/%", false}
    };
    for (size_t i = 0; i < sizeof pct_cases / sizeof pct_cases[0]; i++) {
      PinoString u = pino_str_from_bytes(pct_cases[i].url, (int64_t)strlen(pct_cases[i].url));
      r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == pct_cases[i].ok);
      if (r.err_kind) pino_str_release(r.err_msg);
      else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(u);
    }

    /* field_text: ASCII, valid UTF-8, invalid UTF-8, and control bytes (0x00, 0x09, 0x1F, 0x7F). */
    const struct { const char* val; size_t len; bool ok; } ft_cases[] = {
      {"a b~c", 5, true},
      {"caf\xc3\xa9", 5, true},
      {"bad\xff", 4, false},
      {"bad\xc3", 4, false},
      {"a\x00" "b", 3, false},
      {"a\x09" "b", 3, false},
      {"a\x1f" "b", 3, false},
      {"a\x7f" "b", 3, false}
    };
    for (size_t i = 0; i < sizeof ft_cases / sizeof ft_cases[0]; i++) {
      PinoHttpHeader h = {LIT("X-FT"), pino_str_from_bytes(ft_cases[i].val, (int64_t)ft_cases[i].len)};
      r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &h, 1, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == ft_cases[i].ok);
      if (r.err_kind) pino_str_release(r.err_msg);
      else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(h.value);
    }
    /* Decode path for field_text with valid UTF-8, invalid UTF-8, and control byte. */
    static const char ft_utf8_req[] = "GET / HTTP/1.1\r\nHost: a\r\nX-FT: caf\xc3\xa9\r\n\r\n";
    static const char ft_bad_req[] = "GET / HTTP/1.1\r\nHost: a\r\nX-FT: bad\xff\r\n\r\n";
    static const char ft_ctl_req[] = "GET / HTTP/1.1\r\nHost: a\r\nX-FT: a\x1f" "b\r\n\r\n";
    for (int fsz = 0; fsz < 2; fsz++) {
      size_t fr = fsz ? 8192u : 1u;
      HttpFixture fx = {ft_utf8_req, sizeof ft_utf8_req - 1u, fr, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && msg.count == 2 && str_is(msg.headers[1].value, "caf\xc3\xa9"));
      pino_http_release(&msg);
      HttpFixture fb = {ft_bad_req, sizeof ft_bad_req - 1u, fr, 0};
      r = pino_http_decode(http_fragment, &fb, true, &msg, &rej);
      CHECK(r.err_kind && rej == 400); pino_str_release(r.err_msg);
      HttpFixture fc = {ft_ctl_req, sizeof ft_ctl_req - 1u, fr, 0};
      r = pino_http_decode(http_fragment, &fc, true, &msg, &rej);
      CHECK(r.err_kind && rej == 400); pino_str_release(r.err_msg);
    }

    /* Length-switched reserved headers (mixed case) vs custom headers of same lengths. */
    const char* reserved[] = {"hOsT", "cOnNeCtIoN", "cOnTeNt-LeNgTh", "tRaNsFeR-eNcOdInG"};
    for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; i++) {
      PinoHttpHeader h = {pino_str_from_bytes(reserved[i], (int64_t)strlen(reserved[i])), LIT("v")};
      r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &h, 1, PINO_STR_EMPTY, &addr, &wire);
      CHECK(r.err_kind == PINO_IOERR_GREMLIN);
      pino_str_release(r.err_msg);
      pino_str_release(h.name);
    }
    const char* allowed_same_len[] = {"X-Id", "X-Custom-1", "Content-Type-X", "X-Transfer-Encod1"};
    for (size_t i = 0; i < sizeof allowed_same_len / sizeof allowed_same_len[0]; i++) {
      PinoHttpHeader h = {pino_str_from_bytes(allowed_same_len[i], (int64_t)strlen(allowed_same_len[i])), LIT("v")};
      r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &h, 1, PINO_STR_EMPTY, &addr, &wire);
      CHECK(!r.err_kind);
      pino_str_release(addr); pino_str_release(wire);
      pino_str_release(h.name);
    }

    /* Bare \n, bare \r, and split \r/\n across refills in bulk decode(). */
    const char* bad_lines[] = {
      "GET / HTTP/1.1\nHost: a\r\n\r\n",
      "GET / HTTP/1.1\r\nHost: a\n\r\n",
      "GET / HTTP/1.1\r\nX: a\nb\r\nHost: a\r\n\r\n",
      "GET / HTTP/1.1\rXHost: a\r\n\r\n",
      "GET / HTTP/1.1\r\nHost: a\rX\r\n\r\n"
    };
    for (size_t i = 0; i < sizeof bad_lines / sizeof bad_lines[0]; i++) {
      size_t frs[2] = {1u, 8192u};
      for (int k = 0; k < 2; k++) {
        HttpFixture fx = {bad_lines[i], strlen(bad_lines[i]), frs[k], 0};
        PinoHttpMessage msg; int rej = 0;
        r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
        CHECK(r.err_kind && rej == 400);
        pino_str_release(r.err_msg);
      }
    }
    static const char mixed_req[] = "GET /%2Fok HTTP/1.1\r\nHOST: a\r\ncOnTeNt-LeNgTh: 0\r\n\r\n";
    size_t split_frags[] = {1u, 2u, 19u, 20u, 28u, 8192u};
    for (size_t i = 0; i < sizeof split_frags / sizeof split_frags[0]; i++) {
      HttpFixture fx = {mixed_req, sizeof mixed_req - 1u, split_frags[i], 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && str_is(msg.target, "/%2Fok") && msg.count == 2);
      pino_http_release(&msg);
    }

    /* Exact LINE_LIMIT (8192 OK / 8193 -> 400) and HEADER_LIMIT (32768 OK / 32769 -> 431). */
    char* lim = PINO_ALLOC(pino_cur_alloc, 40960, "http line/hdr limits");
    memcpy(lim, "GET /", 5);
    memset(lim + 5, 'a', 8178); /* 5 + 8178 + 9 (" HTTP/1.1") = 8192 */
    memcpy(lim + 8183, " HTTP/1.1\r\nHost: a\r\n\r\n", 22);
    for (int fsz = 0; fsz < 2; fsz++) {
      HttpFixture fx = {lim, 8183 + 22, fsz ? 8192u : 1u, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind);
      pino_http_release(&msg);
    }
    lim[8183] = 'b'; /* 8193-byte start line */
    memcpy(lim + 8184, " HTTP/1.1\r\nHost: a\r\n\r\n", 22);
    for (int fsz = 0; fsz < 2; fsz++) {
      HttpFixture fx = {lim, 8184 + 22, fsz ? 8192u : 1u, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(r.err_kind && rej == 400);
      pino_str_release(r.err_msg);
    }
    /* Header block: "Host: a\r\n" (9) + "X: " (3) + N*'a' + "\r\n\r\n" (4) = 16 + N. */
    memcpy(lim, "GET / HTTP/1.1\r\nHost: a\r\nX: ", 28);
    memset(lim + 28, 'a', 32752);
    memcpy(lim + 28 + 32752, "\r\n\r\n", 4);
    for (int fsz = 0; fsz < 2; fsz++) {
      HttpFixture fx = {lim, 28 + 32752 + 4, fsz ? 8192u : 1u, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && msg.count == 2);
      pino_http_release(&msg);
    }
    /* 32769 bytes: valid extra byte, bare \n at byte 32769, and \r at 32768 + 'X' at 32769 -> all 431. */
    lim[28 + 32752] = 'a';
    memcpy(lim + 28 + 32753, "\r\n\r\n", 4);
    for (int fsz = 0; fsz < 2; fsz++) {
      HttpFixture fx = {lim, 28 + 32753 + 4, fsz ? 8192u : 1u, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(r.err_kind && rej == 431);
      pino_str_release(r.err_msg);
    }
    memset(lim + 28 + 32752, 'a', 4);
    lim[28 + 32756] = '\n';
    memcpy(lim + 28 + 32757, "\r\n\r\n", 4);
    for (int fsz = 0; fsz < 2; fsz++) {
      HttpFixture fx = {lim, 28 + 32757 + 4, fsz ? 8192u : 1u, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(r.err_kind && rej == 431);
      pino_str_release(r.err_msg);
    }
    lim[28 + 32755] = '\r';
    lim[28 + 32756] = 'X';
    for (int fsz = 0; fsz < 2; fsz++) {
      HttpFixture fx = {lim, 28 + 32757 + 4, fsz ? 8192u : 1u, 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(r.err_kind && rej == 431);
      pino_str_release(r.err_msg);
    }
    pino_dealloc(pino_cur_alloc, lim, 40960);
  }

  /* Perf pass 22: zero-copy buffered decode, max headers, conditional lowercasing,
   * contiguous format_headers(), and authority() LUT/bounds. */
  {
    char* maxh = PINO_ALLOC(pino_cur_alloc, 4096, "http max headers");
    strcpy(maxh, "GET / HTTP/1.1\r\nHost: a\r\n");
    for (int i = 0; i < 99; i++) strcat(maxh, "X: a\r\n");
    strcat(maxh, "\r\n");
    for (int over = 0; over < 2; over++) {
      if (over) strcpy(maxh + strlen(maxh) - 2u, "X: a\r\n\r\n");
      for (int k = 0; k < 2; k++) {
        HttpFixture fx = {maxh, strlen(maxh), k ? 8192u : 1u, 0};
        PinoHttpMessage msg; int rej = 0;
        r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
        if (over) { CHECK(r.err_kind && rej == 431); pino_str_release(r.err_msg); }
        else { CHECK(!r.err_kind && msg.count == 100); pino_http_release(&msg); }
      }
    }
    pino_dealloc(pino_cur_alloc, maxh, 4096);

    static const char case_req[] = "GET /ok HTTP/1.1\r\nHoSt: a\r\nalready-lower: v\r\nX-EmPtY:\r\n\r\n";
    size_t case_frags[] = {1u, 15u, 16u, 17u, 18u, 25u, 26u, 55u, 56u, 8192u};
    for (size_t i = 0; i < sizeof case_frags / sizeof case_frags[0]; i++) {
      HttpFixture fx = {case_req, sizeof case_req - 1u, case_frags[i], 0};
      PinoHttpMessage msg; int rej = 0;
      r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && msg.count == 3 && str_is(msg.headers[0].name, "host") &&
            str_is(msg.headers[1].name, "already-lower") &&
            str_is(msg.headers[2].name, "x-empty") && str_is(msg.headers[2].value, ""));
      pino_http_release(&msg);
    }

    PinoHttpHeader eh = {LIT("X-Empty"), PINO_STR_EMPTY};
    r = pino_http_encode_response(200, &eh, 1, PINO_STR_EMPTY, &wire);
    CHECK(!r.err_kind && str_is(wire,
          "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\nX-Empty: \r\n\r\n"));
    pino_str_release(wire);

    /* format_headers() exact HEADER_LIMIT: "Connection: close\r\nContent-Length: 0\r\n" (38) + "\r\n" (2) + "X: " (3) + v + "\r\n" (2) = 45 + v. */
    char* hv = PINO_ALLOC(pino_cur_alloc, 32725, "http hdr val");
    memset(hv, 'v', 32724);
    for (int extra = 0; extra < 2; extra++) {
      PinoHttpHeader bh = {LIT("X"), pino_str_from_bytes(hv, 32723 + extra)};
      r = pino_http_encode_response(200, &bh, 1, PINO_STR_EMPTY, &wire);
      CHECK((r.err_kind != 0) == (extra != 0));
      if (r.err_kind) pino_str_release(r.err_msg); else pino_str_release(wire);
      pino_str_release(bh.value);
    }
    pino_dealloc(pino_cur_alloc, hv, 32725);

    for (int b = 0; b < 256; b++) {
      bool is_alnum = (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z');
      bool mid_ok = is_alnum || b == '-' || b == '.' || b == '/' || b == '?';
      char ubuf[12] = "http://xby/", sbuf[10] = "http://b/";
      ubuf[8] = (char)b; sbuf[7] = (char)b;
      PinoString u = pino_str_from_bytes(ubuf, 11);
      r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == mid_ok);
      if (r.err_kind) pino_str_release(r.err_msg); else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(u);
      u = pino_str_from_bytes(sbuf, 9);
      r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == is_alnum);
      if (r.err_kind) pino_str_release(r.err_msg); else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(u);
    }

    char lbl[80], lbl64_buf[80];
    memcpy(lbl, "http://", 7); memset(lbl + 7, 'a', 63); memcpy(lbl + 70, "/", 2);
    memcpy(lbl64_buf, "http://", 7); memset(lbl64_buf + 7, 'a', 64); memcpy(lbl64_buf + 71, "/", 2);
    const struct { const char* url; bool ok; } auth_cases[] = {
      {"http://a:0/", false}, {"http://a:1/", true}, {"http://a:65535/", true},
      {"http://a:65536/", false}, {"http://a:/", false}, {"http://a:80x/", false},
      {"http://a-/", false}, {"http://-a/", false}, {"http://a.b-/", false},
      {lbl, true}, {lbl64_buf, false}
    };
    for (size_t i = 0; i < sizeof auth_cases / sizeof auth_cases[0]; i++) {
      PinoString u = pino_str_from_bytes(auth_cases[i].url, (int64_t)strlen(auth_cases[i].url));
      r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == auth_cases[i].ok);
      if (r.err_kind) pino_str_release(r.err_msg); else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(u);
    }
  }
}
