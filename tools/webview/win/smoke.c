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
    int ready, closed, browser, stage;
} Test;

static const PinoWebViewBackendV1 *api;
static const uint8_t json[] = "{\"ok\":true}";
static Test test;
static HRESULT (WINAPI *initialize)(void *, DWORD);
static void (WINAPI *uninitialize)(void);

static const uint8_t page[] =
    "<!doctype html><meta charset=utf-8><script src='/app.js'></script>"
    "<script>window.__inline_ran=1</script>"
    "<script src='/app.js?alias'></script>"
    "<iframe src='/index.html'></iframe>";

static const uint8_t script[] =
    "(()=>{"
    "if(window.loaded)chrome.webview.postMessage({error:'duplicate script'});"
    "window.loaded=true;"
    "const denied=new Set();"
    "addEventListener('securitypolicyviolation',e=>denied.add(e.effectiveDirective));"
    "const send=o=>chrome.webview.postMessage(o);"
    "addEventListener('load',async()=>{"
    " try{"
    "  if(location.href!=='https://pino.invalid/index.html'||window!==top)throw Error('source');"
    "  if(navigator.serviceWorker){"
    "   const registered=await navigator.serviceWorker.register('/worker.js').then(()=>true,()=>false);"
    "   if(registered)throw Error('worker');"
    "  }"
    /* A claimed origin inside the message cannot authorize a different document URL. */
    "  history.replaceState(null,'','/forged.html');"
    "  send({origin:'https://pino.invalid/index.html',forged:true});"
    "  await new Promise(resolve=>setTimeout(resolve,150));"
    "  history.replaceState(null,'','/index.html');"
    "  let blocked=false;"
    "  try{await fetch('https://example.invalid/blocked')}catch{blocked=true}"
    "  const popup=window.open('https://example.invalid/');"
    "  location.assign('https://example.invalid/blocked');"
    "  await new Promise(resolve=>setTimeout(resolve,350));"
    "  if(typeof window.__inline_ran!=='undefined'||!denied.has('script-src-elem'))throw Error('inline');"
    "  if(!blocked||!denied.has('connect-src'))throw Error('fetch');"
    "  if(!denied.has('frame-src'))throw Error('frame');"
    "  if(popup!==null)throw Error('popup');"
    "  if(location.href!=='https://pino.invalid/index.html')throw Error('navigation');"
    "  chrome.webview.addEventListener('message',e=>{"
    /* Chromium can reorder object keys when forwarding native JSON. */
    "   const r=e.data;"
    "   if(!r||Object.keys(r).length!==4||r.v!==1||r.id!=='1'||r.ok!==true||"
    "      !r.value||Object.keys(r.value).length!==1||r.value.msg!=='hello_romdeau')send({error:'echo'});"
    "   else send({done:true,csp_ok:true,fetch_blocked:true,popup_blocked:true});"
    "  });"
    "  send({v:1,id:'1',method:'echo',args:{msg:'hello_romdeau'}});"
    " }catch(e){send({error:String(e)})}"
    "});})();";

static const uint8_t worker[] = "/* valid worker */";
static const PinoWebViewAsset assets[] = {
    {"app.js", "text/javascript", script, sizeof(script) - 1},
    {"index.html", "text/html", page, sizeof(page) - 1},
    {"worker.js", "text/javascript", worker, sizeof(worker) - 1}
};

static void on_message(void *ctx, uint64_t token, const uint8_t *msg, size_t len)
{
    static const char request[] =
        "{\"v\":1,\"id\":\"1\",\"method\":\"echo\",\"args\":{\"msg\":\"hello_romdeau\"}}";
    static const uint8_t reply[] =
        "{\"v\":1,\"id\":\"1\",\"ok\":true,\"value\":{\"msg\":\"hello_romdeau\"}}";
    static const char done[] =
        "{\"done\":true,\"csp_ok\":true,\"fetch_blocked\":true,\"popup_blocked\":true}";
    const char *expected = test.stage ? done : request;
    CHECK(test.browser && test.ready && !test.closed && ctx == &test && token == test.token);
    if (len != strlen(expected) || memcmp(msg, expected, len)) {
        fprintf(stderr, "Unexpected WebView message: %.*s\n", (int)len, (const char *)msg);
        test.stage = -1;
        api->close(test.handle);
        return;
    }
    if (++test.stage == 1)
        CHECK(!api->post_message(test.handle, token, reply, sizeof(reply) - 1));
    else api->close(test.handle);
}

static void CALLBACK timeout(HWND hwnd, UINT msg, UINT_PTR timer, DWORD time)
{
    (void)msg;
    (void)time;
    KillTimer(hwnd, timer);
    fprintf(stderr, "Timed out awaiting IPC stage %d.\n", test.stage);
    api->close(test.handle);
}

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
    if (test.browser) {
        CHECK(SetTimer(hwnd, 1, 15000, timeout));
        return;
    }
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
    if (test.browser) {
        CHECK(test.stage == 2);
        puts("In-memory HTML/JS, CSP, fetch, frame, worker, popup, navigation, forged URI and IPC echo passed.");
        return;
    }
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
    cfg.assets = assets;
    cfg.asset_count = sizeof(assets) / sizeof(assets[0]);
    cfg.on_ipc_message = on_message;
    test.browser = 1;
    cycle(&cfg, 0);
    CHECK(FreeLibrary(dll));
    return 0;
}
