/* Multi-threaded native HTTP worker pool tests (D-202). */
/* Included under #if defined(PINO_TEST_HTTP) && defined(PINO_THREADS) from test_runtime.c. */

#include <signal.h>

/* The owner publishes the ephemeral address after every factory succeeds.
 * Only the test thread calls CHECK. Worker observations use atomic counters. */
static struct {
  int32_t ready, made, dropped, handled, finished, errors, held, resume, stop;
  char address[32];
} pool_test;

typedef struct PoolTestContext {
  PinoString large;
  uint64_t before;
} PoolTestContext;

static bool pool_wait(int32_t* counter, int32_t value) {
  int64_t until = pino_net_now_ms() + 4000;
  while (pino_atomic_add_fetch(counter, 0) < value) {
    if (pino_net_now_ms() >= until) return false;
    pino_sleep_ms(1);
  }
  return true;
}

static PinoNetResult pool_test_make(int64_t factory_id, void** ctx) {
  PoolTestContext* local = PINO_ALLOC(pino_cur_alloc, sizeof *local, "HTTP test handler");
  local->large = PINO_STR_EMPTY;
  *ctx = local;
  int index = pino_atomic_add_fetch(&pool_test.made, 1);
  if (factory_id == 1 && index == 2) {
    return (PinoNetResult){PINO_IOERR_PERMISSION_DENIED,
                           pino_str_to_owned(LIT("The second worker could not build its handler."))};
  }
  return (PinoNetResult){0, PINO_STR_EMPTY};
}

static void pool_test_ready(PinoString addr) {
  snprintf(pool_test.address, sizeof pool_test.address, "%.*s", (int)pino_str_len(&addr), pino_str_data(&addr));
  pino_atomic_add_fetch(&pool_test.ready, 1);
}

static void pool_test_handle(void* ctx, const PinoHttpMessage* req, PinoHttpResponse* out) {
  PoolTestContext* local = ctx;
  pino_atomic_add_fetch(&pool_test.handled, 1);
  if (str_is(req->target, "/hold")) {
    int order = pino_atomic_add_fetch(&pool_test.held, 1);
    if (!pool_wait(&pool_test.resume, order)) pino_atomic_add_fetch(&pool_test.errors, 1);
  }
  out->status = 200;
  out->body = pino_str_len(&req->body) ? req->body : req->method;
  if (str_is(req->target, "/invalid")) out->status = 204;
  if (str_is(req->target, "/large")) {
    PinoStrBuf* b = pino_strbuf_alloc(1048576);
    memset(b->data, 'a', 1048576);
    out->body = local->large = pino_strbuf_seal(b, 1048576);
  }
  local->before = pino_stat_alloc_count;
}

static void pool_test_finish(void* ctx) {
  PoolTestContext* local = ctx;
  if (pino_stat_alloc_count != local->before) pino_atomic_add_fetch(&pool_test.errors, 1);
  pino_str_release(local->large);
  local->large = PINO_STR_EMPTY;
  pino_atomic_add_fetch(&pool_test.finished, 1);
}

static void pool_test_drop(void* ctx) {
  pino_dealloc(pino_cur_alloc, ctx, sizeof(PoolTestContext));
  pino_atomic_add_fetch(&pool_test.dropped, 1);
}

static const PinoHttpPoolCallbacks pool_test_callbacks = {
  pool_test_make, pool_test_handle, pool_test_finish, pool_test_drop, pool_test_ready
};

static void pool_test_owner(void* packet, void* result, PinoString* panic) {
  (void)result;
  PinoHttpPoolOptions* o = packet;
  PinoNetResult r = pino_http_serve_pool(LIT("127.0.0.1:0"), o, &pool_test_callbacks, 0, &pool_test.stop);
  pino_packet_free(o, sizeof *o);
  if (r.err_kind) *panic = r.err_msg;
}

static PinoTask* pool_test_start(PinoHttpPoolOptions options) {
  memset(&pool_test, 0, sizeof pool_test);
  PinoHttpPoolOptions* copy = pino_packet_alloc(sizeof *copy);
  *copy = options;
  PinoTask* task = pino_task_spawn(pool_test_owner, copy, 0, NULL);
  bool ready = pool_wait(&pool_test.ready, 1);
  CHECK(ready);
  if (ready) CHECK(pino_atomic_add_fetch(&pool_test.made, 0) == options.workers);
  return task;
}

static void pool_test_join(PinoTask* owner) {
  PinoString reason;
  bool ok = pino_task_join(owner, NULL, &reason);
  if (!ok) printf("HTTP pool failed: %.*s\n", (int)pino_str_len(&reason), pino_str_data(&reason));
  CHECK(ok);
  pino_str_release(reason);
  pino_task_release(owner);
  CHECK(pool_test.made == pool_test.dropped);
  CHECK(pool_test.handled == pool_test.finished && pool_test.errors == 0);
}

static void pool_send(PinoTcpStream* stream, const char* text) {
  if (!stream) return;
  PinoNetResult r = pino_tcp_stream_write(stream, (const uint8_t*)text, (int64_t)strlen(text));
  CHECK(!r.err_kind);
  pino_str_release(r.err_msg);
}

static PinoTcpStream* pool_connect(const char* text) {
  PinoString addr = PINO_STR_STATIC(pool_test.address, (int64_t)strlen(pool_test.address));
  PinoTcpStreamResult c = pino_net_connect(addr);
  CHECK(!c.err_kind && c.value);
  pino_str_release(c.err_msg);
  pool_send(c.value, text);
  return c.value;
}

static void pool_expect(PinoTcpStream* stream, const char* expected) {
  if (!stream) return;
  char bytes[512];
  size_t used = 0, length = strlen(expected);
  int64_t deadline = pino_net_now_ms() + 4000;
  while (used < length && length <= sizeof bytes) {
    size_t n;
    PinoNetResult r = pino_tcp_stream_receive(stream, (uint8_t*)bytes + used, length - used, deadline, &n);
    pino_str_release(r.err_msg);
    if (r.err_kind || !n) break;
    used += n;
  }
  CHECK(used == length && !memcmp(bytes, expected, used));
}

static void pool_expect_closed(PinoTcpStream* stream) {
  if (!stream) return;
  uint8_t byte;
  size_t n;
  PinoNetResult r = pino_tcp_stream_receive(stream, &byte, 1, pino_net_now_ms() + 2500, &n);
  CHECK(!r.err_kind && n == 0);
  pino_str_release(r.err_msg);
  pino_tcp_stream_release(stream);
}

#define POOL_KEEP "HTTP/1.1 200 OK\r\nConnection: keep-alive\r\nContent-Length: "
#define POOL_CLOSE "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
#define POOL_END "\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"
#define POOL_HOST " HTTP/1.1\r\nHost: a\r\n"
#define POOL_GET "GET /" POOL_HOST "\r\n"

static void pool_test_requests(void) {
  PinoTcpStream* peer = pool_connect("POST /" POOL_HOST "Content-Length: 3\r\n\r\nabc"
                                    "HEAD /" POOL_HOST "Connection: keep-alive\r\n\r\n");
  pool_expect(peer, POOL_KEEP "3\r\n\r\nabc" POOL_KEEP "4\r\n\r\n");
  pool_send(peer, "PUT /" POOL_HOST "Connection: upgrade\r\nConnection: foo, ClOsE , other\r\n\r\n");
  pool_expect(peer, POOL_CLOSE "3\r\n\r\nPUT");
  pool_expect_closed(peer);

  peer = pool_connect(POOL_GET POOL_GET POOL_GET POOL_GET);
  pool_expect(peer, POOL_KEEP "3\r\n\r\nGET" POOL_KEEP "3\r\n\r\nGET"
                    POOL_KEEP "3\r\n\r\nGET" POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(peer);

  peer = pool_connect("GET /invalid" POOL_HOST "\r\n");
  pool_expect(peer, "HTTP/1.1 500 Internal Server Error" POOL_END);
  pool_expect_closed(peer);
  int before = pino_atomic_add_fetch(&pool_test.handled, 0);
  const struct { const char* request; const char* error; } invalid[] = {
    {"GET / HTTP/1.1\r\n\r\n", "HTTP/1.1 400 Bad Request" POOL_END},
    {"POST /" POOL_HOST "Content-Length: 1048577\r\n\r\n", "HTTP/1.1 413 Payload Too Large" POOL_END},
    {"GET /" POOL_HOST "Transfer-Encoding: chunked\r\n\r\n", "HTTP/1.1 501 Not Implemented" POOL_END},
    {"TRACE /" POOL_HOST "\r\n", "HTTP/1.1 501 Not Implemented" POOL_END}
  };
  for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
    peer = pool_connect(invalid[i].request);
    pool_expect(peer, invalid[i].error);
    pool_expect_closed(peer);
  }
  CHECK(pino_atomic_add_fetch(&pool_test.handled, 0) == before);

  /* Keep one worker waiting on a truncated body while another serves a
   * valid request. The absolute deadline also covers subsequent fragments. */
  peer = pool_connect("PATCH /" POOL_HOST "Content-Length: 5\r\n\r\nab");
  PinoTcpStream* fast = pool_connect("OPTIONS /" POOL_HOST "Connection: close\r\n\r\n");
  pool_expect(fast, POOL_CLOSE "7\r\n\r\nOPTIONS");
  pool_expect_closed(fast);
  pool_send(peer, "c");
  pool_expect(peer, "HTTP/1.1 408 Request Timeout" POOL_END);
  pool_expect_closed(peer);
  peer = pool_connect(POOL_GET);
  pool_expect(peer, POOL_KEEP "3\r\n\r\nGET");
  pool_expect_closed(peer); /* idle expiry is silent */

  peer = pool_connect("GET /large" POOL_HOST "Connection: close\r\n\r\n");
  pool_expect(peer, POOL_CLOSE "1048576\r\n\r\n");
  size_t total = 0;
  bool valid = true;
  int64_t until = pino_net_now_ms() + 4000;
  while (peer && total < 1048576) {
    uint8_t data[8192];
    size_t n;
    PinoNetResult r = pino_tcp_stream_receive(peer, data, sizeof data, until, &n);
    pino_str_release(r.err_msg);
    if (r.err_kind || !n) break;
    for (size_t i = 0; i < n; i++) if (data[i] != 'a') valid = false;
    total += n;
  }
  CHECK(total == 1048576 && valid);
  pool_expect_closed(peer);
}

static void pool_wait_accepts(int32_t expected) {
  int64_t until = pino_net_now_ms() + 2000;
  while (pino_net_test_accept_count() < expected && pino_net_now_ms() < until) pino_sleep_ms(1);
  CHECK(pino_net_test_accept_count() == expected);
}

static void pool_test_backpressure(void) {
  int32_t base = pino_net_test_accept_count();
  PinoTcpStream* busy[4];
  for (int i = 0; i < 4; i++) {
    busy[i] = pool_connect(i == 0 ? "GET /hold" POOL_HOST "\r\n"
                                  : "GET /hold" POOL_HOST "Connection: close\r\n\r\n");
    CHECK(pool_wait(&pool_test.held, i + 1));
  }
  PinoTcpStream* queued = pool_connect("DELETE /" POOL_HOST "Connection: close\r\n\r\n");
  PinoTcpStream* backlog = pool_connect("POST /" POOL_HOST "Connection: close\r\n\r\n");
  pool_wait_accepts(base + 5);
  pino_sleep_ms(100);
  CHECK(pino_net_test_accept_count() == base + 5); /* four busy plus one queued */
  /* Only the first worker may return. The full FIFO must force close
   * on its reusable request before any worker can dequeue the next peer. */
  pino_atomic_add_fetch(&pool_test.resume, 1);
  pool_expect(busy[0], POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(busy[0]);
  pino_atomic_add_fetch(&pool_test.resume, 3);
  for (int i = 1; i < 4; i++) {
    pool_expect(busy[i], POOL_CLOSE "3\r\n\r\nGET");
    pool_expect_closed(busy[i]);
  }
  pool_expect(queued, POOL_CLOSE "6\r\n\r\nDELETE");
  pool_expect_closed(queued);
  pool_expect(backlog, POOL_CLOSE "4\r\n\r\nPOST");
  pool_expect_closed(backlog);
  CHECK(pino_net_test_accept_count() == base + 6);
  PinoTcpStream* recovered = pool_connect(POOL_GET "GET /" POOL_HOST "Connection: close\r\n\r\n");
  pool_expect(recovered, POOL_KEEP "3\r\n\r\nGET" POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(recovered);
}

static void pool_test_full_stop(PinoHttpPoolOptions o) {
  /* A held handler cannot be forcibly reaped. Once the drain deadline
   * passes, it must drop its result without starting a late write. */
  o.workers = 1;
  o.queue_capacity = 1;
  o.drain_timeout_ms = 100;
  int32_t base = pino_net_test_accept_count();
  void (*previous)(int) = signal(SIGTERM, SIG_IGN);
  PinoTask* owner = pool_test_start(o);
  PinoTcpStream* active = pool_connect("GET /hold" POOL_HOST "\r\n");
  CHECK(pool_wait(&pool_test.held, 1));
  PinoTcpStream* queued = pool_connect("");
  pool_wait_accepts(base + 2);
  CHECK(raise(SIGTERM) == 0);
  pool_expect_closed(queued);
  pino_atomic_add_fetch(&pool_test.stop, 1); /* fallback if the signal was lost */
  pino_sleep_ms(150);
  pino_atomic_add_fetch(&pool_test.resume, 1);
  pool_expect_closed(active);
  pool_test_join(owner);
  CHECK(signal(SIGTERM, previous) == SIG_IGN);
  CHECK(pool_test.handled == 1);
}

static void pool_test_receive_timeout(void) {
  PinoTcpListenerResult l = pino_net_listen(LIT("127.0.0.1:0"));
  CHECK(!l.err_kind && l.value);
  PinoNetAddrResult a = pino_tcp_listener_local_addr(l.value);
  CHECK(!a.err_kind);
  PinoTcpStreamResult c = pino_net_connect(a.value);
  CHECK(!c.err_kind && c.value);
  PinoTcpStreamResult s = pino_tcp_listener_accept(l.value);
  CHECK(!s.err_kind && s.value);

  uint8_t buf[16];
  int64_t n = -1;
  PinoNetResult r = pino_tcp_stream_receive_timeout(s.value, buf, sizeof buf, 0, &n);
  CHECK(r.err_kind && n == 0 && str_is(r.err_msg, "The connection timed out."));
  pino_str_release(r.err_msg);

  r = pino_tcp_stream_receive_timeout(s.value, buf, sizeof buf, 25, &n);
  CHECK(r.err_kind && n == 0 && str_is(r.err_msg, "The connection timed out."));
  pino_str_release(r.err_msg);

  const uint8_t* msg = (const uint8_t*)"ok";
  const uint8_t* cursor = msg;
  size_t left = 2;
  r = pino_net_write_progress_timeout(c.value, &cursor, &left, 0);
  CHECK(r.err_kind && str_is(r.err_msg, "The connection timed out."));
  CHECK(cursor == msg && left == 2);
  pino_str_release(r.err_msg);
  r = pino_net_write_progress_timeout(c.value, &cursor, &left, 200);
  CHECK(!r.err_kind && cursor == msg + 2 && left == 0);
  pino_str_release(r.err_msg);
  int64_t deadline = pino_net_now_ms() + 1000;
  int64_t got = 0;
  while (got < 2 && pino_net_now_ms() < deadline) {
    r = pino_tcp_stream_receive_timeout(s.value, buf + got, (int64_t)sizeof buf - got, 200, &n);
    CHECK(!r.err_kind && n > 0);
    pino_str_release(r.err_msg);
    got += n;
  }
  CHECK(got == 2 && buf[0] == 'o' && buf[1] == 'k');

  r = pino_tcp_stream_receive_timeout(NULL, buf, sizeof buf, 50, &n);
  CHECK(r.err_kind && n == 0);
  pino_str_release(r.err_msg);
  r = pino_tcp_stream_receive_timeout(s.value, buf, 0, 50, &n);
  CHECK(r.err_kind && n == 0);
  pino_str_release(r.err_msg);
  r = pino_tcp_stream_receive_timeout(s.value, buf, sizeof buf, 50, NULL);
  CHECK(r.err_kind);
  pino_str_release(r.err_msg);

  /* Stop reading and fill the loopback buffers to force a real timed wait. */
  static const uint8_t block[65536] = {0};
  for (int poll = 0; poll < 2; poll++) {
    int64_t started = -1;
    for (int i = 0; i < 1024; i++) {
      cursor = block;
      left = sizeof block;
      r = poll ? pino_net_write_progress_poll(c.value, &cursor, &left, 25, &started)
               : pino_net_write_progress_timeout(c.value, &cursor, &left, 25);
      if (r.err_kind || left || cursor != block + sizeof block) break;
    }
    CHECK(r.err_kind && str_is(r.err_msg, "The connection timed out."));
    CHECK(left > 0 && left <= sizeof block && cursor == block + (sizeof block - left));
    if (poll) CHECK(started >= 0 && pino_net_now_ms() - started >= 25);
    pino_str_release(r.err_msg);
  }

  pino_tcp_stream_release(s.value);
  pino_tcp_stream_release(c.value);
  pino_str_release(a.value);
  pino_str_release(a.err_msg);
  pino_str_release(c.err_msg);
  pino_str_release(s.err_msg);
  pino_str_release(l.err_msg);
  pino_tcp_listener_release(l.value);
}

int32_t pino_net_test_clock_calls(void);

/* Force separate refills even when the kernel coalesces fragments. */
typedef struct PoolReadProbe {
  PinoHttpConn* conn;
  PinoHttpRead read;
  int calls;
  int64_t armed;
} PoolReadProbe;

static PinoNetResult pool_read_probe(void* ctx, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  PoolReadProbe* probe = ctx;
  CHECK(cap > 0);
  CHECK(deadline == (probe->calls ? probe->armed : INT64_MAX));
  PinoNetResult r = probe->read(probe->conn, data, 1, deadline, count);
  if (!probe->calls++) probe->armed = probe->conn->reader.deadline;
  CHECK(probe->armed != INT64_MAX && probe->armed == probe->conn->reader.deadline);
  return r;
}

static void pool_test_reuse(PinoHttpConn* conn, PinoTcpStream* client) {
  PinoHttpMessage req;
  bool keep;
  int status, stop = 0;
  /* Pre-buffer a pipeline so packet scheduling cannot affect the counters. */
  const int counts[] = {16, 17, PINO_HTTP_MAX_HEADERS, 2};
  PinoHttpReader* in = &conn->reader;
  in->pos = in->end = 0;
  for (size_t i = 0; i < sizeof counts / sizeof counts[0]; i++) {
    const char start[] = "GET /" POOL_HOST;
    memcpy(in->bytes + in->end, start, sizeof start - 1);
    in->end += sizeof start - 1;
    int j = 1;
    if (counts[i] == PINO_HTTP_MAX_HEADERS) {
      const char keep_alive[] = "Connection: Keep-Alive\r\n";
      memcpy(in->bytes + in->end, keep_alive, sizeof keep_alive - 1);
      in->end += sizeof keep_alive - 1;
      j++;
    }
    for (; j < counts[i]; j++) {
      const char h[] = "X-Test: value\r\n";
      memcpy(in->bytes + in->end, h, sizeof h - 1);
      in->end += sizeof h - 1;
    }
    memcpy(in->bytes + in->end, "\r\n", 2);
    in->end += 2;
  }
  uint64_t allocs = pino_stat_alloc_count;
  int32_t clocks = pino_net_test_clock_calls();
  for (size_t i = 0; i < sizeof counts / sizeof counts[0]; i++) {
    bool ok = pino_http_conn_receive(conn, 1000, 500, 20, &stop, &req, &keep, &status);
    CHECK(ok && keep && !status && in->deadline == INT64_MAX);
    if (!ok) return;
    CHECK(req.count == counts[i] && str_is(req.headers[counts[i] - 1].value, "value"));
    CHECK(!pino_str_len(&req.body));
    pino_http_release(&req);
  }
  CHECK(in->pos == in->end && pino_net_test_clock_calls() == clocks);
  CHECK(pino_stat_alloc_count == allocs);

  /* Close wins in either field, and only whole tokens count. Parse each
   * frame independently to check that the result resets between frames. */
  const char fields[] =
      "GET /" POOL_HOST "Connection: keep-alive\r\nCoNnEcTiOn: , x ,  cLoSe  ,,\r\n\r\n"
      "GET /" POOL_HOST "Connection: CLOSE\r\nConnection: Keep-Alive\r\n\r\n"
      "GET /" POOL_HOST "Connection: xclose, close-x, closed\r\nConnection: keep-alive\r\n\r\n";
  memcpy(in->bytes, fields, sizeof fields - 1);
  in->pos = 0;
  in->end = sizeof fields - 1;
  for (int i = 0; i < 3; i++) {
    bool received = pino_http_conn_receive(conn, 1000, 500, 20, NULL, &req, &keep, &status);
    CHECK(received && !status && keep == (i == 2));
    if (!received) return;
    CHECK(req.count == 3 && str_is(req.headers[1].name, "connection") && str_is(req.headers[2].name, "connection"));
    pino_http_release(&req);
  }
  CHECK(in->pos == in->end);

  /* Force the split-line decoder by buffering only half the token. */
  const char fragment[] = "GET /" POOL_HOST "Connection: keep-alive\r\nConnection: cl";
  memcpy(in->bytes, fragment, sizeof fragment - 1);
  in->pos = 0;
  in->end = sizeof fragment - 1;
  pool_send(client, "OsE\r\n\r\n");
  bool closed = pino_http_conn_receive(conn, 1000, 500, 20, NULL, &req, &keep, &status);
  CHECK(closed && !keep && !status);
  if (closed) pino_http_release(&req);

  /* Public requests must remain independently releasable in reverse order. */
  pool_send(client, "GET /" POOL_HOST "X-Long: abcdefghijklmnopqrstuvwxyz\r\n\r\n" POOL_GET);
  PinoHttpMessage next;
  bool ok = pino_http_conn_receive(conn, 1000, 500, 20, NULL, &req, &keep, &status);
  CHECK(ok && keep && !status);
  if (!ok) return;
  ok = pino_http_conn_receive(conn, 1000, 500, 20, NULL, &next, &keep, &status);
  CHECK(ok && keep && !status && next.count == 1);
  if (ok) pino_http_release(&next);
  CHECK(req.count == 2 && str_is(req.headers[1].value, "abcdefghijklmnopqrstuvwxyz"));
  pino_http_release(&req);

  /* Two more bytes arrive, then the peer stalls. All stop polls and
   * subsequent refills must expire at the original read deadline. */
  const char partial[] = "POST /" POOL_HOST "Content-Length: 4\r\n\r\na";
  memcpy(in->bytes, partial, sizeof partial - 1);
  in->pos = 0;
  in->end = sizeof partial - 1;
  pool_send(client, "bc");
  PoolReadProbe probe = {conn, in->read, 0, 0};
  in->read = pool_read_probe;
  in->context = &probe;
  int64_t start = pino_net_now_ms();
  ok = pino_http_conn_receive(conn, 1000, 120, 20, &stop, &req, &keep, &status);
  CHECK(!ok && !keep && status == 408 && probe.calls == 3);
  CHECK(probe.armed >= start + 120 && pino_net_now_ms() >= probe.armed);
  if (ok) pino_http_release(&req);
  in->read = probe.read;
  in->context = conn;
}

static void pool_test_direct_conn(void) {
  PinoTcpListenerResult l = pino_net_listen(LIT("127.0.0.1:0"));
  CHECK(!l.err_kind && l.value);
  PinoNetAddrResult a = pino_tcp_listener_local_addr(l.value);
  CHECK(!a.err_kind);
  PinoTcpStreamResult c = pino_net_connect(a.value);
  CHECK(!c.err_kind && c.value);
  PinoTcpStreamResult s = pino_tcp_listener_accept(l.value);
  CHECK(!s.err_kind && s.value);

  pool_send(c.value, "POST /" POOL_HOST "Content-Length: 20\r\n\r\n{\"amountCents\":1250}");
  PinoHttpConn conn;
  pino_http_conn_init(&conn, s.value, pino_net_now_ms());
  PinoHttpMessage req;
  bool keep_alive = false;
  int rejection = 0;
  /* stop_flag == NULL exercises the direct-deadline conn_read fast path. */
  CHECK(pino_http_conn_receive(&conn, 1000, 1000, 50, NULL, &req, &keep_alive, &rejection));
  CHECK(keep_alive && rejection == 0 && str_is(req.body, "{\"amountCents\":1250}") && pino_str_is_inline(&req.body));
  pino_http_release(&req);

  /* Exercise write_borrowed status lines (201, 204, 404, 418) with direct deadline. */
  PinoHttpResponse resp = {201, NULL, 0, LIT("{\"amountCents\":1250}")};
  CHECK(pino_http_write_response_ex(s.value, &resp, false, true, pino_net_now_ms() + 1000));
  pool_expect(c.value, "HTTP/1.1 201 Created\r\nConnection: keep-alive\r\nContent-Length: 20\r\n\r\n{\"amountCents\":1250}");
  resp.status = 418;
  resp.body = PINO_STR_EMPTY;
  CHECK(pino_http_write_response_ex(s.value, &resp, false, false, pino_net_now_ms() + 1000));
  pool_expect(c.value, "HTTP/1.1 418 \r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
  pool_test_reuse(&conn, c.value);

  pino_tcp_stream_release(s.value);
  pino_tcp_stream_release(c.value);
  pino_str_release(a.value);
  pino_str_release(a.err_msg);
  pino_str_release(c.err_msg);
  pino_str_release(s.err_msg);
  pino_str_release(l.err_msg);
  pino_tcp_listener_release(l.value);
}

static void test_http_pool(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoHttpPoolOptions o = PINO_HTTP_POOL_DEFAULTS;
  CHECK(pino_net_test_open_sockets() == 0);
  pool_test_receive_timeout();
  pool_test_direct_conn();
  CHECK(pino_net_test_open_sockets() == 0);
  o.workers = INT64_MAX;
  PinoNetResult r = pino_http_serve_pool(LIT("127.0.0.1:0"), &o, &pool_test_callbacks, 0, NULL);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN && !pool_test.made);
  pino_str_release(r.err_msg);
  o.workers = 4;
  r = pino_http_serve_pool(LIT("127.0.0.1:0"), &o, &pool_test_callbacks, 1, NULL);
  CHECK(r.err_kind == PINO_IOERR_PERMISSION_DENIED && str_is(r.err_msg, "The second worker could not build its handler."));
  CHECK(pool_test.made == 4 && pool_test.dropped == 4 && !pool_test.ready);
  pino_str_release(r.err_msg);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);

  o.idle_timeout_ms = 150;
  o.read_timeout_ms = 600;
  o.max_keepalive_requests = 4;
  PinoTask* owner = pool_test_start(o);
  pool_test_requests();
  pino_atomic_add_fetch(&pool_test.stop, 1);
  pool_test_join(owner);

  o.idle_timeout_ms = 10000;
  o.read_timeout_ms = 5000;
  o.queue_capacity = 1;
  owner = pool_test_start(o);
  pool_test_backpressure();
  pino_atomic_add_fetch(&pool_test.stop, 1);
  pool_test_join(owner);

  owner = pool_test_start(o);
  r = pino_http_serve_pool(LIT("127.0.0.1:0"), &o, &pool_test_callbacks, 0, NULL);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "An HTTP pool is already running."));
  pino_str_release(r.err_msg);
  PinoTcpStream* idle = pool_connect(POOL_GET);
  pool_expect(idle, POOL_KEEP "3\r\n\r\nGET");
  PinoTcpStream* active = pool_connect("GET /hold" POOL_HOST "\r\n");
  CHECK(pool_wait(&pool_test.held, 1));
  pino_atomic_add_fetch(&pool_test.stop, 1);
  pool_expect_closed(idle); /* wakes well before the 10-second idle deadline */
  pino_atomic_add_fetch(&pool_test.resume, 1);
  pool_expect(active, POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(active);
  pool_test_join(owner);
  CHECK(pool_test.handled == 2);
  pool_test_full_stop(o);
  CHECK(pino_net_test_open_sockets() == 0);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
#undef POOL_KEEP
#undef POOL_CLOSE
#undef POOL_END
#undef POOL_HOST
#undef POOL_GET
