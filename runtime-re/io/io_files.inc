/* Args, env, exit, streaming PinoFile handles, and whole-file text I/O for pino_io.c. */

/* ------------------------------------------------------------------------- */
/* Files                                                                      */
/* ------------------------------------------------------------------------- */

static int program_argc;
static char** program_argv;

void pino_set_args(int argc, char** argv) {
  program_argc = argc;
  program_argv = argv;
}

PinoVec_string* pino_args(void) {
  if (program_argc <= 1) return &pino_vec_string_empty;
  PinoVec_string* args = pino_vec_string_new(program_argc - 1);
  for (int i = 1; i < program_argc; i++) {
    const char* arg = program_argv[i];
    pino_vec_string_push(&args, pino_str_from_bytes(arg, (int64_t)strlen(arg)));
  }
  return args;
}

static bool contains_nul(PinoString s) {
  return memchr(pino_str_data(&s), '\0', (size_t)pino_str_len(&s)) != NULL;
}

bool pino_env(PinoString key, PinoString* out) {
  if (contains_nul(key)) return false;
  PinoString name = pino_str_to_cstring(key);
  const char* value = getenv(pino_str_data(&name));
  if (value != NULL) *out = pino_str_from_bytes(value, (int64_t)strlen(value));
  pino_str_release(name);
  return value != NULL;
}

void pino_exit(int64_t code) {
  fflush(stdout);
  fflush(stderr);
  /* Immediate exit leaves frames live, so skip atexit leak checks. */
  _exit((int)code);
}

int32_t pino_errno_to_ioerror_tag(int err) {
  switch (err) {
    case ENOENT:
      return PINO_IOERR_NOT_FOUND;
    case EACCES:
    case EPERM:
      return PINO_IOERR_PERMISSION_DENIED;
    case EEXIST:
      return PINO_IOERR_ALREADY_EXISTS;
    default:
      return PINO_IOERR_GREMLIN;
  }
}

/* Failure result. As in the legacy runtime, NotFound / PermissionDenied / AlreadyExists carry
 * the path and Gremlin carries the system error text. */
static PinoFileResult file_failure(int err, PinoString path) {
  PinoFileResult r;
  r.ok = false;
  r.err_tag = pino_errno_to_ioerror_tag(err);
  if (r.err_tag == PINO_IOERR_GREMLIN) {
    const char* text = strerror(err);
    r.value = pino_str_from_bytes(text, (int64_t)strlen(text));
  } else {
    r.value = pino_str_retain(path);
  }
  return r;
}

#define PINO_FILE_BUF_SIZE 4096u

/* Streaming binary files. All aliases share one cursor and close state. */
struct PinoFile {
  PinoRcHeader hdr;
  FILE* stream;
  char* rbuf;
  size_t rbuf_pos;
  size_t rbuf_len;
  bool readable, writable;
  enum { FILE_IDLE, FILE_READING, FILE_WRITING } last;
};

static size_t file_alloc_size(bool readable) {
  return sizeof(PinoFile) + (readable ? PINO_FILE_BUF_SIZE : 0u);
}

PinoFileHandleResult pino_file_open(PinoString path, PinoString mode) {
  PinoFileHandleResult result = {0};
  const char* flags = NULL;
  if (pino_str_eq(mode, PINO_STR_LIT("r"))) flags = "rb";
  else if (pino_str_eq(mode, PINO_STR_LIT("w"))) flags = "wb";
  else if (pino_str_eq(mode, PINO_STR_LIT("a"))) flags = "ab";
  else if (pino_str_eq(mode, PINO_STR_LIT("rw"))) flags = "r+b";
  if (flags == NULL || contains_nul(path)) {
    result.err_tag = PINO_IOERR_GREMLIN;
    result.err_msg = flags == NULL ? PINO_STR_LIT("Invalid file mode.") : PINO_STR_LIT("Invalid file path.");
    return result;
  }
  PinoString name = pino_str_to_cstring(path);
  FILE* stream = fopen(pino_str_data(&name), flags);
  int err = errno;
  pino_str_release(name);
  if (stream == NULL) {
    PinoFileResult failure = file_failure(err, path);
    result.err_tag = failure.err_tag;
    result.err_msg = failure.value;
    return result;
  }
  bool readable = flags[0] == 'r';
  bool writable = flags[0] != 'r' || flags[1] == '+';
  PinoFile* f = PINO_RC_ALLOC(pino_cur_alloc, file_alloc_size(readable), 0, 0, "file");
  f->stream = stream;
  f->rbuf = readable ? (char*)(f + 1) : NULL;
  f->rbuf_pos = 0;
  f->rbuf_len = 0;
  f->readable = readable;
  f->writable = writable;
  f->last = FILE_IDLE;
  result.ok = true;
  result.value = f;
  return result;
}

PinoFile* pino_file_retain(PinoFile* f) {
  pino_rc_inc(&f->hdr);
  return f;
}

void pino_file_close(PinoFile* f) {
  if (f->stream != NULL) {
    fclose(f->stream);
    f->stream = NULL;
  }
  f->rbuf_pos = 0;
  f->rbuf_len = 0;
}

void pino_file_release(PinoFile* f) {
  if (f != NULL && pino_rc_dec(&f->hdr)) {
    pino_file_close(f);
    pino_dealloc(pino_cur_alloc, f, file_alloc_size(f->readable));
  }
}

/* C update streams require a flush or reposition between directions.
 * Never fflush an input stream or discard unread bytes on ordinary reads. */
static const char* file_begin_read(PinoFile* f) {
  if (!f->stream) return "This file is closed.";
  if (!f->readable) return "This file is not open for reading.";
  if (f->last == FILE_WRITING && fflush(f->stream) != 0) return "Could not flush the file.";
  f->last = FILE_READING;
  return NULL;
}

PinoBytesResult pino_file_read(PinoFile* f, int64_t max_bytes) {
  PinoBytesResult result = {0};
  const char* error = NULL;
  if (!f->stream) error = "This file is closed.";
  else if (max_bytes < 1 || max_bytes > 1048576) error = "Read between 1 and 1048576 bytes.";
  else error = file_begin_read(f);
  if (error == NULL) {
    size_t cap = (size_t)max_bytes;
    uint8_t* data = PINO_ALLOC(pino_cur_alloc, cap, "file bytes");
    size_t n = 0;
    size_t avail = f->rbuf_len - f->rbuf_pos;
    if (avail > 0) {
      size_t take = avail < cap ? avail : cap;
      memcpy(data, f->rbuf + f->rbuf_pos, take);
      f->rbuf_pos += take;
      if (f->rbuf_pos == f->rbuf_len) {
        f->rbuf_pos = 0;
        f->rbuf_len = 0;
      }
      n = take;
    }
    bool read_err = false;
    if (n < cap) {
      n += fread(data + n, 1, cap - n, f->stream);
      read_err = ferror(f->stream) != 0;
    }
    if (n == 0 || read_err) {
      pino_dealloc(pino_cur_alloc, data, cap);
      if (read_err) error = "Could not read the file.";
    } else {
      result.data = n == cap ? data : PINO_REALLOC(pino_cur_alloc, data, cap, n, "file bytes");
      result.len = (int64_t)n;
    }
  }
  result.ok = error == NULL;
  if (error != NULL) {
    result.err_tag = PINO_IOERR_GREMLIN;
    result.err_msg = PINO_STR_STATIC(error, strlen(error));
  }
  return result;
}

typedef struct PinoLineAccum {
  char inline_buf[PINO_STR_INLINE_CAP];
  PinoStrBuf* heap;
  int64_t len;
} PinoLineAccum;

static bool line_accum_append(PinoLineAccum* acc, const char* data, size_t n) {
  if (n == 0) return true;
  if (acc->len > PINO_STR_MAX_BYTES - (int64_t)n) return false;
  int64_t needed = acc->len + (int64_t)n;
  if (acc->heap == NULL) {
    if ((uint64_t)needed <= PINO_STR_INLINE_MAX) {
      memcpy(acc->inline_buf + acc->len, data, n);
      acc->len = needed;
      return true;
    }
    int64_t cap = needed < 64 ? 64 : needed;
    PinoStrBuf* b = pino_strbuf_alloc(cap);
    if (acc->len > 0) {
      memcpy(b->data, acc->inline_buf, (size_t)acc->len);
    }
    memcpy(b->data + acc->len, data, n);
    acc->heap = b;
    acc->len = needed;
    return true;
  }
  if (needed > acc->heap->cap) {
    int64_t old_cap = acc->heap->cap;
    int64_t new_cap = old_cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : old_cap * 2;
    while (new_cap < needed) {
      new_cap = new_cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : new_cap * 2;
    }
    acc->heap = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, acc->heap, strbuf_size(old_cap),
                                          strbuf_size(new_cap), "string buffer");
    acc->heap->cap = new_cap;
  }
  memcpy(acc->heap->data + acc->len, data, n);
  acc->len = needed;
  return true;
}

static PinoString line_accum_finish(PinoLineAccum* acc) {
  if (acc->heap == NULL) {
    return acc->len == 0 ? PINO_STR_EMPTY : pino_str_make_inline(acc->inline_buf, (size_t)acc->len);
  }
  return pino_strbuf_seal(acc->heap, acc->len);
}

static void line_accum_free(PinoLineAccum* acc) {
  if (acc->heap != NULL) {
    if (pino_rc_dec(&acc->heap->hdr)) {
      pino_str_free_buf(acc->heap);
    }
    acc->heap = NULL;
  }
  acc->len = 0;
}

PinoFileLineResult pino_file_read_line(PinoFile* f) {
  PinoFileLineResult result = {0};
  const char* error = file_begin_read(f);
  if (error == NULL) {
    PinoLineAccum acc;
    acc.heap = NULL;
    acc.len = 0;
    bool pending_cr = false;
    for (;;) {
      if (f->rbuf_pos == f->rbuf_len) {
        f->rbuf_pos = 0;
        f->rbuf_len = fread(f->rbuf, 1, PINO_FILE_BUF_SIZE, f->stream);
        if (f->rbuf_len == 0) {
          if (ferror(f->stream)) {
            error = "Could not read the file.";
            break;
          }
          if (pending_cr && !line_accum_append(&acc, "\r", 1)) {
            error = "The line is too long.";
            break;
          }
          result.ok = true;
          result.has_line = acc.len > 0;
          result.value = line_accum_finish(&acc);
          return result;
        }
      }
      const char* p = f->rbuf + f->rbuf_pos;
      size_t avail = f->rbuf_len - f->rbuf_pos;
      const char* nl = (const char*)memchr(p, '\n', avail);
      if (nl != NULL) {
        size_t chunk_len = (size_t)(nl - p);
        f->rbuf_pos += chunk_len + 1u;
        if (f->rbuf_pos == f->rbuf_len) {
          f->rbuf_pos = 0;
          f->rbuf_len = 0;
        }
        if (chunk_len > 0) {
          if (pending_cr && !line_accum_append(&acc, "\r", 1)) {
            error = "The line is too long.";
            break;
          }
          if (p[chunk_len - 1] == '\r') chunk_len--;
          if (acc.len == 0) {
            result.ok = true;
            result.has_line = true;
            result.value = chunk_len == 0 ? PINO_STR_EMPTY : pino_str_from_bytes(p, (int64_t)chunk_len);
            return result;
          }
          if (!line_accum_append(&acc, p, chunk_len)) {
            error = "The line is too long.";
            break;
          }
        }
        result.ok = true;
        result.has_line = true;
        result.value = line_accum_finish(&acc);
        return result;
      }
      f->rbuf_pos = 0;
      f->rbuf_len = 0;
      if (pending_cr) {
        if (!line_accum_append(&acc, "\r", 1)) {
          error = "The line is too long.";
          break;
        }
        pending_cr = false;
      }
      size_t chunk_len = avail;
      if (p[chunk_len - 1] == '\r') {
        pending_cr = true;
        chunk_len--;
      }
      if (!line_accum_append(&acc, p, chunk_len)) {
        error = "The line is too long.";
        break;
      }
    }
    line_accum_free(&acc);
  }
  result.has_line = false;
  result.err_tag = PINO_IOERR_GREMLIN;
  result.value = PINO_STR_STATIC(error, strlen(error));
  return result;
}

static PinoFileResult file_status(const char* error) {
  PinoFileResult result = {0};
  result.ok = error == NULL;
  if (error != NULL) {
    result.err_tag = PINO_IOERR_GREMLIN;
    result.value = PINO_STR_STATIC(error, strlen(error));
  }
  return result;
}

static const char* file_reconcile_read(PinoFile* f, bool always_seek) {
  size_t unread = f->rbuf_len - f->rbuf_pos;
  if (unread > 0) {
    if (fseek(f->stream, -(long)unread, SEEK_CUR) != 0) return "Could not position the file.";
    f->rbuf_pos = 0;
    f->rbuf_len = 0;
    return NULL;
  }
  if (always_seek && fseek(f->stream, 0, SEEK_CUR) != 0) return "Could not position the file.";
  return NULL;
}

PinoFileResult pino_file_write(PinoFile* f, const uint8_t* data, int64_t len) {
  if (!f->stream) return file_status("This file is closed.");
  if (!f->writable) return file_status("This file is not open for writing.");
  if (len < 0 || (uint64_t)len > SIZE_MAX || (len && !data)) return file_status("Invalid file data.");
  if (len == 0) return file_status(NULL);
  if (f->last == FILE_READING) {
    const char* err = file_reconcile_read(f, true);
    if (err != NULL) return file_status(err);
  }
  f->last = FILE_WRITING;
  if (fwrite(data, 1, (size_t)len, f->stream) != (size_t)len) return file_status("Could not write the file.");
  return file_status(NULL);
}

PinoFileResult pino_file_write_str(PinoFile* f, PinoString s) {
  return pino_file_write(f, (const uint8_t*)pino_str_data(&s), pino_str_len(&s));
}

PinoFileResult pino_file_flush(PinoFile* f) {
  if (!f->stream) return file_status("This file is closed.");
  if (f->last == FILE_WRITING && fflush(f->stream) != 0) return file_status("Could not flush the file.");
  if (f->last == FILE_READING && f->writable) {
    const char* err = file_reconcile_read(f, false);
    if (err != NULL) return file_status(err);
  }
  return file_status(NULL);
}

PinoFileResult pino_read_file(PinoString path) {
  if (contains_nul(path)) return file_failure(EINVAL, path);
  PinoString cpath = pino_str_to_cstring(path);
  FILE* f = fopen(pino_str_data(&cpath), "rb");
  if (f == NULL) {
    int err = errno;
    pino_str_release(cpath);
    return file_failure(err, path);
  }
  pino_str_release(cpath);

  /* Avoid an upfront 4 KiB heap alloc for empty and <= 22-byte files. */
  char probe[PINO_STR_INLINE_MAX + 1u];
  size_t probe_len = fread(probe, 1, sizeof probe, f);
  if (ferror(f) != 0) {
    int err = errno;
    fclose(f);
    return file_failure(err != 0 ? err : EIO, path);
  }
  if (probe_len <= PINO_STR_INLINE_MAX) {
    fclose(f);
    PinoFileResult r;
    r.ok = true;
    r.err_tag = 0;
    r.value = probe_len == 0 ? PINO_STR_EMPTY : pino_str_make_inline(probe, probe_len);
    return r;
  }

  /* Size is only a hint. Keep the buffered cursor intact for pipes,
   * changing files and virtual files that report a size of zero. */
  int64_t cap = 4096;
#ifdef _WIN32
  struct _stat64 st;
  bool regular = _fstat64(_fileno(f), &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFREG;
#else
  struct stat st;
  bool regular = fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode);
#endif
  if (regular && st.st_size >= (int64_t)probe_len && st.st_size <= PINO_STR_MAX_BYTES) {
    cap = (int64_t)st.st_size;
  }

  int64_t len = (int64_t)probe_len;
  PinoStrBuf* b = pino_strbuf_alloc(cap);
  memcpy(b->data, probe, probe_len);
  for (;;) {
    if (len == cap) {
      char extra;
      size_t more = fread(&extra, 1, 1, f);
      if (more == 0) {
        break;
      }
      int64_t next_cap = cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : cap * 2;
      if (next_cap <= cap) {
        if (pino_rc_dec(&b->hdr)) pino_str_free_buf(b);
        fclose(f);
        return file_failure(EIO, path);
      }
      b = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, b, strbuf_size(cap), strbuf_size(next_cap), "string buffer");
      cap = next_cap;
      b->cap = cap;
      b->data[len++] = extra;
      continue;
    }
    size_t got = fread(b->data + len, 1, (size_t)(cap - len), f);
    if (got == 0) {
      break;
    }
    len += (int64_t)got;
  }
  bool failed = ferror(f) != 0;
  int err = errno;
  fclose(f);
  if (failed) {
    if (pino_rc_dec(&b->hdr)) pino_str_free_buf(b);
    return file_failure(err != 0 ? err : EIO, path);
  }
  PinoFileResult r;
  r.ok = true;
  r.err_tag = 0;
  r.value = pino_strbuf_seal(b, len);
  return r;
}

static PinoFileResult write_text(PinoString path, PinoString content, const char* mode) {
  if (contains_nul(path)) return file_failure(EINVAL, path);
  PinoString cpath = pino_str_to_cstring(path);
  FILE* f = fopen(pino_str_data(&cpath), mode);
  if (f == NULL) {
    int err = errno;
    pino_str_release(cpath);
    return file_failure(err, path);
  }
  pino_str_release(cpath);
  bool failed = false;
  int64_t clen = pino_str_len(&content);
  if (clen > 0 && fwrite(pino_str_data(&content), 1, (size_t)clen, f) != (size_t)clen) {
    failed = true;
  }
  if (fclose(f) != 0) {
    failed = true;
  }
  if (failed) {
    return file_failure(errno != 0 ? errno : EIO, path);
  }
  PinoFileResult r;
  r.ok = true;
  r.err_tag = 0;
  r.value = pino_str_retain(path);
  return r;
}

PinoFileResult pino_write_file(PinoString path, PinoString content) {
  return write_text(path, content, "wb");
}

PinoFileResult pino_append_file(PinoString path, PinoString content) {
  return write_text(path, content, "ab");
}
