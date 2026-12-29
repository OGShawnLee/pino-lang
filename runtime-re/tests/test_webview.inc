#ifdef PINO_WEBVIEW
#include "../pino_webview.h"

static const uint8_t wvt_bytes[] = { 'a', 0, 255 };
static const PinoWebViewAsset wvt_assets[] = {
  { "index.html", "text/html", wvt_bytes, sizeof(wvt_bytes) }
};

enum {
  WVT_NORMAL, WVT_PIN, WVT_QUEUE, WVT_CANCEL, WVT_CREATE_FAIL, WVT_RUN_FAIL,
  WVT_NATIVE_CLOSE, WVT_NO_HANDLE, WVT_NO_READY, WVT_LIMIT
};

static struct {
  PinoWebViewBackendConfig cfg;
  int mode, runs, posts, calls, closes, destroys;
  bool inside;
} wvt;

static void wvt_send(uint64_t token, const uint8_t* data, size_t len) {
  wvt.cfg.on_ipc_message(wvt.cfg.host_ctx, token, data, len);
}

static int32_t wvt_create(const PinoWebViewBackendConfig* cfg, void** handle) {
  CHECK(pino_webview_state(cfg->host_ctx) == PINO_WEBVIEW_STARTING);
  CHECK(cfg->width == 1 && cfg->height == 16384);
  CHECK(cfg->title_len == 4 && memcmp(cfg->title, "Pino", 4) == 0);
  CHECK(cfg->assets == wvt_assets && cfg->asset_count == 1);
  CHECK(cfg->session_token != 0);
  wvt.cfg = *cfg;
  wvt_send(cfg->session_token, wvt_bytes, sizeof(wvt_bytes));
  CHECK(!pino_webview_post(cfg->host_ctx, wvt_bytes, 1, NULL));
  if (wvt.mode != WVT_NO_HANDLE) *handle = &wvt;
  return wvt.mode == WVT_CREATE_FAIL;
}

static int32_t wvt_post(void* handle, uint64_t token, const uint8_t* msg, size_t len) {
  CHECK(handle == &wvt && token == wvt.cfg.session_token);
  if (wvt.mode == WVT_LIMIT) CHECK(len == 1048576 && msg[len - 1] == 42);
  else CHECK(len == sizeof(wvt_bytes) && memcmp(msg, wvt_bytes, len) == 0);
  wvt.posts++;
  return 0;
}

static void wvt_close(void* handle) {
  CHECK(handle == &wvt);
  CHECK(pino_webview_state(wvt.cfg.host_ctx) == PINO_WEBVIEW_CLOSING);
  wvt.closes++;
  wvt.cfg.on_closed(wvt.cfg.host_ctx, wvt.cfg.session_token);
  wvt_send(wvt.cfg.session_token, wvt_bytes, sizeof(wvt_bytes));
}

static void wvt_destroy(void* handle) {
  CHECK(handle == &wvt);
  CHECK(pino_webview_state(wvt.cfg.host_ctx) == PINO_WEBVIEW_CLOSING);
  wvt.destroys++;
  wvt.cfg.on_ready(wvt.cfg.host_ctx, wvt.cfg.session_token);
  wvt_send(wvt.cfg.session_token, wvt_bytes, sizeof(wvt_bytes));
  CHECK(pino_webview_state(wvt.cfg.host_ctx) == PINO_WEBVIEW_CLOSING);
}

static void wvt_handler(PinoWebView* app, const uint8_t* data, size_t len, void* ctx) {
  CHECK(ctx == &wvt && app == wvt.cfg.host_ctx);
  CHECK(pino_webview_state(app) == PINO_WEBVIEW_RUNNING);
  CHECK(!wvt.inside);
  wvt.inside = true;
  wvt.calls++;
  if (wvt.calls == 1) {
    CHECK(len == sizeof(wvt_bytes) && memcmp(data, wvt_bytes, len) == 0);
    if (wvt.mode == WVT_PIN) pino_webview_release(app); /* Last caller ref. */
    CHECK(!pino_webview_run(app, NULL));
    CHECK(!pino_webview_post(app, data, 1048577, NULL));
    CHECK(!pino_webview_post(app, NULL, 1, NULL));
    if (wvt.mode == WVT_LIMIT) {
      uint8_t* bytes = PINO_ALLOC(pino_cur_alloc, 1048576, "WebViewTestBytes");
      memset(bytes, 42, 1048576);
      CHECK(pino_webview_post(app, bytes, 1048576, NULL));
      for (int i = 0; i < 5; i++) wvt_send(wvt.cfg.session_token, bytes, 1048576);
      pino_dealloc(pino_cur_alloc, bytes, 1048576);
    } else {
      CHECK(pino_webview_post(app, data, len, NULL));
    }
    if (wvt.mode == WVT_QUEUE || wvt.mode == WVT_CANCEL) {
      uint8_t i;
      for (i = 1; i <= 33; ++i) wvt_send(wvt.cfg.session_token, &i, 1);
      CHECK(wvt.calls == 1);
      if (wvt.mode == WVT_CANCEL) pino_webview_close(app);
    }
  } else if (wvt.mode == WVT_LIMIT) {
    CHECK(len == 1048576 && data[0] == 42 && data[len - 1] == 42);
  } else {
    CHECK(len == 1 && data[0] == wvt.calls - 1);
  }
  wvt.inside = false;
}

static PinoWebViewConfig wvt_config(void) {
  PinoWebViewConfig cfg = { LIT("Pino"), 1, 16384, wvt_assets, 1, wvt_handler, &wvt };
  return cfg;
}

static int32_t wvt_run(void* handle) {
  PinoWebView* app = wvt.cfg.host_ctx;
  uint64_t token = wvt.cfg.session_token;
  CHECK(handle == &wvt);
  wvt.runs++;
  wvt.cfg.on_ready(app, token + 1);
  CHECK(pino_webview_state(app) == PINO_WEBVIEW_STARTING);
  if (wvt.mode == WVT_NO_READY) return 0;
  wvt.cfg.on_ready(app, token);
  wvt.cfg.on_closed(app, token + 1);
  CHECK(pino_webview_state(app) == PINO_WEBVIEW_RUNNING);
  if (wvt.mode == WVT_RUN_FAIL) return -1;

  if (wvt.mode == WVT_PIN) {
    PinoWebViewConfig cfg = wvt_config();
    PinoWebView* other;
    CHECK(pino_webview_create(&cfg, &other, NULL));
    CHECK(!pino_webview_run(other, NULL));
    CHECK(pino_webview_state(other) == PINO_WEBVIEW_CREATED);
    pino_webview_close(other);
    CHECK(pino_webview_state(other) == PINO_WEBVIEW_CLOSED);
    pino_webview_release(other);
  }
  wvt_send(token - 1, wvt_bytes, sizeof(wvt_bytes));
  wvt_send(token + 1, wvt_bytes, sizeof(wvt_bytes));
  wvt_send(token, wvt_bytes, 1048577);
  wvt_send(token, NULL, 1);
  CHECK(wvt.calls == 0);
  wvt_send(token, wvt_bytes, sizeof(wvt_bytes));
  CHECK(wvt.calls == (wvt.mode == WVT_QUEUE ? 32 : wvt.mode == WVT_LIMIT ? 5 : 1));
  if (wvt.mode == WVT_NATIVE_CLOSE) wvt.cfg.on_closed(app, token);
  pino_webview_close(app);
  pino_webview_close(app);
  CHECK(pino_webview_state(app) == PINO_WEBVIEW_CLOSING);
  CHECK(!pino_webview_post(app, wvt_bytes, 1, NULL));
  wvt_send(token, wvt_bytes, sizeof(wvt_bytes));
  return 0;
}

static const PinoWebViewBackendV1 wvt_backend = {
  PINO_WEBVIEW_ABI_VERSION, sizeof(PinoWebViewBackendV1),
  wvt_create, wvt_run, wvt_post, wvt_close, wvt_destroy
};

static void wvt_invalid(PinoWebViewConfig cfg) {
  PinoWebViewStatus err;
  PinoWebView* app;
  CHECK(!pino_webview_create(&cfg, &app, &err));
  CHECK(!app && err.code == PINO_WEBVIEW_INVALID && pino_str_len(&err.message) > 0);
  pino_webview_status_drop(&err);
}

static void wvt_validation(void) {
  const int dims[] = { 0, -1, 16385 };
  PinoWebViewConfig cfg = wvt_config();
  for (size_t i = 0; i < sizeof(dims) / sizeof(dims[0]); i++) {
    cfg.width = dims[i];
    wvt_invalid(cfg);
    cfg.width = 1;
    cfg.height = dims[i];
    wvt_invalid(cfg);
    cfg.height = 16384;
  }
  cfg.title = LIT("");
  wvt_invalid(cfg);
  cfg.title = LIT("ab\0cd");
  wvt_invalid(cfg);
  cfg.title = LIT("\xed\xa0\x80");
  wvt_invalid(cfg);
  cfg = wvt_config();
  cfg.assets = NULL;
  wvt_invalid(cfg);
  cfg.assets = wvt_assets;
  cfg.asset_count = 0;
  wvt_invalid(cfg);

  CHECK(!pino_webview_set_test_backend(NULL));
#define WVT_REJECT(field, value) do { \
    PinoWebViewBackendV1 bad = wvt_backend; \
    bad.field = (value); \
    CHECK(!pino_webview_set_test_backend(&bad)); \
  } while (0)
  WVT_REJECT(abi_version, 2);
  WVT_REJECT(struct_size, sizeof(wvt_backend) - 1);
  WVT_REJECT(struct_size, sizeof(wvt_backend) + 1);
  WVT_REJECT(create, NULL);
  WVT_REJECT(run, NULL);
  WVT_REJECT(post_message, NULL);
  WVT_REJECT(close, NULL);
  WVT_REJECT(destroy, NULL);
#undef WVT_REJECT

  PinoWebView* app;
  PinoWebViewStatus err;
  cfg = wvt_config();
  cfg.title = pino_str_from_bytes("A long retained title \xef\xbf\xbd", 25);
  CHECK(pino_webview_create(&cfg, &app, NULL));
  pino_str_release(cfg.title);
  CHECK(!pino_webview_run(app, &err));
  CHECK(err.code == PINO_WEBVIEW_UNAVAILABLE);
  pino_webview_status_drop(&err);
  pino_webview_release(app);
}

static void wvt_cycle(int mode) {
  PinoWebViewConfig cfg = wvt_config();
  PinoWebView* app;
  PinoWebViewStatus err;
  memset(&wvt, 0, sizeof(wvt));
  wvt.mode = mode;
  CHECK(pino_webview_create(&cfg, &app, &err));
  CHECK(err.code == PINO_WEBVIEW_OK && pino_webview_state(app) == PINO_WEBVIEW_CREATED);
  pino_webview_status_drop(&err);
  CHECK(!pino_webview_post(app, wvt_bytes, 1, NULL));
  pino_webview_release(pino_webview_retain(app));
  bool failed = mode == WVT_CREATE_FAIL || mode == WVT_RUN_FAIL ||
                mode == WVT_NO_HANDLE || mode == WVT_NO_READY;
  CHECK(pino_webview_run(app, &err) == !failed);
  CHECK(err.code == (failed ? PINO_WEBVIEW_BACKEND_ERROR : PINO_WEBVIEW_OK));
  pino_webview_status_drop(&err);
  CHECK(wvt.runs == (mode != WVT_CREATE_FAIL && mode != WVT_NO_HANDLE));
  CHECK(wvt.closes == (mode != WVT_NATIVE_CLOSE && mode != WVT_NO_HANDLE));
  CHECK(wvt.destroys == (mode != WVT_NO_HANDLE));
  if (mode != WVT_PIN) {
    CHECK(pino_webview_state(app) == PINO_WEBVIEW_CLOSED);
    CHECK(!pino_webview_run(app, &err));
    CHECK(err.code == PINO_WEBVIEW_BAD_STATE);
    pino_webview_status_drop(&err);
    CHECK(!pino_webview_post(app, wvt_bytes, 1, NULL));
    wvt_send(wvt.cfg.session_token, wvt_bytes, sizeof(wvt_bytes));
    pino_webview_close(app);
    pino_webview_release(app);
  }
  CHECK(wvt.posts == !failed);
  CHECK(wvt.calls == (failed ? 0 : mode == WVT_QUEUE ? 32 : mode == WVT_LIMIT ? 5 : 1));
}

static void test_webview_all(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  wvt_validation();
  CHECK(pino_webview_set_test_backend(&wvt_backend));
  for (int mode = WVT_PIN; mode <= WVT_LIMIT; mode++) wvt_cycle(mode);
  for (int i = 0; i < 100; i++) {
    uint64_t a = pino_stat_alloc_count, f = pino_stat_dealloc_count;
    wvt_cycle(WVT_NORMAL);
    CHECK(pino_stat_alloc_count - a == pino_stat_dealloc_count - f);
  }
  CHECK(!pino_webview_set_test_backend(NULL));
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
#endif
