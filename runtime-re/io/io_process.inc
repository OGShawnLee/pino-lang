/* Executable path, cwd, temp_dir, and subprocess spawning/capture for pino_io.c. */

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

static bool add_size_checked(size_t a, size_t b, size_t* out) {
  if (a > SIZE_MAX - b) return false;
  *out = a + b;
  return true;
}

static bool mul_size_checked(size_t a, size_t b, size_t* out) {
  if (b != 0u && a > SIZE_MAX / b) return false;
  *out = a * b;
  return true;
}

#ifdef _WIN32
static bool is_batch_ext_ascii(char c0, char c1, char c2, char c3) {
  if (c0 != '.') return false;
  if (c1 >= 'A' && c1 <= 'Z') c1 = (char)(c1 + 32);
  if (c2 >= 'A' && c2 <= 'Z') c2 = (char)(c2 + 32);
  if (c3 >= 'A' && c3 <= 'Z') c3 = (char)(c3 + 32);
  return (c1 == 'b' && c2 == 'a' && c3 == 't') || (c1 == 'c' && c2 == 'm' && c3 == 'd');
}

static bool is_batch_path_a(const char* s, size_t len) {
  while (len > 0u && (s[len - 1u] == ' ' || s[len - 1u] == '.')) len--;
  if (len < 4u) return false;
  return is_batch_ext_ascii(s[len - 4u], s[len - 3u], s[len - 2u], s[len - 1u]);
}

static bool is_batch_path_w(const WCHAR* s, size_t len) {
  while (len > 0u && (s[len - 1u] == L' ' || s[len - 1u] == L'.')) len--;
  if (len < 4u) return false;
  WCHAR c0 = s[len - 4u], c1 = s[len - 3u], c2 = s[len - 2u], c3 = s[len - 1u];
  if (c0 != L'.' || c1 > 127 || c2 > 127 || c3 > 127) return false;
  return is_batch_ext_ascii((char)c0, (char)c1, (char)c2, (char)c3);
}

#ifdef PINO_THREADS
static CRITICAL_SECTION g_proc_spawn_cs;
static volatile long g_proc_spawn_state = 0;

static void proc_spawn_lock(void) {
  for (;;) {
    long cur = InterlockedCompareExchange(&g_proc_spawn_state, 0, 0);
    if (cur == 2) break;
    if (cur == 0 && InterlockedCompareExchange(&g_proc_spawn_state, 1, 0) == 0) {
      InitializeCriticalSection(&g_proc_spawn_cs);
      InterlockedExchange(&g_proc_spawn_state, 2);
      break;
    }
    Sleep(0);
  }
  EnterCriticalSection(&g_proc_spawn_cs);
}

static void proc_spawn_unlock(void) {
  LeaveCriticalSection(&g_proc_spawn_cs);
}
#else
static void proc_spawn_lock(void) {}
static void proc_spawn_unlock(void) {}
#endif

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
  const char* cmd_ptr = pino_str_data(&cmd);
  int64_t cmd_len = pino_str_len(&cmd);
  if (cmd_len < 0 || args->len < 0) return EINVAL;
  if (memchr(cmd_ptr, '"', (size_t)cmd_len) || memchr(cmd_ptr, '\r', (size_t)cmd_len) ||
      memchr(cmd_ptr, '\n', (size_t)cmd_len)) {
    return EINVAL;
  }
  /* Refuse implicit cmd.exe batch parsing (BatBadBut, CVE-2024-24576). */
  if (is_batch_path_a(cmd_ptr, (size_t)cmd_len)) return EINVAL;

  size_t cmd_sz = (size_t)cmd_len;
  size_t cap = 0, part = 0;
  if (!mul_size_checked(cmd_sz, 2u, &part) || !add_size_checked(part, 3u, &cap)) return E2BIG;
  for (int64_t i = 0; i < args->len; i++) {
    int64_t alen = pino_str_len(&args->data[i]);
    if (alen < 0) return EINVAL;
    if (!mul_size_checked((size_t)alen, 2u, &part) || !add_size_checked(part, 3u, &part) ||
        !add_size_checked(cap, part, &cap)) {
      return E2BIG;
    }
  }
  char* line = (char*)PINO_ALLOC(pino_cur_alloc, cap, "process command line");
  char* end = quote_argument(line, cmd);
  for (int64_t i = 0; i < args->len; i++) {
    *end++ = ' ';
    end = quote_argument(end, args->data[i]);
  }
  *end = '\0';
  if ((size_t)(end - line) >= 32767u) {
    pino_dealloc(pino_cur_alloc, line, cap);
    return E2BIG;
  }

  SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
  STARTUPINFOA si = {0};
  PROCESS_INFORMATION pi = {0};
  HANDLE reads[2] = {NULL, NULL}, writes[2] = {NULL, NULL};
  PinoProcBuf bufs[2] = {{NULL, 0, {0}}, {NULL, 0, {0}}};
  HANDLE input = INVALID_HANDLE_VALUE;
  int err = EIO;
  bool locked = false;

  /* The ANSI API is lossless for ASCII only. Pass UTF-8 command lines
   * through the wide entry point to preserve non-ASCII characters. */
  bool ascii = true;
  for (char* p = line; p < end; p++) {
    if ((unsigned char)*p >= 128) { ascii = false; break; }
  }
  char cmd_a[1024];
  char resolved_a[1024];
  WCHAR cmd_w[1024];
  WCHAR resolved_w[1024];
  const char* app_a = NULL;
  const WCHAR* app_w = NULL;
  if (ascii) {
    if (cmd_sz >= sizeof cmd_a) { err = ENAMETOOLONG; goto cleanup; }
    memcpy(cmd_a, cmd_ptr, cmd_sz);
    cmd_a[cmd_sz] = '\0';
    DWORD rlen = SearchPathA(NULL, cmd_a, ".exe", (DWORD)(sizeof resolved_a / sizeof resolved_a[0]),
                             resolved_a, NULL);
    if (rlen >= (DWORD)(sizeof resolved_a / sizeof resolved_a[0])) { err = ENAMETOOLONG; goto cleanup; }
    if (rlen > 0u) {
      if (is_batch_path_a(resolved_a, (size_t)rlen)) { err = EINVAL; goto cleanup; }
      app_a = resolved_a;
    } else {
      app_a = cmd_a;
    }
  } else {
    if (cmd_sz >= sizeof cmd_a) { err = ENAMETOOLONG; goto cleanup; }
    memcpy(cmd_a, cmd_ptr, cmd_sz);
    cmd_a[cmd_sz] = '\0';
    int wlen = MultiByteToWideChar(CP_UTF8, 0, cmd_a, -1, cmd_w, (int)(sizeof cmd_w / sizeof cmd_w[0]));
    if (wlen <= 0) { err = EINVAL; goto cleanup; }
    DWORD rlen = SearchPathW(NULL, cmd_w, L".exe", (DWORD)(sizeof resolved_w / sizeof resolved_w[0]),
                             resolved_w, NULL);
    if (rlen >= (DWORD)(sizeof resolved_w / sizeof resolved_w[0])) { err = ENAMETOOLONG; goto cleanup; }
    if (rlen > 0u) {
      if (is_batch_path_w(resolved_w, (size_t)rlen)) { err = EINVAL; goto cleanup; }
      app_w = resolved_w;
    } else {
      app_w = cmd_w;
    }
  }

  /* Serialize inheritable pipe creation through CreateProcess so concurrent
   * spawns under PINO_THREADS never leak each other's write handles. */
  proc_spawn_lock();
  locked = true;
  input = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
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
  if (ascii) {
    if (!CreateProcessA(app_a, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
      err = windows_file_error(GetLastError());
      goto cleanup;
    }
  } else {
    int count = MultiByteToWideChar(CP_UTF8, 0, line, -1, NULL, 0);
    if (count <= 0 || (size_t)count > SIZE_MAX / sizeof(WCHAR)) goto cleanup;
    size_t bytes = (size_t)count * sizeof(WCHAR);
    WCHAR* wide = (WCHAR*)PINO_ALLOC(pino_cur_alloc, bytes, "wide command line");
    STARTUPINFOW info = {0};
    info.cb = sizeof info;
    info.dwFlags = si.dwFlags;
    info.hStdInput = input;
    info.hStdOutput = writes[0];
    info.hStdError = writes[1];
    BOOL started = MultiByteToWideChar(CP_UTF8, 0, line, -1, wide, count)
        && CreateProcessW(app_w, wide, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &info, &pi);
    if (!started) err = windows_file_error(GetLastError());
    pino_dealloc(pino_cur_alloc, wide, bytes);
    if (!started) goto cleanup;
  }
  CloseHandle(pi.hThread);
  CloseHandle(input);
  input = INVALID_HANDLE_VALUE;
  for (int i = 0; i < 2; i++) {
    CloseHandle(writes[i]);
    writes[i] = NULL;
  }
  proc_spawn_unlock();
  locked = false;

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
    if (writes[i]) CloseHandle(writes[i]);
  }
  if (locked) proc_spawn_unlock();
  for (int i = 0; i < 2; i++) {
    if (reads[i]) CloseHandle(reads[i]);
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
  int64_t cmd_len = pino_str_len(&cmd);
  if (cmd_len < 0 || args->len < 0) return EINVAL;
  size_t bytes = 0, ptrs = 0, total = 0;
  if (!add_size_checked((size_t)cmd_len, 1u, &bytes)) return E2BIG;
  for (int64_t i = 0; i < args->len; i++) {
    int64_t alen = pino_str_len(&args->data[i]);
    if (alen < 0) return EINVAL;
    size_t part = 0;
    if (!add_size_checked((size_t)alen, 1u, &part) || !add_size_checked(bytes, part, &bytes)) return E2BIG;
  }
  if ((uint64_t)args->len > SIZE_MAX / sizeof(char*) - 2u) return E2BIG;
  if (!mul_size_checked((size_t)args->len + 2u, sizeof(char*), &ptrs) ||
      !add_size_checked(ptrs, bytes, &total)) {
    return E2BIG;
  }
  char** argv = (char**)PINO_ALLOC(pino_cur_alloc, total, "process arguments");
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
