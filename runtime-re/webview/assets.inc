static const char* wv_origin(bool webkit) {
  return webkit ? PINO_WEBVIEW_WEBKIT_ORIGIN : PINO_WEBVIEW_WINDOWS_ORIGIN;
}

bool pino_webview_match_origin(const char* url, size_t len, bool webkit) {
  const char* origin = wv_origin(webkit);
  size_t n = strlen(origin);
  if (!url || len < n || memcmp(url, origin, n) || (len > n && url[n] != '/')) return false;
  for (size_t i = n; i < len; i++) {
    unsigned char c = (unsigned char)url[i];
    if (c <= 32 || c == 127 || c == '\\' || c == '@' || c == ':') return false;
  }
  return true;
}

/* Match the packer's portable path alphabet without URL decoding. */
static bool wv_path(const char* path, size_t len) {
  size_t start = 0, levels = 1;
  for (size_t i = 0; i < len; i++) {
    char c = path[i];
    if (c == '/') {
      if (i == start || path[i - 1] == '.' || ++levels > 32) return false;
      start = i + 1;
    } else if (c == '.') {
      if (i == start) return false;
    } else if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
               !(c >= '0' && c <= '9') && c != '-' && c != '_') return false;
  }
  return len > start && path[len - 1] != '.';
}

bool pino_webview_resolve_asset(const PinoWebViewAsset* assets, size_t count, const char* method,
                                const char* url, size_t len, bool webkit, const PinoWebViewAsset** out) {
  if (!out) return false;
  *out = NULL;
  size_t prefix = strlen(wv_origin(webkit)) + 1;
  if (!assets || !method || (strcmp(method, "GET") && strcmp(method, "HEAD")) ||
      len < prefix || len - prefix > 240 || !pino_webview_match_origin(url, len, webkit)) return false;

  char path[241] = "index.html";
  if (len > prefix) {
    if (!wv_path(url + prefix, len - prefix)) return false;
    memcpy(path, url + prefix, len - prefix);
    path[len - prefix] = 0;
  }
  size_t lo = 0, hi = count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int cmp = strcmp(path, assets[mid].path);
    if (cmp < 0) hi = mid;
    else if (cmp > 0) lo = mid + 1;
    else {
      *out = &assets[mid];
      return true;
    }
  }
  return false;
}
