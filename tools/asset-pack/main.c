/* Standalone Romdeau asset packer. Input names follow DESK-E1's ASCII subset. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

enum { PATH_CAP = 240, LEVELS = 32, MIB = 1048576 };
typedef struct {
    char path[PATH_CAP + 1];
    unsigned char *bytes;
    size_t size;
} Asset;

static Asset *assets;
static size_t count, capacity, total, max_files = 4096, max_bytes = 32 * MIB;
static const char *prefix = "pino_assets";

static void fail(const char *message)
{
    fprintf(stderr, "pino-asset-pack: %s\n", message);
    exit(EXIT_FAILURE);
}

static void *grow(void *ptr, size_t *cap, size_t width)
{
    if (*cap > SIZE_MAX / width / 2) fail("Too many entries.");
    *cap = *cap ? *cap * 2 : 16;
    ptr = realloc(ptr, *cap * width);
    if (!ptr) fail("Out of memory.");
    return ptr;
}

static Asset *reserve_asset(const char *path, uint64_t length)
{
    Asset *a;
    if (count >= max_files) fail("Too many files (--max-files).");
    if (length > max_bytes - total) fail("Assets exceed --max-bytes.");
    if (length > 16 * MIB) fail("File exceeds 16 MiB.");
    if (count == capacity) assets = grow(assets, &capacity, sizeof *assets);
    a = &assets[count++];
    strcpy(a->path, path);
    a->size = (size_t)length;
    total += a->size;
    a->bytes = malloc(a->size ? a->size : 1);
    if (!a->bytes) fail("Out of memory.");
    return a;
}

static int letter(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int digit(int c) { return c >= '0' && c <= '9'; }

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int folded(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) { ++a; ++b; }
    return lower(*a) - lower(*b);
}

static int compare_names(const void *a, const void *b)
{
    return folded(*(const char *const *)a, *(const char *const *)b);
}

static int compare_assets(const void *a, const void *b)
{
    return strcmp(((const Asset *)a)->path, ((const Asset *)b)->path);
}

static void check_name(const char *s)
{
    char base[5];
    size_t i, n = strcspn(s, ".");
    for (i = 0; s[i]; ++i)
        if (!letter(s[i]) && !digit(s[i]) && s[i] != '-' && s[i] != '.')
            fail("Invalid asset name.");
    if (!n || s[i - 1] == '.') fail("Invalid dot in asset name.");
    if (n > 4) return;
    for (i = 0; i < n; ++i) base[i] = (char)lower(s[i]);
    base[n] = 0;
    if (!strcmp(base, "con") || !strcmp(base, "prn") ||
        !strcmp(base, "aux") || !strcmp(base, "nul") ||
        (n == 4 && (!strncmp(base, "com", 3) || !strncmp(base, "lpt", 3)) &&
         digit(base[3]))) fail("Reserved device name.");
}

#ifdef _WIN32
#include "walk_win32.inc"
#else
#include "walk_posix.inc"
#endif

typedef struct {
    Directory dir;
    char path[PATH_CAP + 1];
    char **names;
    size_t used, cap;
} Frame;

static void check_collisions(char **names, size_t used)
{
    size_t i;
    if (used > 1) qsort(names, used, sizeof *names, compare_names);
    for (i = 1; i < used; ++i)
        if (!folded(names[i-1], names[i])) fail("Asset names collide by case.");
}

static void walk(const char *root)
{
    static Frame stack[LEVELS + 1];
    size_t depth = 0;
    open_root(&stack[0].dir, root);
    for (;;) {
        Frame *f = &stack[depth];
        const char *name = next_name(&f->dir);
        size_t i, n;
        if (!name) {
            close_dir(&f->dir);
            check_collisions(f->names, f->used);
            for (i = 0; i < f->used; ++i) free(f->names[i]);
            free(f->names);
            memset(f, 0, sizeof *f);
            if (!depth) break;
            --depth;
            continue;
        }
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        check_name(name);
        n = strlen(name);
        if (depth >= LEVELS || strlen(f->path) + n + 1 > PATH_CAP)
            fail("Asset path is too deep or too long.");
        if (f->used == f->cap) f->names = grow(f->names, &f->cap, sizeof *f->names);
        f->names[f->used] = malloc(n + 1);
        if (!f->names[f->used]) fail("Out of memory.");
        strcpy(f->names[f->used++], name);
        memcpy(f[1].path, f->path, strlen(f->path) + 1);
        strcat(f[1].path, "/");
        strcat(f[1].path, name);
        if (visit(&f->dir, name, f[1].path, &f[1].dir)) ++depth;
    }
}

static const char *mime(const char *path)
{
    static const char *const types[][2] = {
        {"html","text/html"}, {"htm","text/html"}, {"css","text/css"},
        {"js","text/javascript"}, {"mjs","text/javascript"}, {"json","application/json"},
        {"svg","image/svg+xml"}, {"png","image/png"}, {"jpg","image/jpeg"},
        {"jpeg","image/jpeg"}, {"webp","image/webp"}, {"gif","image/gif"},
        {"ico","image/x-icon"}, {"woff","font/woff"}, {"woff2","font/woff2"},
        {"ttf","font/ttf"}, {"otf","font/otf"}, {"txt","text/plain"},
        {"xml","application/xml"}, {"wasm","application/wasm"}
    };
    const char *ext = strrchr(path, '.');
    size_t i;
    if (ext) for (i = 0; i < sizeof types / sizeof types[0]; ++i)
        if (!folded(ext + 1, types[i][0])) return types[i][1];
    return "application/octet-stream";
}

static void emit(FILE *out)
{
    size_t i, j;
    const char *hex = "0123456789abcdef";
    fputs("#include <stddef.h>\n#include <stdint.h>\n\n", out);
    for (i = 0; i < count; ++i) {
        Asset *a = &assets[i];
        fprintf(out, "static const uint8_t %s_data_%lu[] = {", prefix, (unsigned long)i);
        if (!a->size) fputs(" 0 ", out);
        for (j = 0; j < a->size; ) {
            char line[16 * 5 + 1];
            size_t k = 0;
            line[k++] = '\n';
            while (k < sizeof line && j < a->size) {
                unsigned b = a->bytes[j++];
                line[k++] = '0'; line[k++] = 'x';
                line[k++] = hex[b >> 4]; line[k++] = hex[b & 15]; line[k++] = ',';
            }
            if (fwrite(line, 1, k, out) != k) fail("Cannot write asset data.");
        }
        fputs("};\n", out);
    }
    fprintf(out, "\ntypedef struct { const char *path; const char *mime; "
            "const uint8_t *data; size_t size; } %s_entry;\n", prefix);
    fprintf(out, "const %s_entry %s_entries[] = {\n", prefix, prefix);
    for (i = 0; i < count; ++i) {
        const Asset *a = &assets[i];
        /* check_name excludes quotes, backslashes, question marks and controls. */
        fprintf(out, "    {\"%s\", \"%s\", %s_data_%lu, %lu},\n",
                a->path, mime(a->path), prefix, (unsigned long)i, (unsigned long)a->size);
    }
    fprintf(out, "};\nconst size_t %s_count = %lu;\n", prefix, (unsigned long)count);
}

static size_t number(const char *s, size_t limit)
{
    size_t value = 0;
    if (!*s) fail("Expected a decimal limit.");
    for (; *s; ++s) {
        if (!digit(*s) || value > (limit - (*s - '0')) / 10) fail("Invalid limit.");
        value = 10 * value + (*s - '0');
    }
    return value;
}

int main(int argc, char **argv)
{
    int arg, found = 0;
    size_t i;
    FILE *out;
    if (argc < 3 || argc % 2 == 0)
        fail("Usage: pino-asset-pack ROOT OUT [--prefix NAME] [--max-files N] [--max-bytes N]");
    for (arg = 3; arg < argc; arg += 2) {
        const char *value = argv[arg + 1];
        if (!strcmp(argv[arg], "--max-files")) max_files = number(value, UINT32_MAX);
        else if (!strcmp(argv[arg], "--max-bytes")) max_bytes = number(value, 128 * MIB);
        else if (!strcmp(argv[arg], "--prefix")) {
            if (!letter(*value)) fail("Invalid symbol prefix.");
            for (i = 1; value[i]; ++i)
                if (!letter(value[i]) && !digit(value[i])) fail("Invalid symbol prefix.");
            prefix = value;
        } else fail("Unknown option.");
    }
    /* Check the spelling before Win32 collapses traversal segments. */
    for (i = 0; argv[1][i]; ) {
        const char *part = argv[1] + i;
        size_t len = strcspn(part, "/\\");
        if ((len == 1 && part[0] == '.') ||
            (len == 2 && part[0] == '.' && part[1] == '.'))
            fail("Root traversal is forbidden.");
        i += len + (part[len] != 0);
    }
    walk(argv[1]);
    release_root();
    for (i = 0; i < count; ++i) if (!strcmp(assets[i].path, "/index.html")) found = 1;
    if (!found) fail("Missing root index.html.");
    qsort(assets, count, sizeof *assets, compare_assets);
    out = fopen(argv[2], "wb");
    if (!out) fail("Cannot open output.");
    emit(out);
    if (ferror(out) || fclose(out)) fail("Cannot write output.");
    for (i = 0; i < count; ++i) free(assets[i].bytes);
    free(assets);
    return 0;
}
