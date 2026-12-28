/* Panic reporting, math shims, and console/raw stdio routines for pino_io.c. */

/* ------------------------------------------------------------------------- */
/* Panics                                                                     */
/* ------------------------------------------------------------------------- */

static PINO_NORETURN void pino_emit_test_failure(const char* kind, PinoString msg, PinoLoc loc, int exit_code) {
  fflush(stdout);
  fprintf(stderr, "\x1fPINO_TEST_FAIL\t%s\t%s\t%d\n", kind, loc.file != NULL ? loc.file : "<unknown>", (int)loc.line);
  int64_t len = pino_str_len(&msg);
  if (len > 0) {
    fwrite(pino_str_data(&msg), 1, (size_t)len, stderr);
  }
  fprintf(stderr, "\n\x1fPINO_TEST_FAIL_END\n");
  fflush(stderr);
  _exit(exit_code);
}

void pino_panic_at(PinoString msg, PinoLoc loc) {
  if (pino_test_mode) {
    pino_emit_test_failure("panic", msg, loc, 101);
  }
  fflush(stdout);
#ifdef PINO_THREADS
  fprintf(stderr, "thread '%s' panicked at '%.*s'\n", pino_thread_state()->worker ? "worker" : "main",
          (int)pino_str_len(&msg), pino_str_data(&msg));
#else
  fprintf(stderr, "thread 'main' panicked at '%.*s'\n", (int)pino_str_len(&msg), pino_str_data(&msg));
#endif
  fprintf(stderr, "  at %s:%d:%d\n", loc.file != NULL ? loc.file : "<unknown>", (int)loc.line, (int)loc.col);
  int n = 0;
  for (const PinoFrame* f = pino_frame_top; f != NULL; f = f->prev) {
    fprintf(stderr, "  %d: %s\n", n++, f->name != NULL ? f->name : "<unknown>");
  }
  fflush(stderr);
  _exit(101);
}

void pino_assert_fail_at(PinoString msg, PinoLoc loc) {
  if (pino_test_mode) {
    pino_emit_test_failure("assert", msg, loc, 104);
  }
  pino_panic_at(msg, loc);
}

void pino_panic_cstr_at(const char* msg, PinoLoc loc) {
  PinoString s = PINO_STR_STATIC(msg, (int64_t)strlen(msg));
  pino_panic_at(s, loc);
}

static PINO_NORETURN void panic_printf(PinoLoc loc, const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  buf[sizeof buf - 1] = '\0';
  pino_panic_cstr_at(buf, loc);
}

void pino_panic_div_zero(PinoLoc loc) { pino_panic_cstr_at("Cannot divide by zero.", loc); }

void pino_panic_div_overflow(PinoLoc loc) {
  pino_panic_cstr_at("Integer division overflowed: the smallest 64-bit integer cannot be divided by -1.", loc);
}

void pino_panic_vec_index(int64_t index, int64_t len, PinoLoc loc) {
  panic_printf(loc, "Index %lld is out of range for a vector of length %lld.", (long long)index, (long long)len);
}

void pino_panic_map_key(PinoString key_text, PinoLoc loc) {
  panic_printf(loc, "Key %.*s was not found in map.", (int)pino_str_len(&key_text), pino_str_data(&key_text));
}

void pino_panic_aliased_mut(const char* collection, const char* target, PinoLoc loc) {
  if (target != NULL) {
    panic_printf(loc, "Cannot pass the same element of '%s' as two 'mut' arguments to '%s'.", collection, target);
  } else {
    panic_printf(loc, "Cannot pass the same element of '%s' as two 'mut' arguments to this function.", collection);
  }
}

void pino_panic_stale_handle(const char* pool_name, PinoLoc loc) {
  panic_printf(loc, "This handle no longer points to a value in '%s'; it was removed.", pool_name);
}

void pino_warn_stderr(const char* msg) {
  fflush(stdout);
  fprintf(stderr, "[WARNING] %s\n", msg);
  fflush(stderr);
}

double pino_floor_f64(double x) { return floor(x); }
double pino_fmod_f64(double a, double b) { return fmod(a, b); }

/* ------------------------------------------------------------------------- */
/* Console                                                                    */
/* ------------------------------------------------------------------------- */

static size_t strbuf_size(int64_t cap) { return sizeof(PinoStrBuf) + (size_t)cap + 1; }

static PinoString finish_strbuf(PinoStrBuf* b) {
  if (b == NULL) return PINO_STR_EMPTY;
  int64_t len = b->used;
  if (len <= 0) {
    if (pino_rc_dec(&b->hdr)) pino_str_free_buf(b);
    return PINO_STR_EMPTY;
  }
  if ((uint64_t)len <= PINO_STR_INLINE_MAX) {
    PinoString s = pino_str_make_inline(b->data, (size_t)len);
    if (pino_rc_dec(&b->hdr)) pino_str_free_buf(b);
    return s;
  }
  return pino_strbuf_seal(b, len);
}

#ifdef _WIN32
static bool stdin_binary, stdout_binary;
#endif

PinoString pino_read_stdin_bytes(int64_t count) {
  if (count <= 0) return PINO_STR_EMPTY;
#ifdef _WIN32
  if (!stdin_binary) {
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return PINO_STR_EMPTY;
    stdin_binary = true;
  }
#endif
  if ((uint64_t)count <= PINO_STR_INLINE_MAX) {
    char small[PINO_STR_INLINE_CAP];
    size_t len = 0;
    while (len < (size_t)count) {
      size_t n = fread(small + len, 1, (size_t)count - len, stdin);
      if (!n) break;
      len += n;
    }
    return len ? pino_str_make_inline(small, len) : PINO_STR_EMPTY;
  }
  /* Grow only as input arrives, even for an oversized frame cut short by EOF. */
  int64_t cap = count < 4096 ? count : 4096;
  int64_t len = 0;
  int64_t rem = count;
  PinoStrBuf* buf = pino_strbuf_alloc(cap);
  while (rem > 0) {
    if (len == cap) {
      int64_t max_add = rem < (PINO_STR_MAX_BYTES - len) ? rem : (PINO_STR_MAX_BYTES - len);
      if (max_add <= 0) break;
      int64_t grow = cap < 4096 ? 4096 : cap;
      if (grow > max_add) grow = max_add;
      int64_t next_cap = cap + grow;
      buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, buf, strbuf_size(cap), strbuf_size(next_cap), "string buffer");
      cap = next_cap;
      buf->cap = cap;
    }
    int64_t avail = cap - len;
    int64_t want = rem < avail ? rem : avail;
    size_t n = fread(buf->data + len, 1, (size_t)want, stdin);
    if (!n) break;
    len += (int64_t)n;
    rem -= (int64_t)n;
  }
  buf->used = len;
  return finish_strbuf(buf);
}

void pino_write_stdout_raw(PinoString s) {
#ifdef _WIN32
  if (!stdout_binary) {
    fflush(stdout);
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return;
    stdout_binary = true;
  }
#endif
  fwrite(pino_str_data(&s), 1, (size_t)pino_str_len(&s), stdout);
  fflush(stdout);
}

static void print_line(FILE* stream, const PinoString* parts, int64_t n) {
  for (int64_t i = 0; i < n; i++) {
    if (i > 0) {
      fputc(' ', stream);
    }
    int64_t len = pino_str_len(&parts[i]);
    if (len > 0) {
      const char* p = pino_str_data(&parts[i]);
#ifdef _WIN32
      if (stream == stdout && stdout_binary) {
        fwrite(p, 1, (size_t)len, stream);
        continue;
      }
      /* Windows text-mode stdout turns '\n' into "\r\n", so skip any '\r' directly
       * preceding '\n' to prevent "\r\n" inside multiline strings becoming "\r\r\n". */
      int64_t start = 0;
      for (int64_t k = 0; k < len; k++) {
        if (p[k] == '\r' && k + 1 < len && p[k + 1] == '\n') {
          if (k > start) {
            fwrite(p + start, 1, (size_t)(k - start), stream);
          }
          start = k + 1;
        }
      }
      if (len > start) {
        fwrite(p + start, 1, (size_t)(len - start), stream);
      }
#else
      fwrite(p, 1, (size_t)len, stream);
#endif
    }
  }
  fputc('\n', stream);
}

void pino_println_n(const PinoString* parts, int64_t n) {
  print_line(stdout, parts, n);
}

void pino_eprintln(const PinoString* parts, int64_t n) {
  fflush(stdout);
  print_line(stderr, parts, n);
  fflush(stderr);
}

bool pino_readline(PinoString prompt, PinoString* out) {
  int64_t plen = pino_str_len(&prompt);
  if (plen > 0) {
    fwrite(pino_str_data(&prompt), 1, (size_t)plen, stdout);
    fflush(stdout);
  }
  char inline_buf[PINO_STR_INLINE_CAP];
  PinoStrBuf* buf = NULL;
  int64_t cap = 0;
  int64_t len = 0;
  int c;
  while ((c = fgetc(stdin)) != EOF && c != '\n') {
    if (c == '\r') {
      continue;
    }
    if (buf == NULL) {
      if ((uint64_t)len < PINO_STR_INLINE_MAX) {
        inline_buf[len++] = (char)c;
        continue;
      }
      cap = 128;
      buf = pino_strbuf_alloc(cap);
      memcpy(buf->data, inline_buf, (size_t)len);
    } else if (len == cap) {
      if (len >= PINO_STR_MAX_BYTES) {
        if (pino_rc_dec(&buf->hdr)) {
          pino_str_free_buf(buf);
        }
        *out = PINO_STR_LIT("The line is too long.");
        return false;
      }
      int64_t next_cap = cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : cap * 2;
      buf = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, buf, strbuf_size(cap), strbuf_size(next_cap), "string buffer");
      cap = next_cap;
      buf->cap = cap;
    }
    buf->data[len++] = (char)c;
  }
  bool at_end = (c == EOF && len == 0) || ferror(stdin);
  if (at_end) {
    if (buf != NULL) {
      if (pino_rc_dec(&buf->hdr)) {
        pino_str_free_buf(buf);
      }
    }
    *out = PINO_STR_LIT("There is no more input to read.");
    return false;
  }
  if (buf == NULL) {
    *out = len == 0 ? PINO_STR_EMPTY : pino_str_make_inline(inline_buf, (size_t)len);
  } else {
    *out = pino_strbuf_seal(buf, len);
  }
  return true;
}

void pino_clear(void) {
  fflush(stdout);
#ifdef _WIN32
  HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  CONSOLE_SCREEN_BUFFER_INFO info;
  if (h == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(h, &info)) {
    return; /* output is redirected: nothing to clear */
  }
  DWORD cells = (DWORD)info.dwSize.X * (DWORD)info.dwSize.Y;
  DWORD written = 0;
  COORD origin = {0, 0};
  FillConsoleOutputCharacterA(h, ' ', cells, origin, &written);
  FillConsoleOutputAttribute(h, info.wAttributes, cells, origin, &written);
  SetConsoleCursorPosition(h, origin);
#else
  if (isatty(STDOUT_FILENO)) {
    fputs("\033[2J\033[H", stdout);
    fflush(stdout);
  }
#endif
}
