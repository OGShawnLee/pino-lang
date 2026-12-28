/*
 * pino_io.c - panics, console and file I/O, time, random numbers, regex wrappers
 * (design 056 sections 5.9, 5.10, 7.2).
 */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "pino_rt.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#ifndef CP_UTF8
/* Bundled TCC imports these kernel32 functions but omits winnls.h. */
#define CP_UTF8 65001
WINBASEAPI int WINAPI MultiByteToWideChar(UINT, DWORD, LPCSTR, int, LPWSTR, int);
WINBASEAPI int WINAPI WideCharToMultiByte(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
#endif
#else
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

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

#ifdef _WIN32
static int windows_file_error(DWORD code) {
  switch (code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: return ENOENT;
    case ERROR_ACCESS_DENIED: return EACCES;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS: return EEXIST;
    default: return EIO;
  }
}
#endif

PinoString pino_executable_path(void) {
#ifdef _WIN32
  wchar_t stack_buf[512];
  wchar_t* buf = stack_buf;
  size_t cap = sizeof(stack_buf) / sizeof(stack_buf[0]);
  DWORD len = 0;
  for (;;) {
    len = GetModuleFileNameW(NULL, buf, (DWORD)cap);
    if (len == 0) {
      if (buf != stack_buf) {
        pino_dealloc(pino_cur_alloc, buf, cap * sizeof(wchar_t));
      }
      return PINO_STR_EMPTY;
    }
    if ((size_t)len < cap) {
      break;
    }
    if (cap >= (1u << 20)) {
      if (buf != stack_buf) {
        pino_dealloc(pino_cur_alloc, buf, cap * sizeof(wchar_t));
      }
      return PINO_STR_EMPTY;
    }
    size_t next_cap = cap * 2u;
    wchar_t* next_buf = (wchar_t*)PINO_ALLOC(pino_cur_alloc, next_cap * sizeof(wchar_t), "executable path wide");
    if (buf != stack_buf) {
      pino_dealloc(pino_cur_alloc, buf, cap * sizeof(wchar_t));
    }
    buf = next_buf;
    cap = next_cap;
  }
  int utf8_len = WideCharToMultiByte(CP_UTF8, 0, buf, (int)len, NULL, 0, NULL, NULL);
  PinoString result = PINO_STR_EMPTY;
  if (utf8_len > 0) {
    if ((uint64_t)utf8_len <= PINO_STR_INLINE_MAX) {
      char inl[PINO_STR_INLINE_CAP];
      int wrote = WideCharToMultiByte(CP_UTF8, 0, buf, (int)len, inl, utf8_len, NULL, NULL);
      if (wrote == utf8_len) {
        result = pino_str_make_inline(inl, (size_t)wrote);
      }
    } else {
      PinoStrBuf* sb = pino_strbuf_alloc((int64_t)utf8_len);
      int wrote = WideCharToMultiByte(CP_UTF8, 0, buf, (int)len, sb->data, utf8_len, NULL, NULL);
      if (wrote == utf8_len) {
        result = pino_strbuf_seal(sb, (int64_t)wrote);
      } else {
        pino_str_release(pino_strbuf_seal_ascii(sb, 0));
      }
    }
  }
  if (buf != stack_buf) {
    pino_dealloc(pino_cur_alloc, buf, cap * sizeof(wchar_t));
  }
  return result;
#elif defined(__linux__)
  char stack_buf[512];
  char* buf = stack_buf;
  size_t cap = sizeof(stack_buf);
  for (;;) {
    ssize_t n = readlink("/proc/self/exe", buf, cap);
    if (n < 0) {
      if (buf != stack_buf) {
        pino_dealloc(pino_cur_alloc, buf, cap);
      }
      return PINO_STR_EMPTY;
    }
    if ((size_t)n < cap) {
      PinoString result = pino_str_from_bytes(buf, (int64_t)n);
      if (buf != stack_buf) {
        pino_dealloc(pino_cur_alloc, buf, cap);
      }
      return result;
    }
    if (cap >= (1u << 20)) {
      if (buf != stack_buf) {
        pino_dealloc(pino_cur_alloc, buf, cap);
      }
      return PINO_STR_EMPTY;
    }
    size_t next_cap = cap * 2u;
    char* next_buf = (char*)PINO_ALLOC(pino_cur_alloc, next_cap, "executable path");
    if (buf != stack_buf) {
      pino_dealloc(pino_cur_alloc, buf, cap);
    }
    buf = next_buf;
    cap = next_cap;
  }
#elif defined(__APPLE__)
  char stack_buf[512];
  uint32_t sz = (uint32_t)sizeof(stack_buf);
  if (_NSGetExecutablePath(stack_buf, &sz) == 0) {
    return pino_str_from_bytes(stack_buf, (int64_t)strlen(stack_buf));
  }
  if (sz == 0) {
    return PINO_STR_EMPTY;
  }
  char* heap_buf = (char*)PINO_ALLOC(pino_cur_alloc, (size_t)sz, "executable path");
  PinoString result = PINO_STR_EMPTY;
  if (_NSGetExecutablePath(heap_buf, &sz) == 0) {
    result = pino_str_from_bytes(heap_buf, (int64_t)strlen(heap_buf));
  }
  pino_dealloc(pino_cur_alloc, heap_buf, (size_t)sz);
  return result;
#else
  return PINO_STR_EMPTY;
#endif
}

PinoFileResult pino_cwd(void) {
  char stack_buf[512];
  char* buf = stack_buf;
  size_t cap = sizeof(stack_buf);
  for (;;) {
#ifdef _WIN32
    DWORD len = GetCurrentDirectoryA((DWORD)cap, buf);
    int err = len == 0 ? windows_file_error(GetLastError()) : len >= cap ? ERANGE : 0;
    size_t out_len = (size_t)len;
#else
    int err = getcwd(buf, cap) == NULL ? errno : 0;
    size_t out_len = err == 0 ? strlen(buf) : 0;
#endif
    if (err == 0) {
      PinoFileResult result = {true, 0, pino_str_from_bytes(buf, (int64_t)out_len)};
      if (buf != stack_buf) pino_dealloc(pino_cur_alloc, buf, cap);
      return result;
    }
    if (buf != stack_buf) pino_dealloc(pino_cur_alloc, buf, cap);
    if (err != ERANGE) return file_failure(err, PINO_STR_LIT("."));
    if (cap > SIZE_MAX / 2u) return file_failure(ENAMETOOLONG, PINO_STR_LIT("."));
    cap *= 2u;
    buf = (char*)PINO_ALLOC(pino_cur_alloc, cap, "working directory");
  }
}

PinoString pino_temp_dir(void) {
#ifdef _WIN32
  char buf[32768];
  DWORD count = GetTempPathA((DWORD)sizeof buf, buf);
  const char* path = count && count < sizeof buf ? buf : getenv("TEMP");
  if (!path || !*path) path = getenv("TMP");
#else
  const char* path = getenv("TMPDIR");
#endif
  if (!path || !*path) path = "/tmp";
  size_t len = strlen(path);
#ifdef _WIN32
  size_t root = len >= 3 && path[1] == ':' ? 3 : 1;
  while (len > root && (path[len - 1] == '/' || path[len - 1] == '\\')) len--;
#else
  while (len > 1 && path[len - 1] == '/') len--;
#endif
  return pino_str_from_bytes(path, (int64_t)len);
}

typedef struct PinoProcBuf {
  PinoStrBuf* heap;
  size_t inline_len;
  char inline_data[PINO_STR_INLINE_CAP];
} PinoProcBuf;

static bool append_output(PinoProcBuf* pb, const char* data, size_t n) {
  if (n == 0) return true;
  if (pb->heap == NULL) {
    if (n <= PINO_STR_INLINE_MAX - pb->inline_len) {
      memcpy(pb->inline_data + pb->inline_len, data, n);
      pb->inline_len += n;
      return true;
    }
    if ((int64_t)n > PINO_STR_MAX_BYTES - (int64_t)pb->inline_len) return false;
    int64_t needed = (int64_t)pb->inline_len + (int64_t)n;
    int64_t cap = needed < 4096 ? 4096 : needed;
    PinoStrBuf* b = pino_strbuf_alloc(cap);
    if (pb->inline_len > 0) {
      memcpy(b->data, pb->inline_data, pb->inline_len);
    }
    memcpy(b->data + pb->inline_len, data, n);
    b->used = needed;
    b->data[needed] = '\0';
    pb->heap = b;
    pb->inline_len = 0;
    return true;
  }
  PinoStrBuf* b = pb->heap;
  int64_t used = b->used;
  if ((int64_t)n > PINO_STR_MAX_BYTES - used) return false;
  int64_t needed = used + (int64_t)n;
  if (needed > b->cap) {
    int64_t old_cap = b->cap;
    int64_t new_cap = old_cap < 4096 ? 4096 : (old_cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : old_cap * 2);
    while (new_cap < needed) {
      new_cap = new_cap > PINO_STR_MAX_BYTES / 2 ? PINO_STR_MAX_BYTES : new_cap * 2;
    }
    b = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, b, strbuf_size(old_cap), strbuf_size(new_cap), "string buffer");
    b->cap = new_cap;
    pb->heap = b;
  }
  memcpy(b->data + used, data, n);
  b->used = needed;
  b->data[needed] = '\0';
  return true;
}

static void drop_output_buf(PinoProcBuf* pb) {
  if (pb->heap != NULL && pino_rc_dec(&pb->heap->hdr)) pino_str_free_buf(pb->heap);
  pb->heap = NULL;
  pb->inline_len = 0;
}

static PinoString finish_proc_buf(PinoProcBuf* pb) {
  if (pb->heap != NULL) {
    PinoStrBuf* b = pb->heap;
    pb->heap = NULL;
    pb->inline_len = 0;
    return finish_strbuf(b);
  }
  if (pb->inline_len == 0) return PINO_STR_EMPTY;
  PinoString s = pino_str_make_inline(pb->inline_data, pb->inline_len);
  pb->inline_len = 0;
  return s;
}

#ifdef _WIN32
/* Always quote, including empty arguments. Double backslashes before the
 * closing quote and double them plus one before a literal quote. */
static char* quote_argument(char* dst, PinoString arg) {
  const char* s = pino_str_data(&arg);
  int64_t n = pino_str_len(&arg);
  *dst++ = '"';
  for (int64_t i = 0; i < n;) {
    int64_t start = i;
    while (i < n && s[i] == '\\') i++;
    int64_t slashes = i - start;
    if (i == n || s[i] == '"') slashes *= 2;
    while (slashes-- > 0) *dst++ = '\\';
    if (i < n) {
      if (s[i] == '"') *dst++ = '\\';
      *dst++ = s[i++];
    }
  }
  *dst++ = '"';
  return dst;
}

static int run_process(PinoString cmd, const PinoVec_string* args, PinoProcessResult* out) {
  if (memchr(pino_str_data(&cmd), '"', (size_t)pino_str_len(&cmd))) return EINVAL;
  size_t cap = 2 * (size_t)pino_str_len(&cmd) + 3;
  for (int64_t i = 0; i < args->len; i++) cap += 2 * (size_t)pino_str_len(&args->data[i]) + 3;
  char* line = (char*)PINO_ALLOC(pino_cur_alloc, cap, "process command line");
  char* end = quote_argument(line, cmd);
  for (int64_t i = 0; i < args->len; i++) {
    *end++ = ' ';
    end = quote_argument(end, args->data[i]);
  }
  *end = '\0';

  SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
  STARTUPINFOA si = {0};
  PROCESS_INFORMATION pi = {0};
  HANDLE reads[2] = {NULL, NULL}, writes[2] = {NULL, NULL};
  PinoProcBuf bufs[2] = {{NULL, 0, {0}}, {NULL, 0, {0}}};
  HANDLE input = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  int err = EIO;
  if (input == INVALID_HANDLE_VALUE) goto cleanup;
  for (int i = 0; i < 2; i++) {
    if (!CreatePipe(&reads[i], &writes[i], &sa, 0)
        || !SetHandleInformation(reads[i], HANDLE_FLAG_INHERIT, 0)) goto cleanup;
  }
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = input;
  si.hStdOutput = writes[0];
  si.hStdError = writes[1];
  /* The ANSI API is lossless for ASCII only. Pass UTF-8 command lines
   * through the wide entry point to preserve non-ASCII characters. */
  bool ascii = true;
  for (char* p = line; p < end; p++) {
    if ((unsigned char)*p >= 128) { ascii = false; break; }
  }
  if (ascii) {
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
      err = windows_file_error(GetLastError());
      goto cleanup;
    }
  } else {
    int count = MultiByteToWideChar(CP_UTF8, 0, line, -1, NULL, 0);
    if (!count) goto cleanup;
    size_t bytes = (size_t)count * sizeof(WCHAR);
    WCHAR* wide = (WCHAR*)PINO_ALLOC(pino_cur_alloc, bytes, "wide command line");
    STARTUPINFOW info = {0};
    info.cb = sizeof info;
    info.dwFlags = si.dwFlags;
    info.hStdInput = input;
    info.hStdOutput = writes[0];
    info.hStdError = writes[1];
    BOOL started = MultiByteToWideChar(CP_UTF8, 0, line, -1, wide, count)
        && CreateProcessW(NULL, wide, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &info, &pi);
    if (!started) err = windows_file_error(GetLastError());
    pino_dealloc(pino_cur_alloc, wide, bytes);
    if (!started) goto cleanup;
  }
  CloseHandle(pi.hThread);
  for (int i = 0; i < 2; i++) {
    CloseHandle(writes[i]);
    writes[i] = NULL;
  }

  /* Service one chunk from each stream per turn. Never wait for the child
   * while it may be blocked on a full pipe. Drain after exit as well. */
  err = 0;
  bool exited = false;
  for (;;) {
    bool progress = false;
    for (int i = 0; i < 2; i++) {
      DWORD available = 0, got = 0;
      char buf[8192];
      if (!reads[i]) continue;
      if (!PeekNamedPipe(reads[i], NULL, 0, NULL, &available, NULL)) {
        if (GetLastError() != ERROR_BROKEN_PIPE) err = EIO;
        CloseHandle(reads[i]);
        reads[i] = NULL;
      } else if (available) {
        DWORD size = available < sizeof buf ? available : (DWORD)sizeof buf;
        if (!ReadFile(reads[i], buf, size, &got, NULL)) {
          err = EIO;
          CloseHandle(reads[i]);
          reads[i] = NULL;
        } else if (!append_output(&bufs[i], buf, got)) {
          err = EIO;
          CloseHandle(reads[i]);
          reads[i] = NULL;
        } else {
          progress = true;
        }
      }
    }
    if (progress) continue;
    if (exited) break;
    DWORD status = WaitForSingleObject(pi.hProcess, 1);
    if (status == WAIT_FAILED) { err = EIO; break; }
    exited = status == WAIT_OBJECT_0;
  }
  DWORD code = 0;
  if (!GetExitCodeProcess(pi.hProcess, &code)) err = EIO;
  out->exit_code = (int32_t)code;
  CloseHandle(pi.hProcess);

cleanup:
  if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
  for (int i = 0; i < 2; i++) {
    if (reads[i]) CloseHandle(reads[i]);
    if (writes[i]) CloseHandle(writes[i]);
  }
  if (err) {
    drop_output_buf(&bufs[0]);
    drop_output_buf(&bufs[1]);
  } else {
    out->out_text = finish_proc_buf(&bufs[0]);
    out->err_text = finish_proc_buf(&bufs[1]);
  }
  pino_dealloc(pino_cur_alloc, line, cap);
  return err;
}
#else
static void close_fd(int* fd) {
  if (*fd >= 0) close(*fd);
  *fd = -1;
}

/* Keep pipe descriptors clear of 0..2 even when the host closed stdin. */
static int process_pipe(int fds[2]) {
  if (pipe(fds) < 0) return errno;
  for (int i = 0; i < 2; i++) {
    if (fds[i] <= STDERR_FILENO) {
      int copy = fcntl(fds[i], F_DUPFD, STDERR_FILENO + 1);
      if (copy < 0) return errno;
      close(fds[i]);
      fds[i] = copy;
    }
    if (fcntl(fds[i], F_SETFD, FD_CLOEXEC) < 0) return errno;
  }
  return 0;
}

static int capture_pipes(int output, int errors, PinoProcessResult* out) {
  struct pollfd streams[2] = {{output, POLLIN, 0}, {errors, POLLIN, 0}};
  PinoProcBuf bufs[2] = {{NULL, 0, {0}}, {NULL, 0, {0}}};
  int err = 0;
  while (streams[0].fd >= 0 || streams[1].fd >= 0) {
    if (poll(streams, 2, -1) < 0) {
      if (errno == EINTR) continue;
      err = errno;
      break;
    }
    for (int i = 0; i < 2; i++) {
      if (!streams[i].revents) continue;
      char buf[8192];
      ssize_t got = read(streams[i].fd, buf, sizeof buf);
      if (got < 0) {
        if (errno == EINTR) continue;
        err = errno;
        break;
      }
      if (!got) streams[i].fd = -1;
      else if (!append_output(&bufs[i], buf, (size_t)got)) {
        err = EFBIG;
        break;
      }
    }
    if (err) break;
  }
  if (err) {
    drop_output_buf(&bufs[0]);
    drop_output_buf(&bufs[1]);
    return err;
  }
  out->out_text = finish_proc_buf(&bufs[0]);
  out->err_text = finish_proc_buf(&bufs[1]);
  return 0;
}

static int run_process(PinoString cmd, const PinoVec_string* args, PinoProcessResult* out) {
  size_t bytes = (size_t)pino_str_len(&cmd) + 1;
  for (int64_t i = 0; i < args->len; i++) bytes += (size_t)pino_str_len(&args->data[i]) + 1;
  size_t ptrs = ((size_t)args->len + 2) * sizeof(char*);
  char** argv = (char**)PINO_ALLOC(pino_cur_alloc, ptrs + bytes, "process arguments");
  char* cursor = (char*)argv + ptrs;
  for (int64_t i = 0; i <= args->len; i++) {
    const PinoString* s = i ? &args->data[i - 1] : &cmd;
    size_t n = (size_t)pino_str_len(s);
    argv[i] = cursor;
    memcpy(cursor, pino_str_data(s), n);
    cursor[n] = '\0';
    cursor += n + 1;
  }
  argv[args->len + 1] = NULL;

  int pipes[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
  int err = 0;
  for (int i = 0; i < 3; i++) {
    err = process_pipe(pipes[i]);
    if (err) goto cleanup;
  }
  pid_t pid = fork();
  if (pid < 0) { err = errno; goto cleanup; }
  if (pid == 0) {
    int input = open("/dev/null", O_RDONLY);
    if (input >= 0 && dup2(input, STDIN_FILENO) >= 0 &&
        dup2(pipes[0][1], STDOUT_FILENO) >= 0 && dup2(pipes[1][1], STDERR_FILENO) >= 0) {
      if (input > STDERR_FILENO) close(input);
      execvp(argv[0], argv);
    }
    /* The third pipe closes on successful exec. Only failures write errno. */
    int failure = errno;
    ssize_t sent;
    do { sent = write(pipes[2][1], &failure, sizeof failure); } while (sent < 0 && errno == EINTR);
    _exit(127);
  }

  for (int i = 0; i < 3; i++) close_fd(&pipes[i][1]);
  int failure = 0;
  ssize_t got;
  do { got = read(pipes[2][0], &failure, sizeof failure); } while (got < 0 && errno == EINTR);
  if (got == 0) err = capture_pipes(pipes[0][0], pipes[1][0], out);
  else err = got == (ssize_t)sizeof failure ? failure : EIO;
  for (int i = 0; i < 3; i++) close_fd(&pipes[i][0]);
  int status;
  pid_t waited;
  do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
  if (waited < 0) err = errno;
  else out->exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);

cleanup:
  for (int i = 0; i < 3; i++) {
    close_fd(&pipes[i][0]);
    close_fd(&pipes[i][1]);
  }
  pino_dealloc(pino_cur_alloc, argv, ptrs + bytes);
  return err;
}
#endif

PinoFileResult pino_exec_process(PinoString command, const PinoVec_string* args, PinoProcessResult* out) {
  PinoFileResult invalid = {false, PINO_IOERR_GREMLIN, PINO_STR_LIT("Process arguments cannot contain NUL.")};
  if (contains_nul(command)) return invalid;
  for (int64_t i = 0; i < args->len; i++) {
    if (contains_nul(args->data[i])) return invalid;
  }
  if (!pino_str_len(&command)) return file_failure(ENOENT, command);
  out->out_text = PINO_STR_EMPTY;
  out->err_text = PINO_STR_EMPTY;
  int err = run_process(command, args, out);
  if (err) {
    pino_str_release(out->out_text);
    pino_str_release(out->err_text);
    return file_failure(err == EEXIST ? EIO : err, command);
  }
  PinoFileResult result = {true, 0, PINO_STR_EMPTY};
  return result;
}

static PinoFileResult change_entry(PinoString path, bool create) {
  if (contains_nul(path)) return file_failure(EINVAL, path);
  PinoString cpath = pino_str_to_cstring(path);
  const char* cp = pino_str_data(&cpath);
#ifdef _WIN32
  BOOL ok = create ? CreateDirectoryA(cp, NULL) : DeleteFileA(cp);
  int err = ok ? 0 : windows_file_error(GetLastError());
#else
  int err = (create ? mkdir(cp, 0777) : unlink(cp)) == 0 ? 0 : errno;
#endif
  pino_str_release(cpath);
  if (err != 0) return file_failure(err, path);
  PinoFileResult result = {true, 0, pino_str_retain(path)};
  return result;
}

PinoFileResult pino_make_dir(PinoString path) { return change_entry(path, true); }
PinoFileResult pino_remove_file(PinoString path) { return change_entry(path, false); }

static int compare_names(const void* a, const void* b) {
  return pino_str_cmp(*(const PinoString*)a, *(const PinoString*)b);
}

static void add_entry(PinoVec_string** entries, const char* name) {
  if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
    pino_vec_string_push(entries, pino_str_from_bytes(name, (int64_t)strlen(name)));
  }
}

PinoFileResult pino_list_dir(PinoString path, PinoVec_string** out) {
  if (pino_str_len(&path) == 0 || contains_nul(path)) return file_failure(EINVAL, path);
  PinoVec_string* names = &pino_vec_string_empty;
  int err = 0;
#ifdef _WIN32
  size_t len = (size_t)pino_str_len(&path);
  char* pattern = (char*)PINO_ALLOC(pino_cur_alloc, len + 3, "directory pattern");
  memcpy(pattern, pino_str_data(&path), len);
  size_t end = len;
  if (pattern[end - 1] != '\\' && pattern[end - 1] != '/') pattern[end++] = '\\';
  pattern[end++] = '*';
  pattern[end] = '\0';
  WIN32_FIND_DATAA entry;
  HANDLE dir = FindFirstFileA(pattern, &entry);
  if (dir == INVALID_HANDLE_VALUE) {
    DWORD code = GetLastError();
    if (code != ERROR_FILE_NOT_FOUND || !pino_is_dir(path)) err = windows_file_error(code);
  } else {
    do {
      add_entry(&names, entry.cFileName);
    } while (FindNextFileA(dir, &entry));
    DWORD code = GetLastError();
    if (code != ERROR_NO_MORE_FILES) err = windows_file_error(code);
    FindClose(dir);
  }
  pino_dealloc(pino_cur_alloc, pattern, len + 3);
#else
  PinoString cpath = pino_str_to_cstring(path);
  DIR* dir = opendir(pino_str_data(&cpath));
  if (dir == NULL) {
    err = errno;
  } else {
    for (;;) {
      errno = 0;
      struct dirent* entry = readdir(dir);
      if (entry == NULL) {
        err = errno;
        break;
      }
      add_entry(&names, entry->d_name);
    }
    closedir(dir);
  }
  pino_str_release(cpath);
#endif
  if (err != 0) {
    pino_vec_string_release(names);
    return file_failure(err, path);
  }
  if (names->len > 1) qsort(names->data, (size_t)names->len, sizeof(PinoString), compare_names);
  *out = names;
  PinoFileResult result = {true, 0, PINO_STR_EMPTY};
  return result;
}

static bool entry_exists(PinoString path, bool directory_only) {
  if (contains_nul(path)) return false;
  PinoString cpath = pino_str_to_cstring(path);
  const char* cp = pino_str_data(&cpath);
  bool exists;
#ifdef _WIN32
  DWORD attrs = GetFileAttributesA(cp);
  exists = attrs != INVALID_FILE_ATTRIBUTES && (!directory_only || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
  struct stat st;
  exists = stat(cp, &st) == 0 && (!directory_only || S_ISDIR(st.st_mode));
#endif
  pino_str_release(cpath);
  return exists;
}

bool pino_file_exists(PinoString path) { return entry_exists(path, false); }
bool pino_is_dir(PinoString path) { return entry_exists(path, true); }

/* ------------------------------------------------------------------------- */
/* Lexical paths. Both separator styles are recognized on every host.         */
/* ------------------------------------------------------------------------- */

static bool path_sep(char c) { return c == '/' || c == '\\'; }

static int64_t path_root(const char* s, int64_t n) {
  if (n == 0) return 0;
  bool drive = (s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z');
  if (drive && n >= 3 && s[1] == ':' && path_sep(s[2])) return 3;
  if (!path_sep(s[0])) return 0;
  if (n > 2 && path_sep(s[1]) && !path_sep(s[2])) {
    /* A UNC root includes both the server and the share. */
    int64_t i = 2;
    while (i < n && !path_sep(s[i])) i++;
    if (i + 1 < n && !path_sep(s[i + 1])) {
      i++;
      while (i < n && !path_sep(s[i])) i++;
      return i;
    }
  }
  return 1;
}

PinoString pino_path_join(PinoString a, PinoString b) {
  const char* left = pino_str_data(&a);
  const char* right = pino_str_data(&b);
  int64_t n = pino_str_len(&a), m = pino_str_len(&b);
  if (!n) return pino_str_retain(b);
  if (!m) return pino_str_retain(a);
  int64_t start = 0;
  while (start < m && path_sep(right[start])) start++;
  while (n > 1 && path_sep(left[n - 1]) && path_sep(left[n - 2])) n--;
  int64_t size = n + (m - start) + (path_sep(left[n - 1]) ? 0 : 1);
  if (size > PINO_STR_MAX_BYTES) pino_panic_cstr_at("The path is too long.", PINO_HERE);
  PinoString prefix = pino_str_slice_from(&a, 0, n);
  PinoString suffix = pino_str_slice_from(&b, start, m - start);
  PinoString parts[3];
  parts[0] = prefix;
  parts[1] = path_sep(left[n - 1]) ? PINO_STR_EMPTY : PINO_STR_LIT("/");
  parts[2] = suffix;
  PinoString result = pino_str_concat_n(parts, 3);
  pino_str_release(prefix);
  pino_str_release(suffix);
  return result;
}

static PinoString path_part(PinoString p, bool directory) {
  const char* s = pino_str_data(&p);
  int64_t end = pino_str_len(&p);
  int64_t root = path_root(s, end);
  while (end > root && path_sep(s[end - 1])) end--;
  if (end == root && root) return pino_str_slice_from(&p, 0, root);
  int64_t start = end;
  while (start > root && !path_sep(s[start - 1])) start--;
  if (!directory) return pino_str_slice_from(&p, start, end - start);
  while (start > root && path_sep(s[start - 1])) start--;
  return start ? pino_str_slice_from(&p, 0, start) : PINO_STR_LIT(".");
}

PinoString pino_path_dir(PinoString p) { return path_part(p, true); }
PinoString pino_path_base(PinoString p) { return path_part(p, false); }

PinoString pino_path_ext(PinoString p) {
  PinoString base = pino_path_base(p);
  const char* s = pino_str_data(&base);
  int64_t n = pino_str_len(&base);
  PinoString ext = PINO_STR_EMPTY;
  /* A root includes the complete UNC share name, even if it contains dots. */
  for (int64_t i = n - 1; i > 0 && !path_sep(s[0]); i--) {
    if (s[i] == '.') {
      if (i + 1 < n) ext = pino_str_slice_from(&base, i, n - i);
      break;
    }
  }
  pino_str_release(base);
  return ext;
}

/* ------------------------------------------------------------------------- */
/* Time, random numbers, sleep                                                */
/* ------------------------------------------------------------------------- */

#ifdef _WIN32
typedef void(WINAPI* PinoGetPreciseTimeFn)(LPFILETIME);
static PinoGetPreciseTimeFn g_get_precise_time = NULL;
static bool g_precise_time_init = false;
#ifdef __TINYC__
typedef ULONGLONG (WINAPI *PinoTickFn)(void);
static PinoTickFn io_get_tick_count;
#endif
#endif

double pino_time(void) {
#ifdef _WIN32
  if (!g_precise_time_init) {
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    if (k32 != NULL) {
#ifdef __TINYC__
      /* pino_task_spawn initializes these cached lookups before workers start. */
      io_get_tick_count = (PinoTickFn)GetProcAddress(k32, "GetTickCount64");
#endif
      FARPROC proc = GetProcAddress(k32, "GetSystemTimePreciseAsFileTime");
      if (proc != NULL) {
        g_get_precise_time = (PinoGetPreciseTimeFn)(void (*)(void))proc;
      }
    }
    g_precise_time_init = true;
  }
  FILETIME ft;
  if (g_get_precise_time != NULL) {
    g_get_precise_time(&ft);
  } else {
    GetSystemTimeAsFileTime(&ft);
  }
  unsigned long long ticks = ((unsigned long long)ft.dwHighDateTime << 32) | (unsigned long long)ft.dwLowDateTime;
  /* ticks are 100 ns units since 1601-01-01; shift to the Unix epoch and convert to milliseconds. */
  return (double)(ticks - 116444736000000000ull) / 10000.0;
#else
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (double)tv.tv_sec * 1000.0 + (double)tv.tv_usec / 1000.0;
#endif
}

int64_t pino_now_unix_ms(void) {
#ifdef _WIN32
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
  return (int64_t)(ticks / 10000u) - 11644473600000LL;
#else
  struct timespec now;
  if (clock_gettime(CLOCK_REALTIME, &now) != 0) pino_panic_cstr_at("The system clock is unavailable.", PINO_HERE);
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
#endif
}

int64_t pino_monotonic_ms(void) {
#ifdef _WIN32
#ifdef __TINYC__
  if (!g_precise_time_init) (void)pino_time();
  if (!io_get_tick_count) pino_panic_cstr_at("The monotonic clock is unavailable.", PINO_HERE);
  return (int64_t)io_get_tick_count();
#else
  return (int64_t)GetTickCount64();
#endif
#else
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) pino_panic_cstr_at("The monotonic clock is unavailable.", PINO_HERE);
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
#endif
}

#ifdef PINO_THREADS
#define g_rand_state (pino_thread_state()->rng)
#define g_rand_seeded (pino_thread_state()->seeded)
#else
static uint64_t g_rand_state[4];
static bool g_rand_seeded = false;
#endif

static uint64_t splitmix64(uint64_t* x) {
  uint64_t z = (*x += 0x9E3779B97F4A7C15ull);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

void pino_rand_seed(uint64_t seed) {
  uint64_t x = seed;
  for (int i = 0; i < 4; i++) {
    g_rand_state[i] = splitmix64(&x);
  }
  g_rand_seeded = true;
}

static uint64_t rotl64(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

static uint64_t rand_next(void) {
  if (!g_rand_seeded) {
    int marker = 0;
    pino_rand_seed((uint64_t)(pino_time() * 1000.0) ^ (uint64_t)(uintptr_t)&marker);
  }
  uint64_t* s = g_rand_state;
  uint64_t result = rotl64(s[1] * 5, 7) * 9; /* xoshiro256** */
  uint64_t t = s[1] << 17;
  s[2] ^= s[0];
  s[3] ^= s[1];
  s[1] ^= s[2];
  s[0] ^= s[3];
  s[2] ^= t;
  s[3] = rotl64(s[3], 45);
  return result;
}

double pino_rand_float(void) { return (double)(rand_next() >> 11) * (1.0 / 9007199254740992.0); }

int64_t pino_rand_int(int64_t limit) {
  if (limit <= 0) {
    return 0;
  }
  uint64_t lim = (uint64_t)limit;
  uint64_t threshold = ((uint64_t)0 - lim) % lim; /* rejects the biased low range */
  for (;;) {
    uint64_t r = rand_next();
    if (r >= threshold) {
      return (int64_t)(r % lim);
    }
  }
}

void pino_sleep_ms(int64_t ms) {
  /* Split long waits to avoid DWORD truncation, INFINITE and narrow time_t. */
  while (ms > 0) {
    int64_t chunk = ms > INT32_MAX ? INT32_MAX : ms;
    pino_sleep(chunk);
    ms -= chunk;
  }
}

void pino_sleep(int64_t ms) {
  if (ms <= 0) {
    return;
  }
#ifdef _WIN32
  Sleep((DWORD)ms);
#else
  struct timespec ts;
  ts.tv_sec = (time_t)(ms / 1000);
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
  }
#endif
}
