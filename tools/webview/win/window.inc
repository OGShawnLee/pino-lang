#define HOST_CLOSE (WM_APP + 1)
static const WCHAR class_name[] = L"Pino.WebView.Win.v1";

static HRESULT set_bounds(Host *h)
{
    RECT bounds;
    if (!GetClientRect(h->hwnd, &bounds)) return win_error();
    return ICoreWebView2Controller_put_Bounds(h->controller, bounds);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Host *h = (Host *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        h = ((CREATESTRUCTW *)lp)->lpCreateParams;
        h->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)h);
    }
    if (h) {
        switch (msg) {
        case WM_SIZE:
            if (h->controller && !h->closing && wp != SIZE_MINIMIZED) {
                HRESULT hr = set_bounds(h);
                if (FAILED(hr)) fail(h, hr);
            }
            return 0;
        case WM_DPICHANGED: {
            const RECT *r = (const RECT *)lp;
            SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_CLOSE:
            request_close(h);
            return 0;
        case HOST_CLOSE:
            h->closing = h->stop = TRUE;
            return 0;
        case WM_DESTROY:
            h->closing = TRUE;
            if (h->running) PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            h->hwnd = NULL;
            break;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HRESULT create_window(Host *h, const WCHAR *title)
{
    WNDCLASSEXW wc = {0};
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT r = {0, 0, h->cfg.width, h->cfg.height};
    UINT dpi;
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = window_proc;
    wc.hInstance = h->module;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = class_name;
    /* One private class for the active window. Unregister before DLL unload. */
    h->window_class = RegisterClassExW(&wc);
    if (!h->window_class) return win_error();
    h->previous_dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!CreateWindowExW(0, class_name, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                         CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, h->module, h))
        return win_error();

    /* Let Windows choose the monitor before converting logical pixels. */
    dpi = GetDpiForWindow(h->hwnd);
    if (dpi) {
        r.right = MulDiv(r.right, dpi, 96);
        r.bottom = MulDiv(r.bottom, dpi, 96);
        if (!AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi)) return win_error();
    } else if (!AdjustWindowRectEx(&r, style, FALSE, 0)) {
        return win_error();
    }
    if (!SetWindowPos(h->hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top,
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)) return win_error();
    return S_OK;
}

static void destroy_window(Host *h)
{
    if (h->hwnd) DestroyWindow(h->hwnd);
    if (h->previous_dpi) SetThreadDpiAwarenessContext(h->previous_dpi);
    if (h->window_class) UnregisterClassW(class_name, h->module);
}

static void notify_ready(Host *h)
{
    WCHAR hidden[2];
    if (!h->running || h->closing || h->ready) return;
    if (GetEnvironmentVariableW(L"PINO_WEBVIEW_SMOKE_HEADLESS", hidden, 2) != 1 ||
        hidden[0] != L'1') ShowWindow(h->hwnd, SW_SHOW);
    if (h->closing) return;
    h->ready = TRUE;
    h->cfg.on_ready(h->cfg.host_ctx, h->cfg.session_token);
}

static void release_view(Host *h);

static void pump(Host *h)
{
    MSG msg;
    for (;;) {
        /* Leave the COM callback stack before closing the controller. */
        if (h->stop && h->hwnd) {
            release_view(h);
            if (h->hwnd && !DestroyWindow(h->hwnd)) {
                h->error = win_error();
                break;
            }
        }
        BOOL result = GetMessageW(&msg, NULL, 0, 0);
        if (result == -1) h->error = win_error();
        if (result <= 0) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
