/* pino-atomic-replace DEST SOURCE LENGTH. Snapshot the bounded input before staging. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LIMIT = 16777216 };
static unsigned char *payload;

static void fail(const char *message)
{
    fprintf(stderr, "pino-atomic-replace: %s\n", message);
    exit(EXIT_FAILURE);
}

static void check_path(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    if (!*p) fail("Empty path.");
    while (*p) {
        unsigned c = *p++, n = 0, min = 0;
        if (c > 0xf4) fail("Invalid UTF-8.");
        if (c >= 0xf0) { n = 3; min = 65536; c &= 7; }
        else if (c >= 0xe0) { n = 2; min = 2048; c &= 15; }
        else if (c >= 0xc0) { n = 1; min = 128; c &= 31; }
        else if (c >= 128) fail("Invalid UTF-8.");
        while (n--) {
            if ((*p & 192) != 128) fail("Invalid UTF-8.");
            c = c * 64 + (*p++ & 63);
        }
        if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
            fail("Invalid UTF-8.");
        if (c < 32 || (c >= 127 && c <= 159)) fail("Control character in path.");
    }
    while (*s) {
        size_t len = strcspn(s, "/\\");
        if (len == 2 && !memcmp(s, "..", 2)) fail("Parent traversal is forbidden.");
        s += len;
        if (*s) ++s;
    }
}

#ifdef _WIN32
#include <windows.h>
#ifdef __TINYC__
WINBASEAPI int WINAPI MultiByteToWideChar(UINT, DWORD, LPCSTR, int, LPWSTR, int);
WINBASEAPI int WINAPI WideCharToMultiByte(UINT, DWORD, LPCWSTR, int, LPSTR, int, LPCSTR, LPBOOL);
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 8
#define WC_ERR_INVALID_CHARS 128
#endif

/* Avoid the ANSI argv supplied by both CRTs. TinyCC omits the shell32 import. */
static char **arguments(int *argc)
{
    union { FARPROC raw; LPWSTR *(WINAPI *parse)(LPCWSTR, int *); } api;
    static char *args[4];
    HMODULE shell = LoadLibraryExW(L"shell32.dll", NULL, 0x800); /* LOAD_LIBRARY_SEARCH_SYSTEM32 */
    LPWSTR *wide;
    int i;
    if (!shell) fail("Cannot load shell32.");
    api.raw = GetProcAddress(shell, "CommandLineToArgvW");
    if (!api.raw) fail("Cannot parse command line.");
    wide = api.parse(GetCommandLineW(), argc);
    if (!wide) fail("Cannot read arguments.");
    if (*argc == 4) for (i = 1; i < 4; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, NULL, 0, NULL, NULL);
        if (!n || !(args[i] = malloc((size_t)n)) ||
            !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, args[i], n, NULL, NULL))
            fail("Invalid Unicode argument.");
    }
    LocalFree(wide);
    return args;
}

static void path_w(const char *s, WCHAR *out)
{
    const char *p = s;
    if (s[1] == ':' && strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", s[0])
        && (s[2] == '/' || s[2] == '\\')) p += 2;
    if (strspn(p, "/\\") >= 2 || strchr(p, ':'))
        fail("Invalid network or stream path.");
    while (*p) {
        size_t len = strcspn(p, "/\\");
        char base[5] = {0};
        size_t i = 0;
        while (i < len && i < 4 && p[i] != '.' && p[i] != ' ') {
            base[i] = (char)(p[i] | 32);
            ++i;
        }
        if ((i == len || p[i] == '.' || p[i] == ' ') &&
            (!strcmp(base, "nul") || !strcmp(base, "con") || !strcmp(base, "prn") ||
             !strcmp(base, "aux") || ((!strncmp(base, "com", 3) || !strncmp(base, "lpt", 3))
             && base[3] >= '0' && base[3] <= '9'))) fail("Device path forbidden.");
        if (len && (p[len-1] == ' ' || (p[len-1] == '.' && len != 1)))
            fail("Ambiguous Windows path.");
        p += len;
        if (*p) ++p;
    }
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, 32768))
        fail("Invalid or too long path.");
}

static void replace_file(char *dest, char *source, unsigned length)
{
    static WCHAR src[32768], dst[32768], tmp[32832];
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE h;
    DWORD attr, got, pos = 0;
    unsigned i;
    size_t base = 0, j;
    const char *error = NULL;
    path_w(source, src);
    path_w(dest, dst);
    h = CreateFileW(src, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) fail("Cannot open source.");
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        error = "Expected a regular source file.";
    while (!error && pos <= length) {
        if (!ReadFile(h, payload + pos, length + 1 - pos, &got, NULL)) error = "Source read failed.";
        else if (!got) break;
        else pos += got;
    }
    if (!CloseHandle(h) || error) fail(error ? error : "Source close failed.");
    if (pos != length) fail("Source length mismatch.");
    attr = GetFileAttributesW(dst);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) fail("Check destination parent and permissions.");
    } else if (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        fail("Destination is a directory or reparse point.");
    for (j = 0; dst[j]; ++j) {
        tmp[j] = dst[j];
        if (dst[j] == '/' || dst[j] == '\\') base = j + 1;
    }
    if (!dst[base]) fail("Missing destination filename.");
    for (i = 0; i < 128; ++i) {
        char suffix[64];
        sprintf(suffix, "%cpino-replace-%lu-%u.tmp", dst[base] == '.' ? '_' : '.',
                (unsigned long)GetCurrentProcessId(), i);
        for (j = 0; suffix[j]; ++j) tmp[base + j] = (WCHAR)suffix[j];
        tmp[base + j] = 0;
        h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_FILE_EXISTS) fail("Cannot create sibling in destination directory.");
    }
    if (h == INVALID_HANDLE_VALUE) fail("No free sibling name.");
    for (pos = 0; pos < length; pos += got) {
        if (!WriteFile(h, payload + pos, length - pos, &got, NULL) || !got) {
            error = "Sibling write failed.";
            break;
        }
    }
    if (!error && !FlushFileBuffers(h)) error = "Sibling flush failed.";
    if (!CloseHandle(h)) error = "Sibling close failed.";
    if (!error && MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
    if (!DeleteFileW(tmp)) fail("Replacement failed and sibling cleanup failed.");
    fail(error ? error : "Cannot replace destination.");
}
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

static void replace_file(char *dest, char *source, unsigned length)
{
    struct stat st;
    char tmp[64], *name = strrchr(dest, '/');
    int dir, fd = open(source, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    unsigned pos = 0, i;
    const char *error = NULL;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) fail("Cannot open regular source.");
    while (pos <= length) {
        ssize_t n = read(fd, payload + pos, length + 1 - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) fail("Source read failed.");
        if (!n) break;
        pos += (unsigned)n;
    }
    if (close(fd) || pos != length) fail("Source close or length check failed.");
    if (name) *name++ = 0;
    dir = open(name ? (*dest ? dest : "/") : ".", O_RDONLY | O_DIRECTORY);
    if (!name) name = dest;
    if (dir < 0 || !*name) fail("Check destination name and parent directory.");
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) fail("Expected a regular destination file.");
    } else if (errno != ENOENT) fail("Cannot inspect destination.");
    if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR) fail("Cannot handle file size limits.");
    fd = -1;
    for (i = 0; i < 128; ++i) {
        snprintf(tmp, sizeof tmp, "%cpino-replace-%ld-%u.tmp", *name == '.' ? '_' : '.',
                 (long)getpid(), i);
        fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd >= 0) break;
        if (errno != EEXIST) fail("Cannot create sibling.");
    }
    if (fd < 0) fail("No free sibling name.");
    for (pos = 0; pos < length;) {
        ssize_t n = write(fd, payload + pos, length - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { error = "Sibling write failed."; break; }
        pos += (unsigned)n;
    }
    if (!error && fsync(fd)) error = "Sibling sync failed.";
    if (close(fd)) error = "Sibling close failed.";
    if (error || renameat(dir, tmp, dir, name)) {
        if (unlinkat(dir, tmp, 0)) fail("Replacement failed and sibling cleanup failed.");
        fail(error ? error : "Cannot replace destination.");
    }
    /* Rename committed. A directory sync failure cannot safely undo publication. */
    if (fsync(dir)) fail("Destination replaced but directory sync failed.");
    close(dir);
}
#endif

int main(int argc, char **argv)
{
    unsigned length = 0;
    const char *p;
#ifdef _WIN32
    argv = arguments(&argc);
#endif
    if (argc != 4) fail("Usage: pino-atomic-replace DEST SOURCE LENGTH");
    check_path(argv[1]);
    check_path(argv[2]);
    p = argv[3];
    if (!*p) fail("Missing byte length.");
    for (; *p; ++p) {
        if (*p < '0' || *p > '9') fail("Expected decimal byte length.");
        length = 10 * length + (unsigned)(*p - '0');
        if (length > LIMIT) fail("Length exceeds 16 MiB.");
    }
    payload = malloc(length + 1);
    if (!payload) fail("Cannot allocate source buffer.");
    replace_file(argv[1], argv[2], length);
    free(payload);
    return 0;
}
