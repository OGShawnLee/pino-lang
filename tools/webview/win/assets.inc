/* Keep the route grammar and policy in sync with runtime-re/webview/assets.inc
 * and PINO_WEBVIEW_CSP. The adapter has no dependency on the Pino runtime. */
#define APP_ROOT "https://pino.invalid/"
#define APP_CSP L"default-src 'none'; script-src 'self'; style-src 'self'; " \
                L"img-src 'self'; font-src 'self'; connect-src 'none'; " \
                L"frame-src 'none'; base-uri 'none'; form-action 'none'"
#define COMMON_HEADERS L"X-Content-Type-Options: nosniff\r\nCache-Control: no-store\r\n" \
                       L"Content-Security-Policy: " APP_CSP L"\r\n"

static BOOL portable_path(const char *path)
{
    size_t start = 0, depth = 1, i;
    for (i = 0; path[i]; ++i) {
        char c = path[i];
        if (c == '/') {
            if (i == start || path[i - 1] == '.' || ++depth > 32) return FALSE;
            start = i + 1;
        } else if (c == '.') {
            if (i == start) return FALSE;
        } else if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
                   !(c >= '0' && c <= '9') && c != '-' && c != '_') return FALSE;
    }
    return i > start && path[i - 1] != '.';
}

static const PinoWebViewAsset *lookup(const Host *h, const char *path)
{
    size_t lo = 0, hi = h->cfg.asset_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const PinoWebViewAsset *asset = &h->cfg.assets[mid];
        int cmp = strcmp(path, asset->path);
        if (!cmp) return asset;
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

/* No decoding or normalization after WebView2 supplies its native URI. */
static int route(Host *h, LPCWSTR uri, LPCWSTR verb, BOOL *head, const PinoWebViewAsset **out)
{
    char url[sizeof(APP_ROOT) + 240], method[5];
    const char *path = url + sizeof(APP_ROOT) - 1;
    if (!uri || !verb ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, uri, -1, url, sizeof(url), NULL, NULL) ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, verb, -1, method, sizeof(method), NULL, NULL) ||
        strncmp(url, APP_ROOT, sizeof(APP_ROOT) - 1)) return 403;
    *head = !strcmp(method, "HEAD");
    if (!*head && strcmp(method, "GET")) return 403;
    if (!*path) path = "index.html";
    else if (!portable_path(path)) return 403;
    *out = lookup(h, path);
    return *out ? 200 : 404;
}

static HRESULT respond(Host *h, ICoreWebView2WebResourceRequestedEventArgs *args,
                       int status, BOOL head, const PinoWebViewAsset *asset)
{
    WCHAR headers[768], mime[128];
    ICoreWebView2WebResourceResponse *response = NULL;
    IStream *body = NULL;
    LPCWSTR reason = status == 403 ? L"Forbidden" : L"Not Found";
    LPCWSTR fields = COMMON_HEADERS L"Content-Length: 0\r\n";
    HRESULT hr;
    if (status == 200) {
        if (!asset->mime || strpbrk(asset->mime, "\r\n") || asset->size > 16777216 ||
            (asset->size && !asset->data) ||
            !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, asset->mime, -1, mime, ARRAYSIZE(mime)))
            return E_INVALIDARG;
        int count = swprintf(headers, ARRAYSIZE(headers), COMMON_HEADERS
                             L"Content-Type: %ls\r\nContent-Length: %u\r\n",
                             mime, (unsigned)asset->size);
        if (count < 0 || (size_t)count >= ARRAYSIZE(headers)) return E_FAIL;
        fields = headers;
        reason = L"OK";
        if (!head && asset->size) {
            body = SHCreateMemStream(asset->data, (UINT)asset->size);
            if (!body) return E_OUTOFMEMORY;
        }
    }
    hr = ICoreWebView2Environment_CreateWebResourceResponse(h->env, body, status, reason,
                                                            fields, &response);
    if (body) IStream_Release(body);
    if (SUCCEEDED(hr) && !response) return E_POINTER;
    if (SUCCEEDED(hr)) hr = ICoreWebView2WebResourceRequestedEventArgs_put_Response(args, response);
    if (response) ICoreWebView2WebResourceResponse_Release(response);
    return hr;
}

static BOOL document_request(ICoreWebView2WebResourceRequestedEventArgs *args,
                             ICoreWebView2WebResourceRequest *request)
{
    ICoreWebView2WebResourceRequestedEventArgs2 *extended = NULL;
    ICoreWebView2HttpRequestHeaders *headers = NULL;
    COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS kind;
    BOOL registration = TRUE;
    HRESULT hr = ICoreWebView2WebResourceRequestedEventArgs_QueryInterface(args,
        &IID_ICoreWebView2WebResourceRequestedEventArgs2, (void **)&extended);
    if (FAILED(hr)) return FALSE;
    hr = ICoreWebView2WebResourceRequestedEventArgs2_get_RequestedSourceKind(extended, &kind);
    ICoreWebView2WebResourceRequestedEventArgs2_Release(extended);
    if (FAILED(hr) || kind != COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_DOCUMENT) return FALSE;
    hr = ICoreWebView2WebResourceRequest_get_Headers(request, &headers);
    if (FAILED(hr)) return FALSE;
    hr = ICoreWebView2HttpRequestHeaders_Contains(headers, L"Service-Worker", &registration);
    ICoreWebView2HttpRequestHeaders_Release(headers);
    return SUCCEEDED(hr) && !registration;
}

static HRESULT STDMETHODCALLTYPE resource_invoke(ICoreWebView2WebResourceRequestedEventHandler *self,
    ICoreWebView2 *sender, ICoreWebView2WebResourceRequestedEventArgs *args)
{
    Host *h = CONTAINING_RECORD(self, Host, resource.handler);
    ICoreWebView2WebResourceRequest *request = NULL;
    LPWSTR uri = NULL, method = NULL;
    const PinoWebViewAsset *asset = NULL;
    BOOL head = FALSE;
    int status = 403;
    HRESULT hr;
    if (!h->closing && sender == h->core &&
        SUCCEEDED(ICoreWebView2WebResourceRequestedEventArgs_get_Request(args, &request)) &&
        request && document_request(args, request) &&
        SUCCEEDED(ICoreWebView2WebResourceRequest_get_Uri(request, &uri)) &&
        SUCCEEDED(ICoreWebView2WebResourceRequest_get_Method(request, &method)))
        status = route(h, uri, method, &head, &asset);
    CoTaskMemFree(uri);
    CoTaskMemFree(method);
    if (request) ICoreWebView2WebResourceRequest_Release(request);
    hr = respond(h, args, status, head, asset);
    if (SUCCEEDED(hr) && status == 200 && !head && !strcmp(asset->path, "index.html"))
        h->served = TRUE;
    if (FAILED(hr)) {
        /* A null response is a network fallback. Keep the denial independent
         * of the asset's MIME, size and stream allocation. */
        HRESULT denied = respond(h, args, 403, TRUE, NULL);
        if (FAILED(denied)) ICoreWebView2_Stop(h->core);
        fail(h, hr);
    }
    return hr;
}
