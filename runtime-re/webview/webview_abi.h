#ifndef PINO_WEBVIEW_ABI_H
#define PINO_WEBVIEW_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PINO_WEBVIEW_ABI_VERSION 1u

/* Static packed assets. Path and MIME are terminated, data is a byte span. */
typedef struct PinoWebViewAsset {
  const char* path;
  const char* mime;
  const uint8_t* data;
  size_t size;
} PinoWebViewAsset;

/* Config stays valid through destroy. Marshal copied foreign events onto the
 * UI thread before invoking callbacks. Echo the original token on every event.
 * Invoke on_ready from run once the view accepts messages. */
typedef struct PinoWebViewBackendConfig {
  const uint8_t* title;
  size_t title_len;
  int32_t width, height;
  const PinoWebViewAsset* assets;
  size_t asset_count;
  uint64_t session_token;
  void (*on_ipc_message)(void* ctx, uint64_t token, const uint8_t* data, size_t len);
  void (*on_ready)(void* ctx, uint64_t token);
  void (*on_closed)(void* ctx, uint64_t token);
  void* host_ctx;
} PinoWebViewBackendConfig;

/* Zero means success. Return any partial handle through out_handle on
 * failure so the host can close and destroy it. A null handle leaves no
 * callbacks registered. Copy borrowed message bytes before post returns.
 * close requests shutdown. destroy disconnects and drains all callbacks
 * before returning and frees the adapter's own resources. */
typedef struct PinoWebViewBackendV1 {
  uint32_t abi_version, struct_size;
  int32_t (*create)(const PinoWebViewBackendConfig* cfg, void** out_handle);
  int32_t (*run)(void* handle);
  int32_t (*post_message)(void* handle, uint64_t token, const uint8_t* msg, size_t len);
  void (*close)(void* handle);
  void (*destroy)(void* handle);
} PinoWebViewBackendV1;

const PinoWebViewBackendV1* pino_webview_backend_v1(void);

#ifdef __cplusplus
}
#endif
#endif
