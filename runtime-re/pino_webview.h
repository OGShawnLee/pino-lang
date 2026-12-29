#ifndef PINO_WEBVIEW_H
#define PINO_WEBVIEW_H
#ifdef PINO_WEBVIEW
#include "pino_rt.h"
#include "webview/webview_abi.h"

typedef struct PinoWebView PinoWebView;

typedef enum PinoWebViewState {
  PINO_WEBVIEW_CREATED, PINO_WEBVIEW_STARTING, PINO_WEBVIEW_RUNNING,
  PINO_WEBVIEW_CLOSING, PINO_WEBVIEW_CLOSED
} PinoWebViewState;

enum {
  PINO_WEBVIEW_OK, PINO_WEBVIEW_INVALID, PINO_WEBVIEW_BAD_STATE,
  PINO_WEBVIEW_UNAVAILABLE, PINO_WEBVIEW_BACKEND_ERROR, PINO_WEBVIEW_TOO_LARGE
};

typedef struct PinoWebViewStatus {
  int32_t code;
  PinoString message;
} PinoWebViewStatus;

/* The host retains title. Assets are static and user_ctx lives through run.
 * ipc_cb borrows the app and the byte span only for the duration of the call. */
typedef struct PinoWebViewConfig {
  PinoString title;
  int64_t width, height;
  const PinoWebViewAsset* assets;
  size_t asset_count;
  void (*ipc_cb)(PinoWebView* app, const uint8_t* data, size_t len, void* user_ctx);
  void* user_ctx;
} PinoWebViewConfig;

/* UI thread only. Invalid tables (including NULL) clear the test override.
 * Status outputs are optional. Drop an owned error before reusing its slot. */
bool pino_webview_set_test_backend(const PinoWebViewBackendV1* backend);
bool pino_webview_create(const PinoWebViewConfig* cfg, PinoWebView** out_app, PinoWebViewStatus* err_out);
PinoWebView* pino_webview_retain(PinoWebView* app);
void pino_webview_release(PinoWebView* app);
bool pino_webview_run(PinoWebView* app, PinoWebViewStatus* err_out);
bool pino_webview_post(PinoWebView* app, const uint8_t* msg, size_t len, PinoWebViewStatus* err_out);
void pino_webview_close(PinoWebView* app);
PinoWebViewState pino_webview_state(const PinoWebView* app);
void pino_webview_deliver_ipc(PinoWebView* app, uint64_t session_token, const uint8_t* data, size_t len);
void pino_webview_status_drop(PinoWebViewStatus* s);

#endif
#endif
