/* HTTP/1.1 validation, header/body framing, and core wire codec. */
/* Included from pino_http.c as a single C99 translation unit. */

static bool utf8(const char* p, size_t len) {
  const char* end = p + len;
  while (p < end) {
    int used;
    if (pino_utf8_decode(p, end, &used) == 0xfffd && used == 1) return false;
    p += used;
  }
  return true;
}

static bool field_text(const char* p, size_t len) {
  size_t i = 0;
  while (i + 8u <= len) {
    uint64_t w;
    memcpy(&w, p + i, 8u);
    if (((w - UINT64_C(0x2020202020202020)) |
         (w + UINT64_C(0x0101010101010101)) | w) &
        UINT64_C(0x8080808080808080)) break;
    i += 8u;
  }
  unsigned char or_all = 0;
  for (size_t j = i; j < len; j++) {
    unsigned char c = (unsigned char)p[j];
    if (c < 32u || c == 127u) return false;
    or_all |= c;
  }
  return (or_all & 0x80u) == 0u || utf8(p + i, len - i);
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool named_len(const char* p, size_t n, const char* lower_lit) {
  for (size_t i = 0; i < n; i++) {
    if (lower(p[i]) != lower_lit[i]) return false;
  }
  return true;
}

static bool has_close_token(const char* p, const char* end) {
  while (p < end) {
    while (p < end && (*p == ' ' || *p == ',')) p++;
    const char* start = p;
    while (p < end && *p != ',') p++;
    const char* last = p;
    while (last > start && last[-1] == ' ') last--;
    if (last - start == 5 && named_len(start, 5, "close")) return true;
  }
  return false;
}

#define HTTP_CH_TOKEN  1u
#define HTTP_CH_TARGET 2u
#define HTTP_CH_HEX    4u
#define HTTP_CH_DIGIT  8u
#define HTTP_CH_ALPHA  16u
#define HTTP_CH_ALNUM  (HTTP_CH_DIGIT | HTTP_CH_ALPHA)

#define T    HTTP_CH_TOKEN
#define U    HTTP_CH_TARGET
#define TU   (T | U)
#define TUD  (T | U | HTTP_CH_HEX | HTTP_CH_DIGIT)
#define TUAH (T | U | HTTP_CH_HEX | HTTP_CH_ALPHA)
#define TUA  (T | U | HTTP_CH_ALPHA)

static const uint8_t k_http_char[256] = {
  /* 0x00 */ 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
  /* 0x10 */ 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
  /* 0x20 */ 0,TU,0,T,TU,T,TU,TU, U,U,TU,TU,U,TU,TU,U,
  /* 0x30 */ TUD,TUD,TUD,TUD,TUD,TUD,TUD,TUD, TUD,TUD,U,U,0,U,0,U,
  /* 0x40 */ U,TUAH,TUAH,TUAH,TUAH,TUAH,TUAH,TUA, TUA,TUA,TUA,TUA,TUA,TUA,TUA,TUA,
  /* 0x50 */ TUA,TUA,TUA,TUA,TUA,TUA,TUA,TUA, TUA,TUA,TUA,0,0,0,T,TU,
  /* 0x60 */ T,TUAH,TUAH,TUAH,TUAH,TUAH,TUAH,TUA, TUA,TUA,TUA,TUA,TUA,TUA,TUA,TUA,
  /* 0x70 */ TUA,TUA,TUA,TUA,TUA,TUA,TUA,TUA, TUA,TUA,TUA,0,T,0,TU,0
};

#undef TUA
#undef TUAH
#undef TUD
#undef TU
#undef U
#undef T

static bool digit(char c) { return c >= '0' && c <= '9'; }

static bool token(const char* p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (!(k_http_char[(unsigned char)p[i]] & HTTP_CH_TOKEN)) return false;
  }
  return n != 0;
}

static bool authority(const char* p, size_t n) {
  size_t i = 0;
  while (i < n && p[i] != ':') {
    size_t start = i;
    if (!(k_http_char[(unsigned char)p[i]] & HTTP_CH_ALNUM)) return false;
    i++;
    while (i < n && ((k_http_char[(unsigned char)p[i]] & HTTP_CH_ALNUM) || p[i] == '-')) i++;
    if (i - start > 63 || p[i - 1] == '-') return false;
    if (i < n && p[i] == '.') i++;
    else break;
  }
  if (!i || i > 254) return false;
  if (i == n) return true;
  if (p[i++] != ':') return false;
  int port = 0;
  for (; i < n; i++) {
    if (!(k_http_char[(unsigned char)p[i]] & HTTP_CH_DIGIT)) return false;
    port = port * 10 + p[i] - '0';
    if (port > 65535) return false;
  }
  return port != 0;
}

static bool target(const char* p, size_t n) {
  if (!n || *p != '/') return false;
  for (size_t i = 1; i < n; i++) {
    unsigned char c = (unsigned char)p[i];
    if (c == '%') {
      if (i + 2 >= n ||
          !(k_http_char[(unsigned char)p[i + 1]] & HTTP_CH_HEX) ||
          !(k_http_char[(unsigned char)p[i + 2]] & HTTP_CH_HEX)) return false;
      i += 2;
    } else if (!(k_http_char[c] & HTTP_CH_TARGET)) return false;
  }
  return true;
}

static bool method_ok(const char* p, size_t n) {
  switch (n) {
    case 3: return !memcmp(p, "GET", 3) || !memcmp(p, "PUT", 3);
    case 4: return !memcmp(p, "POST", 4) || !memcmp(p, "HEAD", 4);
    case 5: return !memcmp(p, "PATCH", 5);
    case 6: return !memcmp(p, "DELETE", 6);
    case 7: return !memcmp(p, "OPTIONS", 7);
    default: return false;
  }
}

static bool head_request(PinoString method) { return pino_str_eq(method, PINO_STR_LIT("HEAD")); }
static bool no_body(int64_t status) { return status == 204 || status == 304; }

/* Construct the header block separately so even invalid user fields cannot
 * grow the output beyond the cap. Allocate only the bytes sent on the wire. */
static bool format_content_length(char* block, size_t block_cap, size_t* used, size_t len, bool* overflow) {
  static const char prefix[] = "Content-Length: ";
  char digits[20];
  size_t d = sizeof digits;
  if (len == 0) {
    digits[--d] = '0';
  } else {
    size_t v = len;
    while (v) {
      digits[--d] = (char)('0' + (v % 10u));
      v /= 10u;
    }
  }
  size_t dlen = sizeof digits - d;
  size_t total = (sizeof prefix - 1u) + dlen + 2u;
  if (total > block_cap - *used) {
    if (block_cap < HEADER_LIMIT) *overflow = true;
    return false;
  }
  char* dst = block + *used;
  memcpy(dst, prefix, sizeof prefix - 1u);
  dst += sizeof prefix - 1u;
  memcpy(dst, digits + d, dlen);
  dst += dlen;
  dst[0] = '\r';
  dst[1] = '\n';
  *used += total;
  return true;
}

static bool format_headers(char* block, size_t block_cap, size_t* size, const char* host, size_t host_len,
                           bool omit_length, bool keep_alive, const PinoHttpHeader* headers, int64_t count,
                           PinoString body, bool* overflow) {
  size_t used = 0, len = (size_t)pino_str_len(&body);
  int reserved = 1 + (host != NULL) + !omit_length;
  if (count < 0 || count > PINO_HTTP_MAX_HEADERS - reserved || len > BODY_LIMIT ||
      (omit_length && len) || (!pino_str_is_ascii(&body) && !utf8(pino_str_data(&body), len))) return false;
  const char* connection = "Connection: close\r\n";
  size_t connection_len = 19u;
#ifdef PINO_THREADS
  if (keep_alive) {
    connection = "Connection: keep-alive\r\n";
    connection_len = 24u;
  }
#else
  (void)keep_alive;
#endif
  /* Single bounds check covering both Host and Connection lines. */
  if (host && host_len > HEADER_LIMIT - 8u) return false;
  size_t preamble = (host ? host_len + 8u : 0u) + connection_len;
  if (preamble > block_cap - used) {
    if (block_cap < HEADER_LIMIT) *overflow = true;
    return false;
  }
  {
    char* dst = block + used;
    if (host) {
      memcpy(dst, "Host: ", 6u);
      dst += 6u;
      memcpy(dst, host, host_len);
      dst += host_len;
      dst[0] = '\r';
      dst[1] = '\n';
      dst += 2u;
    }
    memcpy(dst, connection, connection_len);
    used += preamble;
  }
  if (!omit_length && !format_content_length(block, block_cap, &used, len, overflow)) return false;
  for (int i = 0; i < count; i++) {
    const char* name = pino_str_data(&headers[i].name);
    const char* value = pino_str_data(&headers[i].value);
    size_t n = (size_t)pino_str_len(&headers[i].name), v = (size_t)pino_str_len(&headers[i].value);
    if (n > HEADER_LIMIT || v > HEADER_LIMIT || !token(name, n) || !field_text(value, v)) return false;
    switch (n) {
      case 4:  if (named_len(name, 4, "host")) return false; break;
      case 10: if (named_len(name, 10, "connection")) return false; break;
      case 14: if (named_len(name, 14, "content-length")) return false; break;
      case 17: if (named_len(name, 17, "transfer-encoding")) return false; break;
      default: break;
    }
    if (n + v + 4 > block_cap - used) {
      if (block_cap < HEADER_LIMIT) *overflow = true;
      return false;
    }
    char* dst = block + used;
    memcpy(dst, name, n);
    dst += n;
    dst[0] = ':';
    dst[1] = ' ';
    dst += 2;
    if (v) memcpy(dst, value, v);
    dst += v;
    dst[0] = '\r';
    dst[1] = '\n';
    used += n + v + 4;
  }
  if (2u > block_cap - used) {
    if (block_cap < HEADER_LIMIT) *overflow = true;
    return false;
  }
  block[used++] = '\r';
  block[used++] = '\n';
  *size = used;
  return true;
}

static bool encode(const char* line, size_t line_len, const char* host, size_t host_len, bool omit_length, bool head,
                   const PinoHttpHeader* headers, int64_t count, PinoString body, PinoString* wire) {
  char fast[1024];
  char* heap = NULL;
  char* block = fast;
  size_t used = 0;
  bool overflow = false;
  bool ok = format_headers(block, sizeof fast, &used, host, host_len, omit_length, false,
                           headers, count, body, &overflow);
  if (!ok && overflow) {
    heap = (char*)PINO_ALLOC(pino_cur_alloc, HEADER_LIMIT, "HTTP header block");
    block = heap;
    overflow = false;
    ok = format_headers(block, HEADER_LIMIT, &used, host, host_len, omit_length, false,
                        headers, count, body, &overflow);
  }
  if (ok) {
    size_t len = head ? 0 : (size_t)pino_str_len(&body);
    PinoStrBuf* buf = pino_strbuf_alloc((int64_t)(line_len + used + len));
    memcpy(buf->data, line, line_len);
    memcpy(buf->data + line_len, block, used);
    if (len) memcpy(buf->data + line_len + used, pino_str_data(&body), len);
    *wire = pino_strbuf_seal(buf, buf->cap);
  }
  if (heap != NULL) pino_dealloc(pino_cur_alloc, heap, HEADER_LIMIT);
  return ok;
}

void pino_http_release(PinoHttpMessage* msg) {
  pino_str_release(msg->method);
  pino_str_release(msg->target);
  pino_str_release(msg->body);
  for (int i = 0; i < msg->count; i++) {
    pino_str_release(msg->headers[i].name);
    pino_str_release(msg->headers[i].value);
  }
}

typedef PinoHttpReader HttpReader;

static PinoNetResult refill(HttpReader* in) {
  in->pos = 0;
  return in->read(in->context, in->bytes, sizeof in->bytes, in->deadline, &in->end);
}

static char* ensure_line(char** line, size_t* cap, size_t need) {
  if (need <= *cap) return *line;
  size_t next = *cap ? *cap : 256u;
  while (next < need) {
    if (next > HEADER_LIMIT / 2u) {
      next = HEADER_LIMIT;
      break;
    }
    next *= 2u;
  }
  if (*line == NULL) {
    *line = (char*)PINO_ALLOC(pino_cur_alloc, next, "HTTP line buffer");
  } else {
    *line = (char*)PINO_REALLOC(pino_cur_alloc, *line, *cap, next, "HTTP line buffer");
  }
  *cap = next;
  return *line;
}

static bool start_line(PinoHttpMessage* msg, bool request, const char* p, size_t n, int* rejection) {
  if (!request) {
    if (n < 13 || memcmp(p, "HTTP/1.1 ", 9) || p[9] < '2' || p[9] > '5' ||
        !digit(p[10]) || !digit(p[11]) || p[12] != ' ' || !field_text(p + 13, n - 13)) return false;
    msg->status = (p[9] - '0') * 100 + (p[10] - '0') * 10 + p[11] - '0';
    return true;
  }
  const char* space = memchr(p, ' ', n);
  if (!space || n < 12 || memcmp(p + n - 9, " HTTP/1.1", 9)) return false;
  size_t m = (size_t)(space - p);
  if (m + 10 >= n || !token(p, m) || !target(space + 1, n - m - 10)) return false;
  if (!method_ok(p, m)) {
    *rejection = 501;
    return false;
  }
  msg->method = pino_str_from_bytes(p, (int64_t)m);
  msg->target = pino_str_from_bytes(space + 1, (int64_t)(n - m - 10));
  return true;
}

typedef enum HttpFrame { HTTP_REQUEST, HTTP_RESPONSE, HTTP_HEAD_RESPONSE } HttpFrame;

static bool header(PinoHttpMessage* msg, char* p, size_t n, HttpFrame frame,
                   bool* host, int* length, bool* chunked, bool* conn_close, int* rejection) {
  /* Single pass: locate ':', validate token bytes, and lowercase A-Z in place. */
  size_t k = 0;
  for (; k < n; k++) {
    unsigned char ch = (unsigned char)p[k];
    if (ch == ':') break;
    if (!(k_http_char[ch] & HTTP_CH_TOKEN)) return false;
    if ((unsigned)(ch - 'A') < 26u) p[k] = (char)(ch + 32u);
  }
  if (k == 0 || k == n) return false;
  const char* value = p + k + 1;
  const char* end = p + n;
  while (value < end && *value == ' ') value++;
  while (value < end && end[-1] == ' ') end--;
  size_t v = (size_t)(end - value);
  if (!field_text(value, v)) return false;
  PinoString hname = PINO_STR_EMPTY;
  switch (k) {
    case 4:
      if (!memcmp(p, "host", 4)) {
        if (frame == HTTP_REQUEST && (*host || !authority(value, v))) return false;
        if (frame == HTTP_REQUEST) *host = true;
        hname = PINO_STR_LIT("host");
      }
      break;
    case 6:
      if (!memcmp(p, "accept", 6)) hname = PINO_STR_LIT("accept");
      break;
    case 10:
      if (!memcmp(p, "connection", 10)) {
        if (conn_close && !*conn_close) *conn_close = has_close_token(value, end);
        hname = PINO_STR_LIT("connection");
      } else if (!memcmp(p, "user-agent", 10)) {
        hname = PINO_STR_LIT("user-agent");
      }
      break;
    case 12:
      if (!memcmp(p, "content-type", 12)) hname = PINO_STR_LIT("content-type");
      else if (!memcmp(p, "x-request-id", 12)) hname = PINO_STR_LIT("x-request-id");
      break;
    case 13:
      if (!memcmp(p, "authorization", 13)) hname = PINO_STR_LIT("authorization");
      else if (!memcmp(p, "cache-control", 13)) hname = PINO_STR_LIT("cache-control");
      break;
    case 14:
      if (!memcmp(p, "content-length", 14)) {
        if (*length >= 0 || *chunked || !v) return false;
        uint64_t bytes = 0;
        for (size_t i = 0; i < v; i++) {
          if (!digit(value[i])) return false;
          unsigned d = (unsigned)(value[i] - '0');
          if (bytes > (UINT64_MAX - d) / 10) return false;
          bytes = bytes * 10 + d;
          if (frame != HTTP_HEAD_RESPONSE && bytes > BODY_LIMIT) {
            *rejection = 413;
            return false;
          }
        }
        /* HEAD advertises representation size, not bytes to allocate or read. */
        *length = frame == HTTP_HEAD_RESPONSE ? 0 : (int)bytes;
        hname = PINO_STR_LIT("content-length");
      }
      break;
    case 15:
      if (!memcmp(p, "accept-encoding", 15)) hname = PINO_STR_LIT("accept-encoding");
      break;
    case 17:
      if (!memcmp(p, "transfer-encoding", 17)) {
        if (frame == HTTP_REQUEST) {
          *rejection = 501;
          return false;
        }
        if (*chunked || *length >= 0 || v != 7 || !named_len(value, 7, "chunked")) return false;
        *chunked = true;
      }
      break;
    default:
      break;
  }
  PinoHttpHeader* h = &msg->headers[msg->count++];
  h->name = pino_str_len(&hname) ? hname : pino_str_from_bytes(p, (int64_t)k);
  h->value = pino_str_from_bytes(value, (int64_t)v);
  return true;
}

static bool body_utf8_ok(const char* p, size_t len, bool* ascii) {
  size_t i = 0;
  while (i + 8u <= len) {
    uint64_t w;
    memcpy(&w, p + i, 8u);
    if (w & UINT64_C(0x8080808080808080)) {
      *ascii = false;
      return utf8(p + i, len - i);
    }
    i += 8u;
  }
  for (; i < len; i++) {
    if ((unsigned char)p[i] & 0x80u) {
      *ascii = false;
      return utf8(p + i, len - i);
    }
  }
  *ascii = true;
  return true;
}

static PinoNetResult read_body(HttpReader* in, int length, PinoHttpMessage* msg, PinoNetResult invalid) {
  bool ascii = false;
  if (length > 0) {
    size_t want = (size_t)length;
    size_t avail = in->end - in->pos;
    if (want <= avail) {
      const char* data = (const char*)(in->bytes + in->pos);
      if (!body_utf8_ok(data, want, &ascii)) return invalid;
      if (ascii && want > PINO_STR_INLINE_MAX) {
        PinoStrBuf* b = pino_strbuf_alloc((int64_t)want);
        memcpy(b->data, data, want);
        msg->body = pino_strbuf_seal_ascii(b, (int64_t)want);
      } else {
        msg->body = pino_str_from_bytes(data, (int64_t)want);
      }
      in->pos += want;
      return OK;
    }
    if (want <= PINO_STR_INLINE_MAX) {
      char small[PINO_STR_INLINE_MAX];
      size_t used = 0;
      while (used < want) {
        if (in->pos == in->end) {
          PinoNetResult r = refill(in);
          if (r.err_kind) return r;
          if (!in->end) return invalid;
        }
        size_t n = in->end - in->pos;
        if (n > want - used) n = want - used;
        memcpy(small + used, in->bytes + in->pos, n);
        used += n;
        in->pos += n;
      }
      if (!body_utf8_ok(small, used, &ascii)) return invalid;
      msg->body = pino_str_from_bytes(small, (int64_t)used);
      return OK;
    }
  }
  size_t used = 0, cap = length < 0 ? sizeof in->bytes : (size_t)length;
  if (!cap) return OK;
  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)cap);
  uint64_t high_bits = 0u;
  while (length < 0 || used < cap) {
    if (in->pos == in->end) {
      PinoNetResult r = refill(in);
      if (r.err_kind) {
        pino_str_free_buf(buf);
        return r;
      }
      if (!in->end) break;
    }
    size_t n = in->end - in->pos;
    if (length >= 0 && n > cap - used) n = cap - used;
    if (used + n > BODY_LIMIT) {
      pino_str_free_buf(buf);
      return invalid;
    }
    if (used + n > cap) {
      size_t next = cap * 2;
      if (next > BODY_LIMIT) next = BODY_LIMIT;
      buf = PINO_REALLOC(pino_cur_alloc, buf, sizeof *buf + cap + 1,
                         sizeof *buf + next + 1, "string buffer");
      cap = next;
      buf->cap = (int64_t)cap;
    }
    const uint8_t* src = in->bytes + in->pos;
    if ((high_bits & UINT64_C(0x8080808080808080)) == 0u) {
      uint64_t hb = 0u;
      size_t i = 0u;
      while (i + 8u <= n) {
        uint64_t w;
        memcpy(&w, src + i, 8u);
        hb |= w;
        i += 8u;
      }
      for (; i < n; i++) hb |= (uint64_t)src[i];
      high_bits |= hb;
    }
    memcpy(buf->data + used, src, n);
    used += n;
    in->pos += n;
  }
  bool non_ascii = (high_bits & UINT64_C(0x8080808080808080)) != 0u;
  if ((length >= 0 && used != cap) || (non_ascii && !utf8(buf->data, used))) {
    pino_str_free_buf(buf);
    return invalid;
  }
  msg->body = non_ascii ? pino_strbuf_seal(buf, (int64_t)used) : pino_strbuf_seal_ascii(buf, (int64_t)used);
  return OK;
}

static size_t scan_eol(const uint8_t* start, size_t len, bool* bad_lf) {
  size_t i = 0;
  while (i + 8u <= len) {
    uint64_t w;
    memcpy(&w, start + i, 8u);
    uint64_t mask = (w - UINT64_C(0x0E0E0E0E0E0E0E0E)) & ~w & UINT64_C(0x8080808080808080);
    if (mask != 0u) {
      for (size_t j = i; j < i + 8u; j++) {
        uint8_t c = start[j];
        if (c <= '\r') {
          if (c == '\r') return j;
          if (c == '\n') {
            *bad_lf = true;
            return j;
          }
        }
      }
    }
    i += 8u;
  }
  for (; i < len; i++) {
    uint8_t c = start[i];
    if (c <= '\r') {
      if (c == '\r') return i;
      if (c == '\n') {
        *bad_lf = true;
        return i;
      }
    }
  }
  return len;
}

static PinoNetResult read_chunked_body(HttpReader* in, PinoHttpMessage* msg, PinoNetResult invalid);

static PinoNetResult decode_inner(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg,
                                  int* rejection, bool* conn_close, char** line, size_t* line_cap) {
  bool request = frame == HTTP_REQUEST;
  PinoNetResult invalid = request ? FAIL(INVALID_REQUEST) : FAIL(INVALID_RESPONSE);
  int length = -1;
  bool first = true, host = false, chunked = false, cr = false;
  size_t n = 0, total = 0;
  for (;;) {
    if (in->pos == in->end) {
      PinoNetResult r = refill(in);
      if (r.err_kind) return r;
      if (!in->end) return invalid;
    }
    if (!cr) {
      size_t avail = in->end - in->pos;
      size_t room = first ? (LINE_LIMIT - n) : (HEADER_LIMIT - total);
      size_t scan = avail < room ? avail : room;
      if (scan > 1) {
        uint8_t* start = in->bytes + in->pos;
        bool bad_lf = false;
        size_t pos = scan_eol(start, scan, &bad_lf);
        if (bad_lf) return invalid;
        if (n == 0 && pos + 1 < scan) {
          if (start[pos + 1] != '\n') return invalid;
          in->pos += pos + 2;
          if (!first) total += pos + 2;
          if (first) {
            if (!start_line(msg, request, (const char*)start, pos, rejection)) return invalid;
            first = false;
          } else if (!pos) break;
          else if (msg->count == PINO_HTTP_MAX_HEADERS) {
            *rejection = 431;
            return invalid;
          } else if (!header(msg, (char*)start, pos, frame, &host, &length, &chunked, conn_close, rejection)) {
            return invalid;
          }
          continue;
        }
        if (pos > 0) {
          char* dst = ensure_line(line, line_cap, n + pos);
          memcpy(dst + n, start, pos);
          n += pos;
          in->pos += pos;
          if (!first) total += pos;
        }
        if (pos < scan) {
          in->pos++;
          if (!first) total++;
          cr = true;
        }
        continue;
      }
    }
    char c = (char)in->bytes[in->pos++];
    if (!first && ++total > HEADER_LIMIT) {
      *rejection = 431;
      return invalid;
    }
    if (!cr) {
      if (c == '\r') cr = true;
      else {
        if (c == '\n' || (first && n == LINE_LIMIT)) return invalid;
        char* dst = ensure_line(line, line_cap, n + 1u);
        dst[n++] = c;
      }
      continue;
    }
    if (c != '\n') return invalid;
    if (first) {
      if (!start_line(msg, request, *line, n, rejection)) return invalid;
      first = false;
    } else if (!n) break;
    else if (msg->count == PINO_HTTP_MAX_HEADERS) {
      *rejection = 431;
      return invalid;
    } else if (!header(msg, *line, n, frame, &host, &length, &chunked, conn_close, rejection)) {
      return invalid;
    }
    n = 0;
    cr = false;
  }
  if (request && !host) return invalid;
  if (frame == HTTP_HEAD_RESPONSE || (request && length < 0) || no_body(msg->status)) return OK;
  if (chunked) return read_chunked_body(in, msg, invalid);
  return read_body(in, length, msg, invalid);
}

static PinoNetResult decode(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg,
                            int* rejection, bool* conn_close) {
  char* line = NULL;
  size_t line_cap = 0;
  PinoNetResult r = decode_inner(in, frame, msg, rejection, conn_close, &line, &line_cap);
  if (line != NULL) pino_dealloc(pino_cur_alloc, line, line_cap);
  return r;
}

static PinoNetResult read_frame(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg,
                                int* rejection, bool* conn_close) {
  *rejection = 400;
  if (conn_close) *conn_close = false;
  /* Only headers below count are live. Each successful header parse writes
   * both strings, so leave the 100 inline slots alone between frames. */
  msg->method = PINO_STR_EMPTY;
  msg->target = PINO_STR_EMPTY;
  msg->status = 0;
  msg->count = 0;
  msg->body = PINO_STR_EMPTY;
  PinoNetResult r = decode(in, frame, msg, rejection, conn_close);
  if (r.err_kind) {
    pino_http_release(msg);
    if (pino_str_eq(r.err_msg, PINO_STR_LIT("The connection timed out."))) *rejection = 408;
  }
  return r;
}

static PinoNetResult decode_frame(PinoHttpRead read, void* context, HttpFrame frame,
                                  PinoHttpMessage* msg, int* rejection) {
  HttpReader in = {read, context, pino_net_now_ms() + PINO_NET_TIMEOUT_MS, {0}, 0, 0};
  return read_frame(&in, frame, msg, rejection, NULL);
}

PinoNetResult pino_http_decode(PinoHttpRead read, void* context, bool request,
                               PinoHttpMessage* msg, int* rejection) {
  return decode_frame(read, context, request ? HTTP_REQUEST : HTTP_RESPONSE, msg, rejection);
}
