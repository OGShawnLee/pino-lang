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

static void test_http_perf24_buffers_intern_swar(void) {
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  PinoString addr, wire;

  /* 1. encode_request_ex() fast path (<= 512 B line) and lazy heap fallback (> 512 B up to LINE_LIMIT). */
  char* target_buf = PINO_ALLOC(pino_cur_alloc, 8200u, "http perf24 target");
  memcpy(target_buf, "http://a/", 9u);
  memset(target_buf + 9u, 'p', 8190u);
  const struct { size_t url_len; bool ok; } line_cases[] = {
    {64u, true},     /* fast stack path */
    {505u, true},    /* near 512 B boundary */
    {520u, true},    /* triggers lazy heap fallback */
    {8187u, true},   /* "GET " (4) + "/" + 8178 + " HTTP/1.1" (9) = 8192 exact */
    {8188u, false},  /* 8193 > LINE_LIMIT rejected */
  };
  for (size_t i = 0; i < sizeof line_cases / sizeof line_cases[0]; i++) {
    PinoString u = pino_str_from_bytes(target_buf, (int64_t)line_cases[i].url_len);
    PinoNetResult r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
    CHECK((r.err_kind == 0) == line_cases[i].ok);
    if (r.err_kind) pino_str_release(r.err_msg);
    else { pino_str_release(addr); pino_str_release(wire); }
    pino_str_release(u);
  }
  /* Invalid target (> 512 B) frees lazy line buffer with 0 leaks. */
  target_buf[700u] = ' ';
  {
    PinoString u = pino_str_from_bytes(target_buf, 800u);
    PinoNetResult r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
    pino_str_release(u);
  }
  pino_dealloc(pino_cur_alloc, target_buf, 8200u);

  /* 2. encode() fast path (<= 1 KiB headers) and lazy heap fallback (> 1 KiB / > 2 KiB / ~32 KiB, valid & invalid). */
  char* hval = PINO_ALLOC(pino_cur_alloc, 32768u, "http perf24 hval");
  memset(hval, 'h', 32768u);
  const size_t hsizes[] = {64u, 960u, 1100u, 2500u, 32700u};
  for (size_t i = 0; i < sizeof hsizes / sizeof hsizes[0]; i++) {
    PinoHttpHeader h = {LIT("X-Big"), pino_str_from_bytes(hval, (int64_t)hsizes[i])};
    PinoNetResult r = pino_http_encode_response(200, &h, 1, PINO_STR_EMPTY, &wire);
    CHECK(!r.err_kind && pino_str_len(&wire) > (int64_t)hsizes[i]);
    pino_str_release(wire);
    r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &h, 1, PINO_STR_EMPTY, &addr, &wire);
    CHECK(!r.err_kind && pino_str_len(&wire) > (int64_t)hsizes[i]);
    pino_str_release(addr);
    pino_str_release(wire);
    pino_str_release(h.value);
  }
  /* Valid large header followed by invalid header (triggers heap fallback, then fails cleanly). */
  {
    PinoHttpHeader pair[2] = {
      {LIT("X-Big"), pino_str_from_bytes(hval, 2500)},
      {LIT("Bad Name"), LIT("v")},
    };
    PinoNetResult r = pino_http_encode_response(200, pair, 2, PINO_STR_EMPTY, &wire);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
    pino_str_release(pair[0].value);
  }

  /* 3. write_borrowed() fast path (<= 2 KiB + coalesced body) and lazy heap fallback (valid & invalid > 2 KiB). */
#ifdef PINO_THREADS
  {
    PinoTcpListenerResult lst = pino_net_listen(LIT("127.0.0.1:0"));
    CHECK(!lst.err_kind);
    if (!lst.err_kind) {
      PinoNetAddrResult laddr = pino_tcp_listener_local_addr(lst.value);
      CHECK(!laddr.err_kind);
      if (!laddr.err_kind) {
        const struct { size_t hlen; bool invalid; bool body; } wb_cases[] = {
          {32u, false, true},     /* fast 2 KiB + coalesced body */
          {2500u, false, true},   /* heap fallback + body */
          {2500u, true, false},   /* heap fallback + invalid 2nd header -> 500 */
        };
        for (size_t i = 0; i < sizeof wb_cases / sizeof wb_cases[0]; i++) {
          PinoTcpStreamResult cli = pino_net_connect(laddr.value);
          PinoTcpStreamResult srv = pino_tcp_listener_accept(lst.value);
          CHECK(!cli.err_kind && !srv.err_kind);
          if (!cli.err_kind && !srv.err_kind) {
            PinoHttpHeader hdrs[2];
            hdrs[0].name = LIT("X-WB");
            hdrs[0].value = pino_str_from_bytes(hval, (int64_t)wb_cases[i].hlen);
            hdrs[1].name = LIT("Bad Name");
            hdrs[1].value = LIT("v");
            PinoHttpResponse resp = {200, hdrs, wb_cases[i].invalid ? 2 : 1,
                                     wb_cases[i].body ? LIT("ok-body") : PINO_STR_EMPTY};
            bool ok = pino_http_write_response_ex(srv.value, &resp, false, false,
                                                  pino_net_now_ms() + 2000);
            CHECK(ok == !wb_cases[i].invalid);
            pino_str_release(hdrs[0].value);
            pino_tcp_stream_release(srv.value);
            char rbuf[4096];
            size_t rused = 0;
            int64_t dl = pino_net_now_ms() + 2000;
            while (rused < sizeof rbuf - 1u) {
              size_t got = 0;
              PinoNetResult rr = pino_tcp_stream_receive(
                  cli.value, (uint8_t*)rbuf + rused, sizeof rbuf - 1u - rused, dl, &got);
              pino_str_release(rr.err_msg);
              if (rr.err_kind || !got) break;
              rused += got;
            }
            rbuf[rused] = '\0';
            if (wb_cases[i].invalid) CHECK(strstr(rbuf, "500 Internal Server Error") != NULL);
            else CHECK(strstr(rbuf, "200 OK") != NULL && strstr(rbuf, "ok-body") != NULL);
            pino_tcp_stream_release(cli.value);
          } else {
            if (!cli.err_kind) pino_tcp_stream_release(cli.value);
            if (!srv.err_kind) pino_tcp_stream_release(srv.value);
          }
          pino_str_release(cli.err_msg);
          pino_str_release(srv.err_msg);
        }
        pino_str_release(laddr.value);
      }
      pino_str_release(laddr.err_msg);
      pino_tcp_listener_release(lst.value);
    }
    pino_str_release(lst.err_msg);
  }
#endif
  pino_dealloc(pino_cur_alloc, hval, 32768u);

  /* 4. Static-literal interned header names vs inline custom header name. */
  static const char intern_req[] =
      "GET /intern HTTP/1.1\r\n"
      "HoSt: example.com\r\n"
      "CoNnEcTiOn: close\r\n"
      "Content-Length: 0\r\n"
      "Content-Type: application/json\r\n"
      "User-Agent: pino-test\r\n"
      "Accept: */*\r\n"
      "Authorization: Bearer tok\r\n"
      "Accept-Encoding: identity\r\n"
      "Cache-Control: no-cache\r\n"
      "X-Request-Id: abc123\r\n"
      "X-Custom: val\r\n\r\n";
  static const char* const expected_intern[] = {
    "host", "connection", "content-length", "content-type", "user-agent",
    "accept", "authorization", "accept-encoding", "cache-control", "x-request-id", "x-custom"
  };
  for (int fsz = 0; fsz < 2; fsz++) {
    HttpFixture fx = {intern_req, sizeof intern_req - 1u, fsz ? 8192u : 1u, 0};
    PinoHttpMessage msg;
    int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
    CHECK(!r.err_kind && msg.count == 11);
    for (int i = 0; i < 11; i++) {
      PinoString hn = msg.headers[i].name;
      CHECK(str_is(hn, expected_intern[i]));
      if (i < 10) CHECK(!pino_str_is_inline(&hn) && hn.u.heap.owner == NULL);
      else CHECK(pino_str_is_inline(&hn));
    }
    pino_http_release(&msg);
  }

  /* 5. SWAR scan_eol() alignment (0..15 B) & 0x0E false-positive guard. */
  {
    char swar[128];
    for (size_t pad = 0; pad < 16u; pad++) {
      size_t p = (size_t)snprintf(swar, sizeof swar, "GET / HTTP/1.1\r\nHost: a\r\nX-P: ");
      memset(swar + p, 'z', pad);
      p += pad;
      memcpy(swar + p, "\r\n\r\n", 4u);
      p += 4u;
      HttpFixture fx = {swar, p, 8192u, 0};
      PinoHttpMessage msg;
      int rej = 0;
      PinoNetResult r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && msg.count == 2 && pino_str_len(&msg.headers[1].value) == (int64_t)pad);
      pino_http_release(&msg);
    }
  }

  /* 6. Chunked pure-ASCII vs non-ASCII UTF-8 (> 22 B) with empty-trailer fast skip. */
  {
    static const char ascii_big[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "20\r\n0123456789abcdef0123456789abcdef\r\n0\r\n\r\n";
    static const char utf8_big[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "22\r\n0123456789abcdef0123456789abcdef\xc3\xa9\r\n0\r\n\r\n";
    static const char bad_utf8_big[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "21\r\n0123456789abcdef0123456789abcdef\xff\r\n0\r\n\r\n";
    http_response(200, ascii_big, sizeof ascii_big - 1u,
                  "0123456789abcdef0123456789abcdef", "transfer-encoding=chunked|");
    http_response(200, utf8_big, sizeof utf8_big - 1u,
                  "0123456789abcdef0123456789abcdef\xc3\xa9", "transfer-encoding=chunked|");
    http_response(0, bad_utf8_big, sizeof bad_utf8_big - 1u, "", "");
  }

  CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
}

static void test_http_perf20_sso_status(void) {
  PinoString wire;
  PinoNetResult r;
  /* Perf pass 20: zero-alloc SSO read_body (buffered + fragmented), zero-alloc invalid UTF-8,
   * static status lines, uncommon status fallback, and stack Content-Length formatting. */
  static const char sso_req[] =
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 20\r\n\r\n{\"amountCents\":1250}";
  size_t frags[2] = {8192u, 58u};
  for (int i = 0; i < 2; i++) {
    HttpFixture f = {sso_req, sizeof sso_req - 1u, frags[i], 0};
    PinoHttpMessage msg;
    int rejection = 0;
    uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
#ifdef PINO_STATS
    uint64_t l0 = pino_stat_live_bytes;
#endif
    r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
    CHECK(!r.err_kind && str_is(msg.body, "{\"amountCents\":1250}") && pino_str_is_inline(&msg.body));
    CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
#ifdef PINO_STATS
    CHECK(pino_stat_live_bytes == l0);
#endif
    pino_http_release(&msg);
  }
  static const char bad_sso[] =
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 4\r\n\r\n\xff\xfe\xfd\xfc";
  size_t bad_frags[2] = {8192u, 49u};
  for (int i = 0; i < 2; i++) {
    HttpFixture f = {bad_sso, sizeof bad_sso - 1u, bad_frags[i], 0};
    PinoHttpMessage msg;
    int rejection = 0;
    uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
    r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
    CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
    pino_str_release(r.err_msg);
  }
  static const char trunc_sso[] =
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nabc";
  {
    HttpFixture f = {trunc_sso, sizeof trunc_sso - 1u, 49u, 0};
    PinoHttpMessage msg;
    int rejection = 0;
    uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
    r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
    CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
    pino_str_release(r.err_msg);
  }
  static const char bad_buf[] =
      "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 32\r\n\r\n"
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xff";
  {
    HttpFixture f = {bad_buf, sizeof bad_buf - 1u, 8192u, 0};
    PinoHttpMessage msg;
    int rejection = 0;
    uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
    r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
    CHECK(pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0);
    pino_str_release(r.err_msg);
  }
  const struct { int code; const char* line; bool omit_len; } status_cases[] = {
    {200, "HTTP/1.1 200 OK\r\n", false},
    {201, "HTTP/1.1 201 Created\r\n", false},
    {204, "HTTP/1.1 204 No Content\r\n", true},
    {404, "HTTP/1.1 404 Not Found\r\n", false},
    {500, "HTTP/1.1 500 Internal Server Error\r\n", false},
    {418, "HTTP/1.1 418 \r\n", false}
  };
  PinoString body20 = pino_str_from_bytes("{\"amountCents\":1250}", 20);
  PinoHttpHeader x_ok = {LIT("X"), LIT("1")};
  for (size_t i = 0; i < sizeof status_cases / sizeof status_cases[0]; i++) {
    PinoString b = status_cases[i].omit_len ? PINO_STR_EMPTY : body20;
    r = pino_http_encode_response(status_cases[i].code, &x_ok, 1, b, &wire);
    CHECK(!r.err_kind);
    char expected[256];
    if (status_cases[i].omit_len) {
      snprintf(expected, sizeof expected, "%sConnection: close\r\nX: 1\r\n\r\n", status_cases[i].line);
    } else {
      snprintf(expected, sizeof expected, "%sConnection: close\r\nContent-Length: 20\r\nX: 1\r\n\r\n{\"amountCents\":1250}",
               status_cases[i].line);
    }
    CHECK(str_is(wire, expected));
    pino_str_release(wire);
  }
  pino_str_release(body20);
  r = pino_http_encode_response(200, &x_ok, 1, PINO_STR_EMPTY, &wire);
  CHECK(!r.err_kind && str_is(wire, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\nX: 1\r\n\r\n"));
  pino_str_release(wire);
  char* body100k_raw = PINO_ALLOC(pino_cur_alloc, 100000, "http 100k");
  memset(body100k_raw, 'z', 100000);
  PinoString body100k = pino_str_from_bytes(body100k_raw, 100000);
  pino_dealloc(pino_cur_alloc, body100k_raw, 100000);
  CHECK(pino_str_is_ascii(&body100k));
  r = pino_http_encode_response(200, NULL, 0, body100k, &wire);
  CHECK(!r.err_kind);
  static const char hdr100k[] = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 100000\r\n\r\n";
  CHECK(pino_str_len(&wire) == (int64_t)(sizeof hdr100k - 1u + 100000u));
  CHECK(!memcmp(pino_str_data(&wire), hdr100k, sizeof hdr100k - 1u));
  pino_str_release(wire);
  pino_str_release(body100k);
  r = pino_http_encode_response(200, NULL, 0, LIT("\xff\xfe"), &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN);
  pino_str_release(r.err_msg);
}

static void test_http_perf25_swar(void) {
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  PinoString addr, wire;
  /* Exhaustive 0..255 byte x alignment 0..15 test for SWAR field_text(). */
  char val[40];
  for (size_t pad = 0; pad < 16u; pad++) {
    memset(val, 'a', 32u);
    for (int b = 0; b < 256; b++) {
      val[pad] = (char)b;
      bool expect_ok = (b >= 0x20 && b <= 0x7E);
      PinoHttpHeader h = {LIT("X-SW"), pino_str_from_bytes(val, 32)};
      PinoNetResult r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &h, 1, PINO_STR_EMPTY, &addr, &wire);
      CHECK((r.err_kind == 0) == expect_ok);
      if (r.err_kind) pino_str_release(r.err_msg);
      else { pino_str_release(addr); pino_str_release(wire); }
      pino_str_release(h.value);
    }
    /* Valid UTF-8 sequence at every alignment 0..15, plus trailing control byte rejection. */
    memset(val, 'b', 32u);
    memcpy(val + pad, "\xc3\xa9", 2u);
    PinoHttpHeader hu = {LIT("X-SW"), pino_str_from_bytes(val, 32)};
    PinoNetResult r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &hu, 1, PINO_STR_EMPTY, &addr, &wire);
    CHECK(!r.err_kind);
    pino_str_release(addr); pino_str_release(wire);
    pino_str_release(hu.value);
    val[31] = 0x1F;
    hu.value = pino_str_from_bytes(val, 32);
    r = pino_http_encode_request(LIT("GET"), LIT("http://a/"), &hu, 1, PINO_STR_EMPTY, &addr, &wire);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
    pino_str_release(hu.value);
  }
  /* Buffered hex chunk-size parser across refill boundaries + SWAR high_bits lanes 0..15. */
  static const char hex_body[] =
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
      "001a\r\n0123456789abcdef0123456789\r\n0000\r\n\r\n";
  const size_t hfrags[] = {1u, 2u, 3u, 7u, 8u, 9u, 15u, 16u, 50u, 8192u};
  for (size_t i = 0; i < sizeof hfrags / sizeof hfrags[0]; i++) {
    HttpFixture fx = {hex_body, sizeof hex_body - 1u, hfrags[i], 0};
    PinoHttpMessage msg; int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fx, false, &msg, &rej);
    CHECK(!r.err_kind && msg.status == 200 && str_is(msg.body, "0123456789abcdef0123456789"));
    pino_http_release(&msg);
  }
  for (size_t off = 0; off < 16u; off++) {
    char cbuf[128];
    const char* pre = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n20\r\n";
    size_t pl = strlen(pre);
    memcpy(cbuf, pre, pl);
    memset(cbuf + pl, 'x', 32u);
    memcpy(cbuf + pl + off, "\xc3\xa9", 2u);
    memcpy(cbuf + pl + 32u, "\r\n0\r\n\r\n", 7u);
    HttpFixture fx = {cbuf, pl + 39u, 8192u, 0};
    PinoHttpMessage msg; int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fx, false, &msg, &rej);
    CHECK(!r.err_kind && pino_str_len(&msg.body) == 32);
    pino_http_release(&msg);
    cbuf[pl + off] = (char)0xff;
    cbuf[pl + off + 1u] = 'x';
    HttpFixture fb = {cbuf, pl + 39u, 8192u, 0};
    r = pino_http_decode(http_fragment, &fb, false, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
  }
  /* >8 hex digits spanning refill boundary still rejected. */
  {
    static const char nine[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n000000001\r\nx\r\n0\r\n\r\n";
    HttpFixture fx = {nine, sizeof nine - 1u, 4u, 0};
    PinoHttpMessage msg; int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fx, false, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
  }
  CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
}

static void test_http_perf26_swar_chunked(void) {
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  /* 1. SWAR read_body() pure-ASCII fast skip + invalid UTF-8 across inline/heap/alignment lanes. */
  const int clens[] = {1, 7, 8, 15, 22, 23, 31, 32, 39};
  char rbuf[128];
  for (size_t ci = 0; ci < sizeof clens / sizeof clens[0]; ci++) {
    int n = clens[ci];
    int hl = snprintf(rbuf, sizeof rbuf, "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: %d\r\n\r\n", n);
    memset(rbuf + hl, 'a', (size_t)n);
    for (int fi = 0; fi < 2; fi++) {
      HttpFixture fx = {rbuf, (size_t)(hl + n), fi ? 8192u : (size_t)(hl + 2), 0};
      PinoHttpMessage msg; int rej = 0;
      PinoNetResult r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && pino_str_len(&msg.body) == n && pino_str_is_ascii(&msg.body));
      pino_http_release(&msg);
    }
    rbuf[hl + n - 1] = (char)0xff;
    HttpFixture fbad = {rbuf, (size_t)(hl + n), 8192u, 0};
    PinoHttpMessage msg; int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fbad, true, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
  }
  /* 2. Buffered ;chunk-ext and trailing \r\n fast paths across refill boundaries. */
  static const char ext_wire[] =
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
      "5;ext=a\tb;k=v\r\nhello\r\n6;z=1\r\n world\r\n0;last=ok\r\n\r\n";
  const size_t efrags[] = {1u, 2u, 3u, 7u, 16u, 8192u};
  for (size_t i = 0; i < sizeof efrags / sizeof efrags[0]; i++) {
    HttpFixture fx = {ext_wire, sizeof ext_wire - 1u, efrags[i], 0};
    PinoHttpMessage msg; int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fx, false, &msg, &rej);
    CHECK(!r.err_kind && str_is(msg.body, "hello world"));
    pino_http_release(&msg);
  }
  static const char bad_ext_nul[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1;a\0b\r\nx\r\n0\r\n\r\n";
  static const char bad_ext_del[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1;a\x7f" "b\r\nx\r\n0\r\n\r\n";
  static const char bad_trail[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nx\rX0\r\n\r\n";
  http_response(0, bad_ext_nul, sizeof bad_ext_nul - 1u, "", "");
  http_response(0, bad_ext_del, sizeof bad_ext_del - 1u, "", "");
  http_response(0, bad_trail, sizeof bad_trail - 1u, "", "");
  /* 3. Zero-rescan buffered >22B pure-ASCII read_body, large multi-chunk ASCII/non-ASCII read_body,
   * and long SWAR ;chunk-ext boundaries (valid printable, tab, NUL, 0x7F, >LINE_LIMIT). */
  {
    char big[400];
    int hl = snprintf(big, sizeof big, "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 300\r\n\r\n");
    memset(big + hl, 'A', 300u);
    for (int fi = 0; fi < 2; fi++) {
      HttpFixture fx = {big, (size_t)(hl + 300), fi ? 8192u : (size_t)(hl + 50), 0};
      PinoHttpMessage msg; int rej = 0;
      PinoNetResult r = pino_http_decode(http_fragment, &fx, true, &msg, &rej);
      CHECK(!r.err_kind && pino_str_len(&msg.body) == 300 && pino_str_is_ascii(&msg.body));
      pino_http_release(&msg);
    }
    big[hl + 299] = (char)0xff;
    HttpFixture fbad = {big, (size_t)(hl + 300), (size_t)(hl + 50), 0};
    PinoHttpMessage msg; int rej = 0;
    PinoNetResult r = pino_http_decode(http_fragment, &fbad, true, &msg, &rej);
    CHECK(r.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(r.err_msg);
  }
  for (size_t pos = 0u; pos < 16u; pos++) {
    char lext[128];
    const char* pre = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1;";
    size_t pl = strlen(pre);
    memcpy(lext, pre, pl);
    memset(lext + pl, 'e', 32u);
    memcpy(lext + pl + 32u, "\r\nx\r\n0\r\n\r\n", 10u);
    size_t total = pl + 42u;
    lext[pl + pos] = '\t';
    http_response(200, lext, total, "x", "transfer-encoding=chunked|");
    lext[pl + pos] = '\0';
    http_response(0, lext, total, "", "");
    lext[pl + pos] = (char)0x7Fu;
    http_response(0, lext, total, "", "");
  }
  CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
}

static void test_http_2(void) {
  test_http_perf20_sso_status();
  test_http_chunked_sso();
  test_http_chunked_cases();
  test_http_chunked_limits_and_growth();
  test_http_split_line_fallback();
  test_http_perf24_buffers_intern_swar();
  test_http_perf25_swar();
  test_http_perf26_swar_chunked();
}
