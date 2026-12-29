/* The handler storage belongs to Host. Drop our initial references after
 * each async submission and keep pumping until WebView2 drops its own. */
#define HANDLER_METHODS(prefix, Type, field, refs, iid)                           \
static ULONG STDMETHODCALLTYPE prefix##_add(Type *self)                          \
{                                                                                 \
    Host *h = CONTAINING_RECORD(self, Host, field);                              \
    return InterlockedIncrement(&h->refs);                                       \
}                                                                                 \
static ULONG STDMETHODCALLTYPE prefix##_release(Type *self)                      \
{                                                                                 \
    Host *h = CONTAINING_RECORD(self, Host, field);                              \
    LONG remaining = InterlockedDecrement(&h->refs);                             \
    assert(remaining >= 0);                                                      \
    return remaining;                                                            \
}                                                                                 \
static HRESULT STDMETHODCALLTYPE prefix##_query(Type *self, REFIID id, void **out) \
{                                                                                 \
    if (!out) return E_POINTER;                                                  \
    *out = NULL;                                                                 \
    if (!IsEqualIID(id, &IID_IUnknown) && !IsEqualIID(id, &iid))                 \
        return E_NOINTERFACE;                                                    \
    *out = self;                                                                 \
    prefix##_add(self);                                                          \
    return S_OK;                                                                 \
}

HANDLER_METHODS(env, EnvHandler, env_handler, env_refs,
                IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
HANDLER_METHODS(ctrl, CtrlHandler, ctrl_handler, ctrl_refs,
                IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
#include "assets.inc"
#include "events.inc"
#undef HANDLER_METHODS

static HRESULT configure_view(Host *h)
{
    ICoreWebView2Settings *settings = NULL;
    HRESULT hr = ICoreWebView2Controller_get_CoreWebView2(h->controller, &h->core);
    if (FAILED(hr)) return hr;
    if (!h->core) return E_POINTER;
    hr = ICoreWebView2_get_Settings(h->core, &settings);
    if (FAILED(hr)) return hr;
    if (!settings) return E_POINTER;
    hr = ICoreWebView2Settings_put_AreDevToolsEnabled(settings, FALSE);
    if (SUCCEEDED(hr)) hr = ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(settings, FALSE);
    if (SUCCEEDED(hr)) hr = ICoreWebView2Settings_put_IsStatusBarEnabled(settings, FALSE);
    if (SUCCEEDED(hr)) hr = ICoreWebView2Settings_put_IsBuiltInErrorPageEnabled(settings, FALSE);
    if (SUCCEEDED(hr)) hr = ICoreWebView2Settings_put_AreHostObjectsAllowed(settings, FALSE);
    if (SUCCEEDED(hr)) hr = ICoreWebView2Settings_put_IsWebMessageEnabled(settings, TRUE);
    if (SUCCEEDED(hr)) hr = ICoreWebView2Settings_put_IsScriptEnabled(settings, TRUE);
    ICoreWebView2Settings_Release(settings);
    if (FAILED(hr) || h->closing) return hr;
    hr = set_bounds(h);
    if (SUCCEEDED(hr) && !h->closing && h->cfg.asset_count) hr = load_assets(h);
    return hr;
}

static HRESULT STDMETHODCALLTYPE ctrl_invoke(CtrlHandler *self, HRESULT hr,
                                             ICoreWebView2Controller *controller)
{
    Host *h = CONTAINING_RECORD(self, Host, ctrl_handler);
    if (h->closing) {
        if (controller) ICoreWebView2Controller_Close(controller);
        return S_OK;
    }
    if (SUCCEEDED(hr) && !controller) hr = E_POINTER;
    if (SUCCEEDED(hr)) {
        ICoreWebView2Controller_AddRef(controller);
        h->controller = controller;
        hr = configure_view(h);
    }
    if (FAILED(hr)) fail(h, hr);
    else if (!h->closing && !h->cfg.asset_count) notify_ready(h);
    return S_OK;
}

static ICoreWebView2CreateCoreWebView2ControllerCompletedHandlerVtbl ctrl_vtbl = {
    ctrl_query, ctrl_add, ctrl_release, ctrl_invoke
};

static HRESULT STDMETHODCALLTYPE env_invoke(EnvHandler *self, HRESULT hr,
                                            ICoreWebView2Environment *env)
{
    Host *h = CONTAINING_RECORD(self, Host, env_handler);
    if (h->closing) return S_OK;
    if (SUCCEEDED(hr) && !env) hr = E_POINTER;
    if (SUCCEEDED(hr)) {
        ICoreWebView2Environment_AddRef(env);
        h->env = env;
        h->ctrl_handler.lpVtbl = &ctrl_vtbl;
        ctrl_add(&h->ctrl_handler);
        hr = ICoreWebView2Environment_CreateCoreWebView2Controller(env, h->hwnd, &h->ctrl_handler);
        ctrl_release(&h->ctrl_handler);
    }
    if (FAILED(hr)) fail(h, hr);
    return S_OK;
}

static ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandlerVtbl env_vtbl = {
    env_query, env_add, env_release, env_invoke
};

static HRESULT init_com(Host *h)
{
    static const WCHAR file[] = L"WebView2Loader.dll";
    WCHAR path[MAX_PATH], *leaf;
    DWORD n;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return hr;
    h->sta = TRUE; /* Both S_FALSE and S_OK require CoUninitialize. */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, file, &h->module))
        return win_error();
    n = GetModuleFileNameW(h->module, path, MAX_PATH);
    if (!n) return win_error();
    if (n >= MAX_PATH || !(leaf = wcsrchr(path, L'\\')) ||
        (size_t)(leaf + 1 - path) + ARRAYSIZE(file) > MAX_PATH)
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    memcpy(leaf + 1, file, sizeof(file));
    h->loader = LoadLibraryExW(path, NULL,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    return h->loader ? S_OK : win_error();
}

static HRESULT make_profile(Host *h)
{
    WCHAR path[MAX_PATH];
    static const WCHAR prefix[] = L"pino-wv-";
    GUID guid;
    HRESULT hr = CoCreateGuid(&guid);
    if (FAILED(hr)) return hr;
    DWORD n = GetTempPathW(MAX_PATH, path);
    if (!n) return win_error();
    if (n > MAX_PATH - ARRAYSIZE(prefix) - 39)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    memcpy(path + n, prefix, sizeof(prefix));
    n += ARRAYSIZE(prefix) - 1;
    if (!StringFromGUID2(&guid, path + n, MAX_PATH - n)) return E_FAIL;
    if (!CreateDirectoryW(path, NULL)) return win_error();
    wcscpy(h->profile, path); /* Only clean a directory we actually created. */
    return S_OK;
}

static HRESULT start_environment(Host *h)
{
    __typeof__(&CreateCoreWebView2EnvironmentWithOptions) start;
    __typeof__(&GetAvailableCoreWebView2BrowserVersionString) check;
    FARPROC proc;
    WCHAR folder[MAX_PATH], *version = NULL;
    DWORD n = GetEnvironmentVariableW(L"PINO_WEBVIEW_TEST_BROWSER_DIR", folder, MAX_PATH);
    HRESULT hr;
    if (n >= MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    proc = GetProcAddress(h->loader, "CreateCoreWebView2EnvironmentWithOptions");
    if (!proc) return win_error();
    memcpy(&start, &proc, sizeof(start));
    proc = GetProcAddress(h->loader, "GetAvailableCoreWebView2BrowserVersionString");
    if (!proc) return win_error();
    memcpy(&check, &proc, sizeof(check));
    hr = check(n ? folder : NULL, &version);
    if (SUCCEEDED(hr) && (!version || !*version)) hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    CoTaskMemFree(version);
    if (FAILED(hr)) {
        fputs("The WebView2 Runtime is unavailable.\n", stderr);
        return hr;
    }
    hr = make_profile(h);
    if (FAILED(hr)) return hr;
    h->env_handler.lpVtbl = &env_vtbl;
    env_add(&h->env_handler);
    hr = start(n ? folder : NULL, h->profile, NULL, &h->env_handler);
    env_release(&h->env_handler);
    return hr;
}

static void release_view(Host *h)
{
    BOOL quit = FALSE;
    int exit_code = 0;
    /* A cancelled creation still delivers a completion on this STA. Never
     * free a handler or unload the adapter while the SDK holds a reference. */
    while (InterlockedCompareExchange(&h->env_refs, 0, 0) ||
           InterlockedCompareExchange(&h->ctrl_refs, 0, 0)) {
        MSG msg;
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                quit = TRUE;
                exit_code = (int)msg.wParam;
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } else {
            MsgWaitForMultipleObjectsEx(0, NULL, 25, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
    if (h->core) {
        UINT32 pid;
        detach_events(h);
        if (SUCCEEDED(ICoreWebView2_get_BrowserProcessId(h->core, &pid)))
            h->browser = OpenProcess(SYNCHRONIZE, FALSE, pid);
        ICoreWebView2_Release(h->core);
        h->core = NULL;
    }
    if (h->controller) {
        HRESULT hr = ICoreWebView2Controller_Close(h->controller);
        if (FAILED(hr) && SUCCEEDED(h->error)) h->error = hr;
        ICoreWebView2Controller_Release(h->controller);
        h->controller = NULL;
    }
    if (h->env) {
        ICoreWebView2Environment_Release(h->env);
        h->env = NULL;
    }
    check_event_refs(h);
    if (quit) PostQuitMessage(exit_code);
}

/* Never descend into a junction or symlink in the disposable profile. */
static BOOL remove_tree(const WCHAR *path)
{
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND;
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        if (attrs & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
        return DeleteFileW(path);
    }
    if (!(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW entry;
        size_t len = wcslen(path);
        WCHAR *child = malloc((len + MAX_PATH + 2) * sizeof(WCHAR));
        HANDLE find;
        if (!child) return FALSE;
        wcscpy(child, path);
        wcscpy(child + len, L"\\*");
        find = FindFirstFileW(child, &entry);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L"..")) continue;
                wcscpy(child + len + 1, entry.cFileName);
                remove_tree(child);
            } while (FindNextFileW(find, &entry));
            FindClose(find);
        }
        free(child);
    }
    return RemoveDirectoryW(path);
}

static void cleanup_profile(Host *h)
{
    if (h->browser) {
        WaitForSingleObject(h->browser, 5000);
        CloseHandle(h->browser);
    }
    if (!h->profile[0]) return;
    /* Child processes may briefly retain file locks after controller close. */
    for (int i = 0; i < 100; i++) {
        if (remove_tree(h->profile)) return;
        Sleep(50);
    }
    fputs("Could not remove the temporary WebView2 profile.\n", stderr);
}
