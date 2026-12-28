/* HTTP/1.1 validation, header/body framing, and sequential client/server exchanges. */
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
  unsigned char or_all = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)p[i];
    if (c < 32u || c == 127u) return false;
    or_all |= c;
  }
  return (or_all & 0x80u) == 0u || utf8(p, len);
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool named_len(const char* p, size_t n, const char* lower_lit) {
  for (size_t i = 0; i < n; i++) {
    if (lower(p[i]) != lower_lit[i]) return false;
  }
  return true;
}

#ifdef PINO_THREADS
static bool named(const char* p, size_t n, const char* name) {
  return n == strlen(name) && named_len(p, n, name);
}
#endif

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
static bool append(char* block, size_t* used, const char* bytes, size_t n) {
  if (n > HEADER_LIMIT - *used) return false;
  memcpy(block + *used, bytes, n);
  *used += n;
  return true;
}

static bool format_content_length(char* block, size_t* used, size_t len) {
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
  if (total > HEADER_LIMIT - *used) return false;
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

static bool format_headers(char* block, size_t* size, const char* host, size_t host_len, bool omit_length,
                           bool keep_alive, const PinoHttpHeader* headers, int64_t count, PinoString body) {
  size_t used = 0, len = (size_t)pino_str_len(&body);
  int reserved = 1 + (host != NULL) + !omit_length;
  if (count < 0 || count > PINO_HTTP_MAX_HEADERS - reserved || len > BODY_LIMIT ||
      (omit_length && len) || (!pino_str_is_ascii(&body) && !utf8(pino_str_data(&body), len))) return false;
  if (host && (!append(block, &used, "Host: ", 6) || !append(block, &used, host, host_len) ||
               !append(block, &used, "\r\n", 2))) return false;
  const char* connection = "Connection: close\r\n";
  size_t connection_len = 19;
#ifdef PINO_THREADS
  if (keep_alive) {
    connection = "Connection: keep-alive\r\n";
    connection_len = 24;
  }
#else
  (void)keep_alive;
#endif
  if (!append(block, &used, connection, connection_len)) return false;
  if (!omit_length && !format_content_length(block, &used, len)) return false;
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
    if (n + v + 4 > HEADER_LIMIT - used) return false;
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
  if (!append(block, &used, "\r\n", 2)) return false;
  *size = used;
  return true;
}

static bool encode(const char* line, size_t line_len, const char* host, size_t host_len, bool omit_length, bool head,
                   const PinoHttpHeader* headers, int64_t count, PinoString body, PinoString* wire) {
  char block[HEADER_LIMIT];
  size_t used, len = head ? 0 : (size_t)pino_str_len(&body);
  if (!format_headers(block, &used, host, host_len, omit_length, false, headers, count, body)) return false;
  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)(line_len + used + len));
  memcpy(buf->data, line, line_len);
  memcpy(buf->data + line_len, block, used);
  if (len) memcpy(buf->data + line_len + used, pino_str_data(&body), len);
  *wire = pino_strbuf_seal(buf, buf->cap);
  return true;
}

PinoNetResult pino_http_encode_request(PinoString method, PinoString url, const PinoHttpHeader* headers,
                                       int64_t count, PinoString body, PinoString* address, PinoString* wire) {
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
  char line[LINE_LIMIT + 2];
  size_t path = m + 1, slash = k == n || p[k] == '?', t = slash + n - k;
  if (path + t + 9 > LINE_LIMIT) return FAIL(INVALID_REQUEST);
  memcpy(line, verb, m);
  line[m] = ' ';
  if (slash) line[path] = '/';
  memcpy(line + path + slash, p + k, n - k);
  if (!target(line + path, t)) return FAIL(INVALID_REQUEST);
  memcpy(line + path + t, " HTTP/1.1\r\n", 11);
  if (!encode(line, path + t + 11, host, host_hdr_len, false, false, headers, count, body, wire)) return FAIL(INVALID_REQUEST);
  if (memchr(host, ':', h)) *address = pino_str_from_bytes(host, (int64_t)h);
  else {
    char addr[259];
    size_t plen = is_https ? 4u : 3u;
    memcpy(addr, host, h);
    memcpy(addr + h, is_https ? ":443" : ":80", plen);
    *address = pino_str_from_bytes(addr, (int64_t)(h + plen));
  }
  return OK;
}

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

static bool header(PinoHttpMessage* msg, char* p, size_t n, HttpFrame frame, bool* host, int* length, int* rejection) {
  char* colon = memchr(p, ':', n);
  if (!colon || !token(p, (size_t)(colon - p))) return false;
  size_t k = (size_t)(colon - p);
  for (size_t i = 0; i < k; i++) {
    unsigned char ch = (unsigned char)p[i];
    if ((unsigned)(ch - 'A') < 26u) p[i] = (char)(ch + 32u);
  }
  const char* value = colon + 1;
  const char* end = p + n;
  while (value < end && *value == ' ') value++;
  while (value < end && end[-1] == ' ') end--;
  size_t v = (size_t)(end - value);
  if (!field_text(value, v)) return false;
  switch (k) {
    case 4:
      if (frame == HTTP_REQUEST && !memcmp(p, "host", 4)) {
        if (*host || !authority(value, v)) return false;
        *host = true;
      }
      break;
    case 14:
      if (!memcmp(p, "content-length", 14)) {
        if (*length >= 0 || !v) return false;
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
      }
      break;
    case 17:
      if (!memcmp(p, "transfer-encoding", 17)) {
        *rejection = 501;
        return false;
      }
      break;
    default:
      break;
  }
  PinoHttpHeader* h = &msg->headers[msg->count++];
  h->name = pino_str_from_bytes(p, (int64_t)k);
  h->value = pino_str_from_bytes(value, (int64_t)v);
  return true;
}

static PinoNetResult read_body(HttpReader* in, int length, PinoHttpMessage* msg, PinoNetResult invalid) {
  if (length > 0) {
    size_t want = (size_t)length;
    size_t avail = in->end - in->pos;
    if (want <= avail) {
      const char* data = (const char*)(in->bytes + in->pos);
      if (!utf8(data, want)) return invalid;
      msg->body = pino_str_from_bytes(data, (int64_t)want);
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
      if (!utf8(small, used)) return invalid;
      msg->body = pino_str_from_bytes(small, (int64_t)used);
      return OK;
    }
  }
  size_t used = 0, cap = length < 0 ? sizeof in->bytes : (size_t)length;
  if (!cap) return OK;
  PinoStrBuf* buf = pino_strbuf_alloc((int64_t)cap);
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
    memcpy(buf->data + used, in->bytes + in->pos, n);
    used += n;
    in->pos += n;
  }
  if ((length >= 0 && used != cap) || !utf8(buf->data, used)) {
    pino_str_free_buf(buf);
    return invalid;
  }
  msg->body = pino_strbuf_seal(buf, (int64_t)used);
  return OK;
}

static size_t scan_eol(const uint8_t* start, size_t len, bool* bad_lf) {
  for (size_t i = 0; i < len; i++) {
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

static PinoNetResult decode(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg, int* rejection) {
  bool request = frame == HTTP_REQUEST;
  PinoNetResult invalid = request ? FAIL(INVALID_REQUEST) : FAIL(INVALID_RESPONSE);
  char line[HEADER_LIMIT];
  int length = -1;
  bool first = true, host = false, cr = false;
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
          } else if (!header(msg, (char*)start, pos, frame, &host, &length, rejection)) return invalid;
          continue;
        }
        if (pos > 0) {
          memcpy(line + n, start, pos);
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
        line[n++] = c;
      }
      continue;
    }
    if (c != '\n') return invalid;
    if (first) {
      if (!start_line(msg, request, line, n, rejection)) return invalid;
      first = false;
    } else if (!n) break;
    else if (msg->count == PINO_HTTP_MAX_HEADERS) {
      *rejection = 431;
      return invalid;
    } else if (!header(msg, line, n, frame, &host, &length, rejection)) return invalid;
    n = 0;
    cr = false;
  }
  if (request && !host) return invalid;
  if (frame == HTTP_HEAD_RESPONSE || (request && length < 0) || no_body(msg->status)) return OK;
  return read_body(in, length, msg, invalid);
}

static PinoNetResult read_frame(HttpReader* in, HttpFrame frame, PinoHttpMessage* msg, int* rejection) {
  *rejection = 400;
  memset(msg, 0, sizeof *msg);
  PinoNetResult r = decode(in, frame, msg, rejection);
  if (r.err_kind) {
    pino_http_release(msg);
    if (pino_str_eq(r.err_msg, PINO_STR_LIT("The connection timed out."))) *rejection = 408;
  }
  return r;
}

static PinoNetResult decode_frame(PinoHttpRead read, void* context, HttpFrame frame, PinoHttpMessage* msg, int* rejection) {
  HttpReader in = {read, context, pino_net_now_ms() + PINO_NET_TIMEOUT_MS, {0}, 0, 0};
  return read_frame(&in, frame, msg, rejection);
}

PinoNetResult pino_http_decode(PinoHttpRead read, void* context, bool request, PinoHttpMessage* msg, int* rejection) {
  return decode_frame(read, context, request ? HTTP_REQUEST : HTTP_RESPONSE, msg, rejection);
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
  PinoNetResult r = pino_http_encode_request(method, url, headers, count, body, &addr, &wire);
  if (r.err_kind) return r;
#ifdef PINO_TLS
  if (pino_str_len(&url) >= 8 && named_len(pino_str_data(&url), 8, "https://")) {
    const char* hp = pino_str_data(&addr);
    size_t hn = (size_t)pino_str_len(&addr);
    const char* colon = memchr(hp, ':', hn);
    PinoString sni = pino_str_from_bytes(hp, colon ? (int64_t)(colon - hp) : (int64_t)hn);
    PinoTlsStreamResult tls = pino_tls_connect(addr, sni);
    pino_str_release(sni);
    pino_str_release(addr);
    if (tls.err_kind) { pino_str_release(wire); return (PinoNetResult){tls.err_kind, tls.err_msg}; }
    r = pino_tls_stream_write(tls.value, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
    pino_str_release(wire);
    if (!r.err_kind) {
      int ignored;
      r = decode_frame(tls_receive, tls.value, head_request(method) ? HTTP_HEAD_RESPONSE : HTTP_RESPONSE, response, &ignored);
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
