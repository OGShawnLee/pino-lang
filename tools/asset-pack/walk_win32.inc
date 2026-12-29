#include <windows.h>
#ifdef __TINYC__
/* TinyCC's Win32 headers omit winnls.h. */
WINBASEAPI int WINAPI MultiByteToWideChar(UINT, DWORD, LPCSTR, int, LPWSTR, int);
#define CP_ACP 0
#define MB_ERR_INVALID_CHARS 8
#endif

typedef struct {
    HANDLE handle, search;
    BY_HANDLE_FILE_INFORMATION info;
    WIN32_FIND_DATAW data;
    size_t end;
    char name[MAX_PATH];
} Directory;

/* Keep the entire drive-relative chain pinned against renames while walking. */
static WCHAR full[32768];
static HANDLE *ancestors;
static size_t pinned, slots;

static HANDLE checked_open(int directory, BY_HANDLE_FILE_INFORMATION *info)
{
    HANDLE h = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE || GetFileType(h) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(h, info)) fail("Cannot inspect asset handle.");
    if (info->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        fail("Links and reparse points are forbidden.");
    if (!!(info->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory)
        fail("Unexpected file type.");
    return h;
}

static void unchanged(HANDLE h, const BY_HANDLE_FILE_INFORMATION *before)
{
    BY_HANDLE_FILE_INFORMATION after;
    if (!GetFileInformationByHandle(h, &after) ||
        CompareFileTime(&after.ftLastWriteTime, &before->ftLastWriteTime) ||
        after.nFileSizeHigh != before->nFileSizeHigh ||
        after.nFileSizeLow != before->nFileSizeLow ||
        after.dwFileAttributes != before->dwFileAttributes) fail("Asset changed during packing.");
    CloseHandle(h);
}

static void open_root(Directory *d, const char *root)
{
    static WCHAR input[32768];
    DWORD len;
    size_t i;
    if (!*root || !MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, root, -1, input, 32768))
        fail("Invalid root.");
    len = GetFullPathNameW(input, 32764, full + 4, NULL);
    if (len < 3 || len >= 32764 - PATH_CAP - 3 || full[5] != ':' || full[6] != '\\')
        fail("Expected a local drive path.");
    full[0] = full[1] = full[3] = '\\';
    full[2] = '?';
    d->end = len + 4;
    while (d->end > 7 && full[d->end - 1] == '\\') full[--d->end] = 0;
    for (i = 7; i < d->end; ++i) {
        if (full[i] == ':') fail("Invalid root.");
        if (full[i] == '\\') {
            full[i] = 0;
            if (pinned == slots) ancestors = grow(ancestors, &slots, sizeof *ancestors);
            ancestors[pinned++] = checked_open(1, &d->info);
            full[i] = '\\';
        }
    }
    d->handle = checked_open(1, &d->info);
}

static const char *next_name(Directory *d)
{
    size_t i, pos = d->end;
    if (!d->search) {
        if (full[pos - 1] != '\\') full[pos++] = '\\';
        full[pos++] = '*';
        full[pos] = 0;
        d->search = FindFirstFileW(full, &d->data);
        if (d->search == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) return NULL;
            fail("Cannot list directory.");
        }
    } else if (!FindNextFileW(d->search, &d->data)) {
        if (GetLastError() == ERROR_NO_MORE_FILES) return NULL;
        fail("Cannot finish directory listing.");
    }
    if (d->data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        fail("Links and reparse points are forbidden.");
    for (i = 0; d->data.cFileName[i]; ++i) {
        if (d->data.cFileName[i] > 127) fail("Expected a portable ASCII asset name.");
        d->name[i] = (char)d->data.cFileName[i];
    }
    d->name[i] = 0;
    return d->name;
}

static int visit(Directory *parent, const char *name, const char *path, Directory *child)
{
    size_t pos = parent->end;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD got;
    HANDLE h;
    Asset *a;
    if (full[pos - 1] != '\\') full[pos++] = '\\';
    while (*name) full[pos++] = (WCHAR)*name++;
    full[pos] = 0;
    if (parent->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        child->end = pos;
        child->handle = checked_open(1, &child->info);
        return 1;
    }
    h = checked_open(0, &info);
    if (info.nFileSizeHigh != parent->data.nFileSizeHigh ||
        info.nFileSizeLow != parent->data.nFileSizeLow ||
        CompareFileTime(&info.ftLastWriteTime, &parent->data.ftLastWriteTime))
        fail("Asset changed during packing.");
    a = reserve_asset(path, ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow);
    if (!ReadFile(h, a->bytes, (DWORD)a->size, &got, NULL) || got != a->size)
        fail("Cannot read asset.");
    unchanged(h, &info);
    return 0;
}

static void close_dir(Directory *d)
{
    if (d->search != INVALID_HANDLE_VALUE) FindClose(d->search);
    unchanged(d->handle, &d->info);
}

static void release_root(void)
{
    while (pinned) CloseHandle(ancestors[--pinned]);
    free(ancestors);
}
