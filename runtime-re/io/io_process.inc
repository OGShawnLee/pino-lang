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
