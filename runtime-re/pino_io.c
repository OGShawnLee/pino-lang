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

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <process.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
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
  fprintf(stderr, "thread 'main' panicked at '%.*s'\n", (int)pino_str_len(&msg), pino_str_data(&msg));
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

void pino_println_n(const PinoString* parts, int64_t n) {
  for (int64_t i = 0; i < n; i++) {
    if (i > 0) {
      fputc(' ', stdout);
    }
    int64_t len = pino_str_len(&parts[i]);
    if (len > 0) {
      const char* p = pino_str_data(&parts[i]);
#ifdef _WIN32
      /* Windows text-mode stdout turns '\n' into "\r\n", so skip any '\r' directly
       * preceding '\n' to prevent "\r\n" inside multiline strings becoming "\r\r\n". */
      int64_t start = 0;
      for (int64_t k = 0; k < len; k++) {
        if (p[k] == '\r' && k + 1 < len && p[k + 1] == '\n') {
          if (k > start) {
            fwrite(p + start, 1, (size_t)(k - start), stdout);
          }
          start = k + 1;
        }
      }
      if (len > start) {
        fwrite(p + start, 1, (size_t)(len - start), stdout);
      }
#else
      fwrite(p, 1, (size_t)len, stdout);
#endif
    }
  }
  fputc('\n', stdout);
}

bool pino_readline(PinoString prompt, PinoString* out) {
  int64_t plen = pino_str_len(&prompt);
  if (plen > 0) {
    fwrite(pino_str_data(&prompt), 1, (size_t)plen, stdout);
    fflush(stdout);
  }
  size_t cap = 128;
  size_t len = 0;
  char* buf = (char*)PINO_ALLOC(pino_cur_alloc, cap, "line buffer");
  int c;
  while ((c = fgetc(stdin)) != EOF && c != '\n') {
    if (c == '\r') {
      continue;
    }
    if (len == cap) {
      buf = (char*)PINO_REALLOC(pino_cur_alloc, buf, cap, cap * 2, "line buffer");
      cap *= 2;
    }
    buf[len++] = (char)c;
  }
  bool at_end = (c == EOF && len == 0) || ferror(stdin);
  if (at_end) {
    pino_dealloc(pino_cur_alloc, buf, cap);
    *out = PINO_STR_LIT("There is no more input to read.");
    return false;
  }
  *out = pino_str_from_bytes(buf, (int64_t)len);
  pino_dealloc(pino_cur_alloc, buf, cap);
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

static size_t strbuf_size(int64_t cap) { return sizeof(PinoStrBuf) + (size_t)cap + 1; }

PinoFileResult pino_read_file(PinoString path) {
  PinoString cpath = pino_str_to_cstring(path);
  FILE* f = fopen(pino_str_data(&cpath), "rb");
  if (f == NULL) {
    int err = errno;
    pino_str_release(cpath);
    return file_failure(err, path);
  }
  pino_str_release(cpath);
  int64_t cap = 4096;
  int64_t len = 0;
  PinoStrBuf* b = pino_strbuf_alloc(cap);
  for (;;) {
    if (len == cap) {
      b = (PinoStrBuf*)PINO_REALLOC(pino_cur_alloc, b, strbuf_size(cap), strbuf_size(cap * 2), "string buffer");
      cap *= 2;
      b->cap = cap;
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
    pino_str_release(pino_strbuf_seal(b, 0));
    return file_failure(err != 0 ? err : EIO, path);
  }
  PinoFileResult r;
  r.ok = true;
  r.err_tag = 0;
  if (len == 0) {
    pino_str_release(pino_strbuf_seal(b, 0));
    r.value = PINO_STR_EMPTY;
  } else if ((uint64_t)len <= PINO_STR_INLINE_MAX) {
    r.value = pino_str_make_inline(b->data, (size_t)len);
    pino_str_release(pino_strbuf_seal(b, 0));
  } else {
    r.value = pino_strbuf_seal(b, len);
  }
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

PinoFileResult pino_cwd(void) {
  size_t cap = 256;
  for (;;) {
    char* buf = (char*)PINO_ALLOC(pino_cur_alloc, cap, "working directory");
#ifdef _WIN32
    DWORD len = GetCurrentDirectoryA((DWORD)cap, buf);
    int err = len == 0 ? windows_file_error(GetLastError()) : len >= cap ? ERANGE : 0;
#else
    int err = getcwd(buf, cap) == NULL ? errno : 0;
#endif
    if (err == 0) {
      PinoFileResult result = {true, 0, pino_str_from_bytes(buf, (int64_t)strlen(buf))};
      pino_dealloc(pino_cur_alloc, buf, cap);
      return result;
    }
    pino_dealloc(pino_cur_alloc, buf, cap);
    if (err != ERANGE) return file_failure(err, PINO_STR_LIT("."));
    cap *= 2;
  }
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
/* Time, random numbers, sleep                                                */
/* ------------------------------------------------------------------------- */

#ifdef _WIN32
typedef void(WINAPI* PinoGetPreciseTimeFn)(LPFILETIME);
static PinoGetPreciseTimeFn g_get_precise_time = NULL;
static bool g_precise_time_init = false;
#endif

double pino_time(void) {
#ifdef _WIN32
  if (!g_precise_time_init) {
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    if (k32 != NULL) {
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

static uint64_t g_rand_state[4];
static bool g_rand_seeded = false;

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
