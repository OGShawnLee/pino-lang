#ifdef PINO_WEBVIEW
#include "../pino_webview.h"

static void wvi_assets(void) {
  const PinoWebViewAsset table[] = {
    { "app.js", "text/javascript", NULL, 0 },
    { "index.html", "text/html", NULL, 0 },
    { "ui/a.css", "text/css", NULL, 0 }
  };
  const char* denied[] = {
    "https://a@pino.invalid/", "https://pino.invalid:443/", "https://evil.com/",
    "https://pino.invalid.evil/", "https://pino.invalid@evil/", "https://pino.invalid",
    "https://pino.invalid/%69ndex.html", "https://pino.invalid/%2e%2e/",
    "https://pino.invalid/../etc/passwd", "https://pino.invalid/a/../index.html",
    "https://pino.invalid/./index.html", "https://pino.invalid/ui\\a.css",
    "https://pino.invalid/?x=1", "https://pino.invalid/#x", "https://pino.invalid//",
    "https://pino.invalid/ui//a.css", "https://pino.invalid/missing.js",
    "https://pino.invalid/APP.JS", "https://pino.invalid/\t", "pino://app/"
  };
  const PinoWebViewAsset* a;
#define WVI_ROUTE(m, u, w) pino_webview_resolve_asset(table, 3, m, u, sizeof(u) - 1, w, &a)
  CHECK(WVI_ROUTE("GET", "https://pino.invalid/", false) && a == table + 1);
  CHECK(WVI_ROUTE("HEAD", "https://pino.invalid/app.js", false) && a == table);
  CHECK(WVI_ROUTE("GET", "pino://app/ui/a.css", true) && a == table + 2);
  CHECK(WVI_ROUTE("HEAD", "pino://app/", true) && a == table + 1);
  CHECK(!WVI_ROUTE("POST", "pino://app/", true));
  CHECK(!WVI_ROUTE("PUT", "pino://app/", true));
  CHECK(!WVI_ROUTE("get", "pino://app/", true));
  CHECK(!WVI_ROUTE("GET", "pino://app/index.html\0x", true));
#undef WVI_ROUTE
  for (size_t i = 0; i < sizeof(denied) / sizeof(*denied); i++) {
    CHECK(!pino_webview_resolve_asset(table, 3, "GET", denied[i], strlen(denied[i]), false, &a));
    CHECK(a == NULL);
  }
  CHECK(pino_webview_match_origin("pino://app", 10, true));
  CHECK(!pino_webview_match_origin("pino://appx", 11, true));
  CHECK(!pino_webview_match_origin("pino://app/\0", 12, true));
  CHECK(!strcmp(PINO_WEBVIEW_NOSNIFF, "X-Content-Type-Options: nosniff"));
  CHECK(!strcmp(PINO_WEBVIEW_CSP, "default-src 'none'; script-src 'self'; style-src 'self'; "
                "img-src 'self'; font-src 'self'; connect-src 'none'; frame-src 'none'; "
                "base-uri 'none'; form-action 'none'"));
}

static const PinoWebViewIpcOrigin wvi_sender = { "https://pino.invalid", 20, true, false, 9 };

#define WVI_START "{\"v\":1,\"id\":\"1\",\"method\":\"a\",\"args\":"
#define WVI_REQ(v, id, m) "{\"v\":" v ",\"id\":\"" id "\",\"method\":\"" m "\",\"args\":0}"
#define WVI_64 "abcdefghabcdefghabcdefghabcdefghabcdefghabcdefghabcdefghabcdefgh"

static void wvi_requests(void) {
  const char args[] = "{\"n\":18446744073709551615,\"a\":[null,true,false,-1.2e+3,\"\\ud83d\\ude00\"]}";
  char text[512];
  int len = snprintf(text, sizeof(text), " { \"args\" : %s ,\"id\":\"12345678901234567890\","
                     "\"method\":\"save_2\",\"v\":1 } \n", args);
  PinoWebViewRequest r;
  PinoWebViewIpcOrigin s = wvi_sender;
#define WVI_PARSE(p, n) pino_webview_parse_request(&s, 9, (const uint8_t*)(p), n, &r)
  CHECK(WVI_PARSE(text, len));
  CHECK(r.args_ptr == (const uint8_t*)strstr(text, args));
  CHECK(r.args_len == strlen(args) && !memcmp(r.args_ptr, args, r.args_len));
  CHECK(!strcmp(r.id, "12345678901234567890") && !strcmp(r.method, "save_2"));
  s.is_top_frame = false;
  CHECK(!WVI_PARSE(text, len));
  s = wvi_sender;
  s.origin = "https://evil.invalid";
  CHECK(!WVI_PARSE(text, len));
  s = wvi_sender;
  s.session_token++;
  CHECK(!WVI_PARSE(text, len));
  s = (PinoWebViewIpcOrigin){ "pino://app", 10, true, true, 9 };
  CHECK(WVI_PARSE(text, len));
  CHECK(!WVI_PARSE(text, 1048577));
  CHECK(WVI_PARSE(WVI_REQ("1", "0", WVI_64), strlen(WVI_REQ("1", "0", WVI_64))));
  const char* bad[] = {
    WVI_REQ("2", "1", "a"), WVI_REQ("1.0", "1", "a"), WVI_REQ("\"1\"", "1", "a"),
    WVI_REQ("1", "", "a"), WVI_REQ("1", "123456789012345678901", "a"),
    WVI_REQ("1", "a", "a"), WVI_REQ("1", " 1", "a"), WVI_REQ("1", "\\u0031", "a"),
    WVI_REQ("1", "1", "A"), WVI_REQ("1", "1", "a-b"), WVI_REQ("1", "1", WVI_64 "a"),
    WVI_REQ("1", "1", "1x"), WVI_REQ("1", "1", "_x"), WVI_REQ("1", "1", ""),
    WVI_START "0,\"v\":1}", WVI_START "0,\"other\":1}", WVI_START "0}x",
    "{\"v\":1,\"id\":\"1\",\"args\":null}", "{}", "[]", "", WVI_START "0,}",
    WVI_START "\"\xc0\x80\"}", WVI_START "\"\xed\xa0\x80\"}", WVI_START "\"\\ud800\"}",
    WVI_START "\"\\udc00\"}", WVI_START "\"\\q\"}", WVI_START "\"\n\"}",
    WVI_START "[1,]}", WVI_START "{\"x\":}}", WVI_START "01}", WVI_START "1e-}",
    WVI_START "1.}", WVI_START "NaN}", WVI_START "tru}", WVI_START "null"
  };
  for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) CHECK(!WVI_PARSE(bad[i], strlen(bad[i])));
  for (size_t depth = 63; depth <= 64; depth++) {
    size_t n = strlen(WVI_START);
    memcpy(text, WVI_START, n);
    memset(text + n, '[', depth);
    memset(text + n + depth, ']', depth);
    text[n + 2 * depth] = '}';
    CHECK(WVI_PARSE(text, n + 2 * depth + 1) == (depth == 63));
  }
#undef WVI_PARSE
}
#undef WVI_64
#undef WVI_REQ
#undef WVI_START

static void wvi_pending(void) {
  PinoWebViewPending p;
  PinoWebViewIpcOrigin s = wvi_sender;
  pino_webview_pending_reset(&p, 9);
  for (int i = 0; i < 32; i++) {
    char id[12];
    snprintf(id, sizeof(id), "%d", i);
    CHECK(pino_webview_admit(&p, &s, id) == PINO_WEBVIEW_IPC_OK);
  }
  CHECK(pino_webview_admit(&p, &s, "32") == PINO_WEBVIEW_BUSY);
  CHECK(pino_webview_admit(&p, &s, "2") == PINO_WEBVIEW_DUPLICATE_ID);
  s.is_top_frame = false;
  CHECK(!pino_webview_settle(&p, &s, "2"));
  s = wvi_sender;
  CHECK(pino_webview_settle(&p, &s, "2"));
  CHECK(!pino_webview_settle(&p, &s, "2"));
  CHECK(pino_webview_admit(&p, &s, "2") == PINO_WEBVIEW_IPC_OK && p.count == 32);
  pino_webview_pending_reset(&p, 10);
  CHECK(!p.count && pino_webview_admit(&p, &s, "2") == PINO_WEBVIEW_INVALID_REQUEST);
  s.session_token = 10;
  CHECK(pino_webview_admit(&p, &s, "2") == PINO_WEBVIEW_IPC_OK);
  CHECK(!pino_webview_settle(&p, &wvi_sender, "2"));
  pino_webview_pending_reset(&p, 0);
  CHECK(!p.count && !pino_webview_settle(&p, &s, "2"));
}

static void wvi_replies(void) {
  PinoString out = {0};
  CHECK(pino_webview_build_ok_reply("1", "[42]", 4, &out) == PINO_WEBVIEW_IPC_OK);
  check_owned_string(out, "{\"v\":1,\"id\":\"1\",\"ok\":true,\"value\":[42]}");
  CHECK(pino_webview_build_err_reply("2", "invalid_args", "\"\\\n\001", &out) == PINO_WEBVIEW_IPC_OK);
  check_owned_string(out, "{\"v\":1,\"id\":\"2\",\"ok\":false,\"error\":{\"code\":\"invalid_args\","
                         "\"message\":\"\\\"\\\\\\n\\u0001\"}}");
  CHECK(pino_webview_build_err_reply("2", "bad", "", &out) == PINO_WEBVIEW_ENCODING_ERROR);
  CHECK(pino_webview_build_err_reply("2", "busy", "\xff", &out) == PINO_WEBVIEW_ENCODING_ERROR);
  CHECK(pino_webview_build_ok_reply("a", "0", 1, &out) == PINO_WEBVIEW_ENCODING_ERROR);
  CHECK(pino_webview_build_ok_reply("1", "0,1", 3, &out) == PINO_WEBVIEW_ENCODING_ERROR);
  size_t cap = 1048576;
  size_t n = cap - strlen("{\"v\":1,\"id\":\"1\",\"ok\":true,\"value\":}");
  char* buf = PINO_ALLOC(pino_cur_alloc, cap + 1, "WebViewReplyTest");
  memset(buf, ' ', cap);
  buf[0] = '0';
  buf[cap] = 0;
  CHECK(pino_webview_build_ok_reply("1", buf, n, &out) == PINO_WEBVIEW_IPC_OK);
  CHECK(pino_str_len(&out) == (int64_t)cap);
  pino_str_release(out);
  uint64_t before = pino_stat_alloc_count;
  CHECK(pino_webview_build_ok_reply("1", buf, n + 1, &out) == PINO_WEBVIEW_OVERSIZED_OUTPUT);
  CHECK(pino_webview_build_ok_reply("1", buf, cap + 1, &out) == PINO_WEBVIEW_OVERSIZED_OUTPUT);
  memset(buf, '\001', cap / 4);
  buf[cap / 4] = 0;
  CHECK(pino_webview_build_err_reply("1", "busy", buf, &out) == PINO_WEBVIEW_OVERSIZED_OUTPUT);
  CHECK(before == pino_stat_alloc_count);
  pino_dealloc(pino_cur_alloc, buf, cap + 1);
}

static void test_webview_ipc_all(void) {
  uint64_t a = pino_stat_alloc_count, f = pino_stat_dealloc_count;
  wvi_assets();
  wvi_requests();
  wvi_pending();
  wvi_replies();
  CHECK(pino_stat_alloc_count - a == pino_stat_dealloc_count - f);
}
#endif
