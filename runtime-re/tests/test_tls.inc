/* Opt-in TLS (-DPINO_TLS -DPINO_TEST_TLS) offline deterministic tests + optional live check. */
/* Included under #ifdef PINO_TEST_TLS from test_runtime.c. */

#ifdef PINO_TLS
static void tls_check_open_sockets_zero(void) {
#if defined(PINO_THREADS) && defined(PINO_TEST_HTTP)
  CHECK(pino_net_test_open_sockets() == 0);
#endif
}

#ifdef PINO_THREADS
typedef struct TlsPeerSpec {
  uintptr_t listener_ptr;
  bool starttls;
  bool send_corrupt;
} TlsPeerSpec;

static void tls_fake_peer(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  TlsPeerSpec spec;
  memcpy(&spec, ctx, sizeof spec);
  PinoTcpListener* listener = (PinoTcpListener*)spec.listener_ptr;
  bool ok = false;
  PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
  if (!peer.err_kind) {
    if (spec.starttls) {
      uint8_t buf[16];
      int64_t n = 0;
      PinoNetResult rr = pino_tcp_stream_receive_timeout(peer.value, buf, sizeof buf, 2000, &n);
      if (!rr.err_kind && n == 4 && !memcmp(buf, "HELO", 4)) {
        PinoNetResult wr = pino_tcp_stream_write(peer.value, (const uint8_t*)"OK\r\n", 4);
        pino_str_release(wr.err_msg);
        /* Wait for ClientHello bytes before replying with corrupt TLS bytes. */
        if (!wr.err_kind) {
          uint8_t hello[256];
          int64_t hn = 0;
          PinoNetResult hr = pino_tcp_stream_receive_timeout(peer.value, hello, sizeof hello, 2000, &hn);
          pino_str_release(hr.err_msg);
          ok = !hr.err_kind && hn > 0;
        }
      }
      pino_str_release(rr.err_msg);
    } else {
      uint8_t hello[256];
      int64_t hn = 0;
      PinoNetResult hr = pino_tcp_stream_receive_timeout(peer.value, hello, sizeof hello, 2000, &hn);
      pino_str_release(hr.err_msg);
      ok = !hr.err_kind && hn > 0;
    }
    if (spec.send_corrupt) {
      const char* junk = spec.starttls ? "\x16\x03\x03\x00\x05" "BAD!!" : "HTTP/1.1 200 OK\r\n\r\n";
      size_t jlen = spec.starttls ? 10u : 19u;
      PinoNetResult wr = pino_tcp_stream_write(peer.value, (const uint8_t*)junk, (int64_t)jlen);
      pino_str_release(wr.err_msg);
    }
    pino_tcp_stream_close(peer.value);
    pino_tcp_stream_release(peer.value);
  }
  pino_str_release(peer.err_msg);
  *(bool*)result = ok;
}

static void tls_concurrent_client(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  PinoString addr = pino_unpack_string(ctx);
  PinoTlsStreamResult tr = pino_tls_connect(addr, LIT("localhost"));
  pino_str_release(addr);
  bool ok = (tr.err_kind == PINO_IOERR_GREMLIN && tr.value == NULL);
  pino_str_release(tr.err_msg);
  *(bool*)result = ok;
}
#endif

static void test_tls(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  int32_t sockets_before = 0;
#if defined(PINO_THREADS) && defined(PINO_TEST_HTTP)
  sockets_before = pino_net_test_open_sockets();
#endif

  /* 1. Invalid server_name (empty, embedded NUL, >255 B), invalid addr, refused port. */
  {
    char long_host[257];
    memset(long_host, 'a', 256);
    long_host[256] = '\0';
    PinoString bad_names[3] = {
      PINO_STR_EMPTY,
      pino_str_from_bytes("a\0b", 3),
      pino_str_from_bytes(long_host, 256)
    };
    PinoTcpListenerResult lst = pino_net_listen(LIT("127.0.0.1:0"));
    CHECK(!lst.err_kind);
    if (!lst.err_kind) {
      PinoNetAddrResult laddr = pino_tcp_listener_local_addr(lst.value);
      CHECK(!laddr.err_kind);
      if (!laddr.err_kind) {
        for (int i = 0; i < 3; i++) {
          PinoTcpStreamResult tcp = pino_net_connect(laddr.value);
          CHECK(!tcp.err_kind);
          if (!tcp.err_kind) {
            PinoTcpStreamResult peer = pino_tcp_listener_accept(lst.value);
            PinoTlsStreamResult tr = pino_tls_upgrade_tcp(tcp.value, bad_names[i]);
            CHECK(tr.err_kind == PINO_IOERR_GREMLIN && tr.value == NULL);
            pino_str_release(tr.err_msg);
            if (!peer.err_kind) pino_tcp_stream_release(peer.value);
            pino_str_release(peer.err_msg);
            pino_tcp_stream_release(tcp.value);
          }
          pino_str_release(tcp.err_msg);
        }
        pino_str_release(laddr.value);
      }
      pino_str_release(laddr.err_msg);
      pino_tcp_listener_release(lst.value);
    }
    pino_str_release(lst.err_msg);
    for (int i = 1; i < 3; i++) pino_str_release(bad_names[i]);

    PinoTlsStreamResult bad_addr = pino_tls_connect(LIT("not-an-addr"), LIT("example.com"));
    CHECK(bad_addr.err_kind != 0 && bad_addr.value == NULL);
    pino_str_release(bad_addr.err_msg);

    PinoTlsStreamResult null_up = pino_tls_upgrade_tcp(NULL, LIT("example.com"));
    CHECK(null_up.err_kind == PINO_IOERR_GREMLIN && null_up.value == NULL);
    pino_str_release(null_up.err_msg);

    PinoNetResult nr = pino_tls_stream_write(NULL, NULL, 0);
    CHECK(nr.err_kind == PINO_IOERR_GREMLIN);
    pino_str_release(nr.err_msg);
    PinoReadIntoResult ri = pino_tls_stream_read_into(NULL, NULL, 0);
    CHECK(!ri.ok && ri.err_tag == PINO_IOERR_GREMLIN);
    pino_str_release(ri.err_msg);
    PinoNetReadResult rr = pino_tls_stream_read(NULL, 16);
    CHECK(rr.err_kind == PINO_IOERR_GREMLIN && rr.data == NULL);
    pino_str_release(rr.err_msg);
    pino_tls_stream_close(NULL);
    pino_tls_stream_release(NULL);
  }

#ifdef PINO_TEST_HTTP
  /* 2. HTTPS URL validation & encoding tests (default :443, strip :443 from Host, explicit :8443). */
  {
    PinoString addr, wire;
    PinoNetResult r = pino_http_encode_request(LIT("GET"), LIT("https://example.com/a"),
                                               NULL, 0, PINO_STR_EMPTY, &addr, &wire);
    CHECK(!r.err_kind && str_is(addr, "example.com:443") &&
          str_is(wire, "GET /a HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"));
    pino_str_release(addr); pino_str_release(wire);

    r = pino_http_encode_request(LIT("GET"), LIT("https://example.com:443/b"),
                                 NULL, 0, PINO_STR_EMPTY, &addr, &wire);
    CHECK(!r.err_kind && str_is(addr, "example.com:443") &&
          str_is(wire, "GET /b HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"));
    pino_str_release(addr); pino_str_release(wire);

    r = pino_http_encode_request(LIT("GET"), LIT("https://example.com:8443/c"),
                                 NULL, 0, PINO_STR_EMPTY, &addr, &wire);
    CHECK(!r.err_kind && str_is(addr, "example.com:8443") &&
          str_is(wire, "GET /c HTTP/1.1\r\nHost: example.com:8443\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"));
    pino_str_release(addr); pino_str_release(wire);

    const char* bad_urls[] = {"https://", "https://user@a", "https://a:0", "https://a/bad space"};
    for (size_t i = 0; i < sizeof bad_urls / sizeof bad_urls[0]; i++) {
      PinoString u = pino_str_from_bytes(bad_urls[i], (int64_t)strlen(bad_urls[i]));
      r = pino_http_encode_request(LIT("GET"), u, NULL, 0, PINO_STR_EMPTY, &addr, &wire);
      CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
      pino_str_release(r.err_msg);
      pino_str_release(u);
    }
  }
#endif

#ifdef PINO_THREADS
  /* 3. Plaintext TCP peer + mid-handshake EOF + HTTPS client against plaintext peer. */
  {
    PinoTcpListenerResult lst = pino_net_listen(LIT("127.0.0.1:0"));
    CHECK(!lst.err_kind);
    if (!lst.err_kind) {
      PinoNetAddrResult laddr = pino_tcp_listener_local_addr(lst.value);
      CHECK(!laddr.err_kind);
      if (!laddr.err_kind) {
        for (int mode = 0; mode < 2; mode++) {
          TlsPeerSpec spec = {(uintptr_t)lst.value, false, mode == 0};
          PinoTask* task = pino_task_spawn(tls_fake_peer, &spec, sizeof(bool), NULL);
          PinoTlsStreamResult tr = pino_tls_connect(laddr.value, LIT("localhost"));
          CHECK(tr.err_kind == PINO_IOERR_GREMLIN && tr.value == NULL);
          pino_str_release(tr.err_msg);
          bool peer_ok = false;
          CHECK(pino_task_join(task, &peer_ok, NULL) && peer_ok);
          pino_task_release(task);
        }

        /* 4. StartTLS upgrade over existing TCP stream with 4-byte plaintext greeting. */
        {
          TlsPeerSpec spec = {(uintptr_t)lst.value, true, true};
          PinoTask* task = pino_task_spawn(tls_fake_peer, &spec, sizeof(bool), NULL);
          PinoTcpStreamResult tcp = pino_net_connect(laddr.value);
          CHECK(!tcp.err_kind);
          if (!tcp.err_kind) {
            PinoNetResult wr = pino_tcp_stream_write(tcp.value, (const uint8_t*)"HELO", 4);
            CHECK(!wr.err_kind); pino_str_release(wr.err_msg);
            uint8_t ack[8]; int64_t an = 0;
            PinoNetResult rr = pino_tcp_stream_receive_timeout(tcp.value, ack, sizeof ack, 2000, &an);
            CHECK(!rr.err_kind && an == 4 && !memcmp(ack, "OK\r\n", 4));
            pino_str_release(rr.err_msg);
            PinoTlsStreamResult up = pino_tls_upgrade_tcp(tcp.value, LIT("localhost"));
            CHECK(up.err_kind == PINO_IOERR_GREMLIN && up.value == NULL);
            pino_str_release(up.err_msg);
            pino_tcp_stream_close(tcp.value);
            pino_tcp_stream_release(tcp.value);
          }
          pino_str_release(tcp.err_msg);
          bool peer_ok = false;
          CHECK(pino_task_join(task, &peer_ok, NULL) && peer_ok);
          pino_task_release(task);
        }

#ifdef PINO_TEST_HTTP
        /* 5. https://127.0.0.1:<plaintext_port>/ fails TLS handshake with 0 leaks & 0 open sockets. */
        {
          TlsPeerSpec spec = {(uintptr_t)lst.value, false, true};
          PinoTask* task = pino_task_spawn(tls_fake_peer, &spec, sizeof(bool), NULL);
          PinoString parts[3] = {LIT("https://"), laddr.value, LIT("/")};
          PinoString url = pino_str_concat_n(parts, 3);
          PinoHttpMessage resp;
          memset(&resp, 0, sizeof resp);
          PinoNetResult hr = pino_http_get(url, &resp);
          CHECK(hr.err_kind == PINO_IOERR_GREMLIN);
          pino_str_release(hr.err_msg);
          pino_str_release(url);
          bool peer_ok = false;
          CHECK(pino_task_join(task, &peer_ok, NULL) && peer_ok);
          pino_task_release(task);
        }
        /* 5b. Cached CredHandle/SSL_CTX stays valid across repeated sequential & concurrent connects. */
        {
          for (int i = 0; i < 3; i++) {
            TlsPeerSpec spec = {(uintptr_t)lst.value, false, true};
            PinoTask* task = pino_task_spawn(tls_fake_peer, &spec, sizeof(bool), NULL);
            PinoTlsStreamResult tr = pino_tls_connect(laddr.value, LIT("localhost"));
            CHECK(tr.err_kind == PINO_IOERR_GREMLIN && tr.value == NULL);
            pino_str_release(tr.err_msg);
            bool peer_ok = false;
            CHECK(pino_task_join(task, &peer_ok, NULL) && peer_ok);
            pino_task_release(task);
          }
          PinoTcpListenerResult lst2 = pino_net_listen(LIT("127.0.0.1:0"));
          CHECK(!lst2.err_kind);
          if (!lst2.err_kind) {
            PinoNetAddrResult laddr2 = pino_tcp_listener_local_addr(lst2.value);
            CHECK(!laddr2.err_kind);
            if (!laddr2.err_kind) {
              TlsPeerSpec spec1 = {(uintptr_t)lst.value, false, true};
              TlsPeerSpec spec2 = {(uintptr_t)lst2.value, false, true};
              PinoTask* p1 = pino_task_spawn(tls_fake_peer, &spec1, sizeof(bool), NULL);
              PinoTask* p2 = pino_task_spawn(tls_fake_peer, &spec2, sizeof(bool), NULL);
              PinoTask* c1 = pino_task_spawn(tls_concurrent_client, pino_pack_string(laddr.value), sizeof(bool), NULL);
              PinoTask* c2 = pino_task_spawn(tls_concurrent_client, pino_pack_string(laddr2.value), sizeof(bool), NULL);
              bool ok1 = false, ok2 = false, co1 = false, co2 = false;
              CHECK(pino_task_join(c1, &co1, NULL) && co1);
              CHECK(pino_task_join(c2, &co2, NULL) && co2);
              CHECK(pino_task_join(p1, &ok1, NULL) && ok1);
              CHECK(pino_task_join(p2, &ok2, NULL) && ok2);
              pino_task_release(c1); pino_task_release(c2);
              pino_task_release(p1); pino_task_release(p2);
              pino_str_release(laddr2.value);
            }
            pino_str_release(laddr2.err_msg);
            pino_tcp_listener_release(lst2.value);
          }
          pino_str_release(lst2.err_msg);
        }
#endif
        pino_str_release(laddr.value);
      }
      pino_str_release(laddr.err_msg);
      pino_tcp_listener_release(lst.value);
    }
    pino_str_release(lst.err_msg);
  }
#endif

#ifdef PINO_TEST_HTTP
  /* 6. Optional opt-in live TLS check (skipped unless PINO_TEST_TLS_LIVE is set). */
  const char* live = getenv("PINO_TEST_TLS_LIVE");
  if (live != NULL && live[0] != '\0' && strcmp(live, "0") != 0) {
    /* 6a. Real SChannel/OpenSSL handshake + CA/SNI verify + encrypted GET over PinoTlsStream. */
    PinoTlsStreamResult tls = pino_tls_connect(LIT("example.com:443"), LIT("example.com"));
    if (tls.err_kind != 0) {
      fprintf(stderr, "PINO_TEST_TLS_LIVE connect failed: %.*s\n",
              (int)pino_str_len(&tls.err_msg), pino_str_data(&tls.err_msg));
    }
    CHECK(tls.err_kind == 0 && tls.value != NULL);
    if (tls.err_kind == 0 && tls.value != NULL) {
      static const char req[] = "GET / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n";
      PinoNetResult wr = pino_tls_stream_write(tls.value, (const uint8_t*)req, (int64_t)(sizeof req - 1u));
      CHECK(wr.err_kind == 0);
      pino_str_release(wr.err_msg);
      char resp_buf[4096];
      size_t got_total = 0;
      int64_t dl = pino_net_now_ms() + 10000;
      while (got_total < sizeof resp_buf - 1u) {
        size_t got = 0;
        PinoNetResult rr = pino_tls_stream_receive(
            tls.value, (uint8_t*)resp_buf + got_total, sizeof resp_buf - 1u - got_total, dl, &got);
        CHECK(rr.err_kind == 0);
        pino_str_release(rr.err_msg);
        if (rr.err_kind != 0 || got == 0u) break;
        got_total += got;
      }
      resp_buf[got_total] = '\0';
      printf("PINO_TEST_TLS_LIVE: status_line_ok=%d body_ok=%d bytes=%zu\n",
             strstr(resp_buf, "HTTP/1.1 200 OK") != NULL,
             strstr(resp_buf, "Example Domain") != NULL, got_total);
      CHECK(strstr(resp_buf, "HTTP/1.1 200 OK") != NULL && strstr(resp_buf, "Example Domain") != NULL);
      pino_tls_stream_close(tls.value);
      pino_tls_stream_release(tls.value);
    } else {
      pino_str_release(tls.err_msg);
    }
    /* 6b. pino_http_get("https://example.com/") decodes chunked HTTPS response -> HTTP 200. */
    PinoHttpMessage resp;
    memset(&resp, 0, sizeof resp);
    PinoNetResult lr = pino_http_get(LIT("https://example.com/"), &resp);
    if (lr.err_kind != 0) {
      fprintf(stderr, "PINO_TEST_TLS_LIVE pino_http_get failed: %.*s\n",
              (int)pino_str_len(&lr.err_msg), pino_str_data(&lr.err_msg));
    }
    CHECK(lr.err_kind == 0);
    if (lr.err_kind == 0) {
      size_t blen = (size_t)pino_str_len(&resp.body);
      const char* bp = pino_str_data(&resp.body);
      bool has_example = false;
      for (size_t i = 0; i + 14u <= blen; i++) {
        if (!memcmp(bp + i, "Example Domain", 14u)) {
          has_example = true;
          break;
        }
      }
      printf("PINO_TEST_TLS_LIVE http_get: status=%d body_len=%zu has_example=%d\n",
             resp.status, blen, has_example);
      CHECK(resp.status == 200 && blen > 0u && has_example);
      pino_http_release(&resp);
    } else {
      pino_str_release(lr.err_msg);
    }
  }
#endif

  (void)sockets_before;
#if defined(PINO_THREADS) && defined(PINO_TEST_HTTP)
  CHECK(pino_net_test_open_sockets() == sockets_before);
#endif
  tls_check_open_sockets_zero();
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
#else
static void test_tls(void) {}
#endif
