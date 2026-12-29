/* Compile this consumer with both GCC and TinyCC, without the WebView2 SDK. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "webview_abi.h"

#ifndef LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x100
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x800
#endif

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "WebView smoke line %d failed: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

typedef struct Test {
    void *handle;
    uint64_t token;
    int ready, closed;
} Test;

static const PinoWebViewBackendV1 *api;
static const uint8_t json[] = "{\"ok\":true}";
static Test test;
static HRESULT (WINAPI *initialize)(void *, DWORD);
static void (WINAPI *uninitialize)(void);

static BOOL CALLBACK find_window(HWND hwnd, LPARAM result)
{
    WCHAR name[64];
    if (GetClassNameW(hwnd, name, 64) && !wcscmp(name, L"Pino.WebView.Win.v1")) {
        *(HWND *)result = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND window(void)
{
    HWND hwnd = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_window, (LPARAM)&hwnd);
    return hwnd;
}

static void on_ready(void *ctx, uint64_t token)
{
    HWND hwnd = window();
    RECT before, after;
    const uint8_t invalid[] = {0xc0, 0x80};
    CHECK(ctx == &test && token == test.token && !test.closed && !test.ready);
    test.ready++;
    CHECK(hwnd && !IsWindowVisible(hwnd));
    CHECK(GetClientRect(hwnd, &before) && before.right > 0 && before.bottom > 0);
    CHECK(SetWindowPos(hwnd, NULL, 0, 0, 721, 517, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    CHECK(GetClientRect(hwnd, &after) && after.right != before.right);
    CHECK(api->post_message(test.handle, token + 1, json, sizeof(json) - 1) != 0);
    CHECK(api->post_message(test.handle, token, invalid, sizeof(invalid)) != 0);
    CHECK(api->post_message(test.handle, token, json, sizeof(json) - 1) == 0);
    api->close(test.handle);
    CHECK(api->post_message(test.handle, token, json, sizeof(json) - 1) != 0);
}

static void on_closed(void *ctx, uint64_t token)
{
    CHECK(ctx == &test && token == test.token && !test.closed);
    test.closed++;
}

static void clean(void)
{
    MSG msg;
    CHECK(!window());
    CHECK(!PeekMessageW(&msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE));
    /* An outstanding STA initialization would reject this MTA or return S_FALSE. */
    CHECK(initialize(NULL, 0) == 0);
    uninitialize();
}

static void cycle(PinoWebViewBackendConfig *cfg, int cancel)
{
    int32_t status;
    WCHAR title[32];
    test.ready = test.closed = 0;
    cfg->session_token = ++test.token;
    status = api->create(cfg, &test.handle);
    if (status) fprintf(stderr, "create HRESULT 0x%08lx\n", (unsigned long)status);
    CHECK(!status && test.handle && window());
    CHECK(GetWindowTextW(window(), title, 32) && !wcscmp(title, L"Pino \x2713"));
    CHECK(!test.ready && !test.closed);
    CHECK(api->post_message(test.handle, test.token, json, sizeof(json) - 1) != 0);
    if (cancel) SendMessageW(window(), WM_CLOSE, 0, 0);
    status = api->run(test.handle);
    if (status) fprintf(stderr, "run HRESULT 0x%08lx\n", (unsigned long)status);
    CHECK(!status && test.ready == !cancel && test.closed == 1);
    CHECK(api->run(test.handle) != 0 && test.closed == 1);
    api->destroy(test.handle);
    test.handle = NULL;
    CHECK(test.ready == !cancel && test.closed == 1);
    clean();
    puts(cancel ? "WM_CLOSE during startup passed." :
         "on_ready, resize, post_message, close, on_closed and destroy passed.");
}

static void destroy_before_run(PinoWebViewBackendConfig *cfg)
{
    CHECK(!api->create(cfg, &test.handle) && test.handle);
    api->close(test.handle);
    api->destroy(test.handle);
    test.handle = NULL;
    CHECK(!test.ready && !test.closed);
    clean();
    puts("Startup cancellation without run passed.");
}

int main(void)
{
    static const uint8_t title[] = "Pino \xe2\x9c\x93";
    PinoWebViewBackendConfig cfg = {0};
    const PinoWebViewBackendV1 *(*resolve)(void);
    WCHAR path[MAX_PATH];
    FARPROC proc;
    HMODULE dll, ole;
    DWORD len = GetEnvironmentVariableW(L"PINO_WEBVIEW_SMOKE_DLL", path, MAX_PATH);
    CHECK(len > 3 && len < MAX_PATH && path[1] == L':' && path[2] == L'\\');
    dll = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    CHECK(dll);
    proc = GetProcAddress(dll, "pino_webview_backend_v1");
    CHECK(proc);
    memcpy(&resolve, &proc, sizeof(resolve));
    api = resolve();
    CHECK(api && api->abi_version == PINO_WEBVIEW_ABI_VERSION && api->struct_size == sizeof(*api));
    CHECK(api->create && api->run && api->post_message && api->close && api->destroy);

    /* TinyCC ships without an ole32 import library. */
    ole = GetModuleHandleW(L"ole32.dll");
    CHECK(ole);
    proc = GetProcAddress(ole, "CoInitializeEx");
    CHECK(proc);
    memcpy(&initialize, &proc, sizeof(initialize));
    proc = GetProcAddress(ole, "CoUninitialize");
    CHECK(proc);
    memcpy(&uninitialize, &proc, sizeof(uninitialize));

    cfg.title = title;
    cfg.title_len = sizeof(title) - 1;
    cfg.width = 480;
    cfg.height = 320;
    cfg.on_ready = on_ready;
    cfg.on_closed = on_closed;
    cfg.host_ctx = &test;
    cfg.session_token = test.token = 0x1234567800000000ULL;
    CHECK(SetEnvironmentVariableW(L"PINO_WEBVIEW_SMOKE_HEADLESS", L"1"));
    cfg.title_len = sizeof(title);
    CHECK(api->create(&cfg, &test.handle) != 0 && !test.handle); /* Embedded NUL. */
    cfg.title_len = sizeof(title) - 2;
    CHECK(api->create(&cfg, &test.handle) != 0 && !test.handle); /* Truncated UTF-8. */
    cfg.title_len = sizeof(title) - 1;
    cfg.width = 16385;
    CHECK(api->create(&cfg, &test.handle) != 0 && !test.handle);
    cfg.width = 480;
    CHECK(initialize(NULL, 0) == 0);
    CHECK((uint32_t)api->create(&cfg, &test.handle) == 0x80010106u && !test.handle);
    uninitialize();
    clean();

    CHECK(SetEnvironmentVariableW(L"PINO_WEBVIEW_TEST_BROWSER_DIR", L"C:\\pino-nonexistent-webview2-folder"));
    CHECK(initialize(NULL, 2) == 0);
    CHECK((uint32_t)api->create(&cfg, &test.handle) == 0x80070002u && !test.handle);
    CHECK(initialize(NULL, 2) == 1);
    uninitialize();
    uninitialize();
    CHECK(!test.ready && !test.closed);
    clean();
    puts("Missing runtime and apartment balance passed.");
    CHECK(SetEnvironmentVariableW(L"PINO_WEBVIEW_TEST_BROWSER_DIR", NULL));
    destroy_before_run(&cfg);
    cycle(&cfg, 1);
    cycle(&cfg, 0);
    cycle(&cfg, 0);
    CHECK(FreeLibrary(dll));
    return 0;
}
