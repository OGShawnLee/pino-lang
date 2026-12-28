/* RFC 9112 chunked response decoding, response encoding, and sequential exchanges. */
/* Included from pino_http.c as a single C99 translation unit. */

static const char* reason_phrase(int status) {
  switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Entity";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return "";
  }
}

static int write_status_line(char* dst, size_t cap, int status) {
#define STATUS_LINE(code, reason) \
  case code: { \
    static const char lit[] = "HTTP/1.1 " #code " " reason "\r\n"; \
    if (sizeof lit - 1u >= cap) return -1; \
    memcpy(dst, lit, sizeof lit - 1u); \
    dst[sizeof lit - 1u] = '\0'; \
    return (int)(sizeof lit - 1u); \
  }
  switch (status) {
    STATUS_LINE(200, "OK")
    STATUS_LINE(201, "Created")
    STATUS_LINE(202, "Accepted")
    STATUS_LINE(204, "No Content")
    STATUS_LINE(304, "Not Modified")
    STATUS_LINE(400, "Bad Request")
    STATUS_LINE(401, "Unauthorized")
    STATUS_LINE(403, "Forbidden")
    STATUS_LINE(404, "Not Found")
    STATUS_LINE(405, "Method Not Allowed")
    STATUS_LINE(409, "Conflict")
    STATUS_LINE(422, "Unprocessable Entity")
    STATUS_LINE(429, "Too Many Requests")
    STATUS_LINE(500, "Internal Server Error")
    STATUS_LINE(503, "Service Unavailable")
  }
#undef STATUS_LINE
  int n = snprintf(dst, cap, "HTTP/1.1 %d %s\r\n", status, reason_phrase(status));
  return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

static PinoNetResult encode_response(int64_t status, const PinoHttpHeader* headers, int64_t count,
                                     PinoString body, bool head, PinoString* wire) {
  if (status < 200 || status > 599) return FAIL(INVALID_RESPONSE);
  if (!count && !pino_str_len(&body)) {
#define EMPTY_REPLY(code, reason) \
    case code: \
      *wire = PINO_STR_LIT("HTTP/1.1 " #code " " reason "\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"); \
      return OK
    switch ((int)status) {
      EMPTY_REPLY(400, "Bad Request");
      EMPTY_REPLY(408, "Request Timeout");
      EMPTY_REPLY(413, "Payload Too Large");
      EMPTY_REPLY(431, "Request Header Fields Too Large");
      EMPTY_REPLY(500, "Internal Server Error");
      EMPTY_REPLY(501, "Not Implemented");
    }
#undef EMPTY_REPLY
  }
  char line[64];
  int n = write_status_line(line, sizeof line, (int)status);
  if (n < 0 || !encode(line, (size_t)n, NULL, 0, no_body(status), head, headers, count, body, wire))
    return FAIL(INVALID_RESPONSE);
  return OK;
}

PinoNetResult pino_http_encode_response(int64_t status, const PinoHttpHeader* headers, int64_t count,
                                        PinoString body, PinoString* wire) {
  return encode_response(status, headers, count, body, false, wire);
}

static PinoNetResult read_byte(HttpReader* in, uint8_t* out, bool* eof) {
  if (in->pos == in->end) {
    PinoNetResult r = refill(in);
    if (r.err_kind) return r;
    if (!in->end) {
      *eof = true;
      return OK;
    }
  }
  *eof = false;
  *out = in->bytes[in->pos++];
  return OK;
}

static bool validate_trailer(const char* p, size_t n) {
  size_t k = 0;
  for (; k < n; k++) {
    unsigned char ch = (unsigned char)p[k];
    if (ch == ':') break;
    if (!(k_http_char[ch] & HTTP_CH_TOKEN)) return false;
  }
  if (k == 0 || k == n) return false;
  const char* value = p + k + 1;
  const char* end = p + n;
  while (value < end && *value == ' ') value++;
  while (value < end && end[-1] == ' ') end--;
  return field_text(value, (size_t)(end - value));
}

static PinoNetResult read_trailers(HttpReader* in, PinoNetResult invalid) {
  size_t total = 0;
  char* line = NULL;
  size_t line_cap = 0;
  PinoNetResult res = OK;
  for (;;) {
    size_t n = 0;
    bool cr = false;
    for (;;) {
      if (in->pos == in->end) {
        res = refill(in);
        if (res.err_kind) goto done;
        if (!in->end) { res = invalid; goto done; }
      }
      if (!cr && n == 0) {
        size_t avail = in->end - in->pos;
        size_t room = HEADER_LIMIT - total;
        size_t scan = avail < room ? avail : room;
        if (scan > 1) {
          const uint8_t* start = in->bytes + in->pos;
          bool bad_lf = false;
          size_t pos = scan_eol(start, scan, &bad_lf);
          if (bad_lf) { res = invalid; goto done; }
          if (pos + 1 < scan) {
            if (start[pos + 1] != '\n') { res = invalid; goto done; }
            in->pos += pos + 2;
            total += pos + 2;
            if (!pos) goto done;
            if (!validate_trailer((const char*)start, pos)) { res = invalid; goto done; }
            break;
          }
          if (pos > 0) {
            char* dst = ensure_line(&line, &line_cap, pos);
            memcpy(dst, start, pos);
            n = pos;
            in->pos += pos;
            total += pos;
          }
          if (pos < scan) {
            in->pos++;
            total++;
            cr = true;
          }
          continue;
        }
      }
      uint8_t c = in->bytes[in->pos++];
      if (++total > HEADER_LIMIT) { res = invalid; goto done; }
      if (!cr) {
        if (c == '\r') cr = true;
        else if (c == '\n') { res = invalid; goto done; }
        else {
          char* dst = ensure_line(&line, &line_cap, n + 1u);
          dst[n++] = (char)c;
        }
        continue;
      }
      if (c != '\n') { res = invalid; goto done; }
      if (!n) goto done;
      if (!validate_trailer(line, n)) { res = invalid; goto done; }
      break;
    }
  }
done:
  if (line != NULL) pino_dealloc(pino_cur_alloc, line, line_cap);
  return res;
}

static PinoNetResult read_chunked_body(HttpReader* in, PinoHttpMessage* msg, PinoNetResult invalid) {
  char small[PINO_STR_INLINE_MAX];
  PinoStrBuf* buf = NULL;
  size_t used = 0, cap = 0;
  uint64_t high_bits = 0u;
  PinoNetResult res = OK;
  for (;;) {
    size_t chunk_size = 0;
    size_t digits = 0;
    uint8_t c = 0;
    bool eof = false;
    for (;;) {
      if (in->pos < in->end) {
        size_t p = in->pos, end = in->end;
        while (p < end) {
          c = in->bytes[p++];
          if (!(k_http_char[c] & HTTP_CH_HEX)) {
            in->pos = p;
            goto chunk_size_done;
          }
          if (++digits > 8u) { res = invalid; goto done; }
          unsigned d = c <= '9' ? (unsigned)(c - '0') : (unsigned)((c | 32u) - 'a' + 10u);
          chunk_size = (chunk_size << 4u) | d;
        }
        in->pos = p;
      }
      res = refill(in);
      if (res.err_kind) goto done;
      if (!in->end) { res = invalid; goto done; }
    }
  chunk_size_done:
    if (digits == 0u) { res = invalid; goto done; }
    if (c == ';') {
      size_t ext_len = 0;
      for (;;) {
        if (in->pos == in->end) {
          res = refill(in);
          if (res.err_kind) goto done;
          if (!in->end) { res = invalid; goto done; }
        }
        size_t p = in->pos, end = in->end;
        while (p + 8u <= end && ext_len + 8u <= LINE_LIMIT) {
          uint64_t w;
          memcpy(&w, in->bytes + p, 8u);
          if (((w - UINT64_C(0x2020202020202020)) |
               (w + UINT64_C(0x0101010101010101)) | w) &
              UINT64_C(0x8080808080808080)) break;
          p += 8u;
          ext_len += 8u;
        }
        while (p < end) {
          c = in->bytes[p++];
          if (c == '\r') { in->pos = p; goto ext_done; }
          if (c == '\n' || c == 0u || c == 127u || (c < 32u && c != '\t') || ++ext_len > LINE_LIMIT) {
            res = invalid;
            goto done;
          }
        }
        in->pos = p;
      }
    }
  ext_done:
    if (c != '\r') { res = invalid; goto done; }
    if (in->pos < in->end) {
      c = in->bytes[in->pos++];
    } else {
      res = read_byte(in, &c, &eof);
      if (res.err_kind) goto done;
      if (eof) { res = invalid; goto done; }
    }
    if (c != '\n') { res = invalid; goto done; }

    if (chunk_size == 0u) {
      if (in->end - in->pos >= 2u && in->bytes[in->pos] == '\r' && in->bytes[in->pos + 1] == '\n') {
        in->pos += 2u;
      } else {
        res = read_trailers(in, invalid);
        if (res.err_kind) goto done;
      }
      break;
    }
    if (chunk_size > BODY_LIMIT - used) { res = invalid; goto done; }

    char* dst = NULL;
    if (buf == NULL && used + chunk_size <= PINO_STR_INLINE_MAX) {
      dst = small + used;
    } else {
      size_t need = used + chunk_size;
      if (buf == NULL) {
        cap = need < 256u ? 256u : need;
        if (cap > BODY_LIMIT) cap = BODY_LIMIT;
        buf = pino_strbuf_alloc((int64_t)cap);
        if (used) memcpy(buf->data, small, used);
      } else if (need > cap) {
        size_t next = cap;
        while (next < need) {
          if (next > BODY_LIMIT / 2u) { next = BODY_LIMIT; break; }
          next *= 2u;
        }
        buf = PINO_REALLOC(pino_cur_alloc, buf, sizeof *buf + cap + 1,
                           sizeof *buf + next + 1, "string buffer");
        cap = next;
        buf->cap = (int64_t)cap;
      }
      dst = buf->data + used;
    }

    size_t left = chunk_size;
    while (left > 0u) {
      if (in->pos == in->end) {
        res = refill(in);
        if (res.err_kind) goto done;
        if (!in->end) { res = invalid; goto done; }
      }
      size_t avail = in->end - in->pos;
      size_t take = avail < left ? avail : left;
      const uint8_t* src = in->bytes + in->pos;
      if ((high_bits & UINT64_C(0x8080808080808080)) == 0u) {
        uint64_t hb = 0u;
        size_t i = 0;
        while (i + 8u <= take) {
          uint64_t w;
          memcpy(&w, src + i, 8u);
          hb |= w;
          i += 8u;
        }
        for (; i < take; i++) hb |= (uint64_t)src[i];
        high_bits |= hb;
      }
      memcpy(dst, src, take);
      in->pos += take;
      dst += take;
      left -= take;
    }
    used += chunk_size;

    if (in->end - in->pos >= 2u && in->bytes[in->pos] == '\r' && in->bytes[in->pos + 1u] == '\n') {
      in->pos += 2u;
    } else {
      res = read_byte(in, &c, &eof);
      if (res.err_kind) goto done;
      if (eof || c != '\r') { res = invalid; goto done; }
      res = read_byte(in, &c, &eof);
      if (res.err_kind) goto done;
      if (eof || c != '\n') { res = invalid; goto done; }
    }
  }

  bool non_ascii = (high_bits & UINT64_C(0x8080808080808080)) != 0u;
  if (buf == NULL) {
    if (non_ascii && !utf8(small, used)) { res = invalid; goto done; }
    msg->body = pino_str_from_bytes(small, (int64_t)used);
    return OK;
  }
  if (non_ascii && !utf8(buf->data, used)) { res = invalid; goto done; }
  msg->body = pino_strbuf_seal(buf, (int64_t)used);
  return OK;

done:
  if (buf != NULL) pino_str_free_buf(buf);
  return res;
}

static PinoNetResult encode_request_ex(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                       int64_t count, PinoString body, PinoString* address,
                                       PinoString* wire, bool* out_https) {
  const char* p = pino_str_data(&url);
  const char* verb = pino_str_data(&method);
  size_t n = (size_t)pino_str_len(&url), m = (size_t)pino_str_len(&method);
  bool is_https = false;
  size_t scheme_len = 7;
#ifdef PINO_TLS
  if (n >= 9 && named_len(p, 8, "https://")) {
    is_https = true;
    scheme_len = 8;
  } else
#endif
  if (n < 8 || !named_len(p, 7, "http://")) return FAIL(INVALID_REQUEST);
  if (n > HEADER_LIMIT + LINE_LIMIT || !method_ok(verb, m)) return FAIL(INVALID_REQUEST);
  if (head_request(method) && pino_str_len(&body)) return FAIL(INVALID_REQUEST);
  size_t k = scheme_len;
  while (k < n && p[k] != '/' && p[k] != '?') k++;
  const char* host = p + scheme_len;
  size_t h = k - scheme_len;
  if (!authority(host, h)) return FAIL(INVALID_REQUEST);
  size_t host_hdr_len = h;
#ifdef PINO_TLS
  if (is_https && h > 4 && !memcmp(host + h - 4, ":443", 4)) host_hdr_len = h - 4;
#endif
  size_t path = m + 1, slash = k == n || p[k] == '?', t = slash + n - k;
  if (path + t + 9 > LINE_LIMIT) return FAIL(INVALID_REQUEST);
  size_t line_len = path + t + 11;
  char fast[512];
  char* line_heap = NULL;
  char* line = fast;
  if (line_len > sizeof fast) {
    line_heap = (char*)PINO_ALLOC(pino_cur_alloc, line_len, "HTTP request line");
    line = line_heap;
  }
  memcpy(line, verb, m);
  line[m] = ' ';
  if (slash) line[path] = '/';
  memcpy(line + path + slash, p + k, n - k);
  if (!target(line + path, t)) {
    if (line_heap != NULL) pino_dealloc(pino_cur_alloc, line_heap, line_len);
    return FAIL(INVALID_REQUEST);
  }
  memcpy(line + path + t, " HTTP/1.1\r\n", 11);
  bool enc_ok = encode(line, line_len, host, host_hdr_len, false, false, headers, count, body, wire);
  if (line_heap != NULL) pino_dealloc(pino_cur_alloc, line_heap, line_len);
  if (!enc_ok) return FAIL(INVALID_REQUEST);
  if (memchr(host, ':', h)) *address = pino_str_from_bytes(host, (int64_t)h);
  else {
    char addr[259];
    size_t plen = is_https ? 4u : 3u;
    memcpy(addr, host, h);
    memcpy(addr + h, is_https ? ":443" : ":80", plen);
    *address = pino_str_from_bytes(addr, (int64_t)(h + plen));
  }
  *out_https = is_https;
  return OK;
}

PinoNetResult pino_http_encode_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                       int64_t count, PinoString body, PinoString* address, PinoString* wire) {
  bool is_https = false;
  return encode_request_ex(method, url, headers, count, body, address, wire, &is_https);
}

static PinoNetResult receive(void* stream, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  return pino_tcp_stream_receive(stream, data, cap, deadline, count);
}

/* PinoRcHeader is the first member of PinoTcpStream (pino_net.c). Reserve a
 * stream-local flag for the pending reply: generated writers receive only
 * the stream and response fields, and handlers can nest other exchanges. */
#define HTTP_PENDING_HEAD (1u << 15)

PinoNetResult pino_http_read_request(PinoTcpStream* stream, PinoHttpMessage* msg, int* rejection) {
  PinoRcHeader* hdr = (PinoRcHeader*)stream;
  hdr->flags &= ~HTTP_PENDING_HEAD;
  PinoNetResult r = pino_http_decode(receive, stream, true, msg, rejection);
  if (!r.err_kind && head_request(msg->method)) hdr->flags |= HTTP_PENDING_HEAD;
  return r;
}

void pino_http_write_response(PinoTcpStream* stream, int64_t status, const PinoHttpHeader* headers,
                              int64_t count, PinoString body) {
  PinoString wire;
  PinoRcHeader* hdr = (PinoRcHeader*)stream;
  bool head = (hdr->flags & HTTP_PENDING_HEAD) != 0;
  hdr->flags &= ~HTTP_PENDING_HEAD;
  PinoNetResult r = encode_response(status, headers, count, body, head, &wire);
  if (r.err_kind) {
    static const char err500[] =
        "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    pino_str_release(r.err_msg);
    r = pino_tcp_stream_write(stream, (const uint8_t*)err500, (int64_t)(sizeof err500 - 1u));
    pino_str_release(r.err_msg);
    return;
  }
  r = pino_tcp_stream_write(stream, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
  pino_str_release(wire);
  pino_str_release(r.err_msg);
}

bool pino_http_receive_request(PinoTcpStream* stream, PinoHttpMessage* msg) {
  int rejection;
  PinoNetResult r = pino_http_read_request(stream, msg, &rejection);
  if (!r.err_kind) return true;
  pino_str_release(r.err_msg);
  pino_http_write_response(stream, rejection, NULL, 0, PINO_STR_EMPTY);
  return false;
}

#ifdef PINO_TLS
static PinoNetResult tls_receive(void* stream, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  return pino_tls_stream_receive(stream, data, cap, deadline, count);
}
#endif

PinoNetResult pino_http_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                int64_t count, PinoString body, PinoHttpMessage* response) {
  PinoString addr, wire;
  bool is_https = false;
  PinoNetResult r = encode_request_ex(method, url, headers, count, body, &addr, &wire, &is_https);
  if (r.err_kind) return r;
#ifdef PINO_TLS
  if (is_https) {
    const char* hp = pino_str_data(&addr);
    size_t hn = (size_t)pino_str_len(&addr);
    const char* colon = memchr(hp, ':', hn);
    PinoString sni = pino_str_from_bytes(hp, colon ? (int64_t)(colon - hp) : (int64_t)hn);
    PinoTlsStreamResult tls = pino_tls_connect(addr, sni);
    pino_str_release(sni);
    pino_str_release(addr);
    if (tls.err_kind) {
      pino_str_release(wire);
      return (PinoNetResult){tls.err_kind, tls.err_msg};
    }
    r = pino_tls_stream_write(tls.value, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
    pino_str_release(wire);
    if (!r.err_kind) {
      int ignored;
      HttpFrame frame = head_request(method) ? HTTP_HEAD_RESPONSE : HTTP_RESPONSE;
      r = decode_frame(tls_receive, tls.value, frame, response, &ignored);
    }
    pino_tls_stream_release(tls.value);
    return r;
  }
#endif
  PinoTcpStreamResult conn = pino_net_connect(addr);
  pino_str_release(addr);
  if (conn.err_kind) {
    pino_str_release(wire);
    return (PinoNetResult){conn.err_kind, conn.err_msg};
  }
  r = pino_tcp_stream_write(conn.value, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
  pino_str_release(wire);
  if (!r.err_kind) {
    int ignored;
    HttpFrame frame = head_request(method) ? HTTP_HEAD_RESPONSE : HTTP_RESPONSE;
    r = decode_frame(receive, conn.value, frame, response, &ignored);
  }
  pino_tcp_stream_release(conn.value);
  return r;
}

PinoNetResult pino_http_get(PinoString url, PinoHttpMessage* response) {
  return pino_http_request(PINO_STR_LIT("GET"), url, NULL, 0, PINO_STR_EMPTY, response);
}
