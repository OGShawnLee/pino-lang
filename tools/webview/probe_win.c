#include "../../runtime-re/webview/webview_abi.h"

#if PINO_WEBVIEW_ABI_VERSION != 1u
#error Expected Pino WebView ABI v1
#endif

#ifdef PROBE_ABI_ONLY
/* Exercise a loader's entry point and table checks without any SDK headers. */
static const PinoWebViewBackendV1 backend = {
    PINO_WEBVIEW_ABI_VERSION, sizeof(PinoWebViewBackendV1), NULL, NULL, NULL, NULL, NULL
};

const PinoWebViewBackendV1* pino_webview_backend_v1(void)
{
    return &backend;
}

int main(void)
{
    const PinoWebViewBackendV1* (*resolve)(void) = pino_webview_backend_v1;
    const PinoWebViewBackendV1* api = resolve();
    return api->abi_version != 1u || api->struct_size != sizeof(*api) ||
           sizeof(void*) != 8 || offsetof(PinoWebViewBackendV1, create) != 8;
}
#else
/* Use -isystem for the unmodified MIDL header (MSVC pragmas and extern IIDs). */
#define COBJMACROS
#include <windows.h>
#include <WebView2.h>
#include <stdio.h>
#include <string.h>
#include <wctype.h>

/* Each interface starts with IUnknown, followed by its first SDK method. */
#define CHECK_INTERFACE(type, first) \
    typedef char check_##type[sizeof(type) == sizeof(void*) && \
        offsetof(type, lpVtbl) == 0 && \
        offsetof(type##Vtbl, QueryInterface) == 0 && \
        offsetof(type##Vtbl, AddRef) == sizeof(void*) && \
        offsetof(type##Vtbl, Release) == 2 * sizeof(void*) && \
        offsetof(type##Vtbl, first) == 3 * sizeof(void*) && \
        sizeof(IID_##type) == 16 ? 1 : -1]

CHECK_INTERFACE(ICoreWebView2Environment, CreateCoreWebView2Controller);
CHECK_INTERFACE(ICoreWebView2Controller, get_IsVisible);
CHECK_INTERFACE(ICoreWebView2, get_Settings);
CHECK_INTERFACE(ICoreWebView2WebResourceRequestedEventArgs, get_Request);
CHECK_INTERFACE(ICoreWebView2WebMessageReceivedEventArgs, get_Source);
CHECK_INTERFACE(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, Invoke);

static int check_runtime(HMODULE loader)
{
    FARPROC proc = GetProcAddress(loader, "GetAvailableCoreWebView2BrowserVersionString");
    __typeof__(&GetAvailableCoreWebView2BrowserVersionString) version;
    LPWSTR ver = NULL;
    HRESULT hr;

    if (!proc || !GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions")) {
        fputs("Missing WebView2 loader exports.\n", stderr);
        return 1;
    }
    memcpy(&version, &proc, sizeof version);
    hr = version(NULL, &ver);
    if (FAILED(hr) || !ver || !*ver) {
        fprintf(stderr, "The WebView2 Runtime is unavailable. HRESULT 0x%08lx\n",
                (unsigned long)hr);
        CoTaskMemFree(ver);
        return 1;
    }
    printf("WebView2 Evergreen version: %ls\n", ver);
    CoTaskMemFree(ver);

    ver = NULL;
    hr = version(L"C:\\pino-nonexistent-webview2-folder", &ver);
    CoTaskMemFree(ver);
    if (hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
        fprintf(stderr, "Unexpected missing-folder HRESULT 0x%08lx\n", (unsigned long)hr);
        return 1;
    }
    puts("Missing WebView2 folder: ERROR_FILE_NOT_FOUND");
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    HMODULE loader;
    int result;
    if (argc != 2 || !iswalpha(argv[1][0])
        || argv[1][1] != L':' || argv[1][2] != L'\\') {
        fputs("Expected an absolute local loader path.\n", stderr);
        return 1;
    }
    loader = LoadLibraryExW(argv[1], NULL,
                            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader) {
        fprintf(stderr, "Cannot load WebView2Loader.dll (Windows error %lu).\n", GetLastError());
        return 1;
    }
    result = check_runtime(loader);
    FreeLibrary(loader);
    return result;
}
#endif
