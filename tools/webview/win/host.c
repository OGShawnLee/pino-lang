/* The SDK and all COM ownership stay on this side of the v1 boundary. */
#define _WIN32_WINNT 0x0a00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlwapi.h>
#include <WebView2.h>
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "webview_abi.h"

typedef ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler EnvHandler;
typedef ICoreWebView2CreateCoreWebView2ControllerCompletedHandler CtrlHandler;

typedef struct Message {
    struct Message *next;
    size_t len;
    uint8_t bytes[];
} Message;

#define EVENT(type) struct { ICoreWebView2##type##EventHandler handler; \
    volatile LONG refs; EventRegistrationToken token; BOOL attached; }

typedef struct Host {
    PinoWebViewBackendConfig cfg;
    DWORD thread;
    HMODULE module, loader;
    WCHAR profile[MAX_PATH];
    HANDLE browser;
    HWND hwnd;
    ATOM window_class;
    DPI_AWARENESS_CONTEXT previous_dpi;
    BOOL sta, running, ran, ready, closing, stop, destroying;
    HRESULT error;

    EnvHandler env_handler;
    CtrlHandler ctrl_handler;
    volatile LONG env_refs, ctrl_refs;
    ICoreWebView2Environment *env;
    ICoreWebView2Controller *controller;
    ICoreWebView2 *core;
    ICoreWebView2_22 *extended;
    EVENT(WebResourceRequested) resource;
    EVENT(NavigationStarting) navigation, frame;
    EVENT(ContentLoading) content;
    EVENT(NewWindowRequested) popup;
    EVENT(PermissionRequested) permission;
    EVENT(DownloadStarting) download;
    EVENT(LaunchingExternalUriScheme) external;
    EVENT(WebMessageReceived) message;
    BOOL filtered, workers_filtered, started, served, loaded, dispatching;
    Message *first, *last;
    size_t count, queued;
} Host;
#undef EVENT

static HRESULT win_error(void)
{
    DWORD code = GetLastError();
    return code ? HRESULT_FROM_WIN32(code) : E_FAIL;
}

static HRESULT utf16(const uint8_t *bytes, size_t len, WCHAR **out)
{
    int n;
    WCHAR *text;
    if (!bytes || !len || len > INT_MAX || memchr(bytes, 0, len)) return E_INVALIDARG;
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCSTR)bytes, (int)len, NULL, 0);
    if (!n) return win_error();
    text = malloc(((size_t)n + 1) * sizeof(*text));
    if (!text) return E_OUTOFMEMORY;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCSTR)bytes, (int)len, text, n)) {
        HRESULT hr = win_error();
        free(text);
        return hr;
    }
    text[n] = 0;
    *out = text;
    return S_OK;
}

static void request_close(void *handle);
static void fail(Host *h, HRESULT hr)
{
    if (SUCCEEDED(h->error)) h->error = hr;
    request_close(h);
}

#include "window.inc"
#include "com.inc"

static void request_close(void *handle)
{
    Host *h = handle;
    if (!h || h->thread != GetCurrentThreadId() || h->closing) return;
    h->closing = TRUE;
    if (!h->hwnd || !PostMessageW(h->hwnd, HOST_CLOSE, 0, 0)) {
        h->stop = TRUE;
        if (h->running) PostQuitMessage(0);
    }
}

static void destroy(void *handle)
{
    Host *h = handle;
    if (!h || h->thread != GetCurrentThreadId() || h->running || h->destroying) return;
    h->closing = h->destroying = TRUE;
    release_view(h);
    destroy_window(h);
    if (h->loader) FreeLibrary(h->loader);
    if (h->sta) CoUninitialize();
    cleanup_profile(h);
    assert(!h->env_refs && !h->ctrl_refs && !h->hwnd && !h->core && !h->controller && !h->env);
    free(h);
}

static int32_t create(const PinoWebViewBackendConfig *cfg, void **out)
{
    Host *h;
    WCHAR *title;
    HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (!cfg || !cfg->on_ready || !cfg->on_closed || (cfg->asset_count && !cfg->assets) ||
        cfg->width < 1 || cfg->width > 16384 || cfg->height < 1 || cfg->height > 16384)
        return E_INVALIDARG;
    hr = utf16(cfg->title, cfg->title_len, &title);
    if (FAILED(hr)) return hr;
    h = calloc(1, sizeof(*h));
    if (!h) {
        free(title);
        return E_OUTOFMEMORY;
    }
    h->cfg = *cfg;
    h->thread = GetCurrentThreadId();
    hr = init_com(h);
    if (SUCCEEDED(hr)) hr = create_window(h, title);
    if (SUCCEEDED(hr) && cfg->asset_count &&
        !SetWindowLongPtrW(h->hwnd, GWLP_WNDPROC, (LONG_PTR)dispatch_proc)) hr = win_error();
    free(title);
    if (SUCCEEDED(hr)) hr = start_environment(h);
    if (FAILED(hr)) {
        destroy(h);
        return hr;
    }
    *out = h;
    return 0;
}

static int32_t run(void *handle)
{
    Host *h = handle;
    if (!h || h->thread != GetCurrentThreadId() || h->ran || h->destroying) return E_UNEXPECTED;
    h->ran = h->running = TRUE;
    if (h->core && (!h->cfg.asset_count || h->loaded)) notify_ready(h);
    if (h->hwnd) pump(h);
    h->closing = TRUE;
    h->cfg.on_closed(h->cfg.host_ctx, h->cfg.session_token);
    h->running = FALSE;
    return h->error;
}

static int32_t post_message(void *handle, uint64_t token, const uint8_t *msg, size_t len)
{
    Host *h = handle;
    HRESULT hr;
    WCHAR *json;
    if (!h || h->thread != GetCurrentThreadId() || !h->ready || h->closing ||
        token != h->cfg.session_token) return E_UNEXPECTED;
    if (len > MESSAGE_LIMIT || (h->cfg.asset_count && !trusted_document(h, NULL)))
        return E_ACCESSDENIED;
    hr = utf16(msg, len, &json);
    if (FAILED(hr)) return hr;
    hr = ICoreWebView2_PostWebMessageAsJson(h->core, json);
    free(json);
    return FAILED(hr) ? hr : 0;
}

#define PINO_WEBVIEW_EXPORT __declspec(dllexport)
PINO_WEBVIEW_EXPORT const PinoWebViewBackendV1 *pino_webview_backend_v1(void)
{
    static const PinoWebViewBackendV1 api = {
        PINO_WEBVIEW_ABI_VERSION, sizeof(PinoWebViewBackendV1),
        create, run, post_message, request_close, destroy
    };
    return &api;
}
