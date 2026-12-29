/* Directory/entry ops, lexical paths, clocks, PRNG, and sleep for pino_io.c. */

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
static int64_t g_qpc_freq;
#ifdef __TINYC__
typedef ULONGLONG (WINAPI *PinoTickFn)(void);
static PinoTickFn io_get_tick_count;
#endif
#ifdef PINO_THREADS
static volatile long g_precise_time_state = 0; /* 0=uninit, 1=initializing, 2=ready */
#else
static bool g_precise_time_init = false;
#endif

static void io_win32_time_init_body(void) {
  LARGE_INTEGER freq;
  if (QueryPerformanceFrequency(&freq)) g_qpc_freq = freq.QuadPart;
  HMODULE k32 = GetModuleHandleA("kernel32.dll");
  if (k32 != NULL) {
#ifdef __TINYC__
    io_get_tick_count = (PinoTickFn)GetProcAddress(k32, "GetTickCount64");
#endif
    FARPROC proc = GetProcAddress(k32, "GetSystemTimePreciseAsFileTime");
    if (proc != NULL) {
      g_get_precise_time = (PinoGetPreciseTimeFn)(void (*)(void))proc;
    }
  }
}

static void io_win32_time_init(void) {
#ifdef PINO_THREADS
#if defined(__GNUC__) || defined(__clang__)
  if (__atomic_load_n(&g_precise_time_state, __ATOMIC_ACQUIRE) == 2) return;
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__)
  if (g_precise_time_state == 2) return;
#endif
  for (;;) {
    long cur = InterlockedCompareExchange(&g_precise_time_state, 0, 0);
    if (cur == 2) return;
    if (cur == 0 && InterlockedCompareExchange(&g_precise_time_state, 1, 0) == 0) {
      io_win32_time_init_body();
      InterlockedExchange(&g_precise_time_state, 2);
      return;
    }
    Sleep(0);
  }
#else
  if (!g_precise_time_init) {
    io_win32_time_init_body();
    g_precise_time_init = true;
  }
#endif
}
#endif

double pino_time(void) {
#ifdef _WIN32
  io_win32_time_init();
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
  io_win32_time_init();
  if (g_qpc_freq > 0) {
    LARGE_INTEGER counter;
    if (!QueryPerformanceCounter(&counter)) pino_panic_cstr_at("The monotonic clock is unavailable.", PINO_HERE);
    /* Scale only the subsecond remainder to avoid overflowing ticks * 1000. */
    int64_t seconds = counter.QuadPart / g_qpc_freq;
    int64_t remainder = counter.QuadPart % g_qpc_freq;
    return seconds * 1000 + (remainder * 1000) / g_qpc_freq;
  }
#ifdef __TINYC__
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
