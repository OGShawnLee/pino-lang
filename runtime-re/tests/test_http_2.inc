/* RFC 9112 chunked response decoding and split-refill lazy fallback tests. */
/* Included under #ifdef PINO_TEST_HTTP from test_runtime.c. */

static void test_http_chunked_sso(void) {
  /* Inline SSO (<= 22 B) chunked body: zero heap allocs for body (headers may allocate if > SSO). */
  static const char sso_chunked[] =
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
      "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
  size_t frags[3] = {8192u, 1u, 17u};
  for (int i = 0; i < 3; i++) {
    HttpFixture f = {sso_chunked, sizeof sso_chunked - 1u, frags[i], 0};
    PinoHttpMessage msg;
    int rej = 0;
    uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rej);
    CHECK(!r.err_kind && msg.status == 200 && str_is(msg.body, "hello world"));
    CHECK(pino_str_is_inline(&msg.body));
    CHECK(msg.count == 1 && str_is(msg.headers[0].name, "transfer-encoding") &&
          str_is(msg.headers[0].value, "chunked"));
    /* Buffered fast path with SSO header name/value and SSO body performs 0 heap allocations. */
    if (i == 0) CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
    pino_http_release(&msg);
    CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
  }

  /* Exact 22 B inline SSO vs 23 B heap transition across multiple chunks. */
  static const char c22[] =
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
      "a\r\n0123456789\r\nc\r\nabcdefghijkl\r\n0\r\n\r\n";
  static const char c23[] =
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
      "a\r\n0123456789\r\nd\r\nabcdefghijklm\r\n0\r\n\r\n";
  for (int is23 = 0; is23 < 2; is23++) {
    const char* raw = is23 ? c23 : c22;
    size_t len = is23 ? (sizeof c23 - 1u) : (sizeof c22 - 1u);
    for (int k = 0; k < 2; k++) {
      HttpFixture f = {raw, len, k ? 8192u : 1u, 0};
      PinoHttpMessage msg;
      int rej = 0;
      uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
      PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rej);
      CHECK(!r.err_kind && msg.status == 200);
      CHECK(str_is(msg.body, is23 ? "0123456789abcdefghijklm" : "0123456789abcdefghijkl"));
      CHECK(pino_str_is_inline(&msg.body) == (is23 == 0));
      pino_http_release(&msg);
      CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
    }
  }
}

static void test_http_chunked_cases(void) {
  const struct {
    int status;
    const char* wire;
    const char* body;
    const char* headers;
  } cases[] = {
    /* Single chunk, empty chunked body, uppercase hex, case-insensitive header value. */
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n",
     "hello", "transfer-encoding=chunked|"},
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding: ChUnKeD\r\n\r\n0\r\n\r\n",
     "", "transfer-encoding=ChUnKeD|"},
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding:  chunked \r\n\r\nA\r\n0123456789\r\n0\r\n\r\n",
     "0123456789", "transfer-encoding=chunked|"},
    /* Multi-chunk with UTF-8 split across chunk boundary. */
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nh\xc3\r\n1\r\n\xa9\r\n0\r\n\r\n",
     "h\xc3\xa9", "transfer-encoding=chunked|"},
    /* Chunk extensions and trailing headers. */
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;foo=bar\r\nhello\r\n0;ext=1\r\n\r\n",
     "hello", "transfer-encoding=chunked|"},
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\nX-Trailer: ok\r\nX-Two: 2\r\n\r\n",
     "hello", "transfer-encoding=chunked|"},
    /* Leading zeros up to 8 hex digits are accepted; 9 hex digits rejected. */
    {200, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n00000005\r\nhello\r\n00000000\r\n\r\n",
     "hello", "transfer-encoding=chunked|"},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n000000005\r\nhello\r\n0\r\n\r\n", "", ""},
    /* 204 ignores chunked body framing. */
    {204, "HTTP/1.1 204 No Content\r\nTransfer-Encoding: chunked\r\n\r\n",
     "", "transfer-encoding=chunked|"},
    /* Invalid hex, empty size, bare LF, missing CRLF after chunk, truncated. */
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n+5\r\nhello\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5x\r\nhello\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\nhello\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhelloXX0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhel", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;bad\next\r\nhello\r\n0\r\n\r\n", "", ""},
    /* Invalid trailing headers. */
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nBadTrailer\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nX-Bad: a\x1f" "b\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nX-Bad: ok\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nX-Bad: \xff\r\n\r\n", "", ""},
    /* Invalid UTF-8 in SSO and heap chunked body. */
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\n\xff\xfe\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n20\r\naaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xff\r\n0\r\n\r\n", "", ""},
    /* Request/response smuggling & unsupported transfer encodings. */
    {0, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n5\r\nhello\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n0\r\n\r\n", "", ""},
    {0, "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n", "", ""},
  };
  for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    http_response(cases[i].status, cases[i].wire, strlen(cases[i].wire), cases[i].body, cases[i].headers);
  }

  /* Server HTTP_REQUEST MUST still reject Transfer-Encoding: chunked with 501. */
  http_request_frame("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 501);
  http_request_frame("GET / HTTP/1.1\r\nHost: a\r\ntRaNsFeR-eNcOdInG: gzip\r\n\r\n", 501);
}

static void test_http_chunked_limits_and_growth(void) {
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  /* Multi-chunk growth past 256 B initial heap buffer. */
  size_t cap = 16384u;
  char* wire = PINO_ALLOC(pino_cur_alloc, cap, "http chunked growth");
  char* expect = PINO_ALLOC(pino_cur_alloc, 4096u, "http chunked expect");
  size_t w = 0, e = 0;
  static const char hdr[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
  memcpy(wire, hdr, sizeof hdr - 1u);
  w = sizeof hdr - 1u;
  for (int i = 0; i < 40; i++) {
    int n = 10 + (i % 7) * 5;
    w += (size_t)snprintf(wire + w, cap - w, "%x\r\n", (unsigned)n);
    memset(wire + w, 'a' + (i % 26), (size_t)n);
    w += (size_t)n;
    memcpy(wire + w, "\r\n", 2u);
    w += 2u;
    memset(expect + e, 'a' + (i % 26), (size_t)n);
    e += (size_t)n;
  }
  memcpy(wire + w, "0\r\nX-Sum: ok\r\n\r\n", 16u);
  w += 16u;
  expect[e] = '\0';
  http_response(200, wire, w, expect, "transfer-encoding=chunked|");
  pino_dealloc(pino_cur_alloc, wire, cap);
  pino_dealloc(pino_cur_alloc, expect, 4096u);

  /* Exact BODY_LIMIT (1 MiB) accepted; BODY_LIMIT + 1 rejected (both single chunk & two chunks). */
  size_t lim = 1048576u;
  size_t big_cap = lim + 128u;
  char* big = PINO_ALLOC(pino_cur_alloc, big_cap, "http chunked limit");
  static const char hdr_1m[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n100000\r\n";
  memcpy(big, hdr_1m, sizeof hdr_1m - 1u);
  size_t off = sizeof hdr_1m - 1u;
  memset(big + off, 'z', lim);
  memcpy(big + off + lim, "\r\n0\r\n\r\n", 7u);
  {
    HttpFixture f = {big, off + lim + 7u, 8192u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rej);
    CHECK(!r.err_kind && msg.status == 200 && pino_str_len(&msg.body) == (int64_t)lim);
    pino_http_release(&msg);
  }
  /* Single chunk of 1048577 (0x100001) rejected with 0 leaks. */
  memcpy(big, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n100001\r\n", 55u);
  big[55u + lim] = 'z';
  memcpy(big + 55u + lim + 1u, "\r\n0\r\n\r\n", 7u);
  {
    HttpFixture f = {big, 55u + lim + 8u, 8192u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP response."));
    pino_str_release(r.err_msg);
  }
  /* Two chunks summing to 1048577 rejected with 0 leaks after first chunk allocated buf. */
  memcpy(big, hdr_1m, sizeof hdr_1m - 1u);
  memcpy(big + off + lim, "\r\n1\r\nx\r\n0\r\n\r\n", 13u);
  {
    HttpFixture f = {big, off + lim + 13u, 8192u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP response."));
    pino_str_release(r.err_msg);
  }
  pino_dealloc(pino_cur_alloc, big, big_cap);

  /* Trailers exceeding HEADER_LIMIT rejected with 0 leaks. */
  size_t tcap = 33000u;
  char* trl = PINO_ALLOC(pino_cur_alloc, tcap, "http trailer limit");
  static const char trl_pre[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\na\r\n0\r\nX: ";
  size_t tp = sizeof trl_pre - 1u;
  memcpy(trl, trl_pre, tp);
  memset(trl + tp, 't', 32768u);
  memcpy(trl + tp + 32768u, "\r\n\r\n", 4u);
  {
    HttpFixture f = {trl, tp + 32768u + 4u, 8192u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP response."));
    pino_str_release(r.err_msg);
  }
  pino_dealloc(pino_cur_alloc, trl, tcap);
  CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
}

static void test_http_split_line_fallback(void) {
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  /* > 256 B split header triggers ensure_line realloc; valid and invalid paths must leak 0. */
  char* buf = PINO_ALLOC(pino_cur_alloc, 2048u, "http split line");
  size_t off = (size_t)snprintf(buf, 2048u, "GET /split HTTP/1.1\r\nHost: a\r\nX-Long: ");
  memset(buf + off, 'L', 700u);
  off += 700u;
  memcpy(buf + off, "\r\n\r\n", 4u);
  off += 4u;
  size_t frags[4] = {1u, 10u, 300u, 8192u};
  for (int i = 0; i < 4; i++) {
    HttpFixture f = {buf, off, frags[i], 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, true, &msg, &rej);
    CHECK(!r.err_kind && msg.count == 2 && pino_str_len(&msg.headers[1].value) == 700);
    pino_http_release(&msg);
  }
  /* Truncated EOF mid-split line (valid prefix, no CRLF). */
  for (int i = 0; i < 3; i++) {
    HttpFixture f = {buf, off - 6u, frags[i], 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, true, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && rej == 400);
    pino_str_release(r.err_msg);
  }
  /* Invalid split header line (bad token after refill). */
  for (int i = 0; i < 2; i++) {
    static const char bad_split[] = "GET / HTTP/1.1\r\nHost: a\r\nBad Name: val\r\n\r\n";
    HttpFixture f = {bad_split, sizeof bad_split - 1u, i ? 28u : 1u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, true, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && rej == 400);
    pino_str_release(r.err_msg);
  }
  /* Invalid split start line. */
  {
    static const char bad_start[] = "TRACE / HTTP/1.1\r\nHost: a\r\n\r\n";
    HttpFixture f = {bad_start, sizeof bad_start - 1u, 4u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &f, true, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && rej == 501);
    pino_str_release(r.err_msg);
  }
  pino_dealloc(pino_cur_alloc, buf, 2048u);
  CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
}

static void test_http_2(void) {
  test_http_chunked_sso();
  test_http_chunked_cases();
  test_http_chunked_limits_and_growth();
  test_http_split_line_fallback();
}
