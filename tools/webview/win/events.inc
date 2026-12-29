#define MESSAGE_LIMIT 1048576u
#define HOST_MESSAGE (WM_APP + 2)
#define INDEX_URI L"https://pino.invalid/index.html"

static BOOL canonical(LPCWSTR uri)
{
    return uri && (!wcscmp(uri, INDEX_URI) || !wcscmp(uri, L"https://pino.invalid/"));
}

/* The core WebMessageReceived event is top-level only. Never subscribe to
 * ICoreWebView2Frame messages. Pin one navigation for the lifetime of a token. */
static BOOL trusted_document(Host *h, LPCWSTR sender_uri)
{
    LPWSTR uri = NULL;
    BOOL ok = h->started && h->served && !h->closing &&
              SUCCEEDED(ICoreWebView2_get_Source(h->core, &uri)) && canonical(uri) &&
              (!sender_uri || !wcscmp(uri, sender_uri));
    CoTaskMemFree(uri);
    return ok;
}

/* Do not admit messages or call on_ready while Navigate is still on about:blank. */
static HRESULT STDMETHODCALLTYPE content_invoke(ICoreWebView2ContentLoadingEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2ContentLoadingEventArgs *args)
{
    Host *h = CONTAINING_RECORD(self, Host, content.handler);
    BOOL error_page;
    if (h->closing) return S_OK;
    if (sender != h->core || FAILED(ICoreWebView2ContentLoadingEventArgs_get_IsErrorPage(args, &error_page)) ||
        error_page || !trusted_document(h, NULL)) {
        fail(h, E_ACCESSDENIED);
        return S_OK;
    }
    h->loaded = TRUE;
    notify_ready(h);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE navigation_invoke(ICoreWebView2NavigationStartingEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2NavigationStartingEventArgs *args)
{
    Host *h = CONTAINING_RECORD(self, Host, navigation.handler);
    LPWSTR uri = NULL;
    BOOL redirect;
    BOOL allowed = !h->closing && !h->started && sender == h->core &&
                   SUCCEEDED(ICoreWebView2NavigationStartingEventArgs_get_IsRedirected(args, &redirect)) &&
                   !redirect && SUCCEEDED(ICoreWebView2NavigationStartingEventArgs_get_Uri(args, &uri)) &&
                   canonical(uri);
    CoTaskMemFree(uri);
    if (!allowed) return ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
    h->started = TRUE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE frame_invoke(ICoreWebView2NavigationStartingEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2NavigationStartingEventArgs *args)
{
    (void)self;
    (void)sender;
    return ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
}

static HRESULT STDMETHODCALLTYPE popup_invoke(ICoreWebView2NewWindowRequestedEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2NewWindowRequestedEventArgs *args)
{
    (void)self;
    (void)sender;
    return ICoreWebView2NewWindowRequestedEventArgs_put_Handled(args, TRUE);
}

static HRESULT STDMETHODCALLTYPE permission_invoke(ICoreWebView2PermissionRequestedEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2PermissionRequestedEventArgs *args)
{
    (void)self;
    (void)sender;
    return ICoreWebView2PermissionRequestedEventArgs_put_State(args, COREWEBVIEW2_PERMISSION_STATE_DENY);
}

static HRESULT STDMETHODCALLTYPE download_invoke(ICoreWebView2DownloadStartingEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2DownloadStartingEventArgs *args)
{
    (void)self;
    (void)sender;
    return ICoreWebView2DownloadStartingEventArgs_put_Cancel(args, TRUE);
}

static HRESULT STDMETHODCALLTYPE external_invoke(ICoreWebView2LaunchingExternalUriSchemeEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2LaunchingExternalUriSchemeEventArgs *args)
{
    (void)self;
    (void)sender;
    return ICoreWebView2LaunchingExternalUriSchemeEventArgs_put_Cancel(args, TRUE);
}

static void enqueue(Host *h, LPCWSTR json)
{
    if (!json || !*json || h->count >= 32 || wcsnlen(json, MESSAGE_LIMIT + 1) > MESSAGE_LIMIT) return;
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, json, -1, NULL, 0, NULL, NULL);
    if (n <= 1 || (size_t)n - 1 > MESSAGE_LIMIT || h->queued + n - 1 > 4 * MESSAGE_LIMIT) return;
    Message *m = malloc(sizeof(*m) + n);
    if (!m) {
        fail(h, E_OUTOFMEMORY);
        return;
    }
    m->next = NULL;
    m->len = (size_t)n - 1;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, json, -1, (char *)m->bytes, n, NULL, NULL) ||
        memchr(m->bytes, 0, m->len)) {
        free(m);
        return;
    }
    if (h->last) h->last->next = m;
    else h->first = m;
    h->last = m;
    h->count++;
    h->queued += m->len;
    if (!h->dispatching && h->first == m && !PostMessageW(h->hwnd, HOST_MESSAGE, 0, 0))
        fail(h, win_error());
}

static HRESULT STDMETHODCALLTYPE message_invoke(ICoreWebView2WebMessageReceivedEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args)
{
    Host *h = CONTAINING_RECORD(self, Host, message.handler);
    LPWSTR uri = NULL, json = NULL;
    if (!h->closing && h->ready && h->cfg.on_ipc_message && sender == h->core &&
        SUCCEEDED(ICoreWebView2WebMessageReceivedEventArgs_get_Source(args, &uri)) &&
        canonical(uri) && trusted_document(h, uri) &&
        SUCCEEDED(ICoreWebView2WebMessageReceivedEventArgs_get_WebMessageAsJson(args, &json)))
        enqueue(h, json);
    CoTaskMemFree(json);
    CoTaskMemFree(uri);
    return S_OK;
}

static void drain_messages(Host *h)
{
    if (h->dispatching) return;
    h->dispatching = TRUE;
    while (h->first) {
        Message *m = h->first;
        if (!h->closing && trusted_document(h, NULL))
            h->cfg.on_ipc_message(h->cfg.host_ctx, h->cfg.session_token, m->bytes, m->len);
        h->first = m->next;
        h->queued -= m->len;
        h->count--;
        free(m);
    }
    h->last = NULL;
    h->dispatching = FALSE;
}

/* Install before WebView2 sees the HWND. The posted message only wakes
 * the STA. Its payload is never interpreted as a pointer or trusted data. */
static LRESULT CALLBACK dispatch_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == HOST_MESSAGE) {
        Host *h = (Host *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (h && !h->closing) drain_messages(h);
        return 0;
    }
    return window_proc(hwnd, msg, wp, lp);
}

#define CALLBACK_TABLE(name, type) \
    HANDLER_METHODS(name, ICoreWebView2##type##EventHandler, name.handler, name.refs, \
                    IID_ICoreWebView2##type##EventHandler) \
    static ICoreWebView2##type##EventHandlerVtbl name##_vtbl = { \
        name##_query, name##_add, name##_release, name##_invoke \
    }

CALLBACK_TABLE(resource, WebResourceRequested);
CALLBACK_TABLE(navigation, NavigationStarting);
CALLBACK_TABLE(content, ContentLoading);
CALLBACK_TABLE(frame, NavigationStarting);
CALLBACK_TABLE(popup, NewWindowRequested);
CALLBACK_TABLE(permission, PermissionRequested);
CALLBACK_TABLE(download, DownloadStarting);
CALLBACK_TABLE(external, LaunchingExternalUriScheme);
CALLBACK_TABLE(message, WebMessageReceived);
#undef CALLBACK_TABLE

#define ATTACH(view, event, name) do { \
    h->name.handler.lpVtbl = &name##_vtbl; \
    name##_add(&h->name.handler); \
    hr = h->view->lpVtbl->add_##event(h->view, &h->name.handler, &h->name.token); \
    name##_release(&h->name.handler); \
    if (FAILED(hr)) return hr; \
    h->name.attached = TRUE; \
} while (0)

#define WORKERS (COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_SERVICE_WORKER | \
                 COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_SHARED_WORKER)

static HRESULT load_assets(Host *h)
{
    if (!lookup(h, "index.html")) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    HRESULT hr = ICoreWebView2_QueryInterface(h->core, &IID_ICoreWebView2_22, (void **)&h->extended);
    if (FAILED(hr)) return hr;
    hr = ICoreWebView2_AddWebResourceRequestedFilter(h->core, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    if (FAILED(hr)) return hr;
    h->filtered = TRUE;
    hr = ICoreWebView2_22_AddWebResourceRequestedFilterWithRequestSourceKinds(h->extended,
        L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL, WORKERS);
    if (FAILED(hr)) return hr;
    h->workers_filtered = TRUE;
    ATTACH(core, WebResourceRequested, resource);
    ATTACH(core, NavigationStarting, navigation);
    ATTACH(core, ContentLoading, content);
    ATTACH(core, FrameNavigationStarting, frame);
    ATTACH(core, NewWindowRequested, popup);
    ATTACH(core, PermissionRequested, permission);
    ATTACH(extended, DownloadStarting, download);
    ATTACH(extended, LaunchingExternalUriScheme, external);
    ATTACH(core, WebMessageReceived, message);
    return ICoreWebView2_Navigate(h->core, INDEX_URI);
}
#undef ATTACH

#define DETACH(view, event, name) do { \
    if (h->name.attached) { \
        HRESULT hr = h->view->lpVtbl->remove_##event(h->view, h->name.token); \
        if (FAILED(hr)) fail(h, hr); \
        h->name.attached = FALSE; \
    } \
} while (0)

static void detach_events(Host *h)
{
    drain_messages(h);
    DETACH(core, WebMessageReceived, message);
    DETACH(extended, LaunchingExternalUriScheme, external);
    DETACH(extended, DownloadStarting, download);
    DETACH(core, PermissionRequested, permission);
    DETACH(core, NewWindowRequested, popup);
    DETACH(core, FrameNavigationStarting, frame);
    DETACH(core, ContentLoading, content);
    DETACH(core, NavigationStarting, navigation);
    DETACH(core, WebResourceRequested, resource);
    if (h->workers_filtered)
        ICoreWebView2_22_RemoveWebResourceRequestedFilterWithRequestSourceKinds(h->extended,
            L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL, WORKERS);
    if (h->filtered)
        ICoreWebView2_RemoveWebResourceRequestedFilter(h->core, L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    if (h->extended) ICoreWebView2_22_Release(h->extended);
    h->extended = NULL;
}
#undef DETACH
#undef WORKERS

static void check_event_refs(const Host *h)
{
    (void)h;
    assert(!h->navigation.refs && !h->content.refs && !h->frame.refs && !h->resource.refs && !h->popup.refs &&
           !h->permission.refs && !h->download.refs && !h->external.refs && !h->message.refs);
}
