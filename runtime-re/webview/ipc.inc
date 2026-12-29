/* Validate syntax without converting numbers or allocating decoded payloads. */
typedef struct WvCursor {
  const char *p, *end;
} WvCursor;

static bool wv_sender(const PinoWebViewIpcOrigin* s, uint64_t live) {
  return s && s->is_top_frame && live && live == s->session_token &&
         s->origin_len == strlen(wv_origin(s->is_webkit)) &&
         pino_webview_match_origin(s->origin, s->origin_len, s->is_webkit);
}

static bool wv_utf8(const char* p, const char* end) {
  while (p < end) {
    int n;
    if (pino_utf8_decode(p, end, &n) == 0xfffd && n == 1) return false;
    p += n;
  }
  return true;
}

static void wv_space(WvCursor* c) {
  while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r')) c->p++;
}

static bool wv_take(WvCursor* c, char ch) {
  if (c->p == c->end || *c->p != ch) return false;
  c->p++;
  return true;
}

static bool wv_literal(WvCursor* c, const char* word) {
  size_t n = strlen(word);
  if ((size_t)(c->end - c->p) < n || memcmp(c->p, word, n)) return false;
  c->p += n;
  return true;
}

static bool wv_digit(char ch) { return ch >= '0' && ch <= '9'; }

static bool wv_digits(WvCursor* c) {
  const char* start = c->p;
  while (c->p < c->end && wv_digit(*c->p)) c->p++;
  return c->p != start;
}

static bool wv_number(WvCursor* c) {
  wv_take(c, '-');
  if (!wv_take(c, '0') && !wv_digits(c)) return false;
  if (wv_take(c, '.') && !wv_digits(c)) return false;
  if (wv_take(c, 'e') || wv_take(c, 'E')) {
    if (!wv_take(c, '+')) wv_take(c, '-');
    return wv_digits(c);
  }
  return true;
}

static int wv_hex4(WvCursor* c) {
  int value = 0;
  for (int i = 0; i < 4; i++) {
    if (c->p == c->end) return -1;
    char ch = *c->p++;
    value *= 16;
    if (wv_digit(ch)) value += ch - '0';
    else if (ch >= 'a' && ch <= 'f') value += ch - 'a' + 10;
    else if (ch >= 'A' && ch <= 'F') value += ch - 'A' + 10;
    else return -1;
  }
  return value;
}

static bool wv_string(WvCursor* c) {
  if (!wv_take(c, '"')) return false;
  while (c->p < c->end) {
    unsigned char ch = (unsigned char)*c->p++;
    if (ch == '"') return true;
    if (ch < 32) return false;
    if (ch != '\\') continue;
    if (wv_take(c, 'u')) {
      int u = wv_hex4(c);
      if (u < 0 || (u >= 0xdc00 && u <= 0xdfff)) return false;
      if (u >= 0xd800 && u <= 0xdbff) {
        if (!wv_literal(c, "\\u")) return false;
        int low = wv_hex4(c);
        if (low < 0xdc00 || low > 0xdfff) return false;
      }
    } else if (c->p == c->end || !*c->p || !strchr("\"\\/bfnrt", *c->p++)) return false;
  }
  return false;
}

static bool wv_value(WvCursor* c, unsigned depth) {
  if (c->p == c->end) return false;
  switch (*c->p) {
    case '"': return wv_string(c);
    case 't': return wv_literal(c, "true");
    case 'f': return wv_literal(c, "false");
    case 'n': return wv_literal(c, "null");
    case '[': case '{': break;
    default: return wv_number(c);
  }
  if (depth >= 64) return false;
  bool object = *c->p++ == '{';
  char end = object ? '}' : ']';
  wv_space(c);
  if (wv_take(c, end)) return true;
  do {
    wv_space(c);
    if (object) {
      if (!wv_string(c)) return false;
      wv_space(c);
      if (!wv_take(c, ':')) return false;
      wv_space(c);
    }
    if (!wv_value(c, depth + 1)) return false;
    wv_space(c);
  } while (wv_take(c, ','));
  return wv_take(c, end);
}

static bool wv_id(const char* id) {
  if (!id || !*id) return false;
  for (size_t i = 0; id[i]; i++)
    if (i >= 20 || !wv_digit(id[i])) return false;
  return true;
}

static bool wv_name(WvCursor* c, char* out, size_t cap) {
  if (!wv_take(c, '"')) return false;
  size_t n = 0;
  while (c->p < c->end && *c->p != '"') {
    char ch = *c->p++;
    if (n + 1 >= cap || (!(ch >= 'a' && ch <= 'z') && !wv_digit(ch) && ch != '_')) return false;
    out[n++] = ch;
  }
  out[n] = 0;
  return n && wv_take(c, '"');
}

bool pino_webview_parse_request(const PinoWebViewIpcOrigin* sender, uint64_t live,
                                const uint8_t* data, size_t len, PinoWebViewRequest* out) {
  if (!wv_sender(sender, live) || !data || !out || len > WV_MESSAGE_LIMIT) return false;
  const char* p = (const char*)data;
  WvCursor c = { p, p + len };
  if (!wv_utf8(c.p, c.end)) return false;
  PinoWebViewRequest r = {0};
  unsigned seen = 0;
  wv_space(&c);
  if (!wv_take(&c, '{')) return false;
  do {
    char key[7];
    wv_space(&c);
    if (!wv_name(&c, key, sizeof(key))) return false;
    wv_space(&c);
    if (!wv_take(&c, ':')) return false;
    wv_space(&c);
    unsigned bit;
    if (!strcmp(key, "v")) {
      bit = 1;
      if (!wv_take(&c, '1')) return false;
    } else if (!strcmp(key, "id")) {
      bit = 2;
      if (!wv_name(&c, r.id, sizeof(r.id)) || !wv_id(r.id)) return false;
    } else if (!strcmp(key, "method")) {
      bit = 4;
      if (!wv_name(&c, r.method, sizeof(r.method)) || r.method[0] < 'a' || r.method[0] > 'z') return false;
    } else if (!strcmp(key, "args")) {
      bit = 8;
      const char* start = c.p;
      if (!wv_value(&c, 1)) return false;
      r.args_ptr = (const uint8_t*)start;
      r.args_len = (size_t)(c.p - start);
    } else return false;
    if (seen & bit) return false;
    seen |= bit;
    wv_space(&c);
  } while (wv_take(&c, ','));
  if (seen != 15 || !wv_take(&c, '}')) return false;
  wv_space(&c);
  if (c.p != c.end) return false;
  *out = r;
  return true;
}

void pino_webview_pending_reset(PinoWebViewPending* pending, uint64_t token) {
  memset(pending, 0, sizeof(*pending));
  pending->session_token = token;
}

PinoWebViewIpcResult pino_webview_admit(PinoWebViewPending* p, const PinoWebViewIpcOrigin* s,
                                        const char* id) {
  if (!p || !wv_sender(s, p->session_token) || !wv_id(id)) return PINO_WEBVIEW_INVALID_REQUEST;
  for (unsigned i = 0; i < p->count; i++)
    if (!strcmp(p->id[i], id)) return PINO_WEBVIEW_DUPLICATE_ID;
  if (p->count >= 32) return PINO_WEBVIEW_BUSY;
  memcpy(p->id[p->count++], id, strlen(id) + 1);
  return PINO_WEBVIEW_IPC_OK;
}

bool pino_webview_settle(PinoWebViewPending* p, const PinoWebViewIpcOrigin* s, const char* id) {
  if (!p || !wv_sender(s, p->session_token) || !wv_id(id)) return false;
  for (unsigned i = 0; i < p->count; i++) {
    if (strcmp(p->id[i], id)) continue;
    p->count--;
    if (i != p->count) memcpy(p->id[i], p->id[p->count], sizeof(p->id[i]));
    p->id[p->count][0] = 0;
    return true;
  }
  return false;
}

static const char wv_prefix[] = "{\"v\":1,\"id\":\"";
static const char wv_ok[] = "\",\"ok\":true,\"value\":";
static const char wv_err[] = "\",\"ok\":false,\"error\":{\"code\":\"";
static const char wv_message[] = "\",\"message\":\"";

static char* wv_copy(char* dst, const char* str) {
  size_t n = strlen(str);
  memcpy(dst, str, n);
  return dst + n;
}

PinoWebViewIpcResult pino_webview_build_ok_reply(const char* id, const char* raw,
                                                 size_t len, PinoString* out) {
  if (!out || !wv_id(id) || !raw) return PINO_WEBVIEW_ENCODING_ERROR;
  size_t base = strlen(wv_prefix) + strlen(id) + strlen(wv_ok) + 1;
  if (len > WV_MESSAGE_LIMIT - base) return PINO_WEBVIEW_OVERSIZED_OUTPUT;
  WvCursor c = { raw, raw + len };
  wv_space(&c);
  if (!wv_utf8(raw, c.end) || !wv_value(&c, 1)) return PINO_WEBVIEW_ENCODING_ERROR;
  wv_space(&c);
  if (c.p != c.end) return PINO_WEBVIEW_ENCODING_ERROR;

  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)(base + len));
  char* dst = wv_copy(wv_copy(wv_copy(buf->data, wv_prefix), id), wv_ok);
  memcpy(dst, raw, len);
  dst[len] = '}';
  *out = pino_strbuf_seal(buf, (int64_t)(base + len));
  return PINO_WEBVIEW_IPC_OK;
}

/* Encode once for sizing and once into the exactly sized output. */
static size_t wv_escape(unsigned char ch, char* dst) {
  static const char hex[] = "0123456789abcdef";
  const char* short_esc = "\b\f\n\r\t\"\\";
  const char* match = strchr(short_esc, ch);
  if (match) {
    if (dst) {
      dst[0] = '\\';
      dst[1] = "bfnrt\"\\"[match - short_esc];
    }
    return 2;
  }
  if (ch < 32) {
    if (dst) {
      memcpy(dst, "\\u00", 4);
      dst[4] = hex[ch >> 4];
      dst[5] = hex[ch & 15];
    }
    return 6;
  }
  if (dst) *dst = (char)ch;
  return 1;
}

PinoWebViewIpcResult pino_webview_build_err_reply(const char* id, const char* code,
                                                  const char* message, PinoString* out) {
  static const char* const codes[] = {
    "unknown_method", "invalid_args", "handler_error", "encoding_error", "oversized_output",
    "closed", "busy", "invalid_request", "duplicate_id", NULL
  };
  if (!out || !wv_id(id) || !code || !message) return PINO_WEBVIEW_ENCODING_ERROR;
  size_t i = 0;
  while (codes[i] && strcmp(codes[i], code)) i++;
  if (!codes[i]) return PINO_WEBVIEW_ENCODING_ERROR;
  size_t size = strlen(wv_prefix) + strlen(id) + strlen(wv_err) + strlen(code) + strlen(wv_message) + 3;
  const char* end = message;
  while (*end) {
    size += wv_escape((unsigned char)*end++, NULL);
    if (size > WV_MESSAGE_LIMIT) return PINO_WEBVIEW_OVERSIZED_OUTPUT;
  }
  if (!wv_utf8(message, end)) return PINO_WEBVIEW_ENCODING_ERROR;

  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)size);
  char* dst = wv_copy(wv_copy(wv_copy(buf->data, wv_prefix), id), wv_err);
  dst = wv_copy(wv_copy(dst, code), wv_message);
  while (message < end) {
    size_t n = wv_escape((unsigned char)*message++, dst);
    dst += n;
  }
  memcpy(dst, "\"}}", 3);
  *out = pino_strbuf_seal(buf, (int64_t)size);
  return PINO_WEBVIEW_IPC_OK;
}
