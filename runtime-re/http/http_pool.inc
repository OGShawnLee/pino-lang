/* Keep-alive HTTP connections, borrowed writer, signals, and D-202 worker pool. */
/* Included from pino_http.c as a single C99 translation unit. */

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

static PinoNetResult conn_read_from(PinoHttpConn* conn, uint8_t* data, size_t cap, int64_t deadline,
                                    size_t* count, int64_t now) {
  for (;;) {
    if (http_stopped(conn->stop)) {
      *count = 0;
      return OK;
    }
    int64_t until = now + conn->poll_ms;
    if (!conn->stop || until > deadline) until = deadline;
    PinoNetResult r = pino_tcp_stream_receive(conn->stream, data, cap, until, count);
    if (until == deadline || !http_timeout(r)) return r;
    pino_str_release(r.err_msg);
    now = pino_net_now_ms();
  }
}

static PinoNetResult conn_read(void* ctx, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  PinoHttpConn* conn = ctx;
  /* Once armed, every fragment and stop poll shares this absolute deadline. */
  if (!conn->stop && deadline != INT64_MAX) {
    return pino_tcp_stream_receive(conn->stream, data, cap, deadline, count);
  }
  int64_t now = pino_net_now_ms();
  if (deadline == INT64_MAX) conn->reader.deadline = deadline = now + conn->read_ms;
  return conn_read_from(conn, data, cap, deadline, count, now);
}

static PinoNetResult conn_read_idle(PinoHttpConn* conn, uint8_t* data, size_t cap,
                                    int64_t idle_ms, size_t* count) {
  if (!conn->stop) {
    int64_t n = 0;
    PinoNetResult r = pino_tcp_stream_receive_timeout(conn->stream, data, (int64_t)cap, idle_ms, &n);
    *count = (size_t)n;
    return r;
  }
  int64_t first_ms = conn->poll_ms < idle_ms ? conn->poll_ms : idle_ms;
  int64_t n = 0;
  PinoNetResult r = pino_tcp_stream_receive_timeout(conn->stream, data, (int64_t)cap, first_ms, &n);
  *count = (size_t)n;
  if (first_ms == idle_ms || !http_timeout(r)) return r;
  pino_str_release(r.err_msg);
  if (http_stopped(conn->stop)) {
    *count = 0;
    return OK;
  }
  int64_t now = pino_net_now_ms();
  return conn_read_from(conn, data, cap, now + (idle_ms - first_ms), count, now);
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

  /* Only the first read includes queue time. A complete buffered or
   * immediately available keep-alive request needs no clock at all. */
  conn->read_ms = read_ms;
  if (conn->first) {
    in->deadline = conn->accepted_ms + read_ms;
    if (in->pos == in->end) {
      PinoNetResult first = refill(in);
      if (first.err_kind || !in->end) {
        if (http_timeout(first) && !http_stopped(stop_flag)) *status = 408;
        pino_str_release(first.err_msg);
        return false;
      }
    }
  } else {
    if (in->pos == in->end) {
      in->pos = 0;
      PinoNetResult first = conn_read_idle(conn, in->bytes, sizeof in->bytes, idle_ms, &in->end);
      if (first.err_kind || !in->end) {
        pino_str_release(first.err_msg);
        return false;
      }
    }
    in->deadline = INT64_MAX;
  }
  conn->first = false;
  int rejection;
  bool has_conn = false;
  PinoNetResult r = read_frame(in, HTTP_REQUEST, req, &rejection, &has_conn);
  if (r.err_kind) {
    if (!http_stopped(stop_flag)) *status = rejection;
    pino_str_release(r.err_msg);
    return false;
  }
  if (http_stopped(stop_flag)) {
    pino_http_release(req);
    return false;
  }
  *keep_alive = has_conn ? !connection_close(req) : true;
  return true;
}

typedef struct HttpDrain {
  int active;
  int64_t deadline; /* Published before the owner sets active. */
} HttpDrain;

static bool http_send(PinoTcpStream* stream, const char* bytes, int64_t len, int64_t deadline,
                      const HttpDrain* drain, int64_t timeout_ms) {
  const uint8_t* data = (const uint8_t*)bytes;
  /* A complete pool response can defer the clock until send stalls. After
   * the first poll only the unsent suffix and remaining budget survive. */
  if (timeout_ms > 0) {
    if (http_stopped(&drain->active)) {
      deadline = pino_net_now_ms() + timeout_ms;
    } else {
      int64_t started = 0;
      size_t left = (size_t)len;
      PinoNetResult r = timeout_ms <= HTTP_POLL_MS
          ? pino_net_write_progress_timeout(stream, &data, &left, timeout_ms)
          : pino_net_write_progress_poll(stream, &data, &left, HTTP_POLL_MS, &started);
      if (!r.err_kind) return true;
      bool retry = timeout_ms > HTTP_POLL_MS && http_timeout(r);
      pino_str_release(r.err_msg);
      if (!retry) return false;
      len = (int64_t)left;
      deadline = started + timeout_ms;
    }
  }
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
                           bool keep_alive, int64_t deadline, const HttpDrain* drain, int64_t timeout_ms) {
  char fast[2048];
  char* heap = NULL;
  char* block = fast;
  size_t used = 0;
  int n = -1;
  if (resp->status >= 200 && resp->status <= 599 && (!resp->count || resp->headers)) {
    n = write_status_line(block, 64, (int)resp->status);
  }
  bool ok = false;
  if (n >= 0) {
    bool overflow = false;
    ok = format_headers(block + n, sizeof fast - (size_t)n, &used, NULL, 0,
                        no_body(resp->status), keep_alive, resp->headers, resp->count,
                        resp->body, &overflow);
    if (!ok && overflow) {
      heap = (char*)PINO_ALLOC(pino_cur_alloc, 64u + HEADER_LIMIT, "HTTP response block");
      memcpy(heap, block, (size_t)n);
      block = heap;
      overflow = false;
      ok = format_headers(block + n, HEADER_LIMIT, &used, NULL, 0,
                          no_body(resp->status), keep_alive, resp->headers, resp->count,
                          resp->body, &overflow);
    }
  }
  if (!ok) {
    static const char err500[] =
        "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    if (heap != NULL) pino_dealloc(pino_cur_alloc, heap, 64u + HEADER_LIMIT);
    http_send(stream, err500, (int64_t)(sizeof err500 - 1u), deadline, drain, timeout_ms);
    return false;
  }
  used += (size_t)n;
  int64_t body_len = head ? 0 : pino_str_len(&resp->body);
  /* Coalesce small bodies directly into the active buffer (2 KiB stack or heap). */
  size_t coalesce_cap = heap != NULL ? 4096u : sizeof fast;
  if (body_len > 0 && used < coalesce_cap && (uint64_t)body_len <= coalesce_cap - used) {
    memcpy(block + used, pino_str_data(&resp->body), (size_t)body_len);
    used += (size_t)body_len;
    body_len = 0;
  }
  /* Split writes must share one absolute deadline across both pieces. */
  if (body_len && timeout_ms) {
    deadline = pino_net_now_ms() + timeout_ms;
    timeout_ms = 0;
  }
  bool sent = http_send(stream, block, (int64_t)used, deadline, drain, timeout_ms);
  if (heap != NULL) pino_dealloc(pino_cur_alloc, heap, 64u + HEADER_LIMIT);
  if (!sent) return false;
  return !body_len || http_send(stream, pino_str_data(&resp->body), body_len, deadline, drain, 0);
}

bool pino_http_write_response_ex(PinoTcpStream* stream, const PinoHttpResponse* response, bool head,
                                 bool keep_alive, int64_t deadline_ms) {
  return write_borrowed(stream, response, head, keep_alive, deadline_ms, NULL, 0);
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
  PinoHttpMessage req; /* Reuse its inline header slots for this peer. */
  pino_http_conn_init(&conn, stream, raw->accepted_ms);
  const PinoHttpPoolOptions* o = &pool->options;
  for (int64_t left = o->max_keepalive_requests; left > 0 && !pool_stopping(pool); left--) {
    bool reuse;
    int rejection;
    if (!pino_http_conn_receive(&conn, o->idle_timeout_ms, o->read_timeout_ms, HTTP_POLL_MS,
                                &pool->drain.active, &req, &reuse, &rejection)) {
      if (rejection && !pool_stopping(pool)) {
        PinoHttpResponse error = {rejection, NULL, 0, PINO_STR_EMPTY};
        write_borrowed(stream, &error, false, false, 0, &pool->drain, o->write_timeout_ms);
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
                               0, &pool->drain, o->write_timeout_ms);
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
