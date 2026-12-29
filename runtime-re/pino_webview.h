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

#define PINO_WEBVIEW_WINDOWS_ORIGIN "https://pino.invalid"
#define PINO_WEBVIEW_WEBKIT_ORIGIN "pino://app"
#define PINO_WEBVIEW_CSP "default-src 'none'; script-src 'self'; style-src 'self'; " \
  "img-src 'self'; font-src 'self'; connect-src 'none'; frame-src 'none'; " \
  "base-uri 'none'; form-action 'none'"
#define PINO_WEBVIEW_NOSNIFF "X-Content-Type-Options: nosniff"

bool pino_webview_match_origin(const char* url, size_t len, bool is_webkit);
bool pino_webview_resolve_asset(const PinoWebViewAsset* assets, size_t count, const char* method,
                                const char* url, size_t url_len, bool is_webkit,
                                const PinoWebViewAsset** out_asset);

/* Supply native metadata on receipt and again when settling a reply. */
typedef struct PinoWebViewIpcOrigin {
  const char* origin;
  size_t origin_len;
  bool is_top_frame, is_webkit;
  uint64_t session_token;
} PinoWebViewIpcOrigin;

typedef struct PinoWebViewRequest {
  char id[21], method[65];
  const uint8_t* args_ptr; /* Borrows the pinned request until dispatch ends. */
  size_t args_len;
} PinoWebViewRequest;

typedef struct PinoWebViewPending {
  uint64_t session_token;
  uint8_t count;
  char id[32][21];
} PinoWebViewPending;

typedef enum PinoWebViewIpcResult {
  PINO_WEBVIEW_IPC_OK, PINO_WEBVIEW_INVALID_REQUEST, PINO_WEBVIEW_DUPLICATE_ID,
  PINO_WEBVIEW_BUSY, PINO_WEBVIEW_ENCODING_ERROR, PINO_WEBVIEW_OVERSIZED_OUTPUT
} PinoWebViewIpcResult;

bool pino_webview_parse_request(const PinoWebViewIpcOrigin* sender, uint64_t live_token,
                                const uint8_t* data, size_t len, PinoWebViewRequest* out);
/* Reset on navigation with a fresh nonzero token, or with zero on close. */
void pino_webview_pending_reset(PinoWebViewPending* pending, uint64_t token);
PinoWebViewIpcResult pino_webview_admit(PinoWebViewPending* pending, const PinoWebViewIpcOrigin* sender,
                                        const char* id);
bool pino_webview_settle(PinoWebViewPending* pending, const PinoWebViewIpcOrigin* sender, const char* id);

/* Success transfers an owned string. Supply only approved user-facing messages. */
PinoWebViewIpcResult pino_webview_build_ok_reply(const char* id, const char* raw_value_json,
                                                 size_t raw_value_len, PinoString* out);
PinoWebViewIpcResult pino_webview_build_err_reply(const char* id, const char* code,
                                                  const char* message, PinoString* out);

#endif
#endif
