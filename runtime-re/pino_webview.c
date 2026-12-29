/* Optional desktop host. Platform SDKs live in separate adapters. */
#ifdef PINO_WEBVIEW
#include "pino_webview.h"
#include <string.h>

#include "webview/host.inc"
#include "webview/assets.inc"
#include "webview/ipc.inc"
#else
typedef int pino_webview_unused_t;
#endif
