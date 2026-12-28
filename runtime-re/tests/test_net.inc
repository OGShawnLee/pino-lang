/* Blocking IPv4 TCP socket loopback tests. */
/* Included under #ifdef PINO_TEST_NET from test_runtime.c. */

int pino_net_test_nodelay(PinoTcpStream* stream);

static void check_net_error(int32_t kind, PinoString message, const char* expected) {
  CHECK(kind == PINO_IOERR_GREMLIN);
  CHECK(str_is(message, expected));
  pino_str_release(message);
}

static void check_eof(PinoTcpStream* stream) {
  PinoNetReadResult r = pino_tcp_stream_read_deadline(stream, 1, pino_net_now_ms() + 2000);
  CHECK(r.err_kind == 0 && r.len == 0 && r.data == NULL);
  pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
  pino_str_release(r.err_msg);
}

static void check_invalid_address(PinoString addr) {
  PinoTcpListenerResult l = pino_net_listen(addr);
  check_net_error(l.err_kind, l.err_msg, "Invalid network address.");
  CHECK(l.value == NULL);
  PinoTcpStreamResult c = pino_net_connect(addr);
  check_net_error(c.err_kind, c.err_msg, "Invalid network address.");
  CHECK(c.value == NULL);
}

static void check_stream_io(PinoTcpStream* client, PinoTcpStream* peer) {
  CHECK(pino_net_test_nodelay(client) == 1);
  CHECK(pino_net_test_nodelay(peer) == 1);
  PinoNetReadResult small = pino_tcp_stream_read(peer, 0);
  PinoNetReadResult large = pino_tcp_stream_read(peer, 1048577);
  CHECK(small.err_kind == PINO_IOERR_GREMLIN && small.data == NULL);
  CHECK(large.err_kind == PINO_IOERR_GREMLIN && large.data == NULL);
  pino_str_release(small.err_msg);
  pino_str_release(large.err_msg);

  const uint8_t bytes[] = {0x41, 0, 0xff, 0x42, 0x43};
  int64_t deadline = pino_net_now_ms() + 25;
  PinoNetReadResult idle = pino_tcp_stream_read_deadline(peer, 32, deadline);
  check_net_error(idle.err_kind, idle.err_msg, "The connection timed out.");
  CHECK(pino_net_now_ms() >= deadline && idle.data == NULL);
  PinoNetResult expired = pino_tcp_stream_write_deadline(client, bytes, sizeof bytes, deadline);
  check_net_error(expired.err_kind, expired.err_msg, "The connection timed out.");
  CHECK(pino_tcp_stream_write(client, NULL, 0).err_kind == 0);
  PinoNetResult sent = pino_tcp_stream_write(client, bytes, sizeof bytes);
  CHECK(sent.err_kind == 0);
  size_t received = 0;
  deadline = pino_net_now_ms() + 2000;
  while (received < sizeof bytes && sent.err_kind == 0) {
    PinoNetReadResult r = pino_tcp_stream_read_deadline(peer, 2, deadline);
    CHECK(r.err_kind == 0 && r.len >= 1 && r.len <= 2);
    if (r.err_kind || !r.data || r.len <= 0) {
      pino_str_release(r.err_msg);
      break;
    }
    CHECK((size_t)r.len <= sizeof bytes - received && memcmp(r.data, bytes + received, (size_t)r.len) == 0);
    received += (size_t)r.len;
    pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
  }
  CHECK(received == sizeof bytes);
  pino_str_release(sent.err_msg);

  /* Direct-to-buffer pino_tcp_stream_read_into: invalid args, binary partial reads, 0 allocs. */
  uint8_t dst[16];
  PinoReadIntoResult ri_zero = pino_tcp_stream_read_into(peer, dst, 0);
  PinoReadIntoResult ri_neg = pino_tcp_stream_read_into(peer, dst, -1);
  PinoReadIntoResult ri_big = pino_tcp_stream_read_into(peer, dst, 1048577);
  PinoReadIntoResult ri_null = pino_tcp_stream_read_into(peer, NULL, 4);
  PinoReadIntoResult ri_null_s = pino_tcp_stream_read_into(NULL, dst, 1);
  CHECK(!ri_zero.ok && ri_zero.n == 0 && ri_zero.err_tag == PINO_IOERR_GREMLIN);
  CHECK(!ri_neg.ok && ri_neg.n == 0 && ri_neg.err_tag == PINO_IOERR_GREMLIN);
  CHECK(!ri_big.ok && ri_big.n == 0 && ri_big.err_tag == PINO_IOERR_GREMLIN);
  CHECK(!ri_null.ok && ri_null.n == 0 && ri_null.err_tag == PINO_IOERR_GREMLIN);
  CHECK(!ri_null_s.ok && ri_null_s.n == 0 && ri_null_s.err_tag == PINO_IOERR_GREMLIN &&
        str_is(ri_null_s.err_msg, "This socket is closed."));
  pino_str_release(ri_zero.err_msg);
  pino_str_release(ri_neg.err_msg);
  pino_str_release(ri_big.err_msg);
  pino_str_release(ri_null.err_msg);
  pino_str_release(ri_null_s.err_msg);

  const uint8_t bin_payload[] = {0x00, 0x41, 0xff, 0x7f, 0x80, 0x00, 0xfe};
  sent = pino_tcp_stream_write(client, bin_payload, sizeof bin_payload);
  CHECK(sent.err_kind == 0);
  pino_str_release(sent.err_msg);
  memset(dst, 0xaa, sizeof dst);
  uint64_t ri_allocs = pino_stat_alloc_count;
  uint64_t ri_frees = pino_stat_dealloc_count;
  size_t ri_got = 0;
  while (ri_got < sizeof bin_payload) {
    size_t want = sizeof bin_payload - ri_got;
    if (want > 2) want = 2;
    PinoReadIntoResult ri = pino_tcp_stream_read_into(peer, dst + ri_got, (int64_t)want);
    CHECK(ri.ok && ri.err_tag == 0 && ri.n >= 1 && ri.n <= (int64_t)want);
    if (!ri.ok || ri.n <= 0) {
      pino_str_release(ri.err_msg);
      break;
    }
    ri_got += (size_t)ri.n;
  }
  CHECK(ri_got == sizeof bin_payload && memcmp(dst, bin_payload, sizeof bin_payload) == 0);
  CHECK(pino_stat_alloc_count == ri_allocs && pino_stat_dealloc_count == ri_frees);

  /* Lazy clock & strict deadline checks: expired deadline rejects buffered data; INT64_MAX reads it. */
  const uint8_t dl_byte = 0x5a;
  sent = pino_tcp_stream_write(client, &dl_byte, 1);
  CHECK(sent.err_kind == 0);
  pino_str_release(sent.err_msg);
  size_t dl_n = 0;
  PinoNetResult dl_exp = pino_tcp_stream_receive(peer, dst, 1, deadline - 2000, &dl_n);
  check_net_error(dl_exp.err_kind, dl_exp.err_msg, "The connection timed out.");
  CHECK(dl_n == 0);
  PinoNetResult dl_inf = pino_tcp_stream_receive(peer, dst, 1, INT64_MAX, &dl_n);
  CHECK(dl_inf.err_kind == 0 && dl_n == 1 && dst[0] == dl_byte);
  pino_str_release(dl_inf.err_msg);

  PinoTcpStream* alias = pino_tcp_stream_retain(client);
  pino_tcp_stream_close(alias);
  pino_tcp_stream_release(alias);
  uint64_t eof_allocs = pino_stat_alloc_count;
  uint64_t eof_frees = pino_stat_dealloc_count;
  PinoReadIntoResult ri_eof = pino_tcp_stream_read_into(peer, dst, sizeof dst);
  CHECK(ri_eof.ok && ri_eof.n == 0 && ri_eof.err_tag == 0);
  CHECK(pino_stat_alloc_count == eof_allocs && pino_stat_dealloc_count == eof_frees);
  check_eof(peer);
  PinoReadIntoResult ri_closed = pino_tcp_stream_read_into(client, dst, 1);
  CHECK(!ri_closed.ok && ri_closed.n == 0);
  check_net_error(ri_closed.err_tag, ri_closed.err_msg, "This socket is closed.");
  PinoNetReadResult closed_read = pino_tcp_stream_read(client, 1);
  check_net_error(closed_read.err_kind, closed_read.err_msg, "This socket is closed.");
  PinoNetResult closed_write = pino_tcp_stream_write(client, bytes, sizeof bytes);
  check_net_error(closed_write.err_kind, closed_write.err_msg, "This socket is closed.");
}

static void check_replacement_stream(PinoTcpListener* listener, PinoTcpStream* client) {
  PinoTcpStreamResult other = pino_tcp_listener_accept(listener);
  CHECK(other.err_kind == 0 && other.value != NULL);
  if (other.value == NULL) return;
  const uint8_t marker = 0x7f;
  PinoNetResult sent = pino_tcp_stream_write(other.value, &marker, 1);
  CHECK(sent.err_kind == 0);
  if (!sent.err_kind) {
    PinoNetReadResult r = pino_tcp_stream_read(client, 1);
    CHECK(r.err_kind == 0 && r.len == 1 && r.data != NULL && r.data[0] == marker);
    pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
    pino_str_release(r.err_msg);
  }
  pino_str_release(sent.err_msg);
  pino_tcp_stream_release(other.value); /* final drop closes without explicit close */
  check_eof(client);
}

static void test_net(void) {
  uint64_t allocs = pino_stat_alloc_count;
  uint64_t frees = pino_stat_dealloc_count;
  check_invalid_address(LIT(""));
  check_invalid_address(LIT("127.0.0.1"));
  check_invalid_address(LIT(":80"));
  check_invalid_address(LIT("127.0.0.1:"));
  check_invalid_address(LIT("127.0.0.1:-1"));
  check_invalid_address(LIT("127.0.0.1:99999"));
  check_invalid_address(LIT("127.0.0.1:80:1"));
  check_invalid_address(LIT("127.0.0.1\0:80"));
  check_invalid_address(LIT("127.0.0.1:80\0"));
  PinoTcpStreamResult zero = pino_net_connect(LIT("127.0.0.1:0"));
  check_net_error(zero.err_kind, zero.err_msg, "Invalid network address.");
  PinoTcpListenerResult shorthand = pino_net_listen(LIT("0:0"));
  check_net_error(shorthand.err_kind, shorthand.err_msg, "Invalid network address.");
  PinoTcpListenerResult named = pino_net_listen(LIT("localhost:0"));
  check_net_error(named.err_kind, named.err_msg, "Invalid network address.");

  PinoTcpListenerResult bound = pino_net_listen(LIT("127.0.0.1:0"));
  PinoTcpListener* listener = bound.value;
  CHECK(bound.err_kind == 0 && listener != NULL);
  if (!listener) return;
  PinoNetAddrResult addr = pino_tcp_listener_local_addr(listener);
  CHECK(addr.err_kind == 0 && pino_str_starts_with(addr.value, LIT("127.0.0.1:")));
  CHECK(!str_is(addr.value, "127.0.0.1:0"));

  /* The kernel queues the handshake before accept, so no second thread is needed. */
  PinoTcpStreamResult client = pino_net_connect(addr.value);
  CHECK(client.err_kind == 0 && client.value != NULL);
  if (client.value != NULL) {
    PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
    CHECK(peer.err_kind == 0 && peer.value != NULL);
    if (peer.value != NULL) {
      check_stream_io(client.value, peer.value);
      pino_tcp_stream_release(peer.value);
    }
    /* A new socket may already occupy the old descriptor. Neither another
     * close nor final release of the old wrapper may affect the new pair. */
    PinoTcpStreamResult next = pino_net_connect(addr.value);
    CHECK(next.err_kind == 0 && next.value != NULL);
    pino_tcp_stream_close(client.value);
    pino_tcp_stream_release(client.value);
    if (next.value != NULL) {
      check_replacement_stream(listener, next.value);
      pino_tcp_stream_release(next.value);
    }
  }
  pino_str_release(addr.value);
  PinoTcpListener* alias = pino_tcp_listener_retain(listener);
  pino_tcp_listener_close(alias);
  pino_tcp_listener_release(alias);
  pino_tcp_listener_close(listener);
  PinoNetAddrResult closed_addr = pino_tcp_listener_local_addr(listener);
  check_net_error(closed_addr.err_kind, closed_addr.err_msg, "This socket is closed.");
  PinoTcpStreamResult closed_accept = pino_tcp_listener_accept(listener);
  check_net_error(closed_accept.err_kind, closed_accept.err_msg, "This socket is closed.");
  pino_tcp_listener_release(listener);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
