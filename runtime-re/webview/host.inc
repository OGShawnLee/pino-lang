/* UI-thread state. Each run snapshots its adapter and owns one pin until
 * destroy has drained callbacks. Tokens are unique across successive apps. */
#define WV_MESSAGE_LIMIT 1048576u
#define WV_QUEUE_LIMIT (4u * WV_MESSAGE_LIMIT)

typedef struct WebViewMessage {
  struct WebViewMessage* next;
  size_t len;
  uint8_t data[];
} WebViewMessage;

struct PinoWebView {
  PinoAlloc* alloc;
  size_t rc;
  PinoWebViewState state;
  PinoWebViewConfig cfg;
  PinoWebViewBackendV1 backend;
  void* handle;
  uint64_t session_token;
  size_t pending_calls, queued_bytes;
  WebViewMessage *head, *tail;
};

static PinoWebViewBackendV1 wv_backend;
static PinoWebView* wv_active;
static uint64_t wv_next_token;

bool pino_webview_set_test_backend(const PinoWebViewBackendV1* b) {
  if (!b || b->abi_version != PINO_WEBVIEW_ABI_VERSION || b->struct_size != sizeof(*b) ||
      !b->create || !b->run || !b->post_message || !b->close || !b->destroy) {
    wv_backend = (PinoWebViewBackendV1){0};
    return false;
  }
  wv_backend = *b;
  return true;
}

static bool wv_result(PinoWebViewStatus* out, int32_t code, const char* message) {
  if (out) {
    out->code = code;
    out->message = pino_str_from_bytes(message, (int64_t)strlen(message));
  }
  return code == PINO_WEBVIEW_OK;
}

void pino_webview_status_drop(PinoWebViewStatus* s) {
  if (s) {
    pino_str_release(s->message);
    *s = (PinoWebViewStatus){0};
  }
}

static bool wv_valid_title(const PinoString* title) {
  int64_t len = pino_str_len(title);
  if (len <= 0 || (uint64_t)len > SIZE_MAX) return false;
  const char* p = pino_str_data(title);
  const char* end = p + len;
  while (p < end) {
    int n;
    int32_t rune = pino_utf8_decode(p, end, &n);
    /* Invalid sequences consume one byte. Literal U+FFFD consumes three. */
    if (!rune || (rune == 0xfffd && n == 1)) return false;
    p += n;
  }
  return true;
}

bool pino_webview_create(const PinoWebViewConfig* cfg, PinoWebView** out_app, PinoWebViewStatus* err) {
  if (out_app) *out_app = NULL;
  if (!out_app || !cfg || !wv_valid_title(&cfg->title))
    return wv_result(err, PINO_WEBVIEW_INVALID, "Provide a nonempty UTF-8 title without NUL.");
  if (cfg->width < 1 || cfg->width > 16384 || cfg->height < 1 || cfg->height > 16384)
    return wv_result(err, PINO_WEBVIEW_INVALID, "Window dimensions must be between 1 and 16384.");
  if (!cfg->assets || !cfg->asset_count)
    return wv_result(err, PINO_WEBVIEW_INVALID, "Provide embedded desktop assets.");

  PinoAlloc* alloc = pino_cur_alloc;
  PinoWebView* app = PINO_ALLOC(alloc, sizeof(*app), "PinoWebView");
  *app = (PinoWebView){0};
  app->alloc = alloc;
  app->rc = 1;
  app->state = PINO_WEBVIEW_CREATED;
  app->cfg = *cfg;
  app->cfg.title = pino_str_retain(cfg->title);
  *out_app = app;
  return wv_result(err, PINO_WEBVIEW_OK, "");
}

PinoWebView* pino_webview_retain(PinoWebView* app) {
  if (app) app->rc++;
  return app;
}

void pino_webview_release(PinoWebView* app) {
  if (app && --app->rc == 0) {
    pino_str_release(app->cfg.title);
    pino_dealloc(app->alloc, app, sizeof(*app));
  }
}

PinoWebViewState pino_webview_state(const PinoWebView* app) {
  return app ? app->state : PINO_WEBVIEW_CLOSED;
}

static void wv_stop(PinoWebView* app) {
  app->state = PINO_WEBVIEW_CLOSING;
  app->session_token = 0;
}

void pino_webview_close(PinoWebView* app) {
  if (!app || app->state >= PINO_WEBVIEW_CLOSING) return;
  if (app->state == PINO_WEBVIEW_CREATED) {
    app->state = PINO_WEBVIEW_CLOSED;
    return;
  }
  wv_stop(app);
  if (app->handle) app->backend.close(app->handle);
}

bool pino_webview_post(PinoWebView* app, const uint8_t* msg, size_t len, PinoWebViewStatus* err) {
  if (pino_webview_state(app) != PINO_WEBVIEW_RUNNING)
    return wv_result(err, PINO_WEBVIEW_BAD_STATE, "The window is not running.");
  if (len > WV_MESSAGE_LIMIT)
    return wv_result(err, PINO_WEBVIEW_TOO_LARGE, "The reply exceeds 1 MiB.");
  if (!msg && len)
    return wv_result(err, PINO_WEBVIEW_INVALID, "Missing reply bytes.");
  if (app->backend.post_message(app->handle, app->session_token, msg, len))
    return wv_result(err, PINO_WEBVIEW_BACKEND_ERROR, "Could not send the reply.");
  return wv_result(err, PINO_WEBVIEW_OK, "");
}

void pino_webview_deliver_ipc(PinoWebView* app, uint64_t token, const uint8_t* data, size_t len) {
  if (pino_webview_state(app) != PINO_WEBVIEW_RUNNING || token != app->session_token ||
      !app->cfg.ipc_cb || (!data && len) || len > WV_MESSAGE_LIMIT ||
      app->pending_calls >= 32 || len > WV_QUEUE_LIMIT - app->queued_bytes) return;

  /* Borrow the first span. Only reentrant delivery needs a copy. Count
   * the executing handler toward the limit until it returns. */
  if (app->pending_calls++) {
    WebViewMessage* m = PINO_ALLOC(app->alloc, sizeof(*m) + len, "WebViewMessage");
    m->next = NULL;
    m->len = len;
    if (len) memcpy(m->data, data, len);
    if (app->tail) app->tail->next = m;
    else app->head = m;
    app->tail = m;
    app->queued_bytes += len;
    return;
  }

  app->cfg.ipc_cb(app, data, len, app->cfg.user_ctx);
  app->pending_calls--;
  while (app->head) {
    WebViewMessage* m = app->head;
    app->head = m->next;
    if (!app->head) app->tail = NULL;
    app->queued_bytes -= m->len;
    if (app->state == PINO_WEBVIEW_RUNNING)
      app->cfg.ipc_cb(app, m->data, m->len, app->cfg.user_ctx);
    app->pending_calls--;
    pino_dealloc(app->alloc, m, sizeof(*m) + m->len);
  }
}

static void wv_ipc(void* ctx, uint64_t token, const uint8_t* data, size_t len) {
  pino_webview_deliver_ipc(ctx, token, data, len);
}

static void wv_ready(void* ctx, uint64_t token) {
  PinoWebView* app = ctx;
  if (app->state == PINO_WEBVIEW_STARTING && app->handle && token == app->session_token)
    app->state = PINO_WEBVIEW_RUNNING;
}

static void wv_closed(void* ctx, uint64_t token) {
  PinoWebView* app = ctx;
  if (token && token == app->session_token) wv_stop(app);
}

bool pino_webview_run(PinoWebView* app, PinoWebViewStatus* err) {
  if (wv_active || pino_webview_state(app) != PINO_WEBVIEW_CREATED)
    return wv_result(err, PINO_WEBVIEW_BAD_STATE, "Only one window can run, once.");

  wv_active = pino_webview_retain(app);
  app->state = PINO_WEBVIEW_STARTING;
  app->backend = wv_backend;
  if (++wv_next_token == 0) ++wv_next_token;
  app->session_token = wv_next_token;
  PinoWebViewBackendConfig cfg = {
    (const uint8_t*)pino_str_data(&app->cfg.title), (size_t)pino_str_len(&app->cfg.title),
    (int32_t)app->cfg.width, (int32_t)app->cfg.height, app->cfg.assets, app->cfg.asset_count,
    app->session_token, wv_ipc, wv_ready, wv_closed, app
  };

  bool ok;
  if (!app->backend.create) {
    ok = wv_result(err, PINO_WEBVIEW_UNAVAILABLE, "The desktop backend is unavailable.");
  } else if (app->backend.create(&cfg, &app->handle) || !app->handle) {
    ok = wv_result(err, PINO_WEBVIEW_BACKEND_ERROR, "Could not create the window.");
  } else if (app->state == PINO_WEBVIEW_CLOSING) {
    ok = wv_result(err, PINO_WEBVIEW_OK, "");
  } else if (app->backend.run(app->handle) || app->state == PINO_WEBVIEW_STARTING) {
    ok = wv_result(err, PINO_WEBVIEW_BACKEND_ERROR, "Could not run the window.");
  } else {
    ok = wv_result(err, PINO_WEBVIEW_OK, "");
  }

  pino_webview_close(app);
  if (app->handle) app->backend.destroy(app->handle);
  app->handle = NULL;
  app->state = PINO_WEBVIEW_CLOSED;
  wv_active = NULL;
  pino_webview_release(app);
  return ok;
}
