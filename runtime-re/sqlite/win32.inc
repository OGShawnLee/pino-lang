/* Only load an explicit trusted drive path or the private sibling of the
 * executable. Bundled TCC lacks winnls.h and the modern search flag names. */
#ifndef CP_UTF8
#define CP_UTF8 65001
WINBASEAPI int WINAPI MultiByteToWideChar(UINT, DWORD, LPCSTR, int, LPWSTR, int);
WINBASEAPI int WINAPI WideCharToMultiByte(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
#endif
#ifndef MB_ERR_INVALID_CHARS
#define MB_ERR_INVALID_CHARS 0x00000008u
#endif
#ifndef LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x00000100u
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800u
#endif

#define PINO_SQLITE_PATH_CAP 32768

static bool sqlite_win_sep(char c) { return c == '\\' || c == '/'; }

static bool sqlite_win_path_valid(const char* path, size_t len) {
  if (len < 4 || len > 3u * (PINO_SQLITE_PATH_CAP - 1)) return false;
  if (!((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) ||
      path[1] != ':' || !sqlite_win_sep(path[2])) return false;
  /* Reject empty components, traversal, trailing dots/spaces, streams and
   * embedded NULs before handing any bytes to the OS. */
  for (size_t i = 3; i <= len; i++) {
    if (i < len && ((unsigned char)path[i] < 32 || path[i] == ':')) return false;
    if (i < len && !sqlite_win_sep(path[i])) continue;
    char last = path[i - 1];
    if (sqlite_win_sep(last) || last == '.' || last == ' ') return false;
  }
  return true;
}

static bool sqlite_win_sibling(WCHAR* buf) {
  static const WCHAR filename[] = L"pino_sqlite3.dll";
  DWORD n = GetModuleFileNameW(NULL, buf, PINO_SQLITE_PATH_CAP);
  if (!n || n >= PINO_SQLITE_PATH_CAP) return false;
  while (n && buf[n - 1] != L'\\' && buf[n - 1] != L'/') n--;
  if (!n || n + sizeof filename / sizeof *filename > PINO_SQLITE_PATH_CAP) return false;
  memcpy(buf + n, filename, sizeof filename);
  return true;
}

static const PinoSQLiteApi* sqlite_win_load(const char* path, size_t len, PinoSQLiteStatus* err) {
  const size_t bytes = PINO_SQLITE_PATH_CAP * sizeof(WCHAR);
  WCHAR* wide = (WCHAR*)PINO_ALLOC(pino_cur_alloc, bytes, "SQLite DLL path");
  if (path) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, (int)len, wide,
                                PINO_SQLITE_PATH_CAP - 1);
    if (!n) {
      pino_dealloc(pino_cur_alloc, wide, bytes);
      sqlite_provider_error(err, PINO_SQLITE_ERR_INVALID, PINO_SQLITE_BAD_PATH);
      return NULL;
    }
    for (int i = 0; i < n; i++) if (wide[i] == L'/') wide[i] = L'\\';
    wide[n] = 0;
  } else if (!sqlite_win_sibling(wide)) {
    pino_dealloc(pino_cur_alloc, wide, bytes);
    sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, PINO_SQLITE_NO_ENGINE);
    return NULL;
  }

  HMODULE mod = LoadLibraryExW(wide, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  pino_dealloc(pino_cur_alloc, wide, bytes);
  if (!mod) {
    sqlite_provider_error(err, PINO_SQLITE_ERR_ENGINE, PINO_SQLITE_NO_ENGINE);
    return NULL;
  }

  /* No function is called until the entire table is present. Use memcpy as
   * in the SChannel loader to avoid incompatible function pointer casts. */
  static PinoSQLiteApi resident;
  PinoSQLiteApi candidate;
#define PINO_SQLITE_RESOLVE(result, name, args) do { \
    FARPROC proc = GetProcAddress(mod, "sqlite3_" #name); \
    memcpy(&candidate.name, &proc, sizeof proc); \
  } while (0);
  PINO_SQLITE_EXPORTS(PINO_SQLITE_RESOLVE)
#undef PINO_SQLITE_RESOLVE
  if (!sqlite_provider_validate(&candidate, true, err)) {
    FreeLibrary(mod);
    return NULL;
  }
  resident = candidate;
  return &resident; /* Keep the module reference until process exit. */
}

#undef PINO_SQLITE_PATH_CAP
