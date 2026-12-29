#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    DIR *stream;
    struct stat info;
    int parent;
    const char *name;
} Directory;

static void same_file(const struct stat *a, const struct stat *b)
{
#ifdef __APPLE__
#define CHANGE_TIME st_ctimespec
#else
#define CHANGE_TIME st_ctim
#endif
    if (a->st_dev != b->st_dev || a->st_ino != b->st_ino ||
        a->st_size != b->st_size || a->st_mode != b->st_mode ||
        a->CHANGE_TIME.tv_sec != b->CHANGE_TIME.tv_sec ||
        a->CHANGE_TIME.tv_nsec != b->CHANGE_TIME.tv_nsec)
        fail("Asset changed during packing.");
#undef CHANGE_TIME
}

static void verify(int fd, int parent, const char *name, const struct stat *before)
{
    struct stat after;
    if (fstat(fd, &after)) fail("Cannot inspect asset.");
    same_file(before, &after);
    if (fstatat(parent, name, &after, AT_SYMLINK_NOFOLLOW)) fail("Asset disappeared.");
    same_file(before, &after);
}

static void start_dir(Directory *d, int fd, int parent, const char *name)
{
    d->parent = parent;
    d->name = name;
    if (fstat(fd, &d->info) || !(d->stream = fdopendir(fd)))
        fail("Cannot open directory.");
}

static void open_root(Directory *d, const char *root)
{
    struct stat info;
    char *copy = strdup(root), *part, *state;
    int fd = open(*root == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY);
    if (!copy || fd < 0 || lstat(root, &info) || S_ISLNK(info.st_mode) ||
        !S_ISDIR(info.st_mode)) fail("Expected a directory without links.");
    for (part = strtok_r(copy, "/", &state); part; part = strtok_r(NULL, "/", &state)) {
        int next;
        if (!strcmp(part, "..")) fail("Parent traversal is forbidden.");
        next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (next < 0) fail("Cannot open root without following links.");
        close(fd);
        fd = next;
    }
    free(copy);
    start_dir(d, fd, AT_FDCWD, root);
    same_file(&info, &d->info);
}

static const char *next_name(Directory *d)
{
    struct dirent *entry;
    errno = 0;
    entry = readdir(d->stream);
    if (!entry && errno) fail("Cannot list directory.");
    return entry ? entry->d_name : NULL;
}

static int visit(Directory *parent, const char *name, const char *path, Directory *child)
{
    int base = dirfd(parent->stream), fd;
    struct stat info;
    Asset *a;
    size_t pos = 0;
    if (fstatat(base, name, &info, AT_SYMLINK_NOFOLLOW)) fail("Cannot inspect asset.");
    if (S_ISLNK(info.st_mode)) fail("Links are forbidden.");
    if (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode)) fail("Not a regular file.");
    fd = openat(base, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK |
                (S_ISDIR(info.st_mode) ? O_DIRECTORY : 0));
    if (fd < 0) fail("Cannot open asset.");
    verify(fd, base, name, &info);
    if (S_ISDIR(info.st_mode)) {
        /* The parent's readdir buffer stays valid until this child closes. */
        start_dir(child, fd, base, name);
        return 1;
    }
    a = reserve_asset(path, (uint64_t)info.st_size);
    while (pos < a->size) {
        ssize_t n = read(fd, a->bytes + pos, a->size - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail("Cannot read asset.");
        pos += (size_t)n;
    }
    verify(fd, base, name, &info);
    close(fd);
    return 0;
}

static void close_dir(Directory *d)
{
    verify(dirfd(d->stream), d->parent, d->name, &d->info);
    if (closedir(d->stream)) fail("Cannot close directory.");
}

static void release_root(void) { }
