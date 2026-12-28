/*
 * test_runtime.c - standalone tests for runtime-re/ (ticket 064).
 *
 * Build (from the repository root), for example:
 *   tooling/tcc/tcc.exe -Iruntime-re -DPINO_TEST_JSON runtime-re/tests/test_runtime.c \
 *       runtime-re/pino_alloc.c runtime-re/pino_str.c runtime-re/pino_io.c runtime-re/pino_regex.c \
 *       runtime-re/pino_json.c -o test_runtime.exe
 * Add -DPINO_DEBUG_RC for the debug mode checks (poisoning, leak reports, use after free).
 * Omit -DPINO_TEST_JSON when linking only the base runtime (without pino_json.c).
 * Add -DPINO_TEST_ENCODING when linking pino_encoding.c.
 * Add -DPINO_THREADS -DPINO_TEST_THREADS with pino_threads.c and -pthread on POSIX.
 * Add -DPINO_TEST_NET with pino_net.c and, on Windows, ws2_32.def (TCC) or -lws2_32 (GCC).
 *
 * Panic and leak behaviour is verified in child processes: the test program runs itself
 * again with `--child <case>` and checks the exit code and the text written to stderr.
 */
#include "../pino_rt.h"
#ifdef PINO_TEST_ENCODING
#include "../pino_encoding.h"
#endif
#if defined(PINO_TEST_THREADS) || (defined(PINO_TEST_HTTP) && defined(PINO_THREADS))
#include "../pino_threads.h"
#endif
#ifdef PINO_TEST_HTTP
#include "../pino_http.h"
#endif
#include "../pino_regex.h"
#ifdef PINO_TEST_JSON
#include "../pino_json.h"
#endif
#ifdef PINO_TEST_NET
#include "../pino_net.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#endif

static int g_failures = 0;
static int g_checks = 0;
static const char* g_argv0 = NULL;

#define CHECK(cond)                                                       \
  do {                                                                    \
    g_checks++;                                                           \
    if (!(cond)) {                                                        \
      g_failures++;                                                       \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
    }                                                                     \
  } while (0)

#define LIT(s) PINO_STR_LIT(s)

static bool str_is(PinoString s, const char* expected) {
  size_t n = strlen(expected);
  return (size_t)pino_str_len(&s) == n && (n == 0 || memcmp(pino_str_data(&s), expected, n) == 0);
}

/* ------------------------------------------------------------------------- */
/* Child processes                                                            */
/* ------------------------------------------------------------------------- */

static int run_child(const char* name, char* err_text, size_t err_cap) {
  const char* tmp = getenv("TEMP");
  if (tmp == NULL) tmp = getenv("TMPDIR");
  if (tmp == NULL) tmp = "/tmp";
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char err_path[512];
  snprintf(err_path, sizeof err_path, "%s/pino_rt_child_%d_%s.txt", tmp, pid, name);
  char cmd[1536];
#ifdef _WIN32
  /* cmd.exe strips the outer pair of quotes, so wrap the whole command once more. */
  snprintf(cmd, sizeof cmd, "\"\"%s\" --child %s 2>\"%s\"\"", g_argv0, name, err_path);
#else
  snprintf(cmd, sizeof cmd, "\"%s\" --child %s 2>\"%s\"", g_argv0, name, err_path);
#endif
  int status = system(cmd);
  int code = status;
#ifndef _WIN32
  code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  err_text[0] = '\0';
  FILE* f = fopen(err_path, "rb");
  if (f != NULL) {
    size_t n = fread(err_text, 1, err_cap - 1, f);
    err_text[n] = '\0';
    fclose(f);
    remove(err_path);
  }
  return code;
}

static bool contains(const char* text, const char* needle) { return strstr(text, needle) != NULL; }

/* Runs a child that must panic with exit code 101 and print `message` and a location. */
static void expect_panic(const char* name, const char* message) {
  char err[4096];
  int code = run_child(name, err, sizeof err);
  if (code != 101 || !contains(err, message) || !contains(err, "thread 'main' panicked at '") ||
      !contains(err, "  at ")) {
    printf("child '%s' exit=%d stderr=<<%s>>\n", name, code, err);
  }
  CHECK(code == 101);
  CHECK(contains(err, "thread 'main' panicked at '"));
  CHECK(contains(err, message));
  CHECK(contains(err, "  at "));
  CHECK(contains(err, "test_runtime.c:"));
}

static void inner_fn(void) {
  PINO_FRAME_PUSH("inner");
  pino_panic_cstr_at("boom", PINO_HERE);
  PINO_FRAME_POP();
}

static void outer_fn(void) {
  PINO_FRAME_PUSH("outer");
  inner_fn();
  PINO_FRAME_POP();
}

/* Redirect only the child, leaving the harness streams and their modes intact. */
static int child_readline_stack(void) {
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char input[512];
  snprintf(input, sizeof input, "pino_rl_%d.in", pid);
  const char line22[] = "0123456789012345678901";
  const char line23[] = "01234567890123456789012";
  char line200[201];
  for (int i = 0; i < 200; i++) line200[i] = (char)('a' + (i % 26));
  line200[200] = '\0';

  FILE* f = fopen(input, "wb");
  if (!f) return 1;
  fprintf(f, "\r\n");
  fprintf(f, "a\n");
  fprintf(f, "hi\rthere\r\n");
  fprintf(f, "%s\n", line22);
  fprintf(f, "%s\r\n", line23);
  fprintf(f, "%s\n", line200);
  fprintf(f, "short"); /* EOF without newline */
  fclose(f);

  if (!freopen(input, "rb", stdin)) return 2;

  bool ok = true;
  PinoString out;
  uint64_t a0, f0;

  /* 1. Empty CRLF line: 0 allocs, 0 frees */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && str_is(out, "") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);

  /* 2. 1-byte line: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, "a") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);

  /* 3. Embedded CR and CRLF stripped: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, "hithere") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);

  /* 4. Exact 22-byte line: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, line22) &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);

  /* 5. Exact 23-byte line: spills directly to PinoStrBuf (single alloc), exact content, balanced alloc/free */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && !pino_str_is_inline(&out) && str_is(out, line23) &&
       pino_stat_alloc_count == a0 + 1;
  pino_str_release(out);
  ok = ok && pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0;

  /* 6. 200-byte line (triggers PinoStrBuf realloc): single alloc in release, exact content, balanced alloc/free */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && !pino_str_is_inline(&out) && str_is(out, line200);
#ifndef PINO_DEBUG_RC
  ok = ok && pino_stat_alloc_count == a0 + 1;
#endif
  pino_str_release(out);
  ok = ok && pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0;

  /* 7. Short line at EOF without newline: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, "short") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);

  /* 8. Immediate EOF: returns false, 0 allocs, 0 frees */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && !pino_readline(PINO_STR_EMPTY, &out) && str_is(out, "There is no more input to read.") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);

  fclose(stdin);
  remove(input);
  return ok ? 0 : 3;
}

static int child_raw_stdio(void) {
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char input[512], output[512], bytes[12000], actual[sizeof bytes];
  snprintf(input, sizeof input, "pino_raw_%d.in", pid);
  snprintf(output, sizeof output, "pino_raw_%d.out", pid);
  const char header[] = "Content-Length: 11976\r\n\r\n";
  memset(bytes, 'x', sizeof bytes);
  memcpy(bytes, header, sizeof header - 1);
  memcpy(bytes + sizeof bytes - 5, "\0\x1a\r\n!", 5);
  bytes[4095] = '\0';
  bytes[8192] = '\x1a';
  FILE* f = fopen(input, "wb");
  if (!f) return 1;
  size_t n = fwrite(bytes, 1, sizeof bytes, f);
  fclose(f);
  if (n != sizeof bytes || !freopen(input, "r", stdin) || !freopen(output, "w", stdout)) return 2;
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  bool ok = str_is(pino_read_stdin_bytes(0), "") && str_is(pino_read_stdin_bytes(-1), "");
  PinoString head = pino_read_stdin_bytes(sizeof header - 1);
  PinoString body = pino_read_stdin_bytes(sizeof bytes - sizeof header + 1 - 5);
  PinoString tail = pino_read_stdin_bytes(INT64_MAX);
  ok = ok && str_is(head, header) && !pino_str_is_inline(&body) &&
       pino_str_len(&body) == (int64_t)(sizeof bytes - sizeof header + 1 - 5) &&
       !memcmp(pino_str_data(&body), bytes + sizeof header - 1, (size_t)pino_str_len(&body)) &&
       pino_str_is_inline(&tail) && pino_str_len(&tail) == 5 && str_is(pino_read_stdin_bytes(1), "");
  pino_write_stdout_raw(head);
  pino_write_stdout_raw(body);
  pino_write_stdout_raw(tail);
  pino_str_release(head);
  pino_str_release(body);
  pino_str_release(tail);
  /* Observe the flush before closing stdout. */
  f = fopen(output, "rb");
  ok = ok && f && fread(actual, 1, sizeof actual, f) == sizeof bytes &&
       !memcmp(actual, bytes, sizeof bytes) && fgetc(f) == EOF;
  if (f) fclose(f);
  fclose(stdin);
  fclose(stdout);
  remove(input);
  remove(output);
  return ok && pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees ? 0 : 3;
}

/* Child entry points. Each one is expected to terminate the process. */
#ifdef PINO_TEST_THREADS
static void thread_child(const char* name);
#endif

static int child_main(const char* name) {
#ifdef PINO_TEST_THREADS
  if (strncmp(name, "thread_", 7) == 0) {
    thread_child(name);
    return 0;
  }
#endif
  PinoLoc loc = PINO_HERE;
  if (!strcmp(name, "builder_limit")) pino_sb_new(INT64_MAX);
  if (!strcmp(name, "raw_stdio")) return child_raw_stdio();
  if (!strcmp(name, "readline_stack")) return child_readline_stack();
  if (!strcmp(name, "byte_negative")) pino_str_byte_slice(LIT("abc"), -1, 1);
  if (!strcmp(name, "byte_reversed")) pino_str_byte_slice(LIT("abc"), 2, 1);
  if (!strcmp(name, "byte_past")) pino_str_byte_slice(LIT("abc"), 0, INT64_MAX);
  if (!strcmp(name, "byte_start")) pino_str_byte_slice(LIT("\xc3\xa9"), 1, 2);
  if (!strcmp(name, "byte_end")) pino_str_byte_slice(LIT("\xf0\x9f\x98\x80"), 0, 3);
  if (strcmp(name, "exit") == 0) {
    fputs("before exit", stderr);
    pino_exit(42);
  }
  if (strcmp(name, "div_zero") == 0) {
    volatile int64_t z = 0;
    return (int)pino_floordiv_i64(5, z, loc);
  } else if (strcmp(name, "mod_zero") == 0) {
    volatile int64_t z = 0;
    return (int)pino_floormod_i64(5, z, loc);
  } else if (strcmp(name, "div_overflow") == 0) {
    volatile int64_t m = INT64_MIN;
    return (int)pino_floordiv_i64(m, -1, loc);
  } else if (strcmp(name, "mod_overflow") == 0) {
    volatile int64_t m = INT64_MIN;
    return (int)pino_floormod_i64(m, -1, loc);
  } else if (strcmp(name, "div_zero_f64") == 0) {
    volatile double z = 0.0;
    return (int)pino_div_f64(1.0, z, loc);
  } else if (strcmp(name, "substring") == 0) {
    pino_str_substring(LIT("hello"), 3, 5, loc);
  } else if (strcmp(name, "get_rune") == 0) {
    pino_str_get_rune(LIT("abc"), 3, loc);
  } else if (strcmp(name, "vec_index") == 0) {
    pino_panic_vec_index(5, 3, loc);
  } else if (strcmp(name, "map_key") == 0) {
    pino_panic_map_key(LIT("\"x\""), loc);
  } else if (strcmp(name, "alias") == 0) {
    pino_panic_aliased_mut("enemies", "duel", loc);
  } else if (strcmp(name, "alias_fn") == 0) {
    pino_panic_aliased_mut("enemies", NULL, loc);
  } else if (strcmp(name, "stale") == 0) {
    pino_panic_stale_handle("world", loc);
  } else if (strcmp(name, "regex_bad") == 0) {
    pino_regex_compile(LIT("["), loc);
  } else if (strcmp(name, "user_panic") == 0) {
    outer_fn();
#ifdef PINO_DEBUG_RC
  } else if (strcmp(name, "leak") == 0) {
    putenv("PINO_FAIL_ON_LEAK=1");
    void* p = PINO_ALLOC(pino_cur_alloc, 24, "intentionally leaked test block");
    (void)p;
    return 0; /* leaves through the normal exit path, so the atexit leak report runs */
  } else if (strcmp(name, "cycle_leak") == 0) {
    putenv("PINO_FAIL_ON_LEAK=1");
    PinoRcHeader* h = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 7, PINO_FLAG_CYCLE_CANDIDATE, "closure cell");
    (void)h;
    return 0;
  } else if (strcmp(name, "use_after_free") == 0) {
    PinoRcHeader* h = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 1, 0, "test object");
    if (pino_rc_dec(h)) {
      pino_dealloc(pino_cur_alloc, h, 16);
    }
    pino_rc_inc(h);
    return 0;
  } else if (strcmp(name, "double_release") == 0) {
    PinoRcHeader* h = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 1, 0, "test object");
    if (pino_rc_dec(h)) {
      pino_dealloc(pino_cur_alloc, h, 16);
    }
    pino_rc_dec(h);
    return 0;
  } else if (strcmp(name, "double_free") == 0) {
    void* p = PINO_ALLOC(pino_cur_alloc, 16, "test block");
    pino_dealloc(pino_cur_alloc, p, 16);
    pino_dealloc(pino_cur_alloc, p, 16);
    return 0;
#endif
#ifdef PINO_STATS
  } else if (strcmp(name, "stats_smoke") == 0) {
    void* blk = PINO_ALLOC(pino_cur_alloc, 32, "stats block");
    blk = PINO_REALLOC(pino_cur_alloc, blk, 32, 64, "stats block");
    pino_dealloc(pino_cur_alloc, blk, 64);
    /* Short string (<= 22 bytes) uses SSO: 0 allocs, 0 RC ops. */
    PinoString sso = pino_str_from_bytes("hi", 2);
    PinoString sso2 = pino_str_retain(sso);
    pino_str_release(sso2);
    pino_str_release(sso);
    /* Long string (> 22 bytes) uses heap PinoStrBuf: 1 alloc, 1 free, 1 rc_inc, 2 rc_dec. */
    PinoString s = pino_str_from_bytes("hello world from pino stats smoke!", 34);
    PinoString s2 = pino_str_retain(s);
    pino_str_release(s2);
    pino_str_release(s);
    return 0;
#endif
  }
  return 0; /* reaching this means the expected panic did not happen */
}

/* ------------------------------------------------------------------------- */
/* Tests                                                                      */
/* ------------------------------------------------------------------------- */

static void test_layout(void) {
  CHECK(sizeof(PinoRcHeader) == 8);
  CHECK(sizeof(PinoHandle) == 8);
  CHECK(sizeof(PinoClosure) == 16);
  CHECK(sizeof(PinoString) == 24);
  CHECK(sizeof(PinoLoc) >= 16);
}

typedef struct {
  PinoRcHeader hdr;
  int64_t payload;
} TestObj;

static int g_counting_allocs = 0;
static int g_counting_frees = 0;

static void* counting_alloc(void* ctx, size_t size) {
  (void)ctx;
  g_counting_allocs++;
  return pino_sys_alloc.alloc(NULL, size);
}
static void* counting_realloc(void* ctx, void* p, size_t o, size_t n) {
  (void)ctx;
  return pino_sys_alloc.realloc(NULL, p, o, n);
}
static void counting_dealloc(void* ctx, void* p, size_t size) {
  (void)ctx;
  g_counting_frees++;
  pino_sys_alloc.dealloc(NULL, p, size);
}

static void test_rc_and_allocator(void) {
  /* regular count */
  TestObj* o = (TestObj*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(TestObj), 5, 0, "TestObj");
  CHECK(o->hdr.rc == 1 && o->hdr.type_id == 5);
  pino_rc_inc(&o->hdr);
  CHECK(o->hdr.rc == 2);
  CHECK(!pino_rc_dec(&o->hdr));
  CHECK(o->hdr.rc == 1);
  CHECK(pino_rc_dec(&o->hdr));
  CHECK(o->hdr.rc == 0);
  pino_dealloc(pino_cur_alloc, o, sizeof(TestObj));

  /* immortal singleton: never changes, never reaches zero */
  static TestObj immortal = {PINO_RC_IMMORTAL_HDR, 0};
  pino_rc_inc(&immortal.hdr);
  CHECK(immortal.hdr.rc == PINO_RC_IMMORTAL);
  CHECK(!pino_rc_dec(&immortal.hdr));
  CHECK(immortal.hdr.rc == PINO_RC_IMMORTAL);

  /* arena object: rc == 0 means no counting at all */
  TestObj arena = {{PINO_RC_ARENA, PINO_FLAG_ARENA, 0}, 0};
  pino_rc_inc(&arena.hdr);
  CHECK(arena.hdr.rc == 0);
  CHECK(!pino_rc_dec(&arena.hdr));
  CHECK(arena.hdr.rc == 0);

  /* atomic (negative) count: -rc is the number of references */
  TestObj* a = (TestObj*)PINO_RC_ALLOC(pino_cur_alloc, sizeof(TestObj), 6, PINO_FLAG_ATOMIC, "TestObj");
  a->hdr.rc = -1;
  pino_rc_inc(&a->hdr);
  CHECK(a->hdr.rc == -2);
  CHECK(!pino_rc_dec(&a->hdr));
  CHECK(a->hdr.rc == -1);
  CHECK(pino_rc_dec(&a->hdr));
  CHECK(a->hdr.rc == 0);
  pino_dealloc(pino_cur_alloc, a, sizeof(TestObj));

  /* a pluggable allocator is really used, and the statistics follow */
  static PinoAlloc counting = {counting_alloc, counting_realloc, counting_dealloc, NULL};
  uint64_t before_allocs = pino_stat_alloc_count;
  void* blk = PINO_ALLOC(&counting, 100, "counted block");
  CHECK(g_counting_allocs == 1);
  CHECK(pino_stat_alloc_count == before_allocs + 1);
  blk = PINO_REALLOC(&counting, blk, 100, 200, "counted block");
  pino_dealloc(&counting, blk, 200);
#ifndef PINO_DEBUG_RC
  CHECK(g_counting_frees >= 1); /* debug mode holds freed blocks in quarantine first */
#endif

  /* the runtime itself allocates through pino_cur_alloc (heap strings > 22B; short strings use SSO) */
  PinoAlloc* saved = pino_cur_alloc;
  int allocs_seen = g_counting_allocs;
  pino_cur_alloc = &counting;
  PinoString short_s = pino_str_from_bytes("through the plug", 16);
  CHECK(pino_str_is_inline(&short_s));
  CHECK(g_counting_allocs == allocs_seen);
  pino_str_release(short_s);
  PinoString s = pino_str_from_bytes("through the pluggable allocator!", 32);
  CHECK(!pino_str_is_inline(&s));
  CHECK(g_counting_allocs == allocs_seen + 1);
  pino_str_release(s);
  pino_cur_alloc = saved;
}

static void test_small_freelist(void) {
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif

  /* Exercise every small size class (16, 32, 48, 64, 96, 128) plus >128 fallback. */
  const size_t sizes[9] = {1u, 16u, 24u, 32u, 48u, 64u, 80u, 128u, 256u};
  for (int i = 0; i < 9; i++) {
    size_t sz = sizes[i];
    unsigned char* p1 = (unsigned char*)PINO_ALLOC(pino_cur_alloc, sz, "fl class test");
    CHECK(p1 != NULL);
    memset(p1, (int)(0xA0 + i), sz);
    pino_dealloc(pino_cur_alloc, p1, sz);

    unsigned char* p2 = (unsigned char*)PINO_ALLOC(pino_cur_alloc, sz, "fl class reuse");
    CHECK(p2 != NULL);
#if !defined(PINO_DEBUG_RC) && !defined(__SANITIZE_ADDRESS__)
    if (sz <= 128u) {
      CHECK(p2 == p1); /* LIFO free-list reuse */
    }
#endif
    memset(p2, (int)(0x50 + i), sz);
    pino_dealloc(pino_cur_alloc, p2, sz);
  }

  /* Slab exhaustion and refill (>256 concurrent 32-byte blocks). */
  enum { NSLOTS = 320 };
  uint64_t* blocks[NSLOTS];
  for (int i = 0; i < NSLOTS; i++) {
    blocks[i] = (uint64_t*)PINO_ALLOC(pino_cur_alloc, 32u, "fl slab refill");
    CHECK(blocks[i] != NULL);
    blocks[i][0] = (uint64_t)i * 0x10001ull + 7ull;
    blocks[i][3] = (uint64_t)(NSLOTS - i);
  }
  int intact = 1;
  for (int i = 0; i < NSLOTS; i++) {
    if (blocks[i][0] != (uint64_t)i * 0x10001ull + 7ull || blocks[i][3] != (uint64_t)(NSLOTS - i)) {
      intact = 0;
    }
  }
  CHECK(intact);
  for (int i = 0; i < NSLOTS; i++) {
    pino_dealloc(pino_cur_alloc, blocks[i], 32u);
  }

  /* Cross-class realloc: same class, small->small, small->large, large->large, large->small. */
  unsigned char* r = (unsigned char*)PINO_ALLOC(pino_cur_alloc, 12u, "fl realloc");
  for (int i = 0; i < 12; i++) r[i] = (unsigned char)(i + 1);
  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 12u, 16u, "fl realloc same");
  int ok = 1;
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 16u, 64u, "fl realloc grow small");
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  for (int i = 12; i < 64; i++) r[i] = (unsigned char)(i + 3);
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 64u, 256u, "fl realloc small->large");
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  for (int i = 12; i < 64; i++) {
    if (r[i] != (unsigned char)(i + 3)) ok = 0;
  }
  for (int i = 64; i < 256; i++) r[i] = (unsigned char)(i & 0xFF);
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 256u, 512u, "fl realloc large->large");
  for (int i = 64; i < 256; i++) {
    if (r[i] != (unsigned char)(i & 0xFF)) ok = 0;
  }
  CHECK(ok);

  r = (unsigned char*)PINO_REALLOC(pino_cur_alloc, r, 512u, 24u, "fl realloc large->small");
  for (int i = 0; i < 12; i++) {
    if (r[i] != (unsigned char)(i + 1)) ok = 0;
  }
  for (int i = 12; i < 24; i++) {
    if (r[i] != (unsigned char)(i + 3)) ok = 0;
  }
  CHECK(ok);
  pino_dealloc(pino_cur_alloc, r, 24u);

  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes == live_before);
#endif
}

#if defined(__SANITIZE_ADDRESS__)
#define TEST_PINO_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define TEST_PINO_HAS_ASAN 1
#endif
#endif

#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
extern size_t pino_fl_live_slab_count(void);
#endif

static void test_freelist_slab_reclaim(void) {
  enum { SPIKE_N = 10000, CLASS_COUNT = 6, MAX_IDLE_PER_CLASS = 2 };
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif
#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  size_t slabs_before = pino_fl_live_slab_count();
#endif

  uint64_t** ptrs = (uint64_t**)malloc((size_t)SPIKE_N * sizeof(uint64_t*));
  CHECK(ptrs != NULL);

  /* Allocate 10,000 32-byte objects (~40 slabs at 254 slots/slab). */
  for (int i = 0; i < SPIKE_N; i++) {
    ptrs[i] = (uint64_t*)PINO_ALLOC(pino_cur_alloc, 32u, "fl reclaim spike");
    CHECK(ptrs[i] != NULL);
    ptrs[i][0] = (uint64_t)i * 0x9E3779B97F4A7C15ull + 13ull;
    ptrs[i][3] = (uint64_t)(SPIKE_N - i);
  }

#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  size_t peak_slabs = pino_fl_live_slab_count();
  CHECK(peak_slabs >= slabs_before + 30u);
#endif

  /* Verify all 10,000 objects are intact (no slab header corruption or aliasing). */
  int intact = 1;
  for (int i = 0; i < SPIKE_N; i++) {
    if (ptrs[i][0] != (uint64_t)i * 0x9E3779B97F4A7C15ull + 13ull || ptrs[i][3] != (uint64_t)(SPIKE_N - i)) {
      intact = 0;
    }
  }
  CHECK(intact);

  /* Free every other object, re-allocate them to exercise partial-slab reuse, then verify. */
  for (int i = 1; i < SPIKE_N; i += 2) {
    pino_dealloc(pino_cur_alloc, ptrs[i], 32u);
    ptrs[i] = NULL;
  }
  for (int i = 1; i < SPIKE_N; i += 2) {
    ptrs[i] = (uint64_t*)PINO_ALLOC(pino_cur_alloc, 32u, "fl reclaim reuse");
    CHECK(ptrs[i] != NULL);
    ptrs[i][0] = (uint64_t)i * 0x9E3779B97F4A7C15ull + 99ull;
    ptrs[i][3] = (uint64_t)(SPIKE_N + i);
  }
  int reused_ok = 1;
  for (int i = 0; i < SPIKE_N; i++) {
    uint64_t expected0 = (i % 2 == 0) ? ((uint64_t)i * 0x9E3779B97F4A7C15ull + 13ull)
                                      : ((uint64_t)i * 0x9E3779B97F4A7C15ull + 99ull);
    uint64_t expected3 = (i % 2 == 0) ? (uint64_t)(SPIKE_N - i) : (uint64_t)(SPIKE_N + i);
    if (ptrs[i][0] != expected0 || ptrs[i][3] != expected3) {
      reused_ok = 0;
    }
  }
  CHECK(reused_ok);

  /* Free all 10,000 objects: excess empty slabs must be reclaimed back to the OS. */
  for (int i = 0; i < SPIKE_N; i++) {
    pino_dealloc(pino_cur_alloc, ptrs[i], 32u);
  }
  free(ptrs);

#if !defined(PINO_DEBUG_RC) && !defined(TEST_PINO_HAS_ASAN)
  size_t after_slabs = pino_fl_live_slab_count();
  CHECK(after_slabs < peak_slabs);
  CHECK(after_slabs <= (size_t)(CLASS_COUNT * MAX_IDLE_PER_CLASS));
  CHECK(after_slabs <= slabs_before + (size_t)MAX_IDLE_PER_CLASS);
#endif

  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes == live_before);
#endif
}

static void test_strings(void) {
  /* length in runes */
  CHECK(pino_str_rune_len(LIT("Hello")) == 5);
  CHECK(pino_str_rune_len(LIT("\xF0\x9F\x8C\xB2")) == 1); /* U+1F332 */
  CHECK(pino_str_rune_len(LIT("h\xC3\xA9llo\xF0\x9F\x8C\xB2")) == 6);
  CHECK(pino_str_rune_len(PINO_STR_EMPTY) == 0);

  /* rune indexing */
  PinoString mixed = LIT("a\xF0\x9F\x8C\xB2" "b");
  CHECK(pino_str_get_rune(mixed, 0, PINO_HERE) == 'a');
  CHECK(pino_str_get_rune(mixed, 1, PINO_HERE) == 0x1F332);
  CHECK(pino_str_get_rune(mixed, 2, PINO_HERE) == 'b');

  /* short concatenation uses inline SSO: 0 heap allocs, O(1) ASCII, NUL-terminated inline */
  uint64_t allocs_before = pino_stat_alloc_count;
  PinoString hw = pino_str_concat(LIT("hello "), LIT("world"));
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(hw, "hello world"));
  CHECK(pino_str_is_inline(&hw));
  CHECK(pino_str_is_ascii(&hw));
  CHECK(pino_str_data(&hw)[pino_str_len(&hw)] == '\0');

  /* long concatenation (> 22 bytes) uses heap buffer with ASCII flag */
  PinoString long_hw = pino_str_concat(LIT("hello world from "), LIT("a heap string buffer"));
  CHECK(str_is(long_hw, "hello world from a heap string buffer"));
  CHECK(!pino_str_is_inline(&long_hw));
  CHECK(long_hw.u.heap.owner != NULL && long_hw.u.heap.owner->hdr.rc == 1);
  CHECK((long_hw.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
  CHECK(pino_str_data(&long_hw)[pino_str_len(&long_hw)] == '\0');

  /* short slice (<= 22 bytes) from a heap string becomes inline SSO: 0 allocs, 0 RC ops on parent */
  allocs_before = pino_stat_alloc_count;
  PinoString short_sub = pino_str_substring(long_hw, 6, 5, PINO_HERE);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(short_sub, "world"));
  CHECK(pino_str_is_inline(&short_sub));
  CHECK(long_hw.u.heap.owner->hdr.rc == 1);
  pino_str_release(short_sub);

  /* long slice (> 22 bytes) from a heap string is zero-copy: 0 allocs, shared owner, rc + 1 */
  allocs_before = pino_stat_alloc_count;
  PinoString sub = pino_str_substring(long_hw, 6, 31, PINO_HERE);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(sub, "world from a heap string buffer"));
  CHECK(!pino_str_is_inline(&sub));
  CHECK(sub.u.heap.owner == long_hw.u.heap.owner);
  CHECK(long_hw.u.heap.owner->hdr.rc == 2);
  CHECK(pino_str_data(&sub) == pino_str_data(&long_hw) + 6);
  PinoString sub0 = pino_str_substring(long_hw, 0, 0, PINO_HERE);
  CHECK(pino_str_len(&sub0) == 0);
  CHECK(long_hw.u.heap.owner->hdr.rc == 2); /* empty slice returns PINO_STR_EMPTY, 0 RC ops */
  pino_str_release(sub0);
  pino_str_release(sub);
  CHECK(long_hw.u.heap.owner->hdr.rc == 1);

  /* substring of a string with multi-byte runes (both inline SSO and heap) */
  PinoString emoji = pino_str_concat(LIT("a\xF0\x9F\x8C\xB2" "b\xF0\x9F\x8C\xB2"), LIT("c"));
  CHECK(pino_str_rune_len(emoji) == 5);
  CHECK(pino_str_is_inline(&emoji));
  CHECK(!pino_str_is_ascii(&emoji));
  allocs_before = pino_stat_alloc_count;
  PinoString mid = pino_str_substring(emoji, 1, 3, PINO_HERE);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&mid));
  CHECK(str_is(mid, "\xF0\x9F\x8C\xB2" "b\xF0\x9F\x8C\xB2"));
  PinoString tail = pino_str_substring(emoji, 4, 1, PINO_HERE);
  CHECK(str_is(tail, "c"));
  CHECK(pino_str_is_inline(&tail) && pino_str_is_ascii(&tail));
  pino_str_release(tail);
  pino_str_release(mid);
  CHECK(pino_str_index_of(emoji, LIT("b")) == 2);
  CHECK(pino_str_last_index_of(emoji, LIT("\xF0\x9F\x8C\xB2")) == 3);
  pino_str_release(emoji);

  /* concat variants */
  PinoString parts[3] = {LIT("a"), PINO_STR_EMPTY, LIT("bc")};
  allocs_before = pino_stat_alloc_count;
  PinoString cn = pino_str_concat_n(parts, 3);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&cn) && str_is(cn, "abc"));
  pino_str_release(cn);
  allocs_before = pino_stat_alloc_count;
  PinoString only = pino_str_concat(PINO_STR_EMPTY, long_hw); /* one non-empty part: shared, no copy */
  CHECK(pino_stat_alloc_count == allocs_before && only.u.heap.owner == long_hw.u.heap.owner);
  pino_str_release(only);
  allocs_before = pino_stat_alloc_count;
  PinoString cr = pino_str_concat_rune(LIT("x"), 0x1F332);
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&cr));
  CHECK(str_is(cr, "x\xF0\x9F\x8C\xB2"));
  pino_str_release(cr);
  allocs_before = pino_stat_alloc_count;
  PinoString rc = pino_rune_concat_str(0xE9, LIT("t"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rc));
  CHECK(str_is(rc, "\xC3\xA9" "t"));
  pino_str_release(rc);

  /* to_owned / clone / to_cstring */
  PinoString own = pino_str_to_owned(long_hw);
  CHECK(pino_str_eq(own, long_hw) && !pino_str_is_inline(&own) && own.u.heap.owner != long_hw.u.heap.owner);
  pino_str_release(own);
  allocs_before = pino_stat_alloc_count;
  PinoString cl = pino_str_clone(LIT("lit"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&cl) && str_is(cl, "lit"));
  pino_str_release(cl);
  PinoString lit_c = pino_str_to_cstring(LIT("abc"));
  CHECK(!pino_str_is_inline(&lit_c) && lit_c.u.heap.owner == NULL && pino_str_data(&lit_c)[pino_str_len(&lit_c)] == '\0');
  allocs_before = pino_stat_alloc_count;
  PinoString sso_c = pino_str_to_cstring(hw);
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&sso_c) && strcmp(pino_str_data(&sso_c), "hello world") == 0);
  pino_str_release(sso_c);
  /* long slice (> 22 bytes) not ending at NUL copies on to_cstring */
  PinoString slice = pino_str_substring(long_hw, 0, 24, PINO_HERE); /* followed by 'r', not NUL */
  CHECK(!pino_str_is_inline(&slice));
  PinoString slice_c = pino_str_to_cstring(slice);
  CHECK(!pino_str_is_inline(&slice_c) && slice_c.u.heap.owner != slice.u.heap.owner &&
        strcmp(pino_str_data(&slice_c), "hello world from a heap ") == 0);
  pino_str_release(slice_c);
  pino_str_release(slice);

  /* case mapping (short -> inline SSO 0 allocs; long -> heap) */
  allocs_before = pino_stat_alloc_count;
  PinoString lo = pino_str_lower(LIT("ABC \xC3\x80\xC3\x89 \xCE\x91 \xD0\x96"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&lo));
  CHECK(str_is(lo, "abc \xC3\xA0\xC3\xA9 \xCE\xB1 \xD0\xB6"));
  pino_str_release(lo);
  allocs_before = pino_stat_alloc_count;
  PinoString up = pino_str_upper(LIT("abc \xC3\xA0\xC3\xA9"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&up));
  CHECK(str_is(up, "ABC \xC3\x80\xC3\x89"));
  pino_str_release(up);
  /* ASCII fast path: short inline & long heap with PINO_FLAG_ASCII, plus mixed UTF-8 (E-acute, sharp-s) */
  allocs_before = pino_stat_alloc_count;
  PinoString lo_a = pino_str_lower(LIT("Hello, WORLD! 123"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&lo_a) && pino_str_is_ascii(&lo_a));
  CHECK(str_is(lo_a, "hello, world! 123"));
  PinoString up_a = pino_str_upper(lo_a);
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&up_a) && pino_str_is_ascii(&up_a));
  CHECK(str_is(up_a, "HELLO, WORLD! 123"));
  pino_str_release(up_a);
  pino_str_release(lo_a);
  PinoString long_ascii = pino_str_to_owned(LIT("AbCdEfGhIjKlMnOpQrStUvWxYz_0123456789"));
  CHECK(!pino_str_is_inline(&long_ascii) && pino_str_is_ascii(&long_ascii));
  PinoString long_lo = pino_str_lower(long_ascii);
  PinoString long_up = pino_str_upper(long_lo);
  CHECK(!pino_str_is_inline(&long_lo) && pino_str_is_ascii(&long_lo));
  CHECK(str_is(long_lo, "abcdefghijklmnopqrstuvwxyz_0123456789"));
  CHECK(!pino_str_is_inline(&long_up) && pino_str_is_ascii(&long_up));
  CHECK(str_is(long_up, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789"));
  pino_str_release(long_up);
  pino_str_release(long_lo);
  pino_str_release(long_ascii);
  PinoString mix_lo = pino_str_lower(LIT("A\xC3\x89z\xC3\x9F-X"));
  PinoString mix_up = pino_str_upper(mix_lo);
  CHECK(str_is(mix_lo, "a\xC3\xA9z\xC3\x9F-x"));
  CHECK(str_is(mix_up, "A\xC3\x89Z\xC3\x9F-X"));
  pino_str_release(mix_up);
  pino_str_release(mix_lo);
  PinoString long_mix = pino_str_to_owned(LIT("Prefix_AbC_\xC3\x89\xC3\x9F_Suffix_XyZ_12345"));
  PinoString long_mix_lo = pino_str_lower(long_mix);
  PinoString long_mix_up = pino_str_upper(long_mix_lo);
  CHECK(!pino_str_is_inline(&long_mix_lo) && !pino_str_is_ascii(&long_mix_lo));
  CHECK(str_is(long_mix_lo, "prefix_abc_\xC3\xA9\xC3\x9F_suffix_xyz_12345"));
  CHECK(!pino_str_is_inline(&long_mix_up) && !pino_str_is_ascii(&long_mix_up));
  CHECK(str_is(long_mix_up, "PREFIX_ABC_\xC3\x89\xC3\x9F_SUFFIX_XYZ_12345"));
  pino_str_release(long_mix_up);
  pino_str_release(long_mix_lo);
  pino_str_release(long_mix);
  /* SWAR map_case_ascii across lengths 0..40 with boundary ASCII bytes. */
  {
    static const unsigned char k_bounds[] = {'@', 'A', 'Z', '[', '`', 'a', 'z', '{', 0x00, 0x7F};
    const size_t nb = sizeof(k_bounds) / sizeof(k_bounds[0]);
    for (size_t shift = 0; shift < nb; shift++) {
      char raw[40];
      char exp_lo[40];
      char exp_up[40];
      for (size_t i = 0; i < 40; i++) {
        unsigned char c = k_bounds[(i + shift) % nb];
        raw[i] = (char)c;
        exp_lo[i] = (char)((c >= 'A' && c <= 'Z') ? (c + 32u) : c);
        exp_up[i] = (char)((c >= 'a' && c <= 'z') ? (c - 32u) : c);
      }
      for (int64_t len = 0; len <= 40; len++) {
        PinoString src = pino_str_from_bytes(raw, len);
        CHECK(pino_str_is_ascii(&src));
        PinoString l = pino_str_lower(src);
        PinoString u = pino_str_upper(src);
        CHECK(pino_str_is_ascii(&l) && pino_str_len(&l) == len);
        CHECK(pino_str_is_ascii(&u) && pino_str_len(&u) == len);
        CHECK(len == 0 || memcmp(pino_str_data(&l), exp_lo, (size_t)len) == 0);
        CHECK(len == 0 || memcmp(pino_str_data(&u), exp_up, (size_t)len) == 0);
        pino_str_release(u);
        pino_str_release(l);
        pino_str_release(src);
      }
    }
  }

  /* trim: short result -> inline SSO (0 allocs, 0 RC), long result -> zero-copy shared owner */
  PinoString padded = pino_str_concat(LIT("  \t padded text that exceeds twenty-two bytes \r\n"), LIT("."));
  allocs_before = pino_stat_alloc_count;
  PinoString cut = pino_str_substring(padded, 0, 48, PINO_HERE);
  PinoString t = pino_str_trim(cut);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(t, "padded text that exceeds twenty-two bytes"));
  CHECK(!pino_str_is_inline(&t) && t.u.heap.owner == padded.u.heap.owner);
  pino_str_release(t);
  pino_str_release(cut);
  PinoString short_trim = pino_str_trim(LIT("  \t hello \r\n"));
  CHECK(pino_str_is_inline(&short_trim) && str_is(short_trim, "hello"));
  pino_str_release(short_trim);
  PinoString ts = pino_str_trim_start(padded);
  CHECK(str_is(ts, "padded text that exceeds twenty-two bytes \r\n."));
  PinoString te = pino_str_trim_end(padded);
  CHECK(str_is(te, "  \t padded text that exceeds twenty-two bytes \r\n."));
  pino_str_release(te);
  pino_str_release(ts);
  pino_str_release(padded);

  /* searching */
  PinoString text = LIT("one two one");
  CHECK(pino_str_contains(text, LIT("two")) && !pino_str_contains(text, LIT("three")));
  CHECK(pino_str_contains(text, PINO_STR_EMPTY));
  CHECK(pino_str_starts_with(text, LIT("one")) && !pino_str_starts_with(text, LIT("two")));
  CHECK(pino_str_ends_with(text, LIT("one")) && !pino_str_ends_with(text, LIT("two")));
  CHECK(pino_str_index_of(text, LIT("one")) == 0);
  CHECK(pino_str_index_of(text, LIT("zzz")) == -1);
  CHECK(pino_str_last_index_of(text, LIT("one")) == 8);
  CHECK(pino_str_last_index_of(LIT("aaa"), LIT("aa")) == 1);
  CHECK(pino_str_last_index_of(text, LIT("zzz")) == -1);

  /* find_bytes edge cases: embedded NUL, 1-byte needle, end-of-haystack match, repeated prefix */
  CHECK(pino_str_index_of(text, LIT("o")) == 0);
  CHECK(pino_str_index_of(text, LIT("w")) == 5);
  CHECK(pino_str_index_of(text, LIT("e")) == 2);
  CHECK(pino_str_index_of(LIT("xyz!"), LIT("!")) == 3);
  CHECK(pino_str_index_of(LIT("xyz!"), LIT("?")) == -1);
  CHECK(pino_str_index_of(LIT("hello_end"), LIT("_end")) == 5);
  CHECK(!pino_str_contains(LIT("hello_en"), LIT("_end")));
  CHECK(pino_str_index_of(LIT("aaaaab"), LIT("aaab")) == 2);
  CHECK(pino_str_index_of(LIT("abababac"), LIT("abac")) == 4);
  CHECK(!pino_str_contains(LIT("abababab"), LIT("abac")));
  /* nl == 2 and nl >= 3 repeated-prefix needles */
  CHECK(pino_str_index_of(LIT("aaaaaXab"), LIT("ab")) == 6);
  CHECK(pino_str_index_of(LIT("aaaab"), LIT("ac")) == -1);
  CHECK(pino_str_index_of(LIT("aaaa"), LIT("aa")) == 0);
  CHECK(pino_str_index_of(LIT("aa"), LIT("ab")) == -1);
  CHECK(pino_str_index_of(LIT("aaaaaaaXaaab"), LIT("aaab")) == 8);
  CHECK(pino_str_index_of(LIT("aaaaaaaa"), LIT("aaab")) == -1);
  CHECK(pino_str_index_of(LIT("a\xC3\xA9""a\xC3\xA9""ab"), LIT("a\xC3\xA9""ab")) == 2);
  CHECK(pino_str_index_of(LIT("abXabXaba"), LIT("aba")) == 6);
  {
    const char nul_hay[] = "ab\0cd\0ef\xFF\0\x80z";
    PinoString nh = PINO_STR_STATIC(nul_hay, (int64_t)(sizeof(nul_hay) - 1));
    CHECK(pino_str_index_of(nh, LIT("\0")) == 2);
    CHECK(pino_str_index_of(nh, LIT("\0ef")) == 5);
    CHECK(!pino_str_contains(nh, LIT("\0eg")));
    CHECK(pino_str_index_of(nh, LIT("\xFF\0\x80z")) == 8);
    CHECK(pino_str_index_of(nh, LIT("z")) == 10); /* rune index: \x80 is a UTF-8 continuation byte */
    const char nul_rep[] = "a\0a\0ab";
    PinoString nr = PINO_STR_STATIC(nul_rep, (int64_t)(sizeof(nul_rep) - 1));
    CHECK(pino_str_index_of(nr, LIT("a\0ab")) == 2);
    CHECK(pino_str_contains(nr, LIT("ab")));
    CHECK(!pino_str_contains(nr, LIT("abc")));
  }

  /* replace */
  allocs_before = pino_stat_alloc_count;
  PinoString rep = pino_str_replace(text, LIT("one"), LIT("1"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rep));
  CHECK(str_is(rep, "1 two 1"));
  pino_str_release(rep);
  allocs_before = pino_stat_alloc_count;
  PinoString rep_eq = pino_str_replace(text, LIT("one"), LIT("ONE"));
  CHECK(pino_stat_alloc_count == allocs_before && pino_str_is_inline(&rep_eq));
  CHECK(str_is(rep_eq, "ONE two ONE"));
  pino_str_release(rep_eq);
  PinoString none = pino_str_replace(long_hw, LIT("zzz"), LIT("y"));
  CHECK(!pino_str_is_inline(&none) && none.u.heap.owner == long_hw.u.heap.owner);
  pino_str_release(none);
  PinoString del = pino_str_replace(LIT("a-b-c"), LIT("-"), PINO_STR_EMPTY);
  CHECK(pino_str_is_inline(&del) && str_is(del, "abc"));
  pino_str_release(del);
  /* single-pass replace: inline -> heap growth, heap equal-length, heap -> inline shrink, heap -> empty */
  PinoString grow_rep = pino_str_replace(LIT("aaaaaaaaaaaa"), LIT("a"), LIT("XYZ"));
  CHECK(!pino_str_is_inline(&grow_rep) && str_is(grow_rep, "XYZXYZXYZXYZXYZXYZXYZXYZXYZXYZXYZXYZ"));
  pino_str_release(grow_rep);
  PinoString eq_long = pino_str_replace(long_hw, LIT("world"), LIT("WORLD"));
  CHECK(!pino_str_is_inline(&eq_long) && str_is(eq_long, "hello WORLD from a heap string buffer"));
  pino_str_release(eq_long);
  PinoString shrink_rep = pino_str_replace(long_hw, LIT("hello world from a heap string "), LIT("ok:"));
  CHECK(pino_str_is_inline(&shrink_rep) && str_is(shrink_rep, "ok:buffer"));
  pino_str_release(shrink_rep);
  PinoString all_del = pino_str_replace(LIT("xxxxxx"), LIT("xx"), PINO_STR_EMPTY);
  CHECK(pino_str_len(&all_del) == 0 && !pino_str_is_inline(&all_del));
  pino_str_release(all_del);
  PinoString utf8_literal = LIT("hello\xc3\xa9");
  CHECK(!pino_str_is_ascii(&utf8_literal) && pino_str_rune_len(utf8_literal) == 6);
  for (int n = 0; n < 40; n++) {
    char bytes[40];
    memset(bytes, 'a', sizeof bytes);
    PinoString hay = PINO_STR_STATIC(bytes, n);
    CHECK(pino_str_last_index_of(hay, LIT("")) == n);
    CHECK(pino_str_last_index_of(hay, LIT("aaa")) == (n < 3 ? -1 : n - 3));
    CHECK(pino_str_last_index_of(hay, LIT("aab")) == -1);
    for (int pos = 0; pos < n; pos++) {
      const unsigned char markers[] = {0, 0x80, 0xff};
      for (size_t k = 0; k < sizeof markers; k++) {
        bytes[pos] = (char)markers[k];
        CHECK(pino_str_last_index_of(hay, PINO_STR_STATIC(bytes + pos, 1)) == pos);
        if (pos >= 2) CHECK(pino_str_last_index_of(hay, PINO_STR_STATIC(bytes + pos - 2, 3)) == pos - 2);
      }
      bytes[pos] = 'a';
    }
  }

  /* last_index_of single-byte and multi-byte fast paths */
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("a")) == 4);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("b")) == 3);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("z")) == -1);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("ba")) == 3);
  CHECK(pino_str_last_index_of(LIT("ababa"), LIT("ab")) == 2);
  CHECK(pino_str_last_index_of(LIT("ab"), LIT("abc")) == -1);

  /* 2-byte SWAR prefilter: repeated prefix with matching/non-matching last byte and UTF-8 rune offsets */
  {
    const char rep_hay[] = "axxxxxxxxxxxxxxxxxxxxxxxxxxxabcy";
    PinoString rh = PINO_STR_STATIC(rep_hay, (int64_t)(sizeof(rep_hay) - 1));
    CHECK(pino_str_last_index_of(rh, LIT("ab")) == 28);
    CHECK(pino_str_last_index_of(rh, LIT("ac")) == -1);
    CHECK(pino_str_last_index_of(rh, LIT("ay")) == -1);
    CHECK(pino_str_last_index_of(rh, LIT("ax")) == 0);
    CHECK(pino_str_last_index_of(rh, LIT("abc")) == 28);
    CHECK(pino_str_last_index_of(rh, LIT("axc")) == -1);
    CHECK(pino_str_last_index_of(rh, LIT("cy")) == 30);

    const char mid_diff[] = "aaaaaaaaaaaaaaaaabcaaaaaaaaaaaaz";
    PinoString md = PINO_STR_STATIC(mid_diff, (int64_t)(sizeof(mid_diff) - 1));
    CHECK(pino_str_last_index_of(md, LIT("az")) == 30);
    CHECK(pino_str_last_index_of(md, LIT("aaz")) == 29);
    CHECK(pino_str_last_index_of(md, LIT("axz")) == -1);
    CHECK(pino_str_last_index_of(md, LIT("abcz")) == -1);
    CHECK(pino_str_last_index_of(md, LIT("aaabc")) == 14);

    /* Non-ASCII repeated prefix with 2-byte SWAR window and rune count return. */
    PinoString u_hay = LIT("\xC3\xA9" "aaaaaaaaaaaaaaa\xF0\x9F\x8C\xB2" "aZaaaaaaaaaa");
    CHECK(pino_str_last_index_of(u_hay, LIT("aZ")) == 17);
    CHECK(pino_str_last_index_of(u_hay, LIT("a\xF0\x9F\x8C\xB2")) == 15);
    CHECK(pino_str_last_index_of(u_hay, LIT("aX")) == -1);
  }

  /* split: short parts are inline SSO (0 RC ops on parent), long parts share parent owner */
  PinoString csv = pino_str_concat(LIT("a,b,,"), LIT("this-segment-is-longer-than-22-bytes"));
  allocs_before = pino_stat_alloc_count;
  PinoVec_string* sp = pino_str_split(csv, LIT(","));
  CHECK(sp->len == 4);
  CHECK(pino_stat_alloc_count == allocs_before + 2); /* vector header + element array only */
  CHECK(str_is(sp->data[0], "a") && pino_str_is_inline(&sp->data[0]));
  CHECK(str_is(sp->data[1], "b") && pino_str_is_inline(&sp->data[1]));
  CHECK(pino_str_len(&sp->data[2]) == 0);
  CHECK(str_is(sp->data[3], "this-segment-is-longer-than-22-bytes") && !pino_str_is_inline(&sp->data[3]) &&
        sp->data[3].u.heap.owner == csv.u.heap.owner);
  CHECK(csv.u.heap.owner->hdr.rc == 2); /* only the long segment retains csv */
  pino_vec_string_release(sp);
  CHECK(csv.u.heap.owner->hdr.rc == 1);
  pino_str_release(csv);
  PinoVec_string* runes = pino_str_split(LIT("h\xC3\xA9y"), PINO_STR_EMPTY);
  CHECK(runes->len == 3 && str_is(runes->data[1], "\xC3\xA9") && pino_str_is_inline(&runes->data[1]));
  pino_vec_string_release(runes);
  PinoVec_string* nothing = pino_str_split(PINO_STR_EMPTY, LIT(","));
  CHECK(nothing->len == 0 && nothing->hdr.rc == PINO_RC_IMMORTAL);
  pino_vec_string_release(nothing);

  /* equality, ordering, hash */
  PinoString abc_copy = pino_str_to_owned(LIT("abc"));
  CHECK(pino_str_eq(LIT("abc"), abc_copy));
  pino_str_release(abc_copy);
  CHECK(!pino_str_eq(LIT("abc"), LIT("abd")));
  CHECK(pino_str_cmp(LIT("a"), LIT("b")) == -1);
  CHECK(pino_str_cmp(LIT("b"), LIT("a")) == 1);
  CHECK(pino_str_cmp(LIT("ab"), LIT("ab")) == 0);
  CHECK(pino_str_cmp(LIT("ab"), LIT("abc")) == -1);
  CHECK(pino_str_cmp(LIT("\xF0\x9F\x8C\xB2"), LIT("z")) == 1); /* code point order */
  CHECK(pino_str_hash(PINO_STR_EMPTY) == pino_str_hash(LIT("")));
  CHECK(pino_str_hash(LIT("a")) == pino_str_hash(pino_str_from_bytes("a", 1)));
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(LIT("b")));
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(PINO_STR_EMPTY));

  pino_str_release(long_hw);
  pino_str_release(hw);
}

static int64_t ref_count_runes(const char* p, int64_t len) {
  int64_t n = 0;
  for (int64_t i = 0; i < len; i++) {
    if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) n++;
  }
  return n;
}

static int64_t ref_rune_to_byte(const char* p, int64_t len, int64_t rune_index) {
  int64_t seen = 0;
  for (int64_t i = 0; i < len; i++) {
    if ((((unsigned char)p[i]) & 0xC0u) != 0x80u) {
      if (seen == rune_index) return i;
      seen++;
    }
  }
  return len;
}

static void test_utf8_swar_boundaries(void) {
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;

  const char* glyphs[4] = {
      "x",                    /* 1-byte */
      "\xC3\xA9",             /* 2-byte U+00E9 */
      "\xE2\x82\xAC",         /* 3-byte U+20AC */
      "\xF0\x9F\x8C\xB2"      /* 4-byte U+1F332 */
  };
  const int widths[4] = {1, 2, 3, 4};

  /* 1/2/3/4-byte runes crossing every 8-byte boundary across offsets 0..39. */
  char buf[160];
  for (int gi = 0; gi < 4; gi++) {
    const char* g = glyphs[gi];
    int w = widths[gi];
    for (int pad = 0; pad <= 39; pad++) {
      int pos = 0;
      for (int i = 0; i < pad; i++) buf[pos++] = (char)('a' + (i % 26));
      for (int r = 0; r < 6; r++) {
        memcpy(buf + pos, g, (size_t)w);
        pos += w;
      }
      /* Ensure a non-ASCII byte is present even for gi == 0 to force the SWAR path. */
      if (gi == 0) {
        memcpy(buf + pos, "\xC3\xA9", 2);
        pos += 2;
      }
      buf[pos++] = 'Z';
      buf[pos] = '\0';

      PinoString s = pino_str_from_bytes(buf, pos);
      int64_t expected_runes = ref_count_runes(buf, pos);
      CHECK(pino_str_rune_len(s) == expected_runes);

      for (int64_t ri = 0; ri < expected_runes; ri++) {
        int64_t off = ref_rune_to_byte(buf, pos, ri);
        int used = 0;
        int32_t expected_r = pino_utf8_decode(buf + off, buf + pos, &used);
        CHECK(pino_str_get_rune(s, ri, PINO_HERE) == expected_r);
      }

      /* Exercise substring across start/end 8-byte boundaries. */
      int64_t start = pad > 2 ? pad - 2 : 0;
      int64_t sub_len = expected_runes - start > 5 ? 5 : expected_runes - start;
      PinoString sub = pino_str_substring(s, start, sub_len, PINO_HERE);
      int64_t b0 = ref_rune_to_byte(buf, pos, start);
      int64_t b1 = ref_rune_to_byte(buf, pos, start + sub_len);
      CHECK(pino_str_len(&sub) == b1 - b0);
      CHECK(memcmp(pino_str_data(&sub), buf + b0, (size_t)(b1 - b0)) == 0);
      pino_str_release(sub);

      /* index_of / last_index_of count runes via SWAR count_runes. */
      CHECK(pino_str_index_of(s, LIT("Z")) == expected_runes - 1);
      CHECK(pino_str_last_index_of(s, LIT("Z")) == expected_runes - 1);
      pino_str_release(s);
    }
  }

  /* Mixed 1/2/3/4-byte pattern starting at offsets 0..15 with lengths 0..64. */
  const char mixed[] = "a\xC3\xA9" "b\xE2\x82\xAC" "c\xF0\x9F\x8C\xB2" "d\xC3\xA9\xE2\x82\xAC\xF0\x9F\x8C\xB2"
                       "0123456789\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xC3\xA9\xE2\x82\xAC" "xyz\xC3\xA9\xE2\x82\xAC";
  int mixed_len = (int)sizeof(mixed) - 1;
  PinoString ms = pino_str_from_bytes(mixed, mixed_len);
  int64_t mr = ref_count_runes(mixed, mixed_len);
  CHECK(pino_str_rune_len(ms) == mr);
  for (int64_t ri = 0; ri < mr; ri++) {
    int64_t off = ref_rune_to_byte(mixed, mixed_len, ri);
    int used = 0;
    CHECK(pino_str_get_rune(ms, ri, PINO_HERE) == pino_utf8_decode(mixed + off, mixed + mixed_len, &used));
  }
  pino_str_release(ms);

  /* Continuation-only 8-byte chunk edge case (chunk_runes == 0). */
  for (int pad = 0; pad <= 9; pad++) {
    int pos = 0;
    for (int i = 0; i < pad; i++) buf[pos++] = 'A';
    for (int i = 0; i < 16; i++) buf[pos++] = (char)(0x80u + (unsigned)i);
    buf[pos++] = 'B';
    PinoString cs = pino_str_from_bytes(buf, pos);
    CHECK(pino_str_rune_len(cs) == pad + 1);
    CHECK(pino_str_get_rune(cs, pad, PINO_HERE) == 'B');
    pino_str_release(cs);
  }

  /* Leading continuation-only chunk before first rune. */
  memset(buf, 0x80, 16);
  buf[16] = 'Q';
  PinoString lead_cont = pino_str_from_bytes(buf, 17);
  CHECK(pino_str_rune_len(lead_cont) == 1);
  CHECK(pino_str_get_rune(lead_cont, 0, PINO_HERE) == 'Q');
  pino_str_release(lead_cont);

  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
}

static void test_string_append_owned(void) {
  /* 1. Empty left / empty right */
  PinoString e1 = pino_str_append_owned(PINO_STR_EMPTY, LIT("abc"));
  CHECK(str_is(e1, "abc") && !pino_str_is_inline(&e1) && e1.u.heap.owner == NULL);
  PinoString e2 = pino_str_append_owned(e1, PINO_STR_EMPTY);
  CHECK(str_is(e2, "abc") && !pino_str_is_inline(&e2) && e2.u.heap.owner == NULL);

  /* 2. Short append stays inline SSO (0 heap allocs), then promotes cleanly at > 22 bytes */
  uint64_t allocs_before = pino_stat_alloc_count;
  PinoString s = pino_str_append_owned(LIT("hi"), LIT("!"));
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(s, "hi!") && pino_str_is_inline(&s) && pino_str_is_ascii(&s));
  CHECK(pino_str_data(&s)[pino_str_len(&s)] == '\0');

  PinoString s_alias = pino_str_retain(s);
  s = pino_str_append_owned(s, LIT(" world"));
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(str_is(s, "hi! world") && pino_str_is_inline(&s) && pino_str_is_ascii(&s));
  CHECK(str_is(s_alias, "hi!")); /* value copy unaffected by inline append */
  pino_str_release(s_alias);

  /* 3. Promote inline (9B) + 16B = 25B -> heap PinoStrBuf with headroom, then extend in place */
  s = pino_str_append_owned(s, LIT("0123456789abcdef"));
  CHECK(str_is(s, "hi! world0123456789abcdef"));
  CHECK(!pino_str_is_inline(&s) && s.u.heap.owner != NULL && s.u.heap.owner->hdr.rc == 1);
  CHECK(s.u.heap.owner->used == 25 && pino_str_data(&s)[pino_str_len(&s)] == '\0');
  CHECK((s.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);

  PinoStrBuf* orig_owner = s.u.heap.owner;
  allocs_before = pino_stat_alloc_count;
  s = pino_str_append_owned(s, LIT("_fit"));
  CHECK(s.u.heap.owner == orig_owner && pino_stat_alloc_count == allocs_before);
  CHECK(str_is(s, "hi! world0123456789abcdef_fit"));

  /* 3b. Geometric growth >= 2x when heap capacity is exceeded */
  int64_t cap_before = s.u.heap.owner->cap;
  s = pino_str_append_owned(s, LIT("_0123456789abcdef0123456789abcdef"));
  CHECK(s.u.heap.owner->hdr.rc == 1 && s.u.heap.owner->cap >= cap_before * 2);
  CHECK(s.u.heap.owner->used == pino_str_len(&s) && pino_str_data(&s)[pino_str_len(&s)] == '\0');

  /* 4. Shared heap buffer (rc == 2) copies and leaves the other holder unchanged */
  PinoString saved = pino_str_retain(s);
  CHECK(s.u.heap.owner->hdr.rc == 2);
  PinoStrBuf* shared_owner = s.u.heap.owner;
  s = pino_str_append_owned(s, LIT("_next"));
  CHECK(s.u.heap.owner != shared_owner);
  CHECK(shared_owner->hdr.rc == 1 && saved.u.heap.owner == shared_owner);
  CHECK(str_is(saved, "hi! world0123456789abcdef_fit_0123456789abcdef0123456789abcdef"));
  CHECK(str_is(s, "hi! world0123456789abcdef_fit_0123456789abcdef0123456789abcdef_next"));
  pino_str_release(saved);

  /* 5. Self-append (a and b share owner, rc == 2) copies cleanly */
  PinoString dup_b = pino_str_retain(s);
  int64_t len_before = pino_str_len(&s);
  s = pino_str_append_owned(s, dup_b);
  pino_str_release(dup_b);
  CHECK(pino_str_len(&s) == len_before * 2);
  CHECK(s.u.heap.owner->hdr.rc == 1);

  /* 6. Non-ASCII append clears PINO_FLAG_ASCII so rune_len and indexing stay exact */
  CHECK((s.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
  s = pino_str_append_owned(s, LIT("\xF0\x9F\x8C\xB2"));
  CHECK((s.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) == 0);
  CHECK(pino_str_rune_len(s) == len_before * 2 + 1);
  CHECK(pino_str_get_rune(s, len_before * 2, PINO_HERE) == 0x1F332);
  pino_str_release(s);

  /* 7. Long slice ending BEFORE used copies even when rc == 1 */
  PinoString full = pino_str_concat(LIT("hello world from a long "), LIT("heap buffer tail"));
  PinoString head = pino_str_substring(full, 0, 24, PINO_HERE);
  pino_str_release(full);
  CHECK(!pino_str_is_inline(&head) && head.u.heap.owner->hdr.rc == 1 && head.u.heap.owner->used == 40);
  PinoStrBuf* head_owner = head.u.heap.owner;
  head = pino_str_append_owned(head, LIT("!"));
  CHECK(head.u.heap.owner != head_owner);
  CHECK(str_is(head, "hello world from a long !"));
  pino_str_release(head);

  /* 8. Long slice ending AT used with rc == 1 extends in place (including across realloc) */
  PinoString full2 = pino_str_append_owned(LIT("prefix: "), LIT("hello world from a long tail!!"));
  PinoString tail = pino_str_substring(full2, 8, 30, PINO_HERE);
  pino_str_release(full2);
  CHECK(!pino_str_is_inline(&tail) && tail.u.heap.owner->hdr.rc == 1 && tail.u.heap.owner->used == 38);
  PinoStrBuf* tail_owner = tail.u.heap.owner;
  tail = pino_str_append_owned(tail, LIT("!"));
  CHECK(tail.u.heap.owner == tail_owner);
  CHECK(str_is(tail, "hello world from a long tail!!!") && pino_str_data(&tail)[pino_str_len(&tail)] == '\0');
  tail = pino_str_append_owned(tail, LIT("_0123456789012345678901234567890123456789"));
  CHECK(str_is(tail, "hello world from a long tail!!!_0123456789012345678901234567890123456789"));
  CHECK(pino_str_data(&tail)[pino_str_len(&tail)] == '\0' && tail.u.heap.owner->hdr.rc == 1);
  pino_str_release(tail);
}

static const PinoString g_sso_static_init = PINO_STR_STATIC_INIT("static-init-ok", 14);

static void test_sso(void) {
  /* 1. Compile-time static initializer and PINO_STR_STATIC / PINO_STR_LIT / PINO_STR_EMPTY */
  CHECK(!pino_str_is_inline(&g_sso_static_init));
  CHECK(pino_str_len(&g_sso_static_init) == 14);
  CHECK(str_is(g_sso_static_init, "static-init-ok"));
  CHECK(pino_str_len_val(PINO_STR_LIT("rvalue-len")) == 10);
  CHECK(pino_str_len_val(PINO_STR_EMPTY) == 0);

  /* 2. {0} zero-initialized PinoString invariant: valid empty string, non-NULL "" */
  PinoString z = {0};
  uint64_t allocs_before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t inc_before = pino_stat_rc_inc_count;
  uint64_t dec_before = pino_stat_rc_dec_count;
#endif
  CHECK(!pino_str_is_inline(&z));
  CHECK(pino_str_len(&z) == 0);
  CHECK(pino_str_len_val(z) == 0);
  CHECK(pino_str_data(&z) != NULL);
  CHECK(pino_str_data(&z)[0] == '\0');
  CHECK(pino_str_is_ascii(&z));
  CHECK(pino_str_rune_len(z) == 0);
  CHECK(pino_str_first_rune(z) == 0);
  CHECK(pino_str_eq(z, PINO_STR_EMPTY));
  CHECK(pino_str_cmp(z, PINO_STR_EMPTY) == 0);
  CHECK(pino_str_hash(z) == pino_str_hash(PINO_STR_EMPTY));
  PinoString zc = pino_str_to_cstring(z);
  CHECK(pino_str_data(&zc) != NULL && pino_str_data(&zc)[0] == '\0');
  PinoString zr = pino_str_retain(z);
  pino_str_release(zr);
  pino_str_release(zc);
  CHECK(pino_stat_alloc_count == allocs_before);
#ifdef PINO_STATS
  CHECK(pino_stat_rc_inc_count == inc_before);
  CHECK(pino_stat_rc_dec_count == dec_before);
#endif

  /* 3. Boundary lengths: 0, 1, 21, 22 (inline SSO) and 23, 24, 100 (heap) for ASCII */
  const int lengths[] = {0, 1, 21, 22, 23, 24, 100};
  char buf[128];
  for (size_t li = 0; li < sizeof(lengths) / sizeof(lengths[0]); li++) {
    int n = lengths[li];
    for (int i = 0; i < n; i++) {
      buf[i] = (char)('a' + (i % 26));
    }
    buf[n] = '\0';

    uint64_t a0 = pino_stat_alloc_count;
#ifdef PINO_STATS
    uint64_t ri0 = pino_stat_rc_inc_count;
    uint64_t rd0 = pino_stat_rc_dec_count;
#endif
    PinoString s = pino_str_from_bytes(buf, n);
    CHECK(pino_str_len(&s) == n);
    CHECK(pino_str_rune_len(s) == n);
    CHECK(pino_str_is_ascii(&s));
    CHECK(pino_str_data(&s)[n] == '\0');
    CHECK(n == 0 || memcmp(pino_str_data(&s), buf, (size_t)n) == 0);
    PinoString cpy = pino_str_retain(s);
    CHECK(pino_str_eq(s, cpy));
    CHECK(pino_str_hash(s) == pino_str_hash(cpy));
    PinoString cs = pino_str_to_cstring(s);
    CHECK(strcmp(pino_str_data(&cs), buf) == 0);
    pino_str_release(cs);
    pino_str_release(cpy);
    pino_str_release(s);

    if (n == 0) {
      CHECK(!pino_str_is_inline(&s));
      CHECK(pino_stat_alloc_count == a0);
#ifdef PINO_STATS
      CHECK(pino_stat_rc_inc_count == ri0 && pino_stat_rc_dec_count == rd0);
#endif
    } else if (n <= (int)PINO_STR_INLINE_MAX) {
      CHECK(pino_str_is_inline(&s));
      CHECK(pino_stat_alloc_count == a0);
#ifdef PINO_STATS
      CHECK(pino_stat_rc_inc_count == ri0 && pino_stat_rc_dec_count == rd0);
#endif
    } else {
      CHECK(!pino_str_is_inline(&s));
      CHECK(pino_stat_alloc_count == a0 + 1);
#ifdef PINO_STATS
      CHECK(pino_stat_rc_inc_count == ri0 + 2 && pino_stat_rc_dec_count == rd0 + 3);
#endif
    }
  }

  /* 4. Multi-byte UTF-8 boundary: 21B, 22B (inline, non-ASCII), 23B, 24B (heap, non-ASCII) */
  /* 5 x 4-byte emoji (20B) + 1B = 21B; + 2B 'é' = 22B; + 3B '€' = 23B; + 4B emoji = 24B */
  const char* u21 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2" "a";
  const char* u22 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xC3\xA9";
  const char* u23 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xE2\x82\xAC";
  const char* u24 = "\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2\xF0\x9F\x8C\xB2";

  allocs_before = pino_stat_alloc_count;
  PinoString su21 = pino_str_from_bytes(u21, 21);
  PinoString su22 = pino_str_from_bytes(u22, 22);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&su21) && !pino_str_is_ascii(&su21) && pino_str_rune_len(su21) == 6);
  CHECK(pino_str_get_rune(su21, 5, PINO_HERE) == 'a');
  CHECK(pino_str_is_inline(&su22) && !pino_str_is_ascii(&su22) && pino_str_rune_len(su22) == 6);
  CHECK(pino_str_get_rune(su22, 5, PINO_HERE) == 0xE9);
  pino_str_release(su21);
  pino_str_release(su22);

  PinoString su23 = pino_str_from_bytes(u23, 23);
  PinoString su24 = pino_str_from_bytes(u24, 24);
  CHECK(!pino_str_is_inline(&su23) && !pino_str_is_ascii(&su23) && pino_str_rune_len(su23) == 6);
  CHECK(pino_str_get_rune(su23, 5, PINO_HERE) == 0x20AC);
  CHECK(!pino_str_is_inline(&su24) && !pino_str_is_ascii(&su24) && pino_str_rune_len(su24) == 6);
  CHECK(pino_str_get_rune(su24, 5, PINO_HERE) == 0x1F332);
  pino_str_release(su23);
  pino_str_release(su24);

  /* 5. Step-by-step append across 0..22 (0 allocs) -> 23 (promotion) -> 40 with alias snapshot */
  allocs_before = pino_stat_alloc_count;
  PinoString grow = PINO_STR_EMPTY;
  for (int i = 0; i < 22; i++) {
    char ch = (char)('0' + (i % 10));
    PinoString piece = pino_str_make_inline(&ch, 1);
    grow = pino_str_append_owned(grow, piece);
    CHECK(pino_str_is_inline(&grow) && pino_str_len(&grow) == i + 1);
  }
  CHECK(pino_stat_alloc_count == allocs_before);
  PinoString snap22 = pino_str_retain(grow);
  grow = pino_str_append_owned(grow, LIT("X"));
  CHECK(!pino_str_is_inline(&grow) && pino_str_len(&grow) == 23);
  CHECK(pino_stat_alloc_count == allocs_before + 1);
  CHECK(pino_str_is_inline(&snap22) && pino_str_len(&snap22) == 22);
  CHECK(str_is(snap22, "0123456789012345678901"));
  CHECK(str_is(grow, "0123456789012345678901X"));
  pino_str_release(snap22);
  pino_str_release(grow);

  /* 6. i64_to_str and rune_to_str are ALWAYS inline SSO (0 heap allocs, 0 RC ops) */
  allocs_before = pino_stat_alloc_count;
  PinoString imin = pino_i64_to_str(INT64_MIN);
  PinoString imax = pino_i64_to_str(INT64_MAX);
  PinoString r4 = pino_rune_to_str(0x1F332);
  CHECK(pino_stat_alloc_count == allocs_before);
  CHECK(pino_str_is_inline(&imin) && pino_str_is_ascii(&imin) && str_is(imin, "-9223372036854775808"));
  CHECK(pino_str_is_inline(&imax) && pino_str_is_ascii(&imax) && str_is(imax, "9223372036854775807"));
  CHECK(pino_str_is_inline(&r4) && !pino_str_is_ascii(&r4) && str_is(r4, "\xF0\x9F\x8C\xB2"));
  pino_str_release(imin);
  pino_str_release(imax);
  pino_str_release(r4);

  /* 7. pino_strbuf_seal_ascii: length 0, inline SSO (1, 22), heap (23, 64) */
  uint64_t seal_allocs = pino_stat_alloc_count;
  uint64_t seal_frees = pino_stat_dealloc_count;
  const int seal_lens[] = {0, 1, 22, 23, 64};
  for (size_t i = 0; i < sizeof(seal_lens) / sizeof(seal_lens[0]); i++) {
    int n = seal_lens[i];
    PinoStrBuf* sb = pino_strbuf_alloc(n);
    for (int j = 0; j < n; j++) sb->data[j] = (char)('A' + (j % 26));
    PinoString sealed = pino_strbuf_seal_ascii(sb, n);
    CHECK(pino_str_len(&sealed) == n);
    CHECK(pino_str_rune_len(sealed) == n);
    CHECK(pino_str_is_ascii(&sealed));
    CHECK(pino_str_data(&sealed)[n] == '\0');
    if (n == 0) {
      CHECK(!pino_str_is_inline(&sealed) && sealed.u.heap.owner == NULL);
    } else if (n <= (int)PINO_STR_INLINE_MAX) {
      CHECK(pino_str_is_inline(&sealed));
    } else {
      CHECK(!pino_str_is_inline(&sealed) && sealed.u.heap.owner != NULL);
      CHECK((sealed.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
    }
    pino_str_release(sealed);
  }
  CHECK(pino_stat_alloc_count - seal_allocs == pino_stat_dealloc_count - seal_frees);

  /* 8. SWAR bytes_are_ascii boundary tests: offsets 0..15, 23, 31, and tail bytes (1..7 mod 8). */
  {
    uint64_t ascii_allocs = pino_stat_alloc_count;
    uint64_t ascii_frees = pino_stat_dealloc_count;
    const int offsets[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 23, 31};
    char buf[48];
    /* Heap strings (> 22 B) go through pino_strbuf_seal -> bytes_are_ascii. */
    for (int len = 32; len <= 39; len++) {
      memset(buf, 'a', (size_t)len);
      PinoString clean = pino_str_from_bytes(buf, len);
      CHECK(!pino_str_is_inline(&clean) && pino_str_is_ascii(&clean));
      pino_str_release(clean);
      /* Non-ASCII at every tail byte for lengths 33..39 (1..7 mod 8). */
      for (int pos = 32; pos < len; pos++) {
        memset(buf, 'a', (size_t)len);
        buf[pos] = (char)0x80u;
        PinoString bad = pino_str_from_bytes(buf, len);
        CHECK(!pino_str_is_inline(&bad) && !pino_str_is_ascii(&bad));
        pino_str_release(bad);
      }
    }
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
      int pos = offsets[i];
      memset(buf, 'z', 32);
      buf[pos] = (char)0x80u;
      PinoString bad = pino_str_from_bytes(buf, 32);
      CHECK(!pino_str_is_inline(&bad) && !pino_str_is_ascii(&bad));
      pino_str_release(bad);
    }
    /* pino_str_append_owned calls bytes_are_ascii directly on non-flagged static slices of length 1..39. */
    memset(buf, 'm', sizeof buf);
    PinoString base24 = pino_str_from_bytes(buf, 24);
    for (int len = 1; len <= 39; len++) {
      memset(buf, 'x', (size_t)len);
      PinoString a_ok = pino_str_append_owned(pino_str_retain(base24), PINO_STR_STATIC(buf, len));
      CHECK(pino_str_is_ascii(&a_ok));
      pino_str_release(a_ok);
      buf[len - 1] = (char)0xC3u;
      PinoString a_bad = pino_str_append_owned(pino_str_retain(base24), PINO_STR_STATIC(buf, len));
      CHECK(!pino_str_is_ascii(&a_bad));
      pino_str_release(a_bad);
    }
    pino_str_release(base24);
    CHECK(pino_stat_alloc_count - ascii_allocs == pino_stat_dealloc_count - ascii_frees);
  }
}

static int popcount64(uint64_t x) {
  int c = 0;
  while (x != 0) {
    x &= x - 1u;
    c++;
  }
  return c;
}

static void test_string_hash(void) {
  /* 1. Determinism and empty-string representation parity ({0}, PINO_STR_EMPTY, inline empty, heap empty). */
  PinoString z = {0};
  PinoString inl0 = pino_str_make_inline("", 0);
  PinoString inl0_ascii = pino_str_make_inline_ascii("", 0);
  PinoStrBuf* hbuf0 = pino_strbuf_alloc(0);
  PinoString heap0 = pino_strbuf_seal(hbuf0, 0);
  uint64_t empty_h = pino_str_hash(PINO_STR_EMPTY);
  CHECK(pino_str_hash(z) == empty_h);
  CHECK(pino_str_hash(inl0) == empty_h);
  CHECK(pino_str_hash(inl0_ascii) == empty_h);
  CHECK(pino_str_hash(heap0) == empty_h);
  CHECK(pino_str_eq(z, inl0) && pino_str_eq(inl0, heap0));
  pino_str_release(heap0);

  /* 2. Exact SSO-vs-heap-vs-literal hash & equality parity across 1..64 bytes (ASCII and non-ASCII). */
  char buf[80];
  for (int pass = 0; pass < 2; pass++) {
    for (int len = 1; len <= 64; len++) {
      for (int i = 0; i < len; i++) {
        buf[i] = pass == 0 ? (char)('a' + ((i * 7 + len) % 26)) : (char)(0x80u + ((unsigned)(i * 13 + len) & 0x7Fu));
      }
      buf[len] = '\0';

      PinoString lit = pino_str_make_heap(NULL, buf, len);
      PinoStrBuf* hb = pino_strbuf_alloc(len);
      memcpy(hb->data, buf, (size_t)len);
      PinoString heap_s = pino_strbuf_seal(hb, len);
      PinoString from_b = pino_str_from_bytes(buf, len);

      uint64_t h_lit = pino_str_hash(lit);
      uint64_t h_heap = pino_str_hash(heap_s);
      uint64_t h_from = pino_str_hash(from_b);
      CHECK(h_lit == h_heap);
      CHECK(h_lit == h_from);
      CHECK(pino_str_eq(lit, heap_s));
      CHECK(pino_str_eq(lit, from_b));
      CHECK(pino_str_eq(heap_s, from_b));

      if ((uint64_t)len <= PINO_STR_INLINE_MAX) {
        CHECK(pino_str_is_inline(&from_b));
        PinoString inl_s = pass == 0 ? pino_str_make_inline_ascii(buf, (size_t)len)
                                     : pino_str_make_inline(buf, (size_t)len);
        CHECK(pino_str_hash(inl_s) == h_heap);
        CHECK(pino_str_hash(inl_s) == h_lit);
        CHECK(pino_str_eq(inl_s, heap_s));
        CHECK(pino_str_eq(inl_s, lit));
        CHECK(pino_str_eq(inl_s, from_b));
      }
      pino_str_release(from_b);
      pino_str_release(heap_s);
    }
  }

  /* 3. Length sensitivity on repeated/NUL bytes ("", "\0", "\0\0", ..., "a", "aa", "aaa"). */
  char zeros[16];
  memset(zeros, 0, sizeof zeros);
  uint64_t zero_hashes[10];
  for (int len = 0; len < 10; len++) {
    PinoString zs = pino_str_make_heap(NULL, zeros, len);
    zero_hashes[len] = pino_str_hash(zs);
    for (int prev = 0; prev < len; prev++) {
      CHECK(zero_hashes[len] != zero_hashes[prev]);
    }
  }
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(LIT("aa")));
  CHECK(pino_str_hash(LIT("aa")) != pino_str_hash(LIT("aaa")));
  CHECK(pino_str_hash(LIT("a")) != pino_str_hash(LIT("aaa")));

  /* 4. Avalanche sanity across 1..64 bytes: 1-bit flips flip ~32 bits on average. */
  const int av_lens[] = {1, 2, 3, 4, 5, 7, 8, 9, 12, 15, 16, 17, 22, 23, 24, 25, 31, 32, 48, 64};
  int total_flips = 0;
  int total_bits_changed = 0;
  int min_bits = 64;
  for (size_t li = 0; li < sizeof(av_lens) / sizeof(av_lens[0]); li++) {
    int len = av_lens[li];
    for (int i = 0; i < len; i++) {
      buf[i] = (char)('!' + ((i * 11 + len * 3) % 90));
    }
    PinoString base = pino_str_from_bytes(buf, len);
    uint64_t h_base = pino_str_hash(base);
    int positions[3] = {0, len / 2, len - 1};
    for (int pi = 0; pi < 3; pi++) {
      int pos = positions[pi];
      for (int bit = 0; bit < 8; bit++) {
        buf[pos] ^= (char)(1u << bit);
        PinoString mut_s = pino_str_from_bytes(buf, len);
        uint64_t h_mut = pino_str_hash(mut_s);
        pino_str_release(mut_s);
        buf[pos] ^= (char)(1u << bit);
        int diff = popcount64(h_base ^ h_mut);
        if (diff < min_bits) min_bits = diff;
        total_bits_changed += diff;
        total_flips++;
      }
    }
    pino_str_release(base);
  }
  CHECK(min_bits >= 12);
  CHECK(total_bits_changed * 10 >= total_flips * 280); /* avg >= 28.0 bits */
  CHECK(total_bits_changed * 10 <= total_flips * 360); /* avg <= 36.0 bits */

  /* 5. Collision & low-bit bucket distribution sanity on 2,000 word-count-style ASCII keys. */
  enum { NWORDS = 2000, NBUCKETS = 4096 };
  uint64_t* hashes = (uint64_t*)malloc((size_t)NWORDS * sizeof(uint64_t));
  unsigned char* seen = (unsigned char*)calloc((size_t)NBUCKETS, 1u);
  CHECK(hashes != NULL && seen != NULL);
  int distinct_buckets = 0;
  for (int i = 0; i < NWORDS; i++) {
    char wbuf[16];
    int n = snprintf(wbuf, sizeof wbuf, "word%04d", i);
    PinoString ws = pino_str_from_bytes(wbuf, n);
    uint64_t h = pino_str_hash(ws);
    pino_str_release(ws);
    hashes[i] = h;
    size_t b = (size_t)(h & (uint64_t)(NBUCKETS - 1));
    if (!seen[b]) {
      seen[b] = 1;
      distinct_buckets++;
    }
  }
  int exact_collisions = 0;
  for (int i = 0; i < NWORDS; i++) {
    for (int j = i + 1; j < NWORDS; j++) {
      if (hashes[i] == hashes[j]) exact_collisions++;
    }
  }
  CHECK(exact_collisions == 0);
  CHECK(distinct_buckets >= 1450); /* ideal random expectation for 2000 in 4096 is ~1582 */
  free(seen);
  free(hashes);
}

static void test_formatting(void) {
  PinoString s;
  s = pino_i64_to_str(0);
  CHECK(str_is(s, "0"));
  pino_str_release(s);
  s = pino_i64_to_str(-42);
  CHECK(str_is(s, "-42"));
  pino_str_release(s);
  s = pino_i64_to_str(INT64_MIN);
  CHECK(str_is(s, "-9223372036854775808"));
  pino_str_release(s);
  s = pino_i64_to_str(INT64_MAX);
  CHECK(str_is(s, "9223372036854775807"));
  pino_str_release(s);

  s = pino_f64_to_str(1.0);
  CHECK(str_is(s, "1.0"));
  pino_str_release(s);
  s = pino_f64_to_str(42.0);
  CHECK(str_is(s, "42.0"));
  pino_str_release(s);
  s = pino_f64_to_str(-3.0);
  CHECK(str_is(s, "-3.0"));
  pino_str_release(s);
  s = pino_f64_to_str(3.14159);
  CHECK(str_is(s, "3.14159"));
  pino_str_release(s);
  s = pino_f64_to_str(0.1);
  CHECK(str_is(s, "0.1"));
  pino_str_release(s);
  s = pino_f64_to_str(-0.005);
  CHECK(str_is(s, "-0.005"));
  pino_str_release(s);
  s = pino_f64_to_str(1e20);
  CHECK(str_is(s, "1E+20"));
  pino_str_release(s);
  s = pino_f64_to_str(1e17);
  CHECK(str_is(s, "1E+17"));
  pino_str_release(s);
  s = pino_f64_to_str(1e16);
  CHECK(str_is(s, "10000000000000000.0"));
  pino_str_release(s);
  s = pino_f64_to_str(1e15);
  CHECK(str_is(s, "1000000000000000.0"));
  pino_str_release(s);
  s = pino_f64_to_str(1e14);
  CHECK(str_is(s, "100000000000000.0"));
  pino_str_release(s);
  s = pino_f64_to_str(123456789012345680.0);
  CHECK(str_is(s, "1.2345678901234568E+17"));
  pino_str_release(s);
  s = pino_f64_to_str(0.0001);
  CHECK(str_is(s, "0.0001"));
  pino_str_release(s);
  s = pino_f64_to_str(0.00001);
  CHECK(str_is(s, "1E-05"));
  pino_str_release(s);
  s = pino_f64_to_str(1.5e-7);
  CHECK(str_is(s, "1.5E-07"));
  pino_str_release(s);
  s = pino_f64_to_str(0.1 + 0.2);
  CHECK(str_is(s, "0.30000000000000004"));
  pino_str_release(s);
  s = pino_f64_to_str(-0.0);
  CHECK(str_is(s, "-0.0"));
  pino_str_release(s);
  s = pino_f64_to_str(3.0);
  CHECK(str_is(s, "3.0"));
  pino_str_release(s);
  s = pino_f64_to_str(2.5);
  CHECK(str_is(s, "2.5"));
  pino_str_release(s);

  uint64_t allocs = pino_stat_alloc_count;
  CHECK(str_is(pino_bool_to_str(true), "true"));
  CHECK(str_is(pino_bool_to_str(false), "false"));
  CHECK(pino_stat_alloc_count == allocs); /* static literals */

  s = pino_rune_to_str(0x1F332);
  CHECK(str_is(s, "\xF0\x9F\x8C\xB2"));
  pino_str_release(s);
  s = pino_rune_to_str('x');
  CHECK(str_is(s, "x"));
  pino_str_release(s);

  PinoHandle h = {3, 7};
  s = pino_handle_to_str(h);
  CHECK(str_is(s, "Handle(3, 7)"));
  pino_str_release(s);

  int64_t iv = 0;
  CHECK(pino_parse_int(LIT("42"), &iv) && iv == 42);
  CHECK(pino_parse_int(LIT("  -7 "), &iv) && iv == -7);
  CHECK(pino_parse_int(LIT("9223372036854775807"), &iv) && iv == INT64_MAX);
  CHECK(!pino_parse_int(LIT("9223372036854775808"), &iv));
  CHECK(!pino_parse_int(LIT("abc"), &iv));
  CHECK(!pino_parse_int(LIT("12abc"), &iv));
  CHECK(!pino_parse_int(LIT("1.5"), &iv));
  CHECK(!pino_parse_int(PINO_STR_EMPTY, &iv));
  double fv = 0.0;
  CHECK(pino_parse_float(LIT("3.5"), &fv) && fv == 3.5);
  CHECK(pino_parse_float(LIT("1e3"), &fv) && fv == 1000.0);
  CHECK(pino_parse_float(LIT(" -0.25 "), &fv) && fv == -0.25);
  CHECK(!pino_parse_float(LIT("abc"), &fv));
  CHECK(!pino_parse_float(LIT("1.5x"), &fv));
  CHECK(!pino_parse_float(LIT("inf"), &fv));
  CHECK(!pino_parse_float(PINO_STR_EMPTY, &fv));

  CHECK(pino_str_first_rune(LIT("\xF0\x9F\x8C\xB2yz")) == 0x1F332);
  CHECK(pino_str_first_rune(LIT("A")) == 'A');
}

static void check_regex_matches(PinoString pattern, PinoString text, int64_t expected, const char* first) {
  PinoRegex* re = pino_regex_compile(pattern, PINO_HERE);
  int64_t count = pino_regex_count(re, text);
  PinoVec_string* all = pino_regex_find_all(re, text);
  CHECK(count == expected && count == all->len);
  CHECK(pino_regex_has_match(re, text) == (expected != 0));
  if (expected == 0) {
    CHECK(all == &pino_vec_string_empty);
  } else {
    CHECK(all->len > 0 && str_is(all->data[0], first));
  }
  pino_vec_string_release(all);
  pino_regex_release(re);
}

static void test_regex_count(void) {
  PinoString email = LIT("\\w+@\\w+\\.com");
  check_regex_matches(email, LIT("a@b@c.com"), 1, "b@c.com");
  check_regex_matches(email, LIT("@@@.com"), 0, NULL);
  check_regex_matches(email, LIT("x@.com a@b.co invalid@@x.com"), 0, NULL);
  check_regex_matches(email, LIT("@@foo_bar@baz.comx@y.com"), 2, "foo_bar@baz.com");
  check_regex_matches(email, LIT("\xC3\xA9" "a@b.com\xC3\xA9" "_@0.com"), 2, "a@b.com");
  PinoRegex* nul = pino_regex_compile(LIT("[a-z]+\\x00!"), PINO_HERE);
  PinoVec_string* binary = pino_regex_find_all(nul, LIT("9abc\0!"));
  CHECK(pino_regex_count(nul, LIT("9abc\0!")) == 1 && binary->len == 1);
  CHECK(binary->len == 1 && pino_str_eq(binary->data[0], LIT("abc\0!")));
  pino_vec_string_release(binary);
  pino_regex_release(nul);
  check_regex_matches(LIT("[a@]+@x"), LIT("a@@x"), 1, "a@@x");
  check_regex_matches(LIT("[a-z]+@(?:b|bc)"), LIT("aa@bc"), 1, "aa@b");
  check_regex_matches(LIT("[a-z]+@.*?x"), LIT("aa@bb@xx"), 1, "aa@bb@x");
  check_regex_matches(LIT("[a-z]+(?:@x)?"), LIT("abc def@x"), 2, "abc");
  check_regex_matches(LIT("[a-z]+@x|[0-9]+"), LIT("123 abc@x"), 2, "123");
  check_regex_matches(LIT("[a-z\xC3\xA9]+@x"), LIT("\xC3\xA9" "a@x"), 1, "\xC3\xA9" "a@x");
  check_regex_matches(LIT("(?i)[a-z]+x"), LIT("aX"), 1, "aX");
  check_regex_matches(LIT("(?i)\\w+@\\w+\\.com"), LIT("Ab@cd.CoM"), 1, "Ab@cd.CoM");
  check_regex_matches(LIT("(?m)^"), LIT("a\nb\n"), 3, "");
  check_regex_matches(LIT("(?m)$"), LIT("a\nb\n"), 3, "");
  check_regex_matches(LIT("^"), LIT("abc"), 1, "");
  check_regex_matches(LIT("$"), LIT("abc"), 1, "");
  check_regex_matches(LIT("\\b"), LIT("ab cd"), 4, "");
  /* ASCII & multi-byte UTF-8 Pike VM \b word boundaries at start/middle/end */
  check_regex_matches(LIT("\\bfoo\\b"), LIT("foo"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("foo bar"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("bar foo"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("bar foo baz"), 1, "foo");
  check_regex_matches(LIT("\\bfoo\\b"), LIT("xfoo foox"), 0, NULL);
  check_regex_matches(LIT("\\bfoo\\b"), LIT("\xC3\xA9" "foo\xF0\x9F\x8C\xB2"), 1, "foo");
  check_regex_matches(LIT("\\b\\w+\\b"), LIT("\xC3\xA9" "ab cd\xF0\x9F\x8C\xB2" "ef"), 3, "ab");
  {
    /* Verify mid-string from_pos with multi-byte rune directly before word boundary. */
    PinoRegex* wb = pino_regex_compile(LIT("\\bfoo\\b"), PINO_HERE);
    const char wb_utf8[] = "\xC3\xA9" "foo\xF0\x9F\x8C\xB2" "foo";
    size_t ms = 0, me = 0;
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 0, &ms, &me) && ms == 2 && me == 5);
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 2, &ms, &me) && ms == 2 && me == 5);
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 3, &ms, &me) && ms == 9 && me == 12);
    CHECK(pino_re_find_from(wb->prog, wb_utf8, sizeof(wb_utf8) - 1, 9, &ms, &me) && ms == 9 && me == 12);
    pino_regex_release(wb);
  }
  /* Large NFA epsilon closure (> 32 states) exercising insertion-sort fallback to qsort */
  check_regex_matches(LIT("(?:a|b|c|d|e|f|g|h|i|j|k|l|m|n|o|p|q|r|s|t|u|v|w|x|y|z|0|1|2|3|4|5|6|7|8|9)Z"),
                      LIT("xx0Z yyZ zZ"), 3, "0Z");
  check_regex_matches(LIT("(?:a?){40}a{40}"), LIT("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"), 1,
                      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  check_regex_matches(LIT("(?:[a-c]|[b-d]|[c-e]|[d-f]|[e-g]|[f-h]|[g-i]|[h-j]|[i-k]|[j-l]|[k-m]|[l-n]|"
                          "[m-o]|[n-p]|[o-q]|[p-r]|[q-s]|[r-t]|[s-u]|[t-v]|[u-w]|[v-x]|[w-y]|[x-z]|"
                          "[0-2]|[1-3]|[2-4]|[3-5]|[4-6]|[5-7]|[6-8]|[7-9]|[A-C]|[B-D]|[C-E])+!"),
                      LIT("99zB!"), 1, "99zB!");
  check_regex_matches(LIT(""), LIT(""), 1, "");
  check_regex_matches(LIT("a*"), LIT("baaac"), 3, "");
  check_regex_matches(LIT("a*"), LIT("aaa"), 1, "aaa");
  check_regex_matches(LIT("a*"), LIT("\xC3\xA9\xF0\x9F\x98\x80"), 3, "");
  check_regex_matches(LIT("a*b"), LIT("!!aaab"), 1, "aaab");
  check_regex_matches(LIT("ab"), LIT("ababab"), 3, "ab");
  check_regex_matches(LIT("aa"), LIT("aaa"), 1, "aa");
  check_regex_matches(LIT("(?:a?){25}a{25}"), LIT("aaaaaaaaaaaaaaaaaaaaaaaaa"), 1,
                      "aaaaaaaaaaaaaaaaaaaaaaaaa");

  /* Cold DFA transitions may allocate. Once warm, even long slices and
   * multiple vector growth boundaries must cost count no allocations. */
  PinoRegex* ident = pino_regex_compile(LIT("[A-Za-z_][A-Za-z0-9_]*"), PINO_HERE);
  PinoString text = pino_str_concat(LIT("99!_123456789012345678901 a1234567890123456789012 "),
                                    LIT("a b c d e f g h i j k l m n o p q r s t u v w x y z A B C D E F"));
  CHECK(pino_regex_count(ident, text) == 34);
  uint64_t allocs = pino_stat_alloc_count;
  CHECK(pino_regex_count(ident, text) == 34);
  CHECK(pino_stat_alloc_count == allocs && text.u.heap.owner->hdr.rc == 1);
  PinoVec_string* all = pino_regex_find_all(ident, text);
  CHECK(all->len == 34 && all->cap == 64);
  CHECK(pino_str_is_inline(&all->data[0]) && str_is(all->data[0], "_123456789012345678901"));
  CHECK(!pino_str_is_inline(&all->data[1]) && all->data[1].u.heap.owner == text.u.heap.owner);
  pino_str_release(text);
  CHECK(str_is(all->data[1], "a1234567890123456789012") && str_is(all->data[33], "F"));
  pino_vec_string_release(all);
  pino_regex_release(ident);
}

/* The assertion (\b|\B) always succeeds and forces the reference through
 * the Pike VM. Compare offsets as well as materialized matches, including
 * searches that begin inside the run immediately preceding a separator. */
static void check_regex_prefilter(PinoString pattern, PinoString reference) {
  PinoRegex* fast = pino_regex_compile(pattern, PINO_HERE);
  PinoRegex* pike = pino_regex_compile(reference, PINO_HERE);
  const char suffix[] = "@b.com_2@x.com";
  char bytes[5 + sizeof(suffix)];
  memcpy(bytes + 5, suffix, sizeof(suffix));
  for (int i = 0; i < 3125; i++) {
    int digits = i;
    for (int j = 0; j < 5; j++) {
      bytes[j] = "a0@. "[digits % 5];
      digits /= 5;
    }
    size_t len = sizeof(bytes) - 1;
    size_t from = (size_t)i % 6;
    size_t s1 = 0, e1 = 0, s2 = 0, e2 = 0;
    bool found = pino_re_find_from(fast->prog, bytes, len, from, &s1, &e1);
    bool expected = pino_re_find_from(pike->prog, bytes, len, from, &s2, &e2);
    CHECK(found == expected && s1 == s2 && e1 == e2);
    PinoString text = PINO_STR_STATIC(bytes, (int64_t)len);
    PinoVec_string* all = pino_regex_find_all(fast, text);
    PinoVec_string* oracle = pino_regex_find_all(pike, text);
    CHECK(pino_regex_count(fast, text) == all->len && all->len == oracle->len);
    for (int64_t j = 0; j < all->len && j < oracle->len; j++) {
      CHECK(pino_str_eq(all->data[j], oracle->data[j]));
    }
    pino_vec_string_release(oracle);
    pino_vec_string_release(all);
  }
  pino_regex_release(pike);
  pino_regex_release(fast);
}

static void test_regex_prefilters(void) {
  check_regex_prefilter(LIT("\\w+@\\w+\\.com"), LIT("(?:\\b|\\B)\\w+@\\w+\\.com"));
  check_regex_prefilter(LIT("[A-Za-z_][A-Za-z0-9_]*"), LIT("(?:\\b|\\B)[A-Za-z_][A-Za-z0-9_]*"));

  /* A failing unbounded suffix must not be retried at every candidate. */
  char misses[32768];
  for (size_t i = 0; i < sizeof(misses); i += 2) {
    misses[i] = 'a';
    misses[i + 1] = '@';
  }
  PinoString text = PINO_STR_STATIC(misses, sizeof(misses));
  check_regex_matches(LIT("[a]+@[^!]*!"), text, 0, NULL);
  check_regex_matches(LIT("a@[^!]*!"), text, 0, NULL);
}

static void test_regex(void) {
  /* Assertions force Pike. The unanchored class patterns exercise lazy DFA
   * transitions on both sides of the 256-instruction scratch threshold. */
  char input[300];
  memset(input, 'a', sizeof input);
  const char* patterns[] = {"^[ab]{3}$", "[ab]{3}", "^[ab]{300}$", "[ab]{300}"};
  for (int i = 0; i < 4; i++) {
    int n = i < 2 ? 3 : 300;
    PinoRegex* re = pino_regex_compile(PINO_STR_STATIC(patterns[i], strlen(patterns[i])), PINO_HERE);
    uint64_t before = pino_stat_alloc_count;
    CHECK(pino_regex_has_match(re, PINO_STR_STATIC(input, n)));
    CHECK(!pino_regex_has_match(re, PINO_STR_STATIC(input, n - 1)));
    if (i == 0) CHECK(pino_stat_alloc_count == before);
    pino_regex_release(re);
  }

  PinoRegex* r = pino_regex_compile(LIT("[0-9]+"), PINO_HERE);
  CHECK(r->hdr.rc == 1);
  PinoString pat = pino_regex_pattern(r);
  CHECK(str_is(pat, "[0-9]+"));
  pino_str_release(pat);

  PinoString text = pino_str_concat(LIT("a1b22c"), LIT("333"));
  CHECK(pino_regex_has_match(r, text));
  CHECK(!pino_regex_has_match(r, LIT("abc")));

  PinoString found = pino_regex_find(r, text);
  CHECK(str_is(found, "1") && pino_str_is_inline(&found));
  pino_str_release(found);
  PinoString none = pino_regex_find(r, LIT("abc"));
  CHECK(pino_str_len(&none) == 0);

  PinoString pre = pino_regex_match_prefix(r, LIT("123abc"));
  CHECK(str_is(pre, "123") && pino_str_is_inline(&pre));
  pino_str_release(pre);
  PinoString nopre = pino_regex_match_prefix(r, LIT("abc123"));
  CHECK(pino_str_len(&nopre) == 0);

  /* long regex match (> 22 bytes) shares parent heap owner zero-copy */
  PinoString long_digits = pino_str_concat(LIT("x"), LIT("1234567890123456789012345y"));
  PinoString long_match = pino_regex_find(r, long_digits);
  CHECK(str_is(long_match, "1234567890123456789012345"));
  CHECK(!pino_str_is_inline(&long_match) && long_match.u.heap.owner == long_digits.u.heap.owner);
  pino_str_release(long_match);
  pino_str_release(long_digits);

  PinoVec_string* all = pino_regex_find_all(r, text);
  CHECK(all->len == 3 && str_is(all->data[0], "1") && str_is(all->data[1], "22") && str_is(all->data[2], "333"));
  pino_vec_string_release(all);
  PinoVec_string* none_all = pino_regex_find_all(r, LIT("abc"));
  CHECK(none_all->len == 0);
  pino_vec_string_release(none_all);

  PinoString rep = pino_regex_replace(r, text, LIT("#"));
  CHECK(str_is(rep, "a#b#c#"));
  pino_str_release(rep);
  PinoString same = pino_regex_replace(r, LIT("abc"), LIT("#"));
  CHECK(str_is(same, "abc"));
  pino_str_release(same);

  pino_str_release(text);
  pino_regex_release(r);

  PinoRegex* anchored = pino_regex_compile(LIT("^ab"), PINO_HERE);
  CHECK(pino_regex_has_match(anchored, LIT("abc")));
  CHECK(!pino_regex_has_match(anchored, LIT("cab")));
  pino_regex_release(anchored);

  PinoRegex* fold = pino_regex_compile(LIT("(?i)\xC3\xB1" "and\xC3\xBA"), PINO_HERE);
  CHECK(pino_regex_has_match(fold, LIT("\xC3\x91" "AND\xC3\x9A")));
  pino_regex_release(fold);

  PinoRegex* empty_rep = pino_regex_compile(LIT("a*"), PINO_HERE);
  PinoString rep_empty = pino_regex_replace(empty_rep, LIT("baaac"), LIT("-"));
  CHECK(str_is(rep_empty, "-b-c-"));
  pino_str_release(rep_empty);
  pino_regex_release(empty_rep);

  /* ReOutBuf inline 22B SSO (0 heap allocs) and > 22B spill */
  {
    PinoRegex* rx = pino_regex_compile(LIT("[0-9]+"), PINO_HERE);
    /* Warm up lazy DFA states so subsequent allocation checks measure ReOutBuf only. */
    PinoString rx_warm = pino_regex_replace(rx, LIT("a1b22c333"), LIT("#"));
    pino_str_release(rx_warm);
    uint64_t a0 = pino_stat_alloc_count;
    PinoString r_short = pino_regex_replace(rx, LIT("a1b22c333"), LIT("#"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_short) && str_is(r_short, "a#b#c#"));
    pino_str_release(r_short);

    /* Exact 22-byte boundary: stays inline with 0 heap allocs. */
    PinoRegex* rx_x = pino_regex_compile(LIT("X"), PINO_HERE);
    a0 = pino_stat_alloc_count;
    PinoString r_22 = pino_regex_replace(rx_x, LIT("01234567890123456789X"), LIT("YZ"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_22));
    CHECK(str_is(r_22, "01234567890123456789YZ"));
    pino_str_release(r_22);

    /* Exact 23-byte spill: allocates heap buffer. */
    a0 = pino_stat_alloc_count;
    PinoString r_23 = pino_regex_replace(rx_x, LIT("01234567890123456789X"), LIT("YZW"));
    CHECK(pino_stat_alloc_count == a0 + 1 && !pino_str_is_inline(&r_23));
    CHECK(str_is(r_23, "01234567890123456789YZW"));
    pino_str_release(r_23);
    pino_regex_release(rx_x);

    /* Long input shrinking to <= 22 bytes stays inline with 0 heap allocs. */
    PinoRegex* rx_runs = pino_regex_compile(LIT("x+"), PINO_HERE);
    PinoString runs_warm = pino_regex_replace(rx_runs, LIT("axxxb"), LIT("-"));
    pino_str_release(runs_warm);
    a0 = pino_stat_alloc_count;
    PinoString r_shrink = pino_regex_replace(rx_runs, LIT("a" "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" "b"), LIT("-"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_shrink) && str_is(r_shrink, "a-b"));
    pino_str_release(r_shrink);
    pino_regex_release(rx_runs);

    /* Multi-chunk replacement crossing 22B mid-loop spills cleanly. */
    a0 = pino_stat_alloc_count;
    PinoString r_multi_in = pino_regex_replace(rx, LIT("aaaa1111bbbb2222cccc3333"), LIT("---"));
    CHECK(pino_stat_alloc_count == a0 && pino_str_is_inline(&r_multi_in));
    CHECK(str_is(r_multi_in, "aaaa---bbbb---cccc---"));
    pino_str_release(r_multi_in);
    a0 = pino_stat_alloc_count;
    PinoString r_multi_sp = pino_regex_replace(rx, LIT("aaaa1111bbbb2222cccc3333"), LIT("----"));
    CHECK(pino_stat_alloc_count > a0 && !pino_str_is_inline(&r_multi_sp));
    CHECK(str_is(r_multi_sp, "aaaa----bbbb----cccc----"));
    pino_str_release(r_multi_sp);
    pino_regex_release(rx);

    /* Assert-free non-ASCII Pike VM matching (including non-zero from_pos). */
    PinoRegex* rx_u = pino_regex_compile(LIT("[a-z]+\xC3\xA9+"), PINO_HERE);
    PinoString u_text = LIT("xx\xF0\x9F\x8C\xB2" "caf\xC3\xA9\xC3\xA9!\xF0\x9F\x8C\xB2" "th\xC3\xA9.");
    PinoVec_string* u_all = pino_regex_find_all(rx_u, u_text);
    CHECK(u_all->len == 2);
    CHECK(str_is(u_all->data[0], "caf\xC3\xA9\xC3\xA9"));
    CHECK(str_is(u_all->data[1], "th\xC3\xA9"));
    pino_vec_string_release(u_all);
    pino_regex_release(rx_u);

    /* ReOutBuf or_all ASCII tag sealing parity (pure ASCII, scrubbed non-ASCII, retained non-ASCII, 22B boundary). */
    PinoRegex* rx_nonascii = pino_regex_compile(LIT("\xC3\xA9+"), PINO_HERE);
    PinoString scrubbed = pino_regex_replace(rx_nonascii, LIT("caf\xC3\xA9!"), LIT("e"));
    CHECK(pino_str_is_inline(&scrubbed) && pino_str_is_ascii(&scrubbed) && str_is(scrubbed, "cafe!"));
    pino_str_release(scrubbed);
    PinoString scrubbed_22 = pino_regex_replace(rx_nonascii, LIT("01234567890123456789\xC3\xA9!"), LIT("e"));
    CHECK(pino_str_is_inline(&scrubbed_22) && pino_str_is_ascii(&scrubbed_22));
    CHECK(str_is(scrubbed_22, "01234567890123456789e!"));
    pino_str_release(scrubbed_22);
    PinoString kept_nonascii = pino_regex_replace(rx_nonascii, LIT("\xC3\xA9" "x\xC3\xB1"), LIT("e"));
    CHECK(pino_str_is_inline(&kept_nonascii) && !pino_str_is_ascii(&kept_nonascii));
    CHECK(str_is(kept_nonascii, "ex\xC3\xB1"));
    pino_str_release(kept_nonascii);
    pino_regex_release(rx_nonascii);

    PinoRegex* rx_e = pino_regex_compile(LIT("e"), PINO_HERE);
    PinoString ascii_to_ascii = pino_regex_replace(rx_e, LIT("hello"), LIT("a"));
    CHECK(pino_str_is_inline(&ascii_to_ascii) && pino_str_is_ascii(&ascii_to_ascii) && str_is(ascii_to_ascii, "hallo"));
    pino_str_release(ascii_to_ascii);
    PinoString ascii_to_utf8 = pino_regex_replace(rx_e, LIT("hello"), LIT("\xC3\xA9"));
    CHECK(pino_str_is_inline(&ascii_to_utf8) && !pino_str_is_ascii(&ascii_to_utf8));
    CHECK(str_is(ascii_to_utf8, "h\xC3\xA9llo"));
    pino_str_release(ascii_to_utf8);
    PinoString utf8_22 = pino_regex_replace(rx_e, LIT("01234567890123456789e"), LIT("\xC3\xA9"));
    CHECK(pino_str_is_inline(&utf8_22) && !pino_str_is_ascii(&utf8_22));
    CHECK(str_is(utf8_22, "01234567890123456789\xC3\xA9"));
    pino_str_release(utf8_22);
    pino_regex_release(rx_e);

    /* ReOutBuf heap (> 22 B) pure-ASCII seal_ascii vs non-ASCII sealing parity. */
    PinoRegex* rx_nonascii_h = pino_regex_compile(LIT("\xC3\xA9+"), PINO_HERE);
    PinoString heap_scrubbed = pino_regex_replace(
        rx_nonascii_h, LIT("01234567890123456789012345\xC3\xA9" "6789"), LIT("e"));
    CHECK(!pino_str_is_inline(&heap_scrubbed) && pino_str_is_ascii(&heap_scrubbed));
    CHECK(str_is(heap_scrubbed, "01234567890123456789012345e6789"));
    pino_str_release(heap_scrubbed);
    PinoString heap_kept_start = pino_regex_replace(
        rx_nonascii_h, LIT("\xC3\xB1" "01234567890123456789012345\xC3\xA9"), LIT("e"));
    CHECK(!pino_str_is_inline(&heap_kept_start) && !pino_str_is_ascii(&heap_kept_start));
    CHECK(str_is(heap_kept_start, "\xC3\xB1" "01234567890123456789012345e"));
    pino_str_release(heap_kept_start);
    PinoString heap_kept_end = pino_regex_replace(
        rx_nonascii_h, LIT("01234567890123456789012345\xC3\xA9" "end\xC3\xB1"), LIT("e"));
    CHECK(!pino_str_is_inline(&heap_kept_end) && !pino_str_is_ascii(&heap_kept_end));
    CHECK(str_is(heap_kept_end, "01234567890123456789012345eend\xC3\xB1"));
    pino_str_release(heap_kept_end);
    pino_regex_release(rx_nonascii_h);

    PinoRegex* rx_e_h = pino_regex_compile(LIT("e"), PINO_HERE);
    PinoString heap_ascii = pino_regex_replace(
        rx_e_h, LIT("01234567890123456789012345e6789"), LIT("E"));
    CHECK(!pino_str_is_inline(&heap_ascii) && pino_str_is_ascii(&heap_ascii));
    CHECK(str_is(heap_ascii, "01234567890123456789012345E6789"));
    pino_str_release(heap_ascii);
    PinoString heap_spill_ascii = pino_regex_replace(
        rx_e_h, LIT("01234567890123456789e"), LIT("ABCDEF"));
    CHECK(!pino_str_is_inline(&heap_spill_ascii) && pino_str_is_ascii(&heap_spill_ascii));
    CHECK(str_is(heap_spill_ascii, "01234567890123456789ABCDEF"));
    pino_str_release(heap_spill_ascii);
    PinoString heap_spill_utf8 = pino_regex_replace(
        rx_e_h, LIT("01234567890123456789e"), LIT("ABC\xC3\xA9"));
    CHECK(!pino_str_is_inline(&heap_spill_utf8) && !pino_str_is_ascii(&heap_spill_utf8));
    CHECK(str_is(heap_spill_utf8, "01234567890123456789ABC\xC3\xA9"));
    pino_str_release(heap_spill_utf8);
    pino_regex_release(rx_e_h);

    /* ReDfa pc_slab & growable hash_slots (rehashes 64 -> 128 -> 256 -> 512+, zero leaks under PINO_FAIL_ON_LEAK=1). */
    PinoRegex* rx_slab = pino_regex_compile(LIT("a[ab]{10}c"), PINO_HERE);
    char slab_in[512];
    uint32_t lfsr = 0xACE1u;
    for (size_t i = 0; i < sizeof(slab_in) - 1; i++) {
      lfsr = lfsr * 1664525u + 1013904223u;
      slab_in[i] = ((lfsr >> 16) & 1u) ? 'a' : 'b';
    }
    slab_in[sizeof(slab_in) - 1] = 'd';
    CHECK(!pino_regex_has_match(rx_slab, PINO_STR_STATIC(slab_in, (int64_t)sizeof(slab_in))));
    slab_in[sizeof(slab_in) - 1] = 'c';
    slab_in[sizeof(slab_in) - 12] = 'a';
    CHECK(pino_regex_has_match(rx_slab, PINO_STR_STATIC(slab_in, (int64_t)sizeof(slab_in))));
    pino_regex_release(rx_slab);

    /* Deterministic sweep guaranteeing > 64 distinct DFA states for growable ReDfa.hash_slots rehashes. */
    uint64_t dfa_a0 = pino_stat_alloc_count;
    uint64_t dfa_f0 = pino_stat_dealloc_count;
    PinoRegex* rx_rehash = pino_regex_compile(LIT("a[ab]{7}c"), PINO_HERE);
    char rehash_in[256 * 9 + 16];
    size_t rpos = 0;
    for (int pat = 0; pat < 256; pat++) {
      rehash_in[rpos++] = 'a';
      for (int b = 0; b < 7; b++) {
        rehash_in[rpos++] = ((pat >> b) & 1) ? 'a' : 'b';
      }
      rehash_in[rpos++] = 'd';
    }
    CHECK(!pino_regex_has_match(rx_rehash, PINO_STR_STATIC(rehash_in, (int64_t)rpos)));
    rehash_in[rpos - 1] = 'c';
    CHECK(pino_regex_has_match(rx_rehash, PINO_STR_STATIC(rehash_in, (int64_t)rpos)));
    pino_regex_release(rx_rehash);
    CHECK(pino_stat_alloc_count - dfa_a0 == pino_stat_dealloc_count - dfa_f0);

    /* re_out_append SWAR high-bit scan parity on heap buffers (offsets 0..39). */
    PinoRegex* rx_swar = pino_regex_compile(LIT("Z"), PINO_HERE);
    PinoString repl_empty = PINO_STR_EMPTY;
    for (size_t pos = 0; pos < 40u; pos++) {
      /* Pure ASCII prefix/suffix around 'Z' (non-ASCII flag cleared -> stays ASCII). */
      char ascii_in[42];
      memset(ascii_in, 'a', 41u);
      ascii_in[40u] = 'Z';
      ascii_in[41u] = '\0';
      PinoString ascii_src = PINO_STR_STATIC(ascii_in, 41);
      PinoString ascii_out = pino_regex_replace(rx_swar, ascii_src, repl_empty);
      CHECK(!pino_str_is_inline(&ascii_out) && pino_str_is_ascii(&ascii_out));
      CHECK(pino_str_len(&ascii_out) == 40 && memcmp(pino_str_data(&ascii_out), ascii_in, 40u) == 0);
      pino_str_release(ascii_out);

      /* Non-ASCII 2-byte UTF-8 ("é") placed at every offset 0..39 before 'Z'. */
      char utf8_in[43];
      memset(utf8_in, 'a', 41u);
      utf8_in[pos] = (char)0xC3u;
      utf8_in[pos + 1u] = (char)0xA9u;
      utf8_in[41u] = 'Z';
      utf8_in[42u] = '\0';
      PinoString utf8_src = PINO_STR_STATIC(utf8_in, 42);
      PinoString utf8_out = pino_regex_replace(rx_swar, utf8_src, repl_empty);
      CHECK(!pino_str_is_inline(&utf8_out) && !pino_str_is_ascii(&utf8_out));
      CHECK(pino_str_len(&utf8_out) == 41 && memcmp(pino_str_data(&utf8_out), utf8_in, 41u) == 0);
      pino_str_release(utf8_out);

      /* Replacement carrying non-ASCII byte after a heap ASCII prefix. */
      if (pos == 0u) {
        PinoString utf8_repl = pino_regex_replace(rx_swar, ascii_src, LIT("x\xC3\xA9y"));
        CHECK(!pino_str_is_inline(&utf8_repl) && !pino_str_is_ascii(&utf8_repl));
        CHECK(pino_str_len(&utf8_repl) == 44 && memcmp(pino_str_data(&utf8_repl), ascii_in, 40u) == 0 &&
              memcmp(pino_str_data(&utf8_repl) + 40u, "x\xC3\xA9y", 4u) == 0);
        pino_str_release(utf8_repl);
      }
    }
    /* Force !src_ascii on a pure-ASCII replacement slice to exercise the SWAR loop directly. */
    {
      PinoString pure_ascii_src = LIT("0123456789012345678901234567890123456789Z");
      PinoString non_ascii_repl = pino_str_from_bytes("012345678901234567890123456789\xC3\xA9", 32);
      CHECK(!pino_str_is_ascii(&non_ascii_repl));
      PinoString out_mixed = pino_regex_replace(rx_swar, pure_ascii_src, non_ascii_repl);
      CHECK(!pino_str_is_inline(&out_mixed) && !pino_str_is_ascii(&out_mixed));
      CHECK(pino_str_len(&out_mixed) == 72 &&
            memcmp(pino_str_data(&out_mixed) + 40, "012345678901234567890123456789\xC3\xA9", 32u) == 0);
      pino_str_release(out_mixed);
      pino_str_release(non_ascii_repl);
    }
    pino_regex_release(rx_swar);
  }
}

static void test_math(void) {
  PinoLoc loc = PINO_HERE;
  CHECK(pino_floordiv_i64(7, 2, loc) == 3);
  CHECK(pino_floordiv_i64(-7, 2, loc) == -4);
  CHECK(pino_floordiv_i64(7, -2, loc) == -4);
  CHECK(pino_floordiv_i64(-7, -2, loc) == 3);
  CHECK(pino_floordiv_i64(6, 3, loc) == 2);
  CHECK(pino_floordiv_i64(-6, 3, loc) == -2);
  CHECK(pino_floordiv_i64(INT64_MIN, 1, loc) == INT64_MIN);
  CHECK(pino_floordiv_i64(5, -1, loc) == -5);
  CHECK(pino_floormod_i64(7, 3, loc) == 1);
  CHECK(pino_floormod_i64(-7, 3, loc) == 2);
  CHECK(pino_floormod_i64(7, -3, loc) == -2);
  CHECK(pino_floormod_i64(-7, -3, loc) == -1);
  CHECK(pino_floormod_i64(INT64_MIN, 2, loc) == 0);
  CHECK(pino_floormod_i64(5, -1, loc) == 0);
  CHECK(pino_div_f64(1.0, 4.0, loc) == 0.25);
  CHECK(pino_floordiv_f64(7.0, 2.0, loc) == 3.0);
  CHECK(pino_floordiv_f64(-7.0, 2.0, loc) == -4.0);
  CHECK(pino_floormod_f64(-7.0, 3.0, loc) == 2.0);
  CHECK(pino_floormod_f64(7.5, -2.0, loc) == -0.5);
}

static void test_system(void) {
  double t = pino_time();
  CHECK(t > 1700000000000.0);
  CHECK(t < 4000000000000.0);

  /* D-194: verify all 53 bits and mixed integer draws, including rejection. */
  pino_rand_seed(42);
  CHECK(pino_rand_float() * 9007199254740992.0 == 755370490430936.0);
  CHECK(pino_rand_int(100) == 2);
  CHECK(pino_rand_float() * 9007199254740992.0 == 6125286505004179.0);
  CHECK(pino_rand_int(100) == 93);
  pino_rand_seed(42);
  CHECK(pino_rand_int(0) == 0);
  CHECK(pino_rand_int(4611686018427387905LL) == 2379265674537155197LL);
  pino_rand_seed((uint64_t)-1);
  CHECK(pino_rand_int(100) == 92);

  pino_rand_seed(12345);
  int in_range = 1;
  int saw_low = 0;
  int saw_high = 0;
  for (int i = 0; i < 2000; i++) {
    double f = pino_rand_float();
    if (!(f >= 0.0 && f < 1.0)) in_range = 0;
    int64_t n = pino_rand_int(10);
    if (n < 0 || n >= 10) in_range = 0;
    if (n == 0) saw_low = 1;
    if (n == 9) saw_high = 1;
  }
  CHECK(in_range && saw_low && saw_high);
  CHECK(pino_rand_int(0) == 0 && pino_rand_int(-5) == 0 && pino_rand_int(1) == 0);

  pino_sleep(0);
  pino_sleep(1);
}

static void test_os(void) {
  char* argv[] = {"program", "first", "a long argument that requires heap storage", NULL};
  pino_set_args(3, argv);
  PinoVec_string* args = pino_args();
  CHECK(args->len == 2 && str_is(args->data[0], argv[1]) && str_is(args->data[1], argv[2]));
  pino_vec_string_release(args);
  pino_set_args(0, NULL);
  args = pino_args();
  CHECK(args->len == 0);
  pino_vec_string_release(args);

  PinoString value = PINO_STR_EMPTY;
  CHECK(!pino_env(LIT("__PINO_UNSET_TEST_VARIABLE__"), &value));
  if (getenv("PATH") != NULL) {
    CHECK(pino_env(LIT("PATH"), &value) && str_is(value, getenv("PATH")));
    pino_str_release(value);
  }
  char err[256];
  CHECK(run_child("exit", err, sizeof err) == 42);
  CHECK(strcmp(err, "before exit") == 0);

  uint64_t cwd_a0 = pino_stat_alloc_count, cwd_f0 = pino_stat_dealloc_count;
  PinoFileResult cwd = pino_cwd();
  uint64_t cwd_allocs = pino_stat_alloc_count - cwd_a0;
  CHECK(cwd.ok && pino_str_len(&cwd.value) > 0);
  if (pino_str_len(&cwd.value) < 512) {
    uint64_t max_expected = (uint64_t)pino_str_len(&cwd.value) <= PINO_STR_INLINE_MAX ? 0u : 1u;
    CHECK(cwd_allocs <= max_expected);
  }
  CHECK(pino_is_dir(cwd.value));
  pino_str_release(cwd.value);
  CHECK(pino_stat_alloc_count - cwd_a0 == pino_stat_dealloc_count - cwd_f0);
}

static void test_process_and_temp(void) {
  PinoString dir = pino_temp_dir();
  CHECK(pino_str_len(&dir) > 0 && pino_is_dir(dir));
  pino_str_release(dir);

  PinoString command = pino_str_from_bytes(g_argv0, (int64_t)strlen(g_argv0));
  PinoVec_string* args = pino_vec_string_new(6);
  pino_vec_string_push(&args, LIT("--process-child"));
  pino_vec_string_push(&args, LIT("two words"));
  pino_vec_string_push(&args, LIT(""));
  pino_vec_string_push(&args, LIT("a\\\"b"));
  pino_vec_string_push(&args, LIT("ends with \\"));
  pino_vec_string_push(&args, LIT("$HOME & * | ;"));
  PinoProcessResult result;
  PinoFileResult status = pino_exec_process(command, args, &result);
  CHECK(status.ok);
  if (status.ok) {
    CHECK(result.exit_code == 37);
    CHECK(pino_str_len(&result.out_text) == 65536);
    CHECK(pino_str_len(&result.err_text) == 65536);
    CHECK(memchr(pino_str_data(&result.out_text), 'e', (size_t)pino_str_len(&result.out_text)) == NULL);
    CHECK(memchr(pino_str_data(&result.err_text), 'o', (size_t)pino_str_len(&result.err_text)) == NULL);
    pino_str_release(result.out_text);
    pino_str_release(result.err_text);
  }
  pino_str_release(status.value);

  status = pino_exec_process(LIT("no-such-pino-executable-152"), args, &result);
  CHECK(!status.ok && status.err_tag == PINO_IOERR_NOT_FOUND);
  pino_str_release(status.value);
  status = pino_exec_process(LIT("pino-missing-\xcf\x80-152"), args, &result);
  CHECK(!status.ok && status.err_tag == PINO_IOERR_NOT_FOUND);
  pino_str_release(status.value);
  status = pino_exec_process(LIT("bad\0command"), args, &result);
  CHECK(!status.ok && status.err_tag == PINO_IOERR_GREMLIN);
  pino_str_release(status.value);
  pino_vec_string_push(&args, LIT("bad\0arg"));
  status = pino_exec_process(command, args, &result);
  CHECK(!status.ok && status.err_tag == PINO_IOERR_GREMLIN);
  pino_str_release(status.value);
  pino_vec_string_release(args);

  /* Tiny outputs (<= 22 B) stay inline with zero PinoStrBuf heap allocations. */
  PinoVec_string* tiny_args = pino_vec_string_new(1);
  pino_vec_string_push(&tiny_args, LIT("--process-tiny"));
  uint64_t tiny_allocs = pino_stat_alloc_count;
  uint64_t tiny_frees = pino_stat_dealloc_count;
  status = pino_exec_process(command, tiny_args, &result);
  uint64_t tiny_used_allocs = pino_stat_alloc_count - tiny_allocs;
  CHECK(status.ok);
  if (status.ok) {
    bool cmd_ascii = true;
    for (int64_t i = 0; i < pino_str_len(&command); i++) {
      if ((unsigned char)pino_str_data(&command)[i] >= 0x80u) {
        cmd_ascii = false;
        break;
      }
    }
    CHECK(result.exit_code == 19);
    CHECK(pino_str_is_inline(&result.out_text) && pino_str_len(&result.out_text) == 5 &&
          memcmp(pino_str_data(&result.out_text), "a\0b\xc3\xa9", 5) == 0);
    CHECK(!pino_str_is_ascii(&result.out_text));
    CHECK(pino_str_is_inline(&result.err_text) && str_is(result.err_text, "tiny-err-22-bytes-ok!!"));
    CHECK(pino_str_is_ascii(&result.err_text));
    CHECK(tiny_used_allocs == (cmd_ascii ? 1u : 2u));
    pino_str_release(result.out_text);
    pino_str_release(result.err_text);
  }
  CHECK(pino_stat_alloc_count - tiny_allocs == pino_stat_dealloc_count - tiny_frees);
  pino_str_release(status.value);
  pino_vec_string_release(tiny_args);

  pino_str_release(command);
}

static void test_directory(void) {
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char name[80];
  snprintf(name, sizeof name, "pino_rt_directory_test_%d", pid);
  PinoString dir = pino_str_from_bytes(name, (int64_t)strlen(name));
  PinoFileResult made = pino_make_dir(dir);
  CHECK(made.ok && pino_str_eq(made.value, dir) && pino_is_dir(dir));
  pino_str_release(made.value);
  if (made.ok) {
    PinoFileResult dup = pino_make_dir(dir);
    CHECK(!dup.ok && dup.err_tag == PINO_IOERR_ALREADY_EXISTS && pino_str_eq(dup.value, dir));
    pino_str_release(dup.value);
    PinoString paths[2];
    paths[0] = pino_str_concat(dir, LIT("/z"));
    paths[1] = pino_str_concat(dir, LIT("/A"));
    for (int i = 0; i < 2; i++) {
      PinoFileResult appended = pino_append_file(paths[i], LIT("abc"));
      CHECK(appended.ok && pino_str_eq(appended.value, paths[i]) && !pino_is_dir(paths[i]));
      pino_str_release(appended.value);
    }
    PinoVec_string* entries = NULL;
    PinoFileResult list = pino_list_dir(dir, &entries);
    CHECK(list.ok && entries->len == 2 && str_is(entries->data[0], "A") && str_is(entries->data[1], "z"));
    pino_vec_string_release(entries);
    pino_str_release(list.value);
    for (int i = 0; i < 2; i++) {
      PinoFileResult removed = pino_remove_file(paths[i]);
      CHECK(removed.ok && pino_str_eq(removed.value, paths[i]));
      pino_str_release(removed.value);
      pino_str_release(paths[i]);
    }
#ifdef _WIN32
    CHECK(_rmdir(name) == 0);
#else
    CHECK(rmdir(name) == 0);
#endif
    PinoFileResult missing = pino_list_dir(dir, &entries);
    CHECK(!missing.ok && missing.err_tag == PINO_IOERR_NOT_FOUND && pino_str_eq(missing.value, dir));
    pino_str_release(missing.value);
  }
  pino_str_release(dir);
}

static void test_files(void) {
  const char* tmp = getenv("TEMP");
  if (tmp == NULL) tmp = getenv("TMPDIR");
  if (tmp == NULL) tmp = "/tmp";
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char path[512];
  snprintf(path, sizeof path, "%s/pino_rt_file_test_%d.txt", tmp, pid);
  PinoString p = pino_str_from_bytes(path, (int64_t)strlen(path));

  PinoFileResult w = pino_write_file(p, LIT("line one\nh\xC3\xA9llo \xF0\x9F\x8C\xB2\n"));
  CHECK(w.ok && pino_str_eq(w.value, p));
  pino_str_release(w.value);
  CHECK(pino_file_exists(p));

  PinoFileResult r = pino_read_file(p);
  CHECK(r.ok && str_is(r.value, "line one\nh\xC3\xA9llo \xF0\x9F\x8C\xB2\n"));
  CHECK(pino_str_rune_len(r.value) == 17);
  pino_str_release(r.value);

  /* Perf pass 5: zero-alloc read_file for 0 B and 22 B; exact pre-sized alloc for 23 B and multi-KiB. */
  {
    uint64_t a_start = pino_stat_alloc_count, f_start = pino_stat_dealloc_count;
    PinoFileResult we = pino_write_file(p, PINO_STR_EMPTY);
    CHECK(we.ok);
    pino_str_release(we.value);
    uint64_t a0 = pino_stat_alloc_count;
    PinoFileResult re = pino_read_file(p);
    CHECK(re.ok && pino_str_len(&re.value) == 0 && pino_stat_alloc_count == a0);
    pino_str_release(re.value);

    const char s22[] = "0123456789012345678901";
    PinoFileResult w22 = pino_write_file(p, PINO_STR_STATIC(s22, 22));
    CHECK(w22.ok);
    pino_str_release(w22.value);
    a0 = pino_stat_alloc_count;
    PinoFileResult r22 = pino_read_file(p);
    CHECK(r22.ok && pino_str_is_inline(&r22.value) && str_is(r22.value, s22) && pino_stat_alloc_count == a0);
    pino_str_release(r22.value);

    const char s23[] = "01234567890123456789012";
    PinoFileResult w23 = pino_write_file(p, PINO_STR_STATIC(s23, 23));
    CHECK(w23.ok);
    pino_str_release(w23.value);
    a0 = pino_stat_alloc_count;
    PinoFileResult r23 = pino_read_file(p);
    CHECK(r23.ok && !pino_str_is_inline(&r23.value) && str_is(r23.value, s23) &&
          r23.value.u.heap.owner->cap == 23 && pino_stat_alloc_count == a0 + 1);
    pino_str_release(r23.value);

    enum { BIG_LEN = 12345 };
    char* big = (char*)malloc(BIG_LEN);
    CHECK(big != NULL);
    for (int i = 0; i < BIG_LEN; i++) big[i] = (char)('A' + (i % 26));
    PinoFileResult wb = pino_write_file(p, PINO_STR_STATIC(big, BIG_LEN));
    CHECK(wb.ok);
    pino_str_release(wb.value);
    a0 = pino_stat_alloc_count;
    PinoFileResult rb = pino_read_file(p);
    CHECK(rb.ok && !pino_str_is_inline(&rb.value) && pino_str_len(&rb.value) == BIG_LEN &&
          memcmp(pino_str_data(&rb.value), big, BIG_LEN) == 0 &&
          rb.value.u.heap.owner->cap == BIG_LEN && pino_stat_alloc_count == a0 + 1);
    pino_str_release(rb.value);
    free(big);
    CHECK(pino_stat_alloc_count - a_start == pino_stat_dealloc_count - f_start);
  }

  remove(path);
  CHECK(!pino_file_exists(p));
  PinoFileResult missing = pino_read_file(p);
  CHECK(!missing.ok && missing.err_tag == PINO_IOERR_NOT_FOUND && pino_str_eq(missing.value, p));
  pino_str_release(missing.value);

  CHECK(pino_errno_to_ioerror_tag(2) == PINO_IOERR_NOT_FOUND);       /* ENOENT */
  CHECK(pino_errno_to_ioerror_tag(13) == PINO_IOERR_PERMISSION_DENIED); /* EACCES */
  CHECK(pino_errno_to_ioerror_tag(1) == PINO_IOERR_PERMISSION_DENIED);  /* EPERM */
  CHECK(pino_errno_to_ioerror_tag(17) == PINO_IOERR_ALREADY_EXISTS);    /* EEXIST */
  CHECK(pino_errno_to_ioerror_tag(5) == PINO_IOERR_GREMLIN);

  PinoFileResult bad_dir = pino_write_file(LIT("/definitely/not/a/real/dir/file.txt"), LIT("x"));
  CHECK(!bad_dir.ok);
  pino_str_release(bad_dir.value);
  pino_str_release(p);
}

static void check_owned_string(PinoString s, const char* expected) {
  CHECK(str_is(s, expected));
  pino_str_release(s);
}

static void check_bytes(PinoBytesResult r, const void* expected, size_t len) {
  CHECK(r.ok && r.len == (int64_t)len);
  if (!len) CHECK(!r.data);
  else CHECK(r.data && r.len == (int64_t)len && !memcmp(r.data, expected, len));
  pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
  pino_str_release(r.err_msg);
}

static void check_byte_error(PinoBytesResult r, const char* message) {
  CHECK(!r.ok && r.err_tag == PINO_IOERR_GREMLIN && !r.data && !r.len);
  check_owned_string(r.err_msg, message);
}

static void check_file_status(PinoFileResult r, const char* error) {
  CHECK(r.ok == (error == NULL));
  if (error) CHECK(r.err_tag == PINO_IOERR_GREMLIN && str_is(r.value, error));
  pino_str_release(r.value);
}

static void check_line(PinoFile* f, const char* expected) {
  PinoFileLineResult r = pino_file_read_line(f);
  CHECK(r.ok && r.has_line == (expected != NULL));
  check_owned_string(r.value, expected ? expected : "");
}

static void test_file_stream(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = (int)getpid();
#endif
  char name[80];
  snprintf(name, sizeof name, "pino_stream_test_%d.bin", pid);
  PinoString tmp = pino_temp_dir();
  PinoString path = pino_path_join(tmp, PINO_STR_STATIC(name, strlen(name)));
  pino_str_release(tmp);
  PinoFileHandleResult r = pino_file_open(path, LIT("wb"));
  CHECK(!r.ok && !r.value && r.err_tag == PINO_IOERR_GREMLIN);
  check_owned_string(r.err_msg, "Invalid file mode.");
  r = pino_file_open(path, LIT("r\0w"));
  CHECK(!r.ok && !r.value);
  check_owned_string(r.err_msg, "Invalid file mode.");
  r = pino_file_open(LIT("x\0y"), LIT("w"));
  CHECK(!r.ok && !r.value);
  check_owned_string(r.err_msg, "Invalid file path.");

  r = pino_file_open(path, LIT("w"));
  CHECK(r.ok && r.value);
  if (!r.ok) {
    pino_str_release(r.err_msg);
    pino_str_release(path);
    return;
  }
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes < 1024u); /* write-only handle omits 4 KiB read-ahead buffer */
#endif
  PinoFile* alias = pino_file_retain(r.value);
  pino_file_release(r.value);
  check_byte_error(pino_file_read(alias, 1), "This file is not open for reading.");
  const uint8_t binary[] = {0, 0x1a, 0xff, '\n'};
  check_file_status(pino_file_write(alias, NULL, 0), NULL);
  check_file_status(pino_file_write(alias, NULL, 1), "Invalid file data.");
  check_file_status(pino_file_write(alias, binary, sizeof binary), NULL);
  check_file_status(pino_file_write_str(alias, LIT("line\r\n\nh\xc3\xa9\n")), NULL);
  check_file_status(pino_file_flush(alias), NULL);
  char long_line[12288];
  memset(long_line, 'x', sizeof long_line);
  long_line[sizeof long_line - 1] = '\r';
  check_file_status(pino_file_write_str(alias, PINO_STR_STATIC(long_line, sizeof long_line)), NULL);
  check_file_status(pino_file_write_str(alias, LIT("\nlast")), NULL);
  pino_file_release(alias); /* implicit close must flush */
  r = pino_file_open(path, LIT("a"));
  CHECK(r.ok);
  if (r.ok) {
#ifdef PINO_STATS
    CHECK(pino_stat_live_bytes < 1024u); /* append handle omits 4 KiB read-ahead buffer */
#endif
    check_file_status(pino_file_write_str(r.value, LIT("\r")), NULL);
    pino_file_release(r.value);
  }
  pino_str_release(r.err_msg);

  r = pino_file_open(path, LIT("r"));
  CHECK(r.ok);
  if (r.ok) {
    PinoFile* f = r.value;
#ifdef PINO_STATS
    CHECK(pino_stat_live_bytes >= 4096u); /* readable handle allocates 4 KiB read-ahead buffer */
#endif
    check_file_status(pino_file_write_str(f, LIT("no")), "This file is not open for writing.");
    check_byte_error(pino_file_read(f, 0), "Read between 1 and 1048576 bytes.");
    check_byte_error(pino_file_read(f, 1048577), "Read between 1 and 1048576 bytes.");
    check_bytes(pino_file_read(f, 1), binary, 1);
    check_bytes(pino_file_read(f, 3), binary + 1, 3);
    check_line(f, "line");
    check_line(f, "");
    check_line(f, "h\xc3\xa9");
    long_line[sizeof long_line - 1] = '\0';
    check_line(f, long_line);
    check_line(f, "last\r");
    check_line(f, NULL);
    check_bytes(pino_file_read(f, 1048576), NULL, 0);
    alias = pino_file_retain(f);
    pino_file_close(alias);
    pino_file_close(f);
    pino_file_release(alias);
    check_byte_error(pino_file_read(f, 1), "This file is closed.");
    PinoFileLineResult line = pino_file_read_line(f);
    CHECK(!line.ok && !line.has_line);
    check_owned_string(line.value, "This file is closed.");
    check_file_status(pino_file_write(f, NULL, 0), "This file is closed.");
    check_file_status(pino_file_flush(f), "This file is closed.");
    pino_file_release(f);
  }
  pino_str_release(r.err_msg);
  r = pino_file_open(path, LIT("rw"));
  CHECK(r.ok);
  if (r.ok) {
    check_bytes(pino_file_read(r.value, 1), binary, 1);
    check_file_status(pino_file_write_str(r.value, LIT("Z\0")), NULL);
    check_bytes(pino_file_read(r.value, 2), "\nl", 2);
    pino_file_release(r.value);
  }
  pino_str_release(r.err_msg);
  r = pino_file_open(path, LIT("r"));
  CHECK(r.ok);
  if (r.ok) {
    check_bytes(pino_file_read(r.value, 4), "\0Z\0\n", 4);
    pino_file_release(r.value);
  }
  pino_str_release(r.err_msg);
  r = pino_file_open(path, LIT("w"));
  CHECK(r.ok);
  if (r.ok) {
    check_file_status(pino_file_write_str(r.value, LIT("abc")), NULL);
    pino_file_release(r.value);
  }
  pino_str_release(r.err_msg);
  r = pino_file_open(path, LIT("r"));
  CHECK(r.ok);
  if (r.ok) {
    check_bytes(pino_file_read(r.value, 10), "abc", 3);
    pino_file_release(r.value);
  }
  pino_str_release(r.err_msg);
  CHECK(remove(pino_str_data(&path)) == 0);
  r = pino_file_open(path, LIT("rw"));
  CHECK(!r.ok && !r.value && r.err_tag == PINO_IOERR_NOT_FOUND && pino_str_eq(r.err_msg, path));
  pino_str_release(r.err_msg);

  /* Buffered 4 KiB read_line edge cases: CRLF split at byte 4095/4096,
   * double-CR split, CR+char split, trailing CR at EOF, >10 KiB line, embedded NUL,
   * and mixed read_line -> read -> rw write -> flush cursor coherence. */
  {
    char seg[4096];
    /* Case A: every '\r' below lands at exact index 4095 of a 4096-byte fread chunk:
     *   chunk 1 [0..4095]:     4095 'a' + '\r'
     *   chunk 2 [4096..8191]:  '\n' + 4094 'b' + '\r'
     *   chunk 3 [8192..12287]: "\r\n" + 4093 'c' + '\r'
     *   chunk 4 [12288..]:     "d\nab\0cd\r\n\0\0\n" */
    r = pino_file_open(path, LIT("w"));
    CHECK(r.ok);
    if (r.ok) {
      memset(seg, 'a', 4095);
      seg[4095] = '\r';
      check_file_status(pino_file_write(r.value, (const uint8_t*)seg, 4096), NULL);
      check_file_status(pino_file_write_str(r.value, LIT("\n")), NULL);
      memset(seg, 'b', 4094);
      seg[4094] = '\r';
      check_file_status(pino_file_write(r.value, (const uint8_t*)seg, 4095), NULL);
      check_file_status(pino_file_write_str(r.value, LIT("\r\n")), NULL);
      memset(seg, 'c', 4093);
      seg[4093] = '\r';
      check_file_status(pino_file_write(r.value, (const uint8_t*)seg, 4094), NULL);
      check_file_status(pino_file_write_str(r.value, LIT("d\n")), NULL);
      check_file_status(pino_file_write(r.value, (const uint8_t*)"ab\0cd\r\n\0\0\n", 10), NULL);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);

    r = pino_file_open(path, LIT("r"));
    CHECK(r.ok);
    if (r.ok) {
      PinoFileLineResult l = pino_file_read_line(r.value);
      CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 4095);
      memset(seg, 'a', 4095);
      CHECK(!memcmp(pino_str_data(&l.value), seg, 4095));
      pino_str_release(l.value);

      l = pino_file_read_line(r.value);
      CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 4095);
      memset(seg, 'b', 4094);
      seg[4094] = '\r';
      CHECK(!memcmp(pino_str_data(&l.value), seg, 4095));
      pino_str_release(l.value);

      l = pino_file_read_line(r.value);
      CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 4095);
      memset(seg, 'c', 4093);
      CHECK(!memcmp(pino_str_data(&l.value), seg, 4093));
      CHECK(pino_str_data(&l.value)[4093] == '\r' && pino_str_data(&l.value)[4094] == 'd');
      pino_str_release(l.value);

      l = pino_file_read_line(r.value);
      CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 5 &&
            !memcmp(pino_str_data(&l.value), "ab\0cd", 5));
      pino_str_release(l.value);

      l = pino_file_read_line(r.value);
      CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 2 &&
            !memcmp(pino_str_data(&l.value), "\0\0", 2));
      pino_str_release(l.value);

      check_line(r.value, NULL);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);

    /* Case B: exact 4095 'e' + '\r' at byte 4095 + EOF (unterminated CR preserved). */
    r = pino_file_open(path, LIT("w"));
    CHECK(r.ok);
    if (r.ok) {
      memset(seg, 'e', 4095);
      seg[4095] = '\r';
      check_file_status(pino_file_write(r.value, (const uint8_t*)seg, 4096), NULL);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);
    r = pino_file_open(path, LIT("r"));
    CHECK(r.ok);
    if (r.ok) {
      PinoFileLineResult l = pino_file_read_line(r.value);
      CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 4096 && !memcmp(pino_str_data(&l.value), seg, 4096));
      pino_str_release(l.value);
      check_line(r.value, NULL);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);

    /* Case B2: 16 KiB line (4+ chunks) accumulates directly in PinoStrBuf (single alloc in release),
     * and a <=22 B line straddling the 4 KiB boundary stays inline SSO with 0 allocs. */
    {
      char line16k[16384];
      for (size_t i = 0; i < sizeof line16k; i++) line16k[i] = (char)('A' + (i % 26));
      r = pino_file_open(path, LIT("w"));
      CHECK(r.ok);
      if (r.ok) {
        check_file_status(pino_file_write(r.value, (const uint8_t*)line16k, (int64_t)sizeof line16k), NULL);
        check_file_status(pino_file_write_str(r.value, LIT("\r\n")), NULL);
        memset(seg, 'p', 4085);
        seg[4085] = '\n';
        check_file_status(pino_file_write(r.value, (const uint8_t*)seg, 4086), NULL);
        check_file_status(pino_file_write_str(r.value, LIT("0123456789abcdefghij\n")), NULL);
        pino_file_release(r.value);
      }
      pino_str_release(r.err_msg);

      r = pino_file_open(path, LIT("r"));
      CHECK(r.ok);
      if (r.ok) {
        uint64_t la0 = pino_stat_alloc_count;
        uint64_t lf0 = pino_stat_dealloc_count;
        PinoFileLineResult l = pino_file_read_line(r.value);
        CHECK(l.ok && l.has_line && !pino_str_is_inline(&l.value) &&
              pino_str_len(&l.value) == (int64_t)sizeof line16k &&
              !memcmp(pino_str_data(&l.value), line16k, sizeof line16k));
#ifndef PINO_DEBUG_RC
        CHECK(pino_stat_alloc_count == la0 + 1);
#endif
        pino_str_release(l.value);
        CHECK(pino_stat_alloc_count - la0 == pino_stat_dealloc_count - lf0);

        /* Consume padding line before boundary-straddling 20-byte line. */
        l = pino_file_read_line(r.value);
        CHECK(l.ok && l.has_line && pino_str_len(&l.value) == 4085);
        pino_str_release(l.value);

        /* 20-byte line split across byte 4096 (8 bytes in chunk 5, 12 bytes in chunk 6): 0 allocs! */
        la0 = pino_stat_alloc_count;
        lf0 = pino_stat_dealloc_count;
        l = pino_file_read_line(r.value);
        CHECK(l.ok && l.has_line && pino_str_is_inline(&l.value) && str_is(l.value, "0123456789abcdefghij"));
        CHECK(pino_stat_alloc_count == la0 && pino_stat_dealloc_count == lf0);
        pino_str_release(l.value);

        check_line(r.value, NULL);
        pino_file_release(r.value);
      }
      pino_str_release(r.err_msg);
    }

    /* Case C: mixed read_line -> read -> rw write -> flush (with unread buffered bytes) -> read_line. */
    r = pino_file_open(path, LIT("w"));
    CHECK(r.ok);
    if (r.ok) {
      check_file_status(pino_file_write_str(r.value, LIT("first\nsecond\nTHIRD\nFOUR\n")), NULL);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);
    r = pino_file_open(path, LIT("rw"));
    CHECK(r.ok);
    if (r.ok) {
      check_line(r.value, "first");
      check_bytes(pino_file_read(r.value, 3), "sec", 3);
      check_file_status(pino_file_write_str(r.value, LIT("OND\n")), NULL);
      check_line(r.value, "THIRD");
      check_file_status(pino_file_flush(r.value), NULL); /* reconciles unread "FOUR\n" */
      check_line(r.value, "FOUR");
      check_line(r.value, NULL);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);
    r = pino_file_open(path, LIT("r"));
    CHECK(r.ok);
    if (r.ok) {
      check_bytes(pino_file_read(r.value, 64), "first\nsecOND\nTHIRD\nFOUR\n", 24);
      pino_file_release(r.value);
    }
    pino_str_release(r.err_msg);
    CHECK(remove(pino_str_data(&path)) == 0);
  }
  pino_str_release(path);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}

static void test_string_builder(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  char err[4096];
  CHECK(run_child("builder_limit", err, sizeof err) == 101);
  CHECK(contains(err, "The string is too long."));
  PinoStringBuilder* sb = pino_sb_new(-1);
  CHECK(pino_sb_len(sb) == 0);
  check_owned_string(pino_sb_to_string(sb), "");
  pino_sb_write_str(sb, LIT("h\xc3\xa9"));
  pino_sb_write_byte(sb, 0);
  pino_sb_write_line(sb, LIT("ok"));
  PinoString small = pino_sb_to_string(sb);
  CHECK(pino_sb_len(sb) == 7 && pino_str_eq(small, LIT("h\xc3\xa9\0ok\n")));
  pino_str_release(small);
  PinoStringBuilder* alias = pino_sb_retain(sb);
  pino_sb_clear(alias);
  pino_sb_reserve(sb, 64);
  pino_sb_reserve(sb, 1);
  uint64_t before = pino_stat_alloc_count;
#ifdef PINO_STATS
  uint64_t reallocs = pino_stat_realloc_count;
#endif
  pino_sb_write_int(sb, INT64_MIN);
  pino_sb_write_int(sb, 0);
  pino_sb_write_int(sb, INT64_MAX);
  CHECK(pino_stat_alloc_count == before);
#ifdef PINO_STATS
  CHECK(pino_stat_realloc_count == reallocs);
#endif
  PinoString snap = pino_sb_to_string(alias);
  CHECK(str_is(snap, "-922337203685477580809223372036854775807"));
  pino_sb_clear(sb);
  pino_sb_release(sb);
  for (int i = 0; i < 1000; i++) pino_sb_write_int(alias, -10);
  CHECK(pino_sb_len(alias) == 3000);
  pino_sb_write_str(alias, snap);
  PinoString large = pino_sb_to_string(alias);
  pino_sb_release(alias);
  CHECK(pino_str_len(&large) == 3040 && !memcmp(pino_str_data(&large) + 2997, "-10-922", 7));
  check_owned_string(snap, "-922337203685477580809223372036854775807");
  pino_str_release(large);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}

static void test_clocks_paths(void) {
  int64_t now = pino_now_unix_ms();
  CHECK(now > 1700000000000LL && now < 4000000000000LL);
  int64_t start = pino_monotonic_ms();
  pino_sleep_ms(-1);
  pino_sleep_ms(0);
  pino_sleep_ms(32);
  CHECK(pino_monotonic_ms() > start);
  check_owned_string(pino_path_join(LIT(""), LIT("a")), "a");
  check_owned_string(pino_path_join(LIT("a"), LIT("")), "a");
  check_owned_string(pino_path_join(LIT("a"), LIT("b")), "a/b");
  check_owned_string(pino_path_join(LIT("a///"), LIT("//b")), "a/b");
  check_owned_string(pino_path_join(LIT("C:\\"), LIT("\\b")), "C:\\b");
  check_owned_string(pino_path_join(LIT("/"), LIT("b/")), "/b/");
  check_owned_string(pino_path_dir(LIT("")), ".");
  check_owned_string(pino_path_base(LIT("")), "");
  check_owned_string(pino_path_ext(LIT("\\\\host\\share.txt")), "");
  check_owned_string(pino_path_dir(LIT("name")), ".");
  check_owned_string(pino_path_dir(LIT("/file")), "/");
  check_owned_string(pino_path_dir(LIT("C:\\a\\")), "C:\\");
  check_owned_string(pino_path_dir(LIT("\\\\host\\share\\file")), "\\\\host\\share");
  check_owned_string(pino_path_dir(LIT("a/b\\c///")), "a/b");
  check_owned_string(pino_path_base(LIT("/")), "/");
  check_owned_string(pino_path_base(LIT("C:\\")), "C:\\");
  check_owned_string(pino_path_base(LIT("a\\b/c///")), "c");
  check_owned_string(pino_path_ext(LIT(".gitignore")), "");
  check_owned_string(pino_path_ext(LIT("a.b/c")), "");
  check_owned_string(pino_path_ext(LIT("a.b\\c.")), "");
  check_owned_string(pino_path_ext(LIT(".config.json")), ".json");
  check_owned_string(pino_path_ext(LIT("archive.tar.gz/")), ".gz");
  PinoString path = pino_str_to_owned(LIT("/one/abcdefghijklmnopqrstuvwxyz/"));
  PinoString base = pino_path_base(path);
  pino_str_release(path);
  check_owned_string(base, "abcdefghijklmnopqrstuvwxyz");

  uint64_t exe_a0 = pino_stat_alloc_count;
  uint64_t exe_f0 = pino_stat_dealloc_count;
  PinoString exe = pino_executable_path();
  PinoString exe_base = pino_path_base(exe);
  CHECK(pino_str_len(&exe) > 0);
  CHECK(pino_str_contains(exe_base, LIT("test_runtime")));
#ifdef _WIN32
  CHECK(pino_str_ends_with(exe, LIT(".exe")));
#endif
  CHECK(pino_file_exists(exe));
  pino_str_release(exe_base);
  pino_str_release(exe);
  CHECK(pino_stat_alloc_count - exe_a0 == pino_stat_dealloc_count - exe_f0);
}

#ifdef PINO_TEST_ENCODING
static void test_encoding(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  const char* b64[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
  const char* hex[] = {"", "66", "666f", "666f6f", "666f6f62", "666f6f6261", "666f6f626172"};
  const uint8_t* sample = (const uint8_t*)"foobar";
  for (int i = 0; i <= 6; i++) {
    check_owned_string(pino_base64_encode(i ? sample : NULL, i), b64[i]);
    check_owned_string(pino_hex_encode(i ? sample : NULL, i), hex[i]);
    check_bytes(pino_base64_decode(PINO_STR_STATIC(b64[i], strlen(b64[i]))), sample, (size_t)i);
    check_bytes(pino_hex_decode(PINO_STR_STATIC(hex[i], strlen(hex[i]))), sample, (size_t)i);
  }
  check_bytes(pino_hex_decode(LIT("00fFaB")), "\0\xff\xab", 3);
  check_bytes(pino_base64_decode(LIT("+/8=")), "\xfb\xff", 2);
  const char* bad[] = {"A", "Zg", "Zg=", "====", "A===", "=AAA", "A=A=", "AA=A", "Zg==AAAA",
                       "Zm9vAA=!", "Zg==\n", " Zg=", "Zh==", "Zm9=", "____", "----"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    check_byte_error(pino_base64_decode(PINO_STR_STATIC(bad[i], strlen(bad[i]))), "Invalid Base64 input.");
  }
  check_byte_error(pino_base64_decode(LIT("Zm\0v")), "Invalid Base64 input.");
  check_byte_error(pino_hex_decode(LIT("012")), "Invalid hexadecimal input.");
  check_byte_error(pino_hex_decode(LIT("123g")), "Invalid hexadecimal input.");
  check_byte_error(pino_hex_decode(LIT("\xff" "a")), "Invalid hexadecimal input.");
  check_byte_error(pino_hex_decode(LIT("\0a")), "Invalid hexadecimal input.");

  uint8_t bytes[256];
  for (int i = 0; i < 256; i++) bytes[i] = (uint8_t)i;
  for (int i = 0; i <= 256; i++) {
    PinoString a = pino_base64_encode(bytes, i);
    PinoString b = pino_hex_encode(bytes, i);
    CHECK(pino_str_is_ascii(&a) && pino_str_rune_len(a) == pino_str_len(&a));
    CHECK(pino_str_is_ascii(&b) && pino_str_rune_len(b) == pino_str_len(&b));
    if ((uint64_t)pino_str_len(&a) > PINO_STR_INLINE_MAX) {
      CHECK(!pino_str_is_inline(&a) && (a.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
    }
    if ((uint64_t)pino_str_len(&b) > PINO_STR_INLINE_MAX) {
      CHECK(!pino_str_is_inline(&b) && (b.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
    }
    check_bytes(pino_base64_decode(a), bytes, (size_t)i);
    check_bytes(pino_hex_decode(b), bytes, (size_t)i);
    pino_str_release(a);
    pino_str_release(b);
  }
  check_owned_string(pino_sha256_bytes(NULL, 0),
                     "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  check_owned_string(pino_sha256_str(LIT("abc")),
                     "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  check_owned_string(pino_sha256_str(LIT("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
                     "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  check_owned_string(pino_sha256_str(PINO_STR_STATIC((const char*)bytes, sizeof bytes)),
                     "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880");
  check_owned_string(pino_sha256_bytes(bytes, sizeof bytes),
                     "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880");
  uint8_t* many = PINO_ALLOC(pino_cur_alloc, 1000000, "SHA-256 test input");
  memset(many, 'a', 1000000);
  check_owned_string(pino_sha256_bytes(many, 55),
                     "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
  check_owned_string(pino_sha256_bytes(many, 1000000),
                     "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  pino_dealloc(pino_cur_alloc, many, 1000000);

  /* URL percent-encoding (RFC 3986) */
  check_owned_string(pino_url_encode(PINO_STR_EMPTY), "");
  {
    PinoString unres = LIT("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~");
    PinoString enc = pino_url_encode(unres);
    CHECK(pino_str_is_ascii(&enc) && pino_str_eq(enc, unres));
    pino_str_release(enc);
  }
  {
    PinoString enc_sp = pino_url_encode(LIT("a b+c/d?e=f&g%h"));
    CHECK(pino_str_is_ascii(&enc_sp) && str_is(enc_sp, "a%20b%2Bc%2Fd%3Fe%3Df%26g%25h"));
    PinoStrResult dec = pino_url_decode(enc_sp);
    CHECK(dec.ok && str_is(dec.value, "a b+c/d?e=f&g%h"));
    pino_str_release(dec.value);
    pino_str_release(dec.err);
    pino_str_release(enc_sp);
  }
  {
    const char raw_utf8_nul[] = "caf\xC3\xA9\0!\xF0\x9F\x8C\xB2";
    PinoString orig = PINO_STR_STATIC(raw_utf8_nul, (int64_t)(sizeof(raw_utf8_nul) - 1));
    PinoString enc = pino_url_encode(orig);
    CHECK(pino_str_is_ascii(&enc) && str_is(enc, "caf%C3%A9%00%21%F0%9F%8C%B2"));
    PinoStrResult dec = pino_url_decode(enc);
    CHECK(dec.ok && pino_str_len(&dec.value) == pino_str_len(&orig) &&
          memcmp(pino_str_data(&dec.value), raw_utf8_nul, sizeof(raw_utf8_nul) - 1) == 0);
    pino_str_release(dec.value);
    pino_str_release(dec.err);
    pino_str_release(enc);
  }
  {
    PinoStrResult dec_lo = pino_url_decode(LIT("hi%2fthere+ok%c3%a9"));
    CHECK(dec_lo.ok && str_is(dec_lo.value, "hi/there+ok\xC3\xA9"));
    pino_str_release(dec_lo.value);
    pino_str_release(dec_lo.err);
    PinoStrResult dec_empty = pino_url_decode(PINO_STR_EMPTY);
    CHECK(dec_empty.ok && pino_str_len(&dec_empty.value) == 0);
    pino_str_release(dec_empty.value);
    pino_str_release(dec_empty.err);
    const char* bad_urls[] = {"%", "%2", "abc%", "abc%a", "%GG", "%2g", "%z0"};
    for (size_t i = 0; i < sizeof bad_urls / sizeof bad_urls[0]; i++) {
      PinoStrResult br = pino_url_decode(PINO_STR_STATIC(bad_urls[i], strlen(bad_urls[i])));
      CHECK(!br.ok && str_is(br.err, "Invalid URL encoding."));
      pino_str_release(br.value);
      pino_str_release(br.err);
    }
  }

  /* RFC 4122 UUID v4 */
  {
    enum { NUUID = 100 };
    PinoString uuids[NUUID];
    for (int i = 0; i < NUUID; i++) {
      PinoString u = pino_uuid_v4();
      CHECK(pino_str_len(&u) == 36 && !pino_str_is_inline(&u));
      CHECK((u.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      const char* s = pino_str_data(&u);
      for (int k = 0; k < 36; k++) {
        if (k == 8 || k == 13 || k == 18 || k == 23) {
          CHECK(s[k] == '-');
        } else {
          CHECK((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'f'));
        }
      }
      CHECK(s[14] == '4');
      CHECK(s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
      uuids[i] = u;
    }
    int dupes = 0;
    for (int i = 0; i < NUUID; i++) {
      for (int j = i + 1; j < NUUID; j++) {
        if (pino_str_eq(uuids[i], uuids[j])) dupes++;
      }
    }
    CHECK(dupes == 0);
    for (int i = 0; i < NUUID; i++) pino_str_release(uuids[i]);
  }

  /* ISO-8601 UTC datetime */
  {
    const struct {
      int64_t ms;
      const char* iso;
    } cases[] = {
        {0, "1970-01-01T00:00:00.000Z"},
        {-1, "1969-12-31T23:59:59.999Z"},
        {-86400000, "1969-12-31T00:00:00.000Z"},
        {951782400000LL, "2000-02-29T00:00:00.000Z"},
        {1709164800123LL, "2024-02-29T00:00:00.123Z"},
        {-2203891200000LL, "1900-03-01T00:00:00.000Z"},
        {-62167219200000LL, "0000-01-01T00:00:00.000Z"},
        {253402300799999LL, "9999-12-31T23:59:59.999Z"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
      PinoString f = pino_format_iso8601(cases[i].ms);
      CHECK(pino_str_len(&f) == 24 && !pino_str_is_inline(&f));
      CHECK((f.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      CHECK(str_is(f, cases[i].iso));
      PinoIntResult pr = pino_parse_iso8601(f);
      CHECK(pr.ok && pr.value == cases[i].ms);
      pino_str_release(pr.err);
      pino_str_release(f);
    }
    /* Clamping outside 0000..9999 */
    check_owned_string(pino_format_iso8601(-62167219200001LL), "0000-01-01T00:00:00.000Z");
    check_owned_string(pino_format_iso8601(253402300800000LL), "9999-12-31T23:59:59.999Z");
    /* Timezone offsets and variable fractional digits */
    PinoIntResult p;
    p = pino_parse_iso8601(LIT("2026-01-01T05:30:00+05:30"));
    CHECK(p.ok && p.value == 1767225600000LL);
    p = pino_parse_iso8601(LIT("2025-12-31T18:00:00-06:00"));
    CHECK(p.ok && p.value == 1767225600000LL);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00.5Z"));
    CHECK(p.ok && p.value == 500);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00.25Z"));
    CHECK(p.ok && p.value == 250);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00.125Z"));
    CHECK(p.ok && p.value == 125);
    p = pino_parse_iso8601(LIT("1970-01-01T00:00:00Z"));
    CHECK(p.ok && p.value == 0);
    const char* bad_iso[] = {
        "",
        "1970-01-01 00:00:00Z",
        "1970-01-01T00:00:00",
        "1970-01-01T00:00:00.Z",
        "1970-01-01T00:00:00.1234Z",
        "1970-01-01T00:00:00Z ",
        "2023-02-29T00:00:00Z",
        "1900-02-29T00:00:00Z",
        "2026-13-01T00:00:00Z",
        "2026-00-01T00:00:00Z",
        "2026-04-31T00:00:00Z",
        "2026-01-01T24:00:00Z",
        "2026-01-01T00:60:00Z",
        "2026-01-01T00:00:60Z",
        "2026-01-01T00:00:00+24:00",
        "2026-01-01T00:00:00-00:60",
        "2026-01-01T00:00:00+0530",
        "2026-01-01t00:00:00Z",
        "2026-01-01T00:00:00z",
    };
    for (size_t i = 0; i < sizeof bad_iso / sizeof bad_iso[0]; i++) {
      PinoIntResult br = pino_parse_iso8601(PINO_STR_STATIC(bad_iso[i], strlen(bad_iso[i])));
      CHECK(!br.ok && str_is(br.err, "Invalid ISO-8601 timestamp."));
      pino_str_release(br.err);
    }
  }

  /* RFC 4648 §5 unpadded Base64url */
  {
    const char* b64u[] = {"", "Zg", "Zm8", "Zm9v", "Zm9vYg", "Zm9vYmE", "Zm9vYmFy"};
    for (int i = 0; i <= 6; i++) {
      check_owned_string(pino_base64url_encode(i ? sample : NULL, i), b64u[i]);
      PinoStrResult dr = pino_base64url_decode(PINO_STR_STATIC(b64u[i], strlen(b64u[i])));
      CHECK(dr.ok && pino_str_len(&dr.value) == i &&
            (i == 0 || memcmp(pino_str_data(&dr.value), sample, (size_t)i) == 0));
      pino_str_release(dr.value);
      pino_str_release(dr.err);
    }
    const uint8_t url_diff[3] = {0xFBu, 0xFFu, 0xFEu};
    check_owned_string(pino_base64url_encode(url_diff, 3), "-__-");
    PinoStrResult dr_diff = pino_base64url_decode(LIT("-__-"));
    CHECK(dr_diff.ok && pino_str_len(&dr_diff.value) == 3 &&
          memcmp(pino_str_data(&dr_diff.value), url_diff, 3) == 0);
    pino_str_release(dr_diff.value);
    pino_str_release(dr_diff.err);

    for (int i = 0; i <= 256; i++) {
      PinoString enc = pino_base64url_encode(bytes, i);
      CHECK(pino_str_is_ascii(&enc));
      if ((uint64_t)pino_str_len(&enc) > PINO_STR_INLINE_MAX) {
        CHECK(!pino_str_is_inline(&enc) && (enc.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      }
      PinoStrResult dec = pino_base64url_decode(enc);
      CHECK(dec.ok && pino_str_len(&dec.value) == i &&
            (i == 0 || memcmp(pino_str_data(&dec.value), bytes, (size_t)i) == 0));
      pino_str_release(dec.value);
      pino_str_release(dec.err);
      pino_str_release(enc);
    }
    const char* bad_b64u[] = {"A", "Zg==", "Zg=", "+/8=", "Zm+v", "Zm/v", "Zm9v\n", " Zh",
                              "Zh", "Zm9", "AAAAA", "Zm9v!"};
    for (size_t i = 0; i < sizeof bad_b64u / sizeof bad_b64u[0]; i++) {
      PinoStrResult br = pino_base64url_decode(PINO_STR_STATIC(bad_b64u[i], strlen(bad_b64u[i])));
      CHECK(!br.ok && str_is(br.err, "Invalid Base64url input."));
      pino_str_release(br.value);
      pino_str_release(br.err);
    }
    PinoStrResult br_nul = pino_base64url_decode(LIT("Zm\0v"));
    CHECK(!br_nul.ok && str_is(br_nul.err, "Invalid Base64url input."));
    pino_str_release(br_nul.value);
    pino_str_release(br_nul.err);
  }

  /* RFC 4231 HMAC-SHA256 test vectors (cases 1, 2, 3, 4, 6, 7) */
  {
    uint8_t k20_0b[20], k20_aa[20], k25_seq[25], k131_aa[131];
    uint8_t d50_dd[50], d50_cd[50];
    memset(k20_0b, 0x0bu, sizeof k20_0b);
    memset(k20_aa, 0xaau, sizeof k20_aa);
    memset(k131_aa, 0xaau, sizeof k131_aa);
    memset(d50_dd, 0xddu, sizeof d50_dd);
    memset(d50_cd, 0xcdu, sizeof d50_cd);
    for (int i = 0; i < 25; i++) k25_seq[i] = (uint8_t)(i + 1);

    const char* msg1 = "Hi There";
    const char* msg2 = "what do ya want for nothing?";
    const char* msg6 = "Test Using Larger Than Block-Size Key - Hash Key First";
    const char* msg7 =
        "This is a test using a larger than block-size key and a larger than block-size data. "
        "The key needs to be hashed before being used by the HMAC algorithm.";
    const struct {
      const uint8_t* key;
      int64_t key_len;
      const uint8_t* msg;
      int64_t msg_len;
      const char* hex;
    } hmac_cases[] = {
        {k20_0b, 20, (const uint8_t*)msg1, (int64_t)strlen(msg1),
         "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"},
        {(const uint8_t*)"Jefe", 4, (const uint8_t*)msg2, (int64_t)strlen(msg2),
         "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
        {k20_aa, 20, d50_dd, 50,
         "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"},
        {k25_seq, 25, d50_cd, 50,
         "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b"},
        {k131_aa, 131, (const uint8_t*)msg6, (int64_t)strlen(msg6),
         "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"},
        {k131_aa, 131, (const uint8_t*)msg7, (int64_t)strlen(msg7),
         "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"},
    };
    for (size_t i = 0; i < sizeof hmac_cases / sizeof hmac_cases[0]; i++) {
      uint8_t digest[32];
      pino_hmac_sha256_bytes(hmac_cases[i].key, hmac_cases[i].key_len,
                             hmac_cases[i].msg, hmac_cases[i].msg_len, digest);
      check_owned_string(pino_hex_encode(digest, 32), hmac_cases[i].hex);
      PinoString hk = PINO_STR_STATIC((const char*)hmac_cases[i].key, hmac_cases[i].key_len);
      PinoString hm = PINO_STR_STATIC((const char*)hmac_cases[i].msg, hmac_cases[i].msg_len);
      PinoString hhex = pino_hmac_sha256_hex(hk, hm);
      CHECK(pino_str_is_ascii(&hhex) && !pino_str_is_inline(&hhex));
      CHECK((hhex.u.heap.owner->hdr.flags & PINO_FLAG_ASCII) != 0);
      CHECK(str_is(hhex, hmac_cases[i].hex));
      pino_str_release(hhex);
    }
    /* Empty key and empty message. */
    uint8_t empty_mac[32];
    pino_hmac_sha256_bytes(NULL, 0, NULL, 0, empty_mac);
    check_owned_string(pino_hex_encode(empty_mac, 32),
                       "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad");
  }

  /* pino_random_bytes */
  {
    CHECK(!pino_random_bytes(NULL, -1));
    CHECK(pino_random_bytes(NULL, 0));
    CHECK(!pino_random_bytes(NULL, 1));
    const int64_t lens[] = {16, 32, 64};
    for (size_t i = 0; i < sizeof lens / sizeof lens[0]; i++) {
      uint8_t a[64] = {0}, b[64] = {0};
      CHECK(pino_random_bytes(a, lens[i]));
      CHECK(pino_random_bytes(b, lens[i]));
      int nz_a = 0, diff = 0;
      for (int64_t k = 0; k < lens[i]; k++) {
        if (a[k] != 0) nz_a++;
        if (a[k] != b[k]) diff++;
      }
      CHECK(nz_a > 0 && diff > 0);
    }
  }

  /* pino_constant_time_eq */
  {
    const uint8_t x[17] = "0123456789abcdef";
    uint8_t y[17];
    memcpy(y, x, sizeof x);
    CHECK(pino_constant_time_eq(NULL, 0, NULL, 0));
    CHECK(pino_constant_time_eq(x, 0, y, 0));
    CHECK(pino_constant_time_eq(x, 16, y, 16));
    CHECK(!pino_constant_time_eq(x, -1, y, -1));
    CHECK(!pino_constant_time_eq(x, 15, y, 16));
    CHECK(!pino_constant_time_eq(x, 16, y, 15));
    CHECK(!pino_constant_time_eq(NULL, 1, y, 1));
    CHECK(!pino_constant_time_eq(x, 1, NULL, 1));
    y[0] ^= 0x01u;
    CHECK(!pino_constant_time_eq(x, 16, y, 16));
    y[0] ^= 0x01u;
    y[7] ^= 0x80u;
    CHECK(!pino_constant_time_eq(x, 16, y, 16));
    y[7] ^= 0x80u;
    y[15] ^= 0x01u;
    CHECK(!pino_constant_time_eq(x, 16, y, 16));
  }
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
#endif

static void test_byte_helpers(void) {
  char err[4096];
  CHECK(run_child("raw_stdio", err, sizeof err) == 0);
  CHECK(run_child("readline_stack", err, sizeof err) == 0);
  PinoString text = LIT("\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80");
  CHECK(str_is(pino_str_byte_slice(PINO_STR_EMPTY, 0, 0), ""));
  CHECK(str_is(pino_str_byte_slice(text, 9, 9), ""));
  CHECK(str_is(pino_str_byte_slice(text, 0, 2), "\xc3\xa9"));
  CHECK(str_is(pino_str_byte_slice(text, 2, 5), "\xe2\x82\xac"));
  CHECK(str_is(pino_str_byte_slice(text, 5, 9), "\xf0\x9f\x98\x80"));
  PinoString src = pino_str_from_bytes("abcdefghijklmnopqrstuvwxyz", 26);
  PinoString small = pino_str_byte_slice(src, 1, 23);
  PinoString large = pino_str_byte_slice(src, 1, 24);
  PinoString full = pino_str_byte_slice(src, 0, 26);
  CHECK(pino_str_is_inline(&small) && str_is(small, "bcdefghijklmnopqrstuvw"));
  CHECK(!pino_str_is_inline(&large) && large.u.heap.owner != src.u.heap.owner);
  pino_str_release(src);
  CHECK(str_is(large, "bcdefghijklmnopqrstuvwx"));
  CHECK(str_is(full, "abcdefghijklmnopqrstuvwxyz"));
  pino_str_release(small);
  pino_str_release(large);
  pino_str_release(full);

  const char* cases[] = {"byte_negative", "byte_reversed", "byte_past", "byte_start", "byte_end"};
  for (int i = 0; i < 5; i++) {
    CHECK(run_child(cases[i], err, sizeof err) == 101);
    CHECK(contains(err, i < 3 ? "Byte range is out of bounds" : "Byte range splits a UTF-8 character."));
  }
}

static void test_panics(void) {
  expect_panic("div_zero", "Cannot divide by zero.");
  expect_panic("mod_zero", "Cannot divide by zero.");
  expect_panic("div_zero_f64", "Cannot divide by zero.");
  expect_panic("div_overflow",
               "Integer division overflowed: the smallest 64-bit integer cannot be divided by -1.");
  expect_panic("mod_overflow",
               "Integer division overflowed: the smallest 64-bit integer cannot be divided by -1.");
  expect_panic("substring",
               "Substring starting at 3 with length 5 is out of range for a string of length 5.");
  expect_panic("get_rune", "Index 3 is out of range for a string of length 3.");
  expect_panic("vec_index", "Index 5 is out of range for a vector of length 3.");
  expect_panic("map_key", "Key \"x\" was not found in map.");
  expect_panic("alias", "Cannot pass the same element of 'enemies' as two 'mut' arguments to 'duel'.");
  expect_panic("alias_fn", "Cannot pass the same element of 'enemies' as two 'mut' arguments to this function.");
  expect_panic("stale", "This handle no longer points to a value in 'world'; it was removed.");
  expect_panic("regex_bad", "Invalid pattern '[': missing ].");
  expect_panic("user_panic", "boom");

  char err[4096];
  int code = run_child("user_panic", err, sizeof err);
  CHECK(code == 101);
  CHECK(contains(err, "0: inner"));
  CHECK(contains(err, "1: outer"));
}

#ifdef PINO_DEBUG_RC
static void test_debug_mode(void) {
  int64_t live_before = pino_debug_live_count();
  void* p = PINO_ALLOC(pino_cur_alloc, 40, "debug test block");
  CHECK(pino_debug_live_count() == live_before + 1);
  int64_t cycles = 0;
  CHECK(pino_debug_leak_count(&cycles) == live_before + 1);
  memset(p, 0x11, 40);
  pino_dealloc(pino_cur_alloc, p, 40);
  CHECK(pino_debug_live_count() == live_before);

  /* the freed block is poisoned with 0xDD and marked with 0xDEADFACE (still readable in quarantine) */
  const unsigned char* bytes = (const unsigned char*)p;
  int all_poisoned = 1;
  for (int i = 0; i < 40; i++) {
    if (bytes[i] != 0xDD) all_poisoned = 0;
  }
  CHECK(all_poisoned);
  uint32_t magic = 0;
  memcpy(&magic, bytes - 64, sizeof magic);
  CHECK(magic == 0xDEADFACEu);

  /* a cycle candidate is counted separately */
  PinoRcHeader* cell = (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 3, 0, "closure cell");
  pino_rc_mark_cycle_candidate(cell);
  CHECK((cell->flags & PINO_FLAG_CYCLE_CANDIDATE) != 0);
  int64_t plain = pino_debug_leak_count(&cycles);
  CHECK(cycles == 1 && plain == live_before);
  CHECK(pino_rc_dec(cell));
  pino_dealloc(pino_cur_alloc, cell, 16);
  CHECK(pino_debug_live_count() == live_before);

  /* pino_debug_reset_leaks reclaims any leaked blocks and clears the quarantine cleanly */
  void* leaked_plain = PINO_ALLOC(pino_cur_alloc, 32, "batch leak plain");
  PinoRcHeader* leaked_cycle =
      (PinoRcHeader*)PINO_RC_ALLOC(pino_cur_alloc, 16, 4, PINO_FLAG_CYCLE_CANDIDATE, "batch leak cycle");
  (void)leaked_plain;
  (void)leaked_cycle;
  CHECK(pino_debug_live_count() == live_before + 2);
  cycles = 0;
  plain = pino_debug_leak_count(&cycles);
  CHECK(plain == live_before + 1 && cycles == 1);
  pino_debug_reset_leaks();
  CHECK(pino_debug_live_count() == 0);
  cycles = -1;
  CHECK(pino_debug_leak_count(&cycles) == 0 && cycles == 0);

  void* after_reset = PINO_ALLOC(pino_cur_alloc, 24, "post-reset block");
  CHECK(pino_debug_live_count() == 1);
  pino_dealloc(pino_cur_alloc, after_reset, 24);
  CHECK(pino_debug_live_count() == 0);

  /* child processes: leak report, cycle leak, use after free, double free */
  char err[4096];
  int code = run_child("leak", err, sizeof err);
  if (code != 102) printf("leak child exit=%d stderr=<<%s>>\n", code, err);
  CHECK(code == 102);
  CHECK(contains(err, "LEAK: intentionally leaked test block"));
  CHECK(!contains(err, "CYCLE-LEAK"));
  CHECK(contains(err, "test_runtime.c:"));

  code = run_child("cycle_leak", err, sizeof err);
  CHECK(code == 0); /* closure cycles are reported but do not fail the run */
  CHECK(contains(err, "CYCLE-LEAK: closure cell rc=1"));

  code = run_child("use_after_free", err, sizeof err);
  CHECK(code == 103);
  CHECK(contains(err, "already freed"));
  code = run_child("double_release", err, sizeof err);
  CHECK(code == 103);
  CHECK(contains(err, "already freed"));
  code = run_child("double_free", err, sizeof err);
  CHECK(code == 103);
  CHECK(contains(err, "double free"));
}
#endif

#ifdef PINO_STATS
static void test_stats_mode(void) {
  char err[4096];
  int code = run_child("stats_smoke", err, sizeof err);
  if (code != 0 || !contains(err, "PINO_STATS allocs=")) {
    printf("stats_smoke exit=%d stderr=<<%s>>\n", code, err);
  }
  CHECK(code == 0);
  CHECK(contains(err, "PINO_STATS allocs="));
  CHECK(contains(err, "reallocs=1"));
  CHECK(contains(err, "rc_inc=1 rc_dec=2"));
}
#endif

#ifdef PINO_TEST_JSON
typedef struct JsonTestSink {
  PinoJsonWriter writer;
  uint8_t stack[PINO_JSON_MAX_DEPTH]; /* 0 = array, 1 = object */
  uint32_t counts[PINO_JSON_MAX_DEPTH];
  int depth;
  bool after_key;
  int events;
  int abort_at_event; /* > 0 to return false on that 1-based event */
  double last_number;
  uint64_t last_number_bits;
  int number_count;
  char last_str[256];
  size_t last_str_len;
  int string_count;
  char keys[8][32];
  int key_count;
} JsonTestSink;

static void json_sink_init(JsonTestSink* s, int abort_at) {
  memset(s, 0, sizeof *s);
  pino_json_writer_init(&s->writer);
  s->abort_at_event = abort_at;
}

static void json_sink_free(JsonTestSink* s) { pino_json_writer_free(&s->writer); }

static bool json_sink_before_value(JsonTestSink* s) {
  if (s->depth > 0) {
    if (s->stack[s->depth - 1] == 0u) {
      if (s->counts[s->depth - 1] > 0u && !pino_json_write_comma(&s->writer)) {
        return false;
      }
      s->counts[s->depth - 1]++;
    } else if (s->after_key) {
      s->after_key = false;
    }
  }
  return true;
}

static bool json_sink_step(JsonTestSink* s) {
  s->events++;
  return s->abort_at_event <= 0 || s->events != s->abort_at_event;
}

static bool json_cb_null(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  return json_sink_before_value(s) && pino_json_write_null(&s->writer);
}

static bool json_cb_bool(void* ctx, bool value) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  return json_sink_before_value(s) && pino_json_write_bool(&s->writer, value);
}

static bool json_cb_number(void* ctx, double value) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  s->last_number = value;
  memcpy(&s->last_number_bits, &value, sizeof value);
  s->number_count++;
  return json_sink_before_value(s) && pino_json_write_number(&s->writer, value);
}

static bool json_cb_string(void* ctx, const char* utf8, size_t len) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  size_t copy_n = len < sizeof s->last_str ? len : sizeof s->last_str;
  if (copy_n > 0u) {
    memcpy(s->last_str, utf8, copy_n);
  }
  s->last_str_len = len;
  s->string_count++;
  return json_sink_before_value(s) && pino_json_write_string(&s->writer, utf8, len);
}

static bool json_cb_array_begin(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  if (!json_sink_before_value(s) || !pino_json_write_array_begin(&s->writer)) return false;
  s->stack[s->depth] = 0u;
  s->counts[s->depth] = 0u;
  s->depth++;
  return true;
}

static bool json_cb_array_end(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  s->depth--;
  return pino_json_write_array_end(&s->writer);
}

static bool json_cb_object_begin(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  if (!json_sink_before_value(s) || !pino_json_write_object_begin(&s->writer)) return false;
  s->stack[s->depth] = 1u;
  s->counts[s->depth] = 0u;
  s->depth++;
  return true;
}

static bool json_cb_object_key(void* ctx, const char* utf8, size_t len) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  if (s->key_count < 8 && len < sizeof s->keys[0]) {
    memcpy(s->keys[s->key_count], utf8, len);
    s->keys[s->key_count][len] = '\0';
    s->key_count++;
  }
  if (s->counts[s->depth - 1] > 0u && !pino_json_write_comma(&s->writer)) return false;
  s->counts[s->depth - 1]++;
  s->after_key = true;
  return pino_json_write_string(&s->writer, utf8, len) && pino_json_write_colon(&s->writer);
}

static bool json_cb_object_end(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  s->depth--;
  return pino_json_write_object_end(&s->writer);
}

static const PinoJsonCallbacks k_json_sink_cbs = {
    json_cb_null,         json_cb_bool,       json_cb_number,
    json_cb_string,       json_cb_array_begin, json_cb_array_end,
    json_cb_object_begin, json_cb_object_key,  json_cb_object_end,
};

static bool json_roundtrip_eq(const char* input, size_t input_len, const char* expected) {
  JsonTestSink sink;
  json_sink_init(&sink, 0);
  bool ok = pino_json_parse_bytes(input, input_len, &k_json_sink_cbs, &sink);
  if (!ok) {
    json_sink_free(&sink);
    return false;
  }
  PinoString out = pino_json_writer_finish(&sink.writer);
  bool eq = str_is(out, expected);
  pino_str_release(out);
  return eq;
}

static uint64_t f64_bits(double v) {
  uint64_t b = 0u;
  memcpy(&b, &v, sizeof b);
  return b;
}

static double f64_from_bits(uint64_t b) {
  double v = 0.0;
  memcpy(&v, &b, sizeof v);
  return v;
}

static void test_json(void) {
  uint64_t allocs_before = pino_stat_alloc_count;
  uint64_t frees_before = pino_stat_dealloc_count;
#ifdef PINO_STATS
  uint64_t live_before = pino_stat_live_bytes;
#endif

  /* 1. Constants and normalized messages (D-196). */
  CHECK(PINO_JSON_MAX_DEPTH == 64);
  CHECK(strcmp(PINO_JSON_INVALID_ERR, "Invalid JSON.") == 0);
  CHECK(strcmp(PINO_JSON_WRITE_PANIC, "This value cannot be written as JSON.") == 0);

  /* 2. Valid primitives, whitespace, containers, and length-bounded slices. */
  CHECK(json_roundtrip_eq("null", 4u, "null"));
  CHECK(json_roundtrip_eq("true", 4u, "true"));
  CHECK(json_roundtrip_eq("false", 5u, "false"));
  CHECK(json_roundtrip_eq(" \t\r\n 42 \r\n\t ", 12u, "42.0"));
  CHECK(json_roundtrip_eq("[]", 2u, "[]"));
  CHECK(json_roundtrip_eq("{}", 2u, "{}"));
  CHECK(json_roundtrip_eq("[ \t\r\n ]", 7u, "[]"));
  CHECK(json_roundtrip_eq("{ \r\n }", 6u, "{}"));
  CHECK(json_roundtrip_eq("[1,true,false,null,\"hi\",[],{}]", 30u, "[1.0,true,false,null,\"hi\",[],{}]"));
  CHECK(json_roundtrip_eq("{\"a\":[1,{\"b\":true}],\"c\":null}", 29u, "{\"a\":[1.0,{\"b\":true}],\"c\":null}"));

  /* Length-bounded input: do not read past data + len (no NUL needed). */
  CHECK(json_roundtrip_eq("12345garbage", 2u, "12.0"));
  CHECK(json_roundtrip_eq("\"abc\"TRAILING", 5u, "\"abc\""));
  CHECK(pino_json_parse_bytes("trueXYZ", 4u, NULL, NULL));

  /* Convenience wrapper pino_json_parse_str on both inline SSO and heap PinoString. */
  {
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    PinoString short_json = pino_str_from_bytes("[1,2,3]", 7);
    CHECK(pino_str_is_inline(&short_json));
    CHECK(pino_json_parse_str(short_json, &k_json_sink_cbs, &sink));
    PinoString out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "[1.0,2.0,3.0]"));
    pino_str_release(out);
    pino_str_release(short_json);

    json_sink_init(&sink, 0);
    PinoString long_json = pino_str_from_bytes("{\"long_key_exceeding_sso\": [1, 2, 3, 4]}", 40);
    CHECK(!pino_str_is_inline(&long_json));
    CHECK(pino_json_parse_str(long_json, &k_json_sink_cbs, &sink));
    out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "{\"long_key_exceeding_sso\":[1.0,2.0,3.0,4.0]}"));
    pino_str_release(out);
    pino_str_release(long_json);
  }

  /* 3. Exact binary64 number parsing: -0.0, exponents, subnormals, 53-bit ints, rounding, long decimals. */
  {
    const struct {
      const char* text;
      uint64_t expected_bits;
    } num_cases[] = {
        {"0", 0x0000000000000000ULL},
        {"-0", 0x8000000000000000ULL},
        {"-0.0", 0x8000000000000000ULL},
        {"-0e999999", 0x8000000000000000ULL},
        {"0e999999", 0x0000000000000000ULL},
        {"1e-400", 0x0000000000000000ULL},
        {"-1e-400", 0x8000000000000000ULL},
        {"0.1", f64_bits(0.1)},
        {"0.2", f64_bits(0.2)},
        {"0.3", f64_bits(0.3)},
        {"-3.14159", f64_bits(-3.14159)},
        {"1e20", f64_bits(1e20)},
        {"1e23", 0x44B52D02C7E14AF6ULL},
        {"1E+05", f64_bits(1e5)},
        {"1.5e-07", f64_bits(1.5e-7)},
        {"9007199254740991", f64_bits(9007199254740991.0)}, /* 2^53 - 1 */
        {"9007199254740992", f64_bits(9007199254740992.0)}, /* 2^53 */
        {"9007199254740993", f64_bits(9007199254740992.0)}, /* tie to even -> 2^53 */
        {"9007199254740995", f64_bits(9007199254740996.0)}, /* tie to even -> 2^53 + 4 */
        {"1.7976931348623157e308", 0x7FEFFFFFFFFFFFFFULL},  /* DBL_MAX */
        {"-1.7976931348623157e308", 0xFFEFFFFFFFFFFFFFULL}, /* -DBL_MAX */
        {"2.2250738585072014e-308", 0x0010000000000000ULL}, /* DBL_MIN */
        {"2.2250738585072012e-308", 0x0010000000000000ULL}, /* above midpoint -> rounds up to DBL_MIN */
        {"2.2250738585072011e-308", 0x000FFFFFFFFFFFFFULL}, /* below midpoint -> max subnormal */
        {"2.2250738585072009e-308", 0x000FFFFFFFFFFFFFULL}, /* max subnormal */
        {"5e-324", 0x0000000000000001ULL},                  /* min positive subnormal */
        {"-5e-324", 0x8000000000000001ULL},                 /* min negative subnormal */
        {"2.4703282292062327e-324", 0x0000000000000000ULL}, /* below 2^-1075 -> 0.0 */
        {"2.4703282292062328e-324", 0x0000000000000001ULL}, /* above 2^-1075 -> 5e-324 */
        {"1.0000000000000000000000000000000000000000", f64_bits(1.0)},
    };
    for (size_t i = 0; i < sizeof(num_cases) / sizeof(num_cases[0]); i++) {
      JsonTestSink sink;
      json_sink_init(&sink, 0);
      bool ok = pino_json_parse_bytes(num_cases[i].text, strlen(num_cases[i].text), &k_json_sink_cbs, &sink);
      CHECK(ok);
      CHECK(sink.number_count == 1);
      CHECK(sink.last_number_bits == num_cases[i].expected_bits);
      json_sink_free(&sink);
    }

    /* Very long decimal (> 768 digits) with sticky bit and exponent compensation. */
    char long_num[900];
    long_num[0] = '0';
    long_num[1] = '.';
    memset(long_num + 2, '0', 800u);
    long_num[802] = '1';
    memcpy(long_num + 803, "e801", 4u);
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes(long_num, 807u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_number_bits == f64_bits(1.0));
    json_sink_free(&sink);
  }

  /* 4. Strings: escapes, UTF-8 multibyte, surrogate pair combining, embedded NUL, scratch growth. */
  {
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes("\"a\\u0000b\"", 10u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 3u);
    CHECK(sink.last_str[0] == 'a' && sink.last_str[1] == '\0' && sink.last_str[2] == 'b');
    PinoString out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "\"a\\u0000b\""));
    pino_str_release(out);

    /* Surrogate pair \uD83D\uDE00 -> U+1F600 (😀: F0 9F 98 80). */
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes("\"\\uD83D\\uDE00\"", 14u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 4u && memcmp(sink.last_str, "\xF0\x9F\x98\x80", 4u) == 0);
    out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "\"\xF0\x9F\x98\x80\""));
    pino_str_release(out);

    /* Extreme surrogate pairs: U+10000 and U+10FFFF. */
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes("\"\\uD800\\uDC00\\uDBFF\\uDFFF\"", 26u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 8u && memcmp(sink.last_str, "\xF0\x90\x80\x80\xF4\x8F\xBF\xBF", 8u) == 0);
    json_sink_free(&sink);

    /* All standard escapes + BMP \uXXXX + raw UTF-8. */
    const char* esc_in = "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\\u0041\\u00e9\\u20AC\\u2028\xF0\x9F\x8C\xB2\"";
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes(esc_in, strlen(esc_in), &k_json_sink_cbs, &sink));
    const char* expected_decoded = "\"\\/\b\f\n\r\tA\xC3\xA9\xE2\x82\xAC\xE2\x80\xA8\xF0\x9F\x8C\xB2";
    CHECK(sink.last_str_len == strlen(expected_decoded));
    CHECK(memcmp(sink.last_str, expected_decoded, sink.last_str_len) == 0);
    out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "\"\\\"\\\\/\\b\\f\\n\\r\\tA\xC3\xA9\xE2\x82\xAC\xE2\x80\xA8\xF0\x9F\x8C\xB2\""));
    pino_str_release(out);

    /* Long escaped string forcing scratch buffer reallocation (> 64 bytes). */
    char long_esc[200];
    size_t p = 0u;
    long_esc[p++] = '"';
    for (int i = 0; i < 45; i++) {
      long_esc[p++] = '\\';
      long_esc[p++] = 'n';
      long_esc[p++] = 'a';
    }
    long_esc[p++] = '"';
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes(long_esc, p, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 90u);
    json_sink_free(&sink);
  }

  /* 5. Duplicate object keys emitted in exact input order. */
  {
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    const char* dup = "{\"a\":1,\"b\":2,\"a\":3}";
    CHECK(pino_json_parse_bytes(dup, strlen(dup), &k_json_sink_cbs, &sink));
    CHECK(sink.key_count == 3);
    CHECK(strcmp(sink.keys[0], "a") == 0 && strcmp(sink.keys[1], "b") == 0 && strcmp(sink.keys[2], "a") == 0);
    PinoString out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "{\"a\":1.0,\"b\":2.0,\"a\":3.0}"));
    pino_str_release(out);
  }

  /* 6. Exact container nesting depth boundary: depth 64 succeeds, depth 65 rejected. */
  {
    char arr64[140];
    for (int i = 0; i < 64; i++) arr64[i] = '[';
    arr64[64] = '1';
    for (int i = 0; i < 64; i++) arr64[65 + i] = ']';
    CHECK(pino_json_parse_bytes(arr64, 129u, NULL, NULL));

    char arr65[140];
    for (int i = 0; i < 65; i++) arr65[i] = '[';
    for (int i = 0; i < 65; i++) arr65[65 + i] = ']';
    CHECK(!pino_json_parse_bytes(arr65, 130u, NULL, NULL));

    char arr64_obj[140];
    for (int i = 0; i < 64; i++) arr64_obj[i] = '[';
    arr64_obj[64] = '{';
    arr64_obj[65] = '}';
    for (int i = 0; i < 64; i++) arr64_obj[66 + i] = ']';
    CHECK(!pino_json_parse_bytes(arr64_obj, 130u, NULL, NULL));

    /* Depth 64 nested objects succeeds; depth 65 fails. */
    char obj_buf[512];
    size_t op = 0u;
    for (int i = 0; i < 64; i++) {
      memcpy(obj_buf + op, "{\"a\":", 5u);
      op += 5u;
    }
    obj_buf[op++] = '0';
    for (int i = 0; i < 64; i++) obj_buf[op++] = '}';
    CHECK(pino_json_parse_bytes(obj_buf, op, NULL, NULL));

    op = 0u;
    for (int i = 0; i < 65; i++) {
      memcpy(obj_buf + op, "{\"a\":", 5u);
      op += 5u;
    }
    obj_buf[op++] = '0';
    for (int i = 0; i < 65; i++) obj_buf[op++] = '}';
    CHECK(!pino_json_parse_bytes(obj_buf, op, NULL, NULL));
  }

  /* 7. Comprehensive invalid inputs (root and nested). */
  {
    CHECK(!pino_json_parse_bytes(NULL, 1u, NULL, NULL));
    CHECK(!pino_json_parse_bytes("", 0u, NULL, NULL));
    CHECK(!pino_json_parse_bytes("1\0", 2u, NULL, NULL));           /* trailing NUL */
    CHECK(!pino_json_parse_bytes("\"a\0b\"", 5u, NULL, NULL));      /* unescaped NUL in string */
    CHECK(!pino_json_parse_bytes("{\"a\0b\":1}", 9u, NULL, NULL));  /* unescaped NUL in key */

    const char* bad_inputs[] = {
        "   \t\r\n  ",
        "\xEF\xBB\xBF" "1",
        "\xEF\xBB\xBF{}",
        "\v1",
        "\f1",
        "\xC2\xA0" "1",
        "1 2",
        "true false",
        "{} []",
        "[] ,",
        "// comment\n1",
        "/* comment */ 1",
        "[1 /* c */]",
        "[1,]",
        "[1, ]",
        "[,]",
        "{\"a\":1,}",
        "{,}",
        "[",
        "]",
        "{",
        "}",
        "[1 2]",
        "{\"a\" 1}",
        "{\"a\":}",
        "{1:2}",
        "{a:1}",
        "{'a':1}",
        "'hello'",
        "[1,2}",
        "{1]",
        "tru",
        "truee",
        "fals",
        "nul",
        "True",
        "NULL",
        "undefined",
        "\"unterminated",
        "\"line\nbreak\"",
        "\"raw\ttab\"",
        "\"raw\rcr\"",
        "\"ctrl\x01x\"",
        "\"ctrl\x1Fx\"",
        "\"\\x\"",
        "\"\\a\"",
        "\"\\'\"",
        "\"\\0\"",
        "\"\\u\"",
        "\"\\u123\"",
        "\"\\u123g\"",
        "\"\\",
        "\"\\uD800\"",
        "\"\\uDBFF\"",
        "\"\\uDC00\"",
        "\"\\uDFFF\"",
        "\"\\uD83Da\"",
        "\"\\uD83D\\n\"",
        "\"\\uD83D\\u0041\"",
        "\"\\uD83D\\uD83D\"",
        "\"\\uDE00\\uD83D\"",
        "\"\\uD83D\\u123\"",
        "\"\x80\"",
        "\"\xBF\"",
        "\"\xC0\xAF\"",
        "\"\xC1\x80\"",
        "\"\xC3\"",
        "\"\xE0\x80\x80\"",
        "\"\xE0\x9F\xBF\"",
        "\"\xE2\x82\"",
        "\"\xED\xA0\x80\"",
        "\"\xED\xBF\xBF\"",
        "\"\xF0\x80\x80\x80\"",
        "\"\xF0\x8F\xBF\xBF\"",
        "\"\xF0\x9F\x98\"",
        "\"\xF4\x90\x80\x80\"",
        "\"\xF5\x80\x80\x80\"",
        "\"\xFF\"",
        "+1",
        "-",
        "01",
        "-01",
        "00",
        ".5",
        "-.5",
        "1.",
        "-0.",
        "1.e2",
        "1e",
        "1e+",
        "1E-",
        "1e+a",
        "0x10",
        "NaN",
        "Infinity",
        "-Infinity",
        "1e309",
        "-1e309",
        "1e9999",
        "1.7976931348623159e308",
        "-1.7976931348623159e308",
        "[\"escaped\\nscratch\\tbuffer\", 1e9999]",
        "{\"k\\n1\": [\"a\\tb\", invalid]}",
    };
    for (size_t i = 0; i < sizeof(bad_inputs) / sizeof(bad_inputs[0]); i++) {
      JsonTestSink sink;
      json_sink_init(&sink, 0);
      bool ok = pino_json_parse_bytes(bad_inputs[i], strlen(bad_inputs[i]), &k_json_sink_cbs, &sink);
      if (ok) {
        printf("UNEXPECTED JSON PARSE SUCCESS: %s\n", bad_inputs[i]);
      }
      CHECK(!ok);
      json_sink_free(&sink);
    }
  }

  /* 8. Callback-abort cleanup at every event position (12 events total, including after escaped scratch alloc). */
  {
    const char* sample = "{\"k\\n1\":[null,true,false,1.5,\"hello\\u0020world\",{}]}";
    for (int abort_at = 1; abort_at <= 12; abort_at++) {
      JsonTestSink sink;
      json_sink_init(&sink, abort_at);
      bool ok = pino_json_parse_bytes(sample, strlen(sample), &k_json_sink_cbs, &sink);
      CHECK(!ok);
      CHECK(sink.events == abort_at);
      json_sink_free(&sink);
    }
  }

  /* 9. Writer SSO fast path, escaping, UTF-8 preservation, number formatting, and non-finite rejection. */
  {
    /* Short output (<= 22 bytes) uses inline SSO with 0 heap allocations. */
    uint64_t a0 = pino_stat_alloc_count;
    PinoJsonWriter w;
    pino_json_writer_init(&w);
    CHECK(pino_json_write_array_begin(&w));
    CHECK(pino_json_write_null(&w));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_bool(&w, true));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_bool(&w, false));
    CHECK(pino_json_write_array_end(&w));
    PinoString short_out = pino_json_writer_finish(&w);
    CHECK(pino_stat_alloc_count == a0);
    CHECK(pino_str_is_inline(&short_out));
    CHECK(str_is(short_out, "[null,true,false]"));
    pino_str_release(short_out);

    /* All control bytes 0x00..0x1F plus quotes, backslashes, HTML chars, U+2028/U+2029, emoji. */
    char ctrl[32];
    for (int i = 0; i < 32; i++) ctrl[i] = (char)i;
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, ctrl, 32u));
    PinoString ctrl_out = pino_json_writer_finish(&w);
    CHECK(str_is(ctrl_out,
                 "\"\\u0000\\u0001\\u0002\\u0003\\u0004\\u0005\\u0006\\u0007"
                 "\\b\\t\\n\\u000b\\f\\r\\u000e\\u000f"
                 "\\u0010\\u0011\\u0012\\u0013\\u0014\\u0015\\u0016\\u0017"
                 "\\u0018\\u0019\\u001a\\u001b\\u001c\\u001d\\u001e\\u001f\""));
    pino_str_release(ctrl_out);

    pino_json_writer_init(&w);
    const char* raw_utf8 = "\"\\<>&'/\x7F\xE2\x80\xA8\xE2\x80\xA9\xF0\x9F\x98\x80";
    CHECK(pino_json_write_pino_str(&w, pino_str_make_heap(NULL, raw_utf8, (int64_t)strlen(raw_utf8))));
    PinoString utf8_out = pino_json_writer_finish(&w);
    CHECK(str_is(utf8_out, "\"\\\"\\\\<>&'/\x7F\xE2\x80\xA8\xE2\x80\xA9\xF0\x9F\x98\x80\""));
    pino_str_release(utf8_out);

    /* Number spellings match pino_f64_to_str including -0.0, exponents, DBL_MAX/MIN, subnormals,
     * and pino_json_write_number performs zero extra PinoString heap allocations even for 23-24B floats. */
    const double nums[] = {
        0.0,
        -0.0,
        1.5,
        -1.0,
        -42.0,
        42.0,
        -3.5,
        1e20,
        1e-10,
        1.5e-7,
        0.0001,
        0.00001,
        1e16,
        1e17,
        5e-324,
        -5e-324,
        f64_from_bits(0x000FFFFFFFFFFFFFULL), /* largest subnormal */
        2.2250738585072014e-308,             /* DBL_MIN */
        -2.2250738585072014e-308,            /* -DBL_MIN */
        1.7976931348623157e308,              /* DBL_MAX */
        -1.7976931348623157e308,             /* -DBL_MAX */
    };
    for (size_t i = 0; i < sizeof(nums) / sizeof(nums[0]); i++) {
      pino_json_writer_init(&w);
      CHECK(pino_json_write_number(&w, nums[i]));
      PinoString got = pino_json_writer_finish(&w);
      PinoString exp = pino_f64_to_str(nums[i]);
      CHECK(pino_str_eq(got, exp));
      pino_str_release(got);
      pino_str_release(exp);
    }
    /* Zero extra PinoString allocs (or reallocs) when appending >22B floats into a pre-sized writer buffer. */
    static const char k_pad_160[] =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef";
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, k_pad_160, 160u)); /* reserves 256B capacity */
    uint64_t num_a0 = pino_stat_alloc_count;
#ifdef PINO_STATS
    uint64_t num_r0 = pino_stat_realloc_count;
#endif
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, -1.7976931348623157e308));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, -2.2250738585072014e-308));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, 1.7976931348623157e308));
    CHECK(pino_json_write_comma(&w));
    CHECK(pino_json_write_number(&w, -5e-324));
    CHECK(pino_stat_alloc_count == num_a0);
#ifdef PINO_STATS
    CHECK(pino_stat_realloc_count == num_r0);
#endif
    pino_json_writer_free(&w);

    /* Non-finite NaN / +Inf / -Inf return false cleanly without leaking (inline & heap). */
    const double bad_nums[3] = {
        f64_from_bits(0x7FF8000000000000ULL), /* NaN */
        f64_from_bits(0x7FF0000000000000ULL), /* +Inf */
        f64_from_bits(0xFFF0000000000000ULL), /* -Inf */
    };
    for (int i = 0; i < 3; i++) {
      pino_json_writer_init(&w);
      CHECK(!pino_json_write_number(&w, bad_nums[i]));
      pino_json_writer_free(&w);

      pino_json_writer_init(&w);
      CHECK(pino_json_write_string(&w, "force-heap-buffer-beyond-22-bytes", 33u));
      CHECK(!pino_json_write_number(&w, bad_nums[i]));
      pino_json_writer_free(&w);
    }
    /* SWAR pino_json_write_string escapes at every byte offset 0..39 plus UTF-8 and DEL. */
    const struct {
      unsigned char ch;
      const char* esc;
    } esc_cases[] = {
        {'"', "\\\""},
        {'\\', "\\\\"},
        {'\n', "\\n"},
        {0x00u, "\\u0000"},
        {0x01u, "\\u0001"},
        {0x1Fu, "\\u001f"},
    };
    for (size_t c = 0; c < sizeof(esc_cases) / sizeof(esc_cases[0]); c++) {
      for (size_t pos = 0; pos < 40u; pos++) {
        char raw[40];
        memset(raw, 'a', sizeof raw);
        raw[pos] = (char)esc_cases[c].ch;
        char expected[64];
        size_t elen = strlen(esc_cases[c].esc);
        size_t k = 0;
        expected[k++] = '"';
        if (pos > 0) {
          memset(expected + k, 'a', pos);
          k += pos;
        }
        memcpy(expected + k, esc_cases[c].esc, elen);
        k += elen;
        if (pos + 1u < 40u) {
          memset(expected + k, 'a', 40u - pos - 1u);
          k += 40u - pos - 1u;
        }
        expected[k++] = '"';
        expected[k] = '\0';

        pino_json_writer_init(&w);
        CHECK(pino_json_write_string(&w, raw, sizeof raw));
        PinoString got = pino_json_writer_finish(&w);
        CHECK(str_is(got, expected));
        pino_str_release(got);
      }
    }
    /* UTF-8 multibyte (é, 🚀) and DEL (0x7F) pass through unescaped across 8-byte boundaries. */
    for (size_t pos = 0; pos < 16u; pos++) {
      const char* mb = "\xC3\xA9" "x\xF0\x9F\x9A\x80"; /* 7 bytes */
      char raw[32];
      memset(raw, 'z', sizeof raw);
      memcpy(raw + pos, mb, 7u);
      raw[pos + 7u] = (char)0x7Fu;
      char expected[40];
      expected[0] = '"';
      memcpy(expected + 1, raw, sizeof raw);
      expected[1 + sizeof raw] = '"';
      expected[2 + sizeof raw] = '\0';

      pino_json_writer_init(&w);
      CHECK(pino_json_write_string(&w, raw, sizeof raw));
      PinoString got = pino_json_writer_finish(&w);
      CHECK((size_t)pino_str_len(&got) == sizeof raw + 2u &&
            memcmp(pino_str_data(&got), expected, sizeof raw + 2u) == 0);
      pino_str_release(got);
    }
    /* Mixed UTF-8 and escape sequences in the same word. */
    pino_json_writer_init(&w);
    CHECK(pino_json_write_string(&w, "\xC3\xA9\n\xF0\x9F\x9A\x80\"", 8u));
    PinoString mixed_utf8 = pino_json_writer_finish(&w);
    CHECK(str_is(mixed_utf8, "\"\xC3\xA9\\n\xF0\x9F\x9A\x80\\\"\""));
    pino_str_release(mixed_utf8);

    /* SWAR parser_parse_string boundaries at offsets 0..39 (escapes, UTF-8, control chars, bad UTF-8). */
    for (size_t pos = 0; pos < 40u; pos++) {
      /* Unescaped plain ASCII (exact length 40..40). */
      char plain[44];
      plain[0] = '"';
      memset(plain + 1, 'b', 40u);
      plain[41u] = '"';
      plain[42u] = '\0';
      CHECK(json_roundtrip_eq(plain, 42u, plain));

      /* Escape sequence '\\n' placed at offset pos (both before and after SWAR skip). */
      char esc_in[45];
      esc_in[0] = '"';
      memset(esc_in + 1, 'a', 41u);
      esc_in[1u + pos] = '\\';
      esc_in[2u + pos] = 'n';
      esc_in[42u] = '"';
      esc_in[43u] = '\0';
      CHECK(json_roundtrip_eq(esc_in, 43u, esc_in));

      /* Multibyte UTF-8 ("é") at offset pos. */
      char utf_in[45];
      utf_in[0] = '"';
      memset(utf_in + 1, 'c', 40u);
      utf_in[1u + pos] = (char)0xC3u;
      utf_in[2u + pos] = (char)0xA9u;
      utf_in[42u] = '"';
      utf_in[43u] = '\0';
      CHECK(json_roundtrip_eq(utf_in, 43u, utf_in));

      /* Unescaped control character 0x1F at offset pos must be rejected. */
      char ctrl_in[43];
      ctrl_in[0] = '"';
      memset(ctrl_in + 1, 'd', 40u);
      ctrl_in[1u + pos] = (char)0x1Fu;
      ctrl_in[41u] = '"';
      ctrl_in[42u] = '\0';
      JsonTestSink bad_sink;
      json_sink_init(&bad_sink, 0);
      CHECK(!pino_json_parse_bytes(ctrl_in, 42u, &k_json_sink_cbs, &bad_sink));
      json_sink_free(&bad_sink);

      /* Invalid UTF-8 lead byte 0xFF at offset pos must be rejected. */
      char bad_utf[43];
      bad_utf[0] = '"';
      memset(bad_utf + 1, 'e', 40u);
      bad_utf[1u + pos] = (char)0xFFu;
      bad_utf[41u] = '"';
      bad_utf[42u] = '\0';
      json_sink_init(&bad_sink, 0);
      CHECK(!pino_json_parse_bytes(bad_utf, 42u, &k_json_sink_cbs, &bad_sink));
      json_sink_free(&bad_sink);
    }
    /* Escaped prefix followed by >16 plain ASCII bytes and another escape. */
    {
      const char* mixed_esc = "\"\\t0123456789abcdef0123456789abcdef\\\"end\"";
      CHECK(json_roundtrip_eq(mixed_esc, strlen(mixed_esc), mixed_esc));
    }
  }

  /* 10. Zero leaks across every single JSON parser & writer test above. */
  CHECK(pino_stat_alloc_count - allocs_before == pino_stat_dealloc_count - frees_before);
#ifdef PINO_STATS
  CHECK(pino_stat_live_bytes == live_before);
#endif
}
#endif /* PINO_TEST_JSON */

#ifdef PINO_TEST_NET
static void check_net_error(int32_t kind, PinoString message, const char* expected) {
  CHECK(kind == PINO_IOERR_GREMLIN);
  CHECK(str_is(message, expected));
  pino_str_release(message);
}

static void check_eof(PinoTcpStream* stream) {
  PinoNetReadResult r = pino_tcp_stream_read_deadline(stream, 1, pino_net_now_ms() + 2000);
  CHECK(r.err_kind == 0 && r.len == 0 && r.data == NULL);
  pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
  pino_str_release(r.err_msg);
}

static void check_invalid_address(PinoString addr) {
  PinoTcpListenerResult l = pino_net_listen(addr);
  check_net_error(l.err_kind, l.err_msg, "Invalid network address.");
  CHECK(l.value == NULL);
  PinoTcpStreamResult c = pino_net_connect(addr);
  check_net_error(c.err_kind, c.err_msg, "Invalid network address.");
  CHECK(c.value == NULL);
}

static void check_stream_io(PinoTcpStream* client, PinoTcpStream* peer) {
  PinoNetReadResult small = pino_tcp_stream_read(peer, 0);
  PinoNetReadResult large = pino_tcp_stream_read(peer, 1048577);
  CHECK(small.err_kind == PINO_IOERR_GREMLIN && small.data == NULL);
  CHECK(large.err_kind == PINO_IOERR_GREMLIN && large.data == NULL);
  pino_str_release(small.err_msg);
  pino_str_release(large.err_msg);

  const uint8_t bytes[] = {0x41, 0, 0xff, 0x42, 0x43};
  int64_t deadline = pino_net_now_ms() + 25;
  PinoNetReadResult idle = pino_tcp_stream_read_deadline(peer, 32, deadline);
  check_net_error(idle.err_kind, idle.err_msg, "The connection timed out.");
  CHECK(pino_net_now_ms() >= deadline && idle.data == NULL);
  PinoNetResult expired = pino_tcp_stream_write_deadline(client, bytes, sizeof bytes, deadline);
  check_net_error(expired.err_kind, expired.err_msg, "The connection timed out.");
  CHECK(pino_tcp_stream_write(client, NULL, 0).err_kind == 0);
  PinoNetResult sent = pino_tcp_stream_write(client, bytes, sizeof bytes);
  CHECK(sent.err_kind == 0);
  size_t received = 0;
  deadline = pino_net_now_ms() + 2000;
  while (received < sizeof bytes && sent.err_kind == 0) {
    PinoNetReadResult r = pino_tcp_stream_read_deadline(peer, 2, deadline);
    CHECK(r.err_kind == 0 && r.len >= 1 && r.len <= 2);
    if (r.err_kind || !r.data || r.len <= 0) {
      pino_str_release(r.err_msg);
      break;
    }
    CHECK((size_t)r.len <= sizeof bytes - received && memcmp(r.data, bytes + received, (size_t)r.len) == 0);
    received += (size_t)r.len;
    pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
  }
  CHECK(received == sizeof bytes);
  pino_str_release(sent.err_msg);

  PinoTcpStream* alias = pino_tcp_stream_retain(client);
  pino_tcp_stream_close(alias);
  pino_tcp_stream_release(alias);
  check_eof(peer);
  PinoNetReadResult closed_read = pino_tcp_stream_read(client, 1);
  check_net_error(closed_read.err_kind, closed_read.err_msg, "This socket is closed.");
  PinoNetResult closed_write = pino_tcp_stream_write(client, bytes, sizeof bytes);
  check_net_error(closed_write.err_kind, closed_write.err_msg, "This socket is closed.");
}

static void check_replacement_stream(PinoTcpListener* listener, PinoTcpStream* client) {
  PinoTcpStreamResult other = pino_tcp_listener_accept(listener);
  CHECK(other.err_kind == 0 && other.value != NULL);
  if (other.value == NULL) return;
  const uint8_t marker = 0x7f;
  PinoNetResult sent = pino_tcp_stream_write(other.value, &marker, 1);
  CHECK(sent.err_kind == 0);
  if (!sent.err_kind) {
    PinoNetReadResult r = pino_tcp_stream_read(client, 1);
    CHECK(r.err_kind == 0 && r.len == 1 && r.data != NULL && r.data[0] == marker);
    pino_dealloc(pino_cur_alloc, r.data, (size_t)r.len);
    pino_str_release(r.err_msg);
  }
  pino_str_release(sent.err_msg);
  pino_tcp_stream_release(other.value); /* final drop closes without explicit close */
  check_eof(client);
}

static void test_net(void) {
  uint64_t allocs = pino_stat_alloc_count;
  uint64_t frees = pino_stat_dealloc_count;
  check_invalid_address(LIT(""));
  check_invalid_address(LIT("127.0.0.1"));
  check_invalid_address(LIT(":80"));
  check_invalid_address(LIT("127.0.0.1:"));
  check_invalid_address(LIT("127.0.0.1:-1"));
  check_invalid_address(LIT("127.0.0.1:99999"));
  check_invalid_address(LIT("127.0.0.1:80:1"));
  check_invalid_address(LIT("127.0.0.1\0:80"));
  check_invalid_address(LIT("127.0.0.1:80\0"));
  PinoTcpStreamResult zero = pino_net_connect(LIT("127.0.0.1:0"));
  check_net_error(zero.err_kind, zero.err_msg, "Invalid network address.");
  PinoTcpListenerResult shorthand = pino_net_listen(LIT("0:0"));
  check_net_error(shorthand.err_kind, shorthand.err_msg, "Invalid network address.");
  PinoTcpListenerResult named = pino_net_listen(LIT("localhost:0"));
  check_net_error(named.err_kind, named.err_msg, "Invalid network address.");

  PinoTcpListenerResult bound = pino_net_listen(LIT("127.0.0.1:0"));
  PinoTcpListener* listener = bound.value;
  CHECK(bound.err_kind == 0 && listener != NULL);
  if (!listener) return;
  PinoNetAddrResult addr = pino_tcp_listener_local_addr(listener);
  CHECK(addr.err_kind == 0 && pino_str_starts_with(addr.value, LIT("127.0.0.1:")));
  CHECK(!str_is(addr.value, "127.0.0.1:0"));

  /* The kernel queues the handshake before accept, so no second thread is needed. */
  PinoTcpStreamResult client = pino_net_connect(addr.value);
  CHECK(client.err_kind == 0 && client.value != NULL);
  if (client.value != NULL) {
    PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
    CHECK(peer.err_kind == 0 && peer.value != NULL);
    if (peer.value != NULL) {
      check_stream_io(client.value, peer.value);
      pino_tcp_stream_release(peer.value);
    }
    /* A new socket may already occupy the old descriptor. Neither another
     * close nor final release of the old wrapper may affect the new pair. */
    PinoTcpStreamResult next = pino_net_connect(addr.value);
    CHECK(next.err_kind == 0 && next.value != NULL);
    pino_tcp_stream_close(client.value);
    pino_tcp_stream_release(client.value);
    if (next.value != NULL) {
      check_replacement_stream(listener, next.value);
      pino_tcp_stream_release(next.value);
    }
  }
  pino_str_release(addr.value);
  PinoTcpListener* alias = pino_tcp_listener_retain(listener);
  pino_tcp_listener_close(alias);
  pino_tcp_listener_release(alias);
  pino_tcp_listener_close(listener);
  PinoNetAddrResult closed_addr = pino_tcp_listener_local_addr(listener);
  check_net_error(closed_addr.err_kind, closed_addr.err_msg, "This socket is closed.");
  PinoTcpStreamResult closed_accept = pino_tcp_listener_accept(listener);
  check_net_error(closed_accept.err_kind, closed_accept.err_msg, "This socket is closed.");
  pino_tcp_listener_release(listener);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
#endif /* PINO_TEST_NET */

#ifdef PINO_TEST_HTTP
typedef struct HttpFixture {
  const char* p;
  size_t remaining, fragment;
  int64_t deadline;
} HttpFixture;

static PinoNetResult http_fragment(void* ctx, uint8_t* data, size_t cap, int64_t deadline, size_t* count) {
  HttpFixture* f = ctx;
  if (!f->deadline) f->deadline = deadline;
  CHECK(f->deadline == deadline);
  size_t n = f->remaining < f->fragment ? f->remaining : f->fragment;
  if (n > cap) n = cap;
  memcpy(data, f->p, n);
  f->remaining -= n;
  f->p += n;
  *count = n;
  return (PinoNetResult){0, PINO_STR_EMPTY};
}

static void http_response(int status, const char* bytes, size_t n, const char* body, const char* headers) {
  for (int i = 0; i < 2; i++) {
    HttpFixture f = {bytes, n, i ? 8192u : 1u, 0};
    PinoHttpMessage msg;
    int rejection;
    PinoNetResult r = pino_http_decode(http_fragment, &f, false, &msg, &rejection);
    CHECK(r.err_kind == (status ? 0 : PINO_IOERR_GREMLIN));
    if (r.err_kind) {
      CHECK(str_is(r.err_msg, "Invalid HTTP response."));
      pino_str_release(r.err_msg);
      continue;
    }
    CHECK(msg.status == status && str_is(msg.body, body));
    char actual[512] = {0};
    size_t used = 0;
    for (int j = 0; j < msg.count; j++) {
      PinoHttpHeader h = msg.headers[j];
      int written = snprintf(actual + used, sizeof actual - used, "%.*s=%.*s|",
                             (int)pino_str_len(&h.name), pino_str_data(&h.name),
                             (int)pino_str_len(&h.value), pino_str_data(&h.value));
      if (written < 0 || (size_t)written >= sizeof actual - used) break;
      used += (size_t)written;
    }
    CHECK(!strcmp(actual, headers));
    pino_http_release(&msg);
  }
}

static void http_request_frame(const char* bytes, int expected) {
  HttpFixture f = {bytes, strlen(bytes), 1, 0};
  PinoHttpMessage msg;
  int rejection;
  PinoNetResult r = pino_http_decode(http_fragment, &f, true, &msg, &rejection);
  CHECK((r.err_kind ? rejection : 0) == expected);
  if (r.err_kind) pino_str_release(r.err_msg);
  else {
    CHECK(str_is(msg.method, "POST") && str_is(msg.target, "/?x=1") && str_is(msg.body, "h\xc3\xa9"));
    pino_http_release(&msg);
  }
}

/* Exercise both ends without a worker, including in the frozen C# harness.
 * Compare the complete wire through EOF so a stray HEAD body cannot hide
 * behind a client that correctly ignores it. Status zero expects rejection. */
static void http_exchange(PinoTcpListener* listener, PinoString url, PinoString method, PinoString body,
                          int status, PinoString reply, const char* expected) {
  PinoString addr, wire;
  PinoHttpHeader json = {LIT("Content-Type"), LIT("application/json")};
  PinoNetResult r = pino_http_encode_request(method, url, &json, pino_str_len(&body) != 0, body, &addr, &wire);
  CHECK((r.err_kind != 0) == (status == 0));
  if (r.err_kind) {
    CHECK(str_is(r.err_msg, "Invalid HTTP request."));
    pino_str_release(r.err_msg);
    if (status) return;
    PinoNetAddrResult local = pino_tcp_listener_local_addr(listener);
    CHECK(!local.err_kind);
    addr = local.value;
    wire = LIT("TRACE / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  }
  PinoTcpStreamResult client = pino_net_connect(addr);
  pino_str_release(addr);
  CHECK(!client.err_kind);
  if (!client.err_kind) {
    PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
    CHECK(!peer.err_kind);
    if (!peer.err_kind) {
      r = pino_tcp_stream_write(client.value, (const uint8_t*)pino_str_data(&wire), pino_str_len(&wire));
      CHECK(!r.err_kind);
      pino_str_release(r.err_msg);
      PinoHttpMessage msg;
      bool accepted = !r.err_kind && pino_http_receive_request(peer.value, &msg);
      CHECK(accepted == (status != 0));
      if (accepted) {
        CHECK(pino_str_eq(msg.method, method) && str_is(msg.target, "/items?x=1"));
        CHECK(pino_str_eq(msg.body, body));
        if (pino_str_len(&body)) {
          CHECK(msg.count == 4 && str_is(msg.headers[3].name, "content-type") &&
                str_is(msg.headers[3].value, "application/json"));
        }
        pino_http_release(&msg);
        PinoHttpHeader allow = {LIT("Allow"), LIT("GET, HEAD")};
        pino_http_write_response(peer.value, status, &allow, status == 405, reply);
      }
      pino_tcp_stream_release(peer.value);
      char buf[256];
      size_t used = 0;
      int64_t deadline = pino_net_now_ms() + 2000;
      while (used < sizeof buf) {
        size_t n = 0;
        r = pino_tcp_stream_receive(client.value, (uint8_t*)buf + used, sizeof buf - used, deadline, &n);
        CHECK(!r.err_kind);
        pino_str_release(r.err_msg);
        if (r.err_kind || !n) break;
        used += n;
      }
      CHECK(used == strlen(expected) && !memcmp(buf, expected, used));
    }
    pino_str_release(peer.err_msg);
    pino_tcp_stream_release(client.value);
  }
  pino_str_release(client.err_msg);
  pino_str_release(wire);
}

#ifdef PINO_TEST_THREADS
static void http_head_client(void* ctx, void* result, PinoString* panic) {
  PinoString url = pino_unpack_string(ctx);
  PinoHttpMessage msg;
  PinoNetResult r = pino_http_request(LIT("HEAD"), url, NULL, 0, PINO_STR_EMPTY, &msg);
  pino_str_release(url);
  if (r.err_kind) {
    *(bool*)result = false;
    if (!str_is(r.err_msg, "Invalid HTTP response.")) *panic = r.err_msg;
    else pino_str_release(r.err_msg);
    return;
  }
  *(bool*)result = true;
  if (msg.status != 200 || pino_str_len(&msg.body)) *panic = LIT("Unexpected HEAD response.");
  pino_http_release(&msg);
}

static void http_head_without_eof(PinoTcpListener* listener, PinoString url, const char* response, bool valid) {
  PinoTask* task = pino_task_spawn(http_head_client, pino_pack_string(url), sizeof(bool), NULL);
  PinoTcpStreamResult peer = pino_tcp_listener_accept(listener);
  CHECK(!peer.err_kind);
  if (!peer.err_kind) {
    PinoHttpMessage req;
    bool accepted = pino_http_receive_request(peer.value, &req);
    CHECK(accepted);
    if (accepted) {
      CHECK(str_is(req.method, "HEAD") && !pino_str_len(&req.body));
      pino_http_release(&req);
      PinoNetResult r = pino_tcp_stream_write(peer.value, (const uint8_t*)response, (int64_t)strlen(response));
      CHECK(!r.err_kind);
      pino_str_release(r.err_msg);
      /* The client must close first. Bound the wait even on a regression. */
      uint8_t byte;
      size_t n = 0;
      r = pino_tcp_stream_receive(peer.value, &byte, 1, pino_net_now_ms() + 2000, &n);
      CHECK(!r.err_kind && n == 0);
      pino_str_release(r.err_msg);
    }
    pino_tcp_stream_release(peer.value);
  }
  pino_str_release(peer.err_msg);
  bool success = false;
  CHECK(pino_task_join(task, &success, NULL) && success == valid);
  pino_task_release(task);
}
#endif

static void http_rest(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoTcpListenerResult bound = pino_net_listen(LIT("127.0.0.1:0"));
  CHECK(!bound.err_kind);
  if (bound.err_kind) {
    pino_str_release(bound.err_msg);
    return;
  }
  PinoNetAddrResult addr = pino_tcp_listener_local_addr(bound.value);
  CHECK(!addr.err_kind);
  if (!addr.err_kind) {
    PinoString parts[3] = {LIT("http://"), addr.value, LIT("/items?x=1")};
    PinoString url = pino_str_concat_n(parts, 3);
    PinoString json = LIT("{\"id\":42}");
    http_exchange(bound.value, url, LIT("PUT"), json, 201, json,
                  "HTTP/1.1 201 Created\r\nConnection: close\r\nContent-Length: 9\r\n\r\n{\"id\":42}");
    http_exchange(bound.value, url, LIT("PATCH"), json, 422, LIT("invalid"),
                  "HTTP/1.1 422 Unprocessable Entity\r\nConnection: close\r\nContent-Length: 7\r\n\r\ninvalid");
    http_exchange(bound.value, url, LIT("DELETE"), json, 204, PINO_STR_EMPTY,
                  "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
    http_exchange(bound.value, url, LIT("OPTIONS"), PINO_STR_EMPTY, 405, PINO_STR_EMPTY,
                  "HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\nContent-Length: 0\r\nAllow: GET, HEAD\r\n\r\n");
    http_exchange(bound.value, url, LIT("HEAD"), PINO_STR_EMPTY, 200, LIT("h\xc3\xa9"),
                  "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 3\r\n\r\n");
    http_exchange(bound.value, url, LIT("HEAD"), PINO_STR_EMPTY, 304, PINO_STR_EMPTY,
                  "HTTP/1.1 304 Not Modified\r\nConnection: close\r\n\r\n");
    http_exchange(bound.value, url, LIT("HEAD"), PINO_STR_EMPTY, 204, LIT("forbidden"),
                  "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    http_exchange(bound.value, url, LIT("GET"), PINO_STR_EMPTY, 429, LIT("later"),
                  "HTTP/1.1 429 Too Many Requests\r\nConnection: close\r\nContent-Length: 5\r\n\r\nlater");
    http_exchange(bound.value, url, LIT("POST"), json, 202, PINO_STR_EMPTY,
                  "HTTP/1.1 202 Accepted\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    http_exchange(bound.value, url, LIT("TRACE"), PINO_STR_EMPTY, 0, PINO_STR_EMPTY,
                  "HTTP/1.1 501 Not Implemented\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
#ifdef PINO_TEST_THREADS
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\n", true);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\n\r\n", true);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 1048577\r\n\r\n", true);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: +1\r\n\r\n", false);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\n", false);
    http_head_without_eof(bound.value, url, "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\n", false);
#endif
    pino_str_release(url);
    pino_str_release(addr.value);
  }
  pino_str_release(addr.err_msg);
  pino_tcp_listener_release(bound.value);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}

static void test_http(void) {
  PinoString addr, wire;
  PinoHttpHeader fields[] = {{LIT("X-Test"), LIT("one")}, {LIT("X-Test"), LIT("two")}};
  PinoNetResult r;
  const int codes[] = {400, 408, 413, 431, 500, 501};
  const char* reasons[] = {"Bad Request", "Request Timeout", "Payload Too Large",
                           "Request Header Fields Too Large", "Internal Server Error", "Not Implemented"};
  for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
    char expected[128];
    snprintf(expected, sizeof expected, "HTTP/1.1 %d %s\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
             codes[i], reasons[i]);
    uint64_t before = pino_stat_alloc_count;
    r = pino_http_encode_response(codes[i], NULL, 0, PINO_STR_EMPTY, &wire);
    CHECK(!r.err_kind && str_is(wire, expected));
    CHECK(!pino_str_is_inline(&wire) && !wire.u.heap.owner && pino_stat_alloc_count == before);
    pino_str_release(wire);
  }
#define HTTP_GET(expected) \
  r = pino_http_encode_request(LIT("GET"), LIT("http://example.org"), NULL, 0, PINO_STR_EMPTY, &addr, &wire); \
  CHECK(!r.err_kind && str_is(addr, "example.org:80") && str_is(wire, expected)); \
  pino_str_release(addr); pino_str_release(wire);
#define HTTP_POST(expected) \
  r = pino_http_encode_request(LIT("POST"), LIT("http://example.org:8080?x=1"), fields, 2, LIT("h\xc3\xa9"), &addr, &wire); \
  CHECK(!r.err_kind && str_is(addr, "example.org:8080") && str_is(wire, expected)); \
  pino_str_release(addr); pino_str_release(wire); \
  http_request_frame(expected, 0);
#define HTTP_CASE(status, bytes, body, headers) http_response(status, bytes, sizeof(bytes) - 1, body, headers);
#include "../../conformance/stdlib-http/frames.inc"
#undef HTTP_CASE
#undef HTTP_POST
#undef HTTP_GET

  /* No Content-Length. Force multiple growth steps, then validate at EOF. */
  {
    const char prefix[] = "HTTP/1.1 200 OK\r\n\r\n";
    size_t limit = 1048576, header = sizeof prefix - 1;
    char* frame = malloc(header + limit + 2);
    CHECK(frame != NULL);
    if (frame) {
      memcpy(frame, prefix, header);
      char* body = frame + header;
      memset(body, 'x', limit);
      body[limit] = '\0';
      http_response(200, frame, header + limit, body, "");
      body[limit] = 'x';
      http_response(0, frame, header + limit + 1, "", "");
      body[limit - 1] = (char)0xc3;
      http_response(0, frame, header + limit, "", "");
      free(frame);
    }
  }

  http_request_frame("GET / HTTP/1.1\r\n\r\n", 400);
  http_request_frame("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", 400);
  http_request_frame("GET / HTTP/1.1\r\nHost: user@host\r\n\r\n", 400);
  http_request_frame("TRACE / HTTP/1.1\r\nHost: a\r\n\r\n", 501);
  http_request_frame("CONNECT / HTTP/1.1\r\nHost: a\r\n\r\n", 501);
  http_request_frame("put / HTTP/1.1\r\nHost: a\r\n\r\n", 501);
  http_request_frame("OPTIONS * HTTP/1.1\r\nHost: a\r\n\r\n", 400);
  r = pino_http_encode_request(LIT("HEAD"), LIT("http://a"), NULL, 0, LIT("x"), &addr, &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "Invalid HTTP request."));
  pino_str_release(r.err_msg);
  http_rest();
  http_request_frame("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1048577\r\n\r\n", 413);
  http_request_frame("GET / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n", 501);
  r = pino_http_encode_response(200, fields, 2, LIT("h\xc3\xa9"), &wire);
  CHECK(!r.err_kind);
  http_response(200, pino_str_data(&wire), (size_t)pino_str_len(&wire), "h\xc3\xa9",
                "connection=close|content-length=3|x-test=one|x-test=two|");
  pino_str_release(wire);
  {
    const struct { int code; const char* reason; } phrases[] = {
      {301, "Moved Permanently"}, {302, "Found"}, {307, "Temporary Redirect"}, {308, "Permanent Redirect"},
      {401, "Unauthorized"}, {403, "Forbidden"}, {404, "Not Found"}, {409, "Conflict"},
      {415, "Unsupported Media Type"}, {502, "Bad Gateway"}, {503, "Service Unavailable"},
      {504, "Gateway Timeout"}, {599, ""}
    };
    for (size_t i = 0; i < sizeof phrases / sizeof phrases[0]; i++) {
      char expected[128];
      snprintf(expected, sizeof expected, "HTTP/1.1 %d %s\r\nConnection: close\r\nContent-Length: 0\r\n\r\n",
               phrases[i].code, phrases[i].reason);
      r = pino_http_encode_response(phrases[i].code, NULL, 0, PINO_STR_EMPTY, &wire);
      CHECK(!r.err_kind && str_is(wire, expected));
      pino_str_release(wire);
    }
  }
  r = pino_http_encode_response(204, NULL, 0, LIT("forbidden"), &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN);
  pino_str_release(r.err_msg);
  fields[0].value = LIT("bad\r\nInjected: x");
  r = pino_http_encode_request(LIT("GET"), LIT("http://a"), fields, 1, PINO_STR_EMPTY, &addr, &wire);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN);
  pino_str_release(r.err_msg);

  char* bytes = PINO_ALLOC(pino_cur_alloc, 1048600, "HTTP limits");
  const char* prefix = "HTTP/1.1 200 OK\r\n\r\n";
  size_t n = strlen(prefix);
  memcpy(bytes, prefix, n);
  memset(bytes + n, 'x', 1048577);
  for (int extra = 0; extra <= 1; extra++) {
    HttpFixture f = {bytes, n + 1048576 + extra, 8192, 0};
    PinoHttpMessage msg;
    int rejection;
    r = pino_http_decode(http_fragment, &f, false, &msg, &rejection);
    CHECK((r.err_kind != 0) == (extra != 0));
    if (r.err_kind) pino_str_release(r.err_msg);
    else {
      CHECK(pino_str_len(&msg.body) == 1048576);
      pino_http_release(&msg);
    }
  }
  strcpy(bytes, "GET / HTTP/1.1\r\nHost: a\r\n");
  for (int i = 0; i < 100; i++) strcat(bytes, "X: a\r\n");
  strcat(bytes, "\r\n");
  http_request_frame(bytes, 431);
  strcpy(bytes, "GET / HTTP/1.1\r\nHost: a\r\nX: ");
  n = strlen(bytes);
  memset(bytes + n, 'a', 32768);
  strcpy(bytes + n + 32768, "\r\n\r\n");
  http_request_frame(bytes, 431);
  pino_dealloc(pino_cur_alloc, bytes, 1048600);
}
#endif

#if defined(PINO_TEST_HTTP) && defined(PINO_THREADS)
#include <signal.h>

/* The owner publishes the ephemeral address after every factory succeeds.
 * Only the test thread calls CHECK. Worker observations use atomic counters. */
static struct {
  int32_t ready, made, dropped, handled, finished, errors, held, resume, stop;
  char address[32];
} pool_test;

typedef struct PoolTestContext {
  PinoString large;
  uint64_t before;
} PoolTestContext;

static bool pool_wait(int32_t* counter, int32_t value) {
  int64_t until = pino_net_now_ms() + 4000;
  while (pino_atomic_add_fetch(counter, 0) < value) {
    if (pino_net_now_ms() >= until) return false;
    pino_sleep_ms(1);
  }
  return true;
}

static PinoNetResult pool_test_make(int64_t factory_id, void** ctx) {
  PoolTestContext* local = PINO_ALLOC(pino_cur_alloc, sizeof *local, "HTTP test handler");
  local->large = PINO_STR_EMPTY;
  *ctx = local;
  int index = pino_atomic_add_fetch(&pool_test.made, 1);
  if (factory_id == 1 && index == 2) {
    return (PinoNetResult){PINO_IOERR_PERMISSION_DENIED,
                           pino_str_to_owned(LIT("The second worker could not build its handler."))};
  }
  return (PinoNetResult){0, PINO_STR_EMPTY};
}

static void pool_test_ready(PinoString addr) {
  snprintf(pool_test.address, sizeof pool_test.address, "%.*s", (int)pino_str_len(&addr), pino_str_data(&addr));
  pino_atomic_add_fetch(&pool_test.ready, 1);
}

static void pool_test_handle(void* ctx, const PinoHttpMessage* req, PinoHttpResponse* out) {
  PoolTestContext* local = ctx;
  pino_atomic_add_fetch(&pool_test.handled, 1);
  if (str_is(req->target, "/hold")) {
    int order = pino_atomic_add_fetch(&pool_test.held, 1);
    if (!pool_wait(&pool_test.resume, order)) pino_atomic_add_fetch(&pool_test.errors, 1);
  }
  out->status = 200;
  out->body = pino_str_len(&req->body) ? req->body : req->method;
  if (str_is(req->target, "/invalid")) out->status = 204;
  if (str_is(req->target, "/large")) {
    PinoStrBuf* b = pino_strbuf_alloc(1048576);
    memset(b->data, 'a', 1048576);
    out->body = local->large = pino_strbuf_seal(b, 1048576);
  }
  local->before = pino_stat_alloc_count;
}

static void pool_test_finish(void* ctx) {
  PoolTestContext* local = ctx;
  if (pino_stat_alloc_count != local->before) pino_atomic_add_fetch(&pool_test.errors, 1);
  pino_str_release(local->large);
  local->large = PINO_STR_EMPTY;
  pino_atomic_add_fetch(&pool_test.finished, 1);
}

static void pool_test_drop(void* ctx) {
  pino_dealloc(pino_cur_alloc, ctx, sizeof(PoolTestContext));
  pino_atomic_add_fetch(&pool_test.dropped, 1);
}

static const PinoHttpPoolCallbacks pool_test_callbacks = {
  pool_test_make, pool_test_handle, pool_test_finish, pool_test_drop, pool_test_ready
};

static void pool_test_owner(void* packet, void* result, PinoString* panic) {
  (void)result;
  PinoHttpPoolOptions* o = packet;
  PinoNetResult r = pino_http_serve_pool(LIT("127.0.0.1:0"), o, &pool_test_callbacks, 0, &pool_test.stop);
  pino_packet_free(o, sizeof *o);
  if (r.err_kind) *panic = r.err_msg;
}

static PinoTask* pool_test_start(PinoHttpPoolOptions options) {
  memset(&pool_test, 0, sizeof pool_test);
  PinoHttpPoolOptions* copy = pino_packet_alloc(sizeof *copy);
  *copy = options;
  PinoTask* task = pino_task_spawn(pool_test_owner, copy, 0, NULL);
  bool ready = pool_wait(&pool_test.ready, 1);
  CHECK(ready);
  if (ready) CHECK(pino_atomic_add_fetch(&pool_test.made, 0) == options.workers);
  return task;
}

static void pool_test_join(PinoTask* owner) {
  PinoString reason;
  bool ok = pino_task_join(owner, NULL, &reason);
  if (!ok) printf("HTTP pool failed: %.*s\n", (int)pino_str_len(&reason), pino_str_data(&reason));
  CHECK(ok);
  pino_str_release(reason);
  pino_task_release(owner);
  CHECK(pool_test.made == pool_test.dropped);
  CHECK(pool_test.handled == pool_test.finished && pool_test.errors == 0);
}

static void pool_send(PinoTcpStream* stream, const char* text) {
  if (!stream) return;
  PinoNetResult r = pino_tcp_stream_write(stream, (const uint8_t*)text, (int64_t)strlen(text));
  CHECK(!r.err_kind);
  pino_str_release(r.err_msg);
}

static PinoTcpStream* pool_connect(const char* text) {
  PinoString addr = PINO_STR_STATIC(pool_test.address, (int64_t)strlen(pool_test.address));
  PinoTcpStreamResult c = pino_net_connect(addr);
  CHECK(!c.err_kind && c.value);
  pino_str_release(c.err_msg);
  pool_send(c.value, text);
  return c.value;
}

static void pool_expect(PinoTcpStream* stream, const char* expected) {
  if (!stream) return;
  char bytes[512];
  size_t used = 0, length = strlen(expected);
  int64_t deadline = pino_net_now_ms() + 4000;
  while (used < length && length <= sizeof bytes) {
    size_t n;
    PinoNetResult r = pino_tcp_stream_receive(stream, (uint8_t*)bytes + used, length - used, deadline, &n);
    pino_str_release(r.err_msg);
    if (r.err_kind || !n) break;
    used += n;
  }
  CHECK(used == length && !memcmp(bytes, expected, used));
}

static void pool_expect_closed(PinoTcpStream* stream) {
  if (!stream) return;
  uint8_t byte;
  size_t n;
  PinoNetResult r = pino_tcp_stream_receive(stream, &byte, 1, pino_net_now_ms() + 2500, &n);
  CHECK(!r.err_kind && n == 0);
  pino_str_release(r.err_msg);
  pino_tcp_stream_release(stream);
}

#define POOL_KEEP "HTTP/1.1 200 OK\r\nConnection: keep-alive\r\nContent-Length: "
#define POOL_CLOSE "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
#define POOL_END "\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"
#define POOL_HOST " HTTP/1.1\r\nHost: a\r\n"
#define POOL_GET "GET /" POOL_HOST "\r\n"

static void pool_test_requests(void) {
  PinoTcpStream* peer = pool_connect("POST /" POOL_HOST "Content-Length: 3\r\n\r\nabc"
                                    "HEAD /" POOL_HOST "Connection: keep-alive\r\n\r\n");
  pool_expect(peer, POOL_KEEP "3\r\n\r\nabc" POOL_KEEP "4\r\n\r\n");
  pool_send(peer, "PUT /" POOL_HOST "Connection: upgrade\r\nConnection: foo, ClOsE , other\r\n\r\n");
  pool_expect(peer, POOL_CLOSE "3\r\n\r\nPUT");
  pool_expect_closed(peer);

  peer = pool_connect(POOL_GET POOL_GET POOL_GET POOL_GET);
  pool_expect(peer, POOL_KEEP "3\r\n\r\nGET" POOL_KEEP "3\r\n\r\nGET"
                    POOL_KEEP "3\r\n\r\nGET" POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(peer);

  peer = pool_connect("GET /invalid" POOL_HOST "\r\n");
  pool_expect(peer, "HTTP/1.1 500 Internal Server Error" POOL_END);
  pool_expect_closed(peer);
  int before = pino_atomic_add_fetch(&pool_test.handled, 0);
  const struct { const char* request; const char* error; } invalid[] = {
    {"GET / HTTP/1.1\r\n\r\n", "HTTP/1.1 400 Bad Request" POOL_END},
    {"POST /" POOL_HOST "Content-Length: 1048577\r\n\r\n", "HTTP/1.1 413 Payload Too Large" POOL_END},
    {"GET /" POOL_HOST "Transfer-Encoding: chunked\r\n\r\n", "HTTP/1.1 501 Not Implemented" POOL_END},
    {"TRACE /" POOL_HOST "\r\n", "HTTP/1.1 501 Not Implemented" POOL_END}
  };
  for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
    peer = pool_connect(invalid[i].request);
    pool_expect(peer, invalid[i].error);
    pool_expect_closed(peer);
  }
  CHECK(pino_atomic_add_fetch(&pool_test.handled, 0) == before);

  /* Keep one worker waiting on a truncated body while another serves a
   * valid request. The absolute deadline also covers subsequent fragments. */
  peer = pool_connect("PATCH /" POOL_HOST "Content-Length: 5\r\n\r\nab");
  PinoTcpStream* fast = pool_connect("OPTIONS /" POOL_HOST "Connection: close\r\n\r\n");
  pool_expect(fast, POOL_CLOSE "7\r\n\r\nOPTIONS");
  pool_expect_closed(fast);
  pool_send(peer, "c");
  pool_expect(peer, "HTTP/1.1 408 Request Timeout" POOL_END);
  pool_expect_closed(peer);
  peer = pool_connect(POOL_GET);
  pool_expect(peer, POOL_KEEP "3\r\n\r\nGET");
  pool_expect_closed(peer); /* idle expiry is silent */

  peer = pool_connect("GET /large" POOL_HOST "Connection: close\r\n\r\n");
  pool_expect(peer, POOL_CLOSE "1048576\r\n\r\n");
  size_t total = 0;
  bool valid = true;
  int64_t until = pino_net_now_ms() + 4000;
  while (peer && total < 1048576) {
    uint8_t data[8192];
    size_t n;
    PinoNetResult r = pino_tcp_stream_receive(peer, data, sizeof data, until, &n);
    pino_str_release(r.err_msg);
    if (r.err_kind || !n) break;
    for (size_t i = 0; i < n; i++) if (data[i] != 'a') valid = false;
    total += n;
  }
  CHECK(total == 1048576 && valid);
  pool_expect_closed(peer);
}

static void pool_wait_accepts(int32_t expected) {
  int64_t until = pino_net_now_ms() + 2000;
  while (pino_net_test_accept_count() < expected && pino_net_now_ms() < until) pino_sleep_ms(1);
  CHECK(pino_net_test_accept_count() == expected);
}

static void pool_test_backpressure(void) {
  int32_t base = pino_net_test_accept_count();
  PinoTcpStream* busy[4];
  for (int i = 0; i < 4; i++) {
    busy[i] = pool_connect(i == 0 ? "GET /hold" POOL_HOST "\r\n"
                                  : "GET /hold" POOL_HOST "Connection: close\r\n\r\n");
    CHECK(pool_wait(&pool_test.held, i + 1));
  }
  PinoTcpStream* queued = pool_connect("DELETE /" POOL_HOST "Connection: close\r\n\r\n");
  PinoTcpStream* backlog = pool_connect("POST /" POOL_HOST "Connection: close\r\n\r\n");
  pool_wait_accepts(base + 5);
  pino_sleep_ms(100);
  CHECK(pino_net_test_accept_count() == base + 5); /* four busy plus one queued */
  /* Only the first worker may return. The full FIFO must force close
   * on its reusable request before any worker can dequeue the next peer. */
  pino_atomic_add_fetch(&pool_test.resume, 1);
  pool_expect(busy[0], POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(busy[0]);
  pino_atomic_add_fetch(&pool_test.resume, 3);
  for (int i = 1; i < 4; i++) {
    pool_expect(busy[i], POOL_CLOSE "3\r\n\r\nGET");
    pool_expect_closed(busy[i]);
  }
  pool_expect(queued, POOL_CLOSE "6\r\n\r\nDELETE");
  pool_expect_closed(queued);
  pool_expect(backlog, POOL_CLOSE "4\r\n\r\nPOST");
  pool_expect_closed(backlog);
  CHECK(pino_net_test_accept_count() == base + 6);
  PinoTcpStream* recovered = pool_connect(POOL_GET "GET /" POOL_HOST "Connection: close\r\n\r\n");
  pool_expect(recovered, POOL_KEEP "3\r\n\r\nGET" POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(recovered);
}

static void pool_test_full_stop(PinoHttpPoolOptions o) {
  /* A held handler cannot be forcibly reaped. Once the drain deadline
   * passes, it must drop its result without starting a late write. */
  o.workers = 1;
  o.queue_capacity = 1;
  o.drain_timeout_ms = 100;
  int32_t base = pino_net_test_accept_count();
  void (*previous)(int) = signal(SIGTERM, SIG_IGN);
  PinoTask* owner = pool_test_start(o);
  PinoTcpStream* active = pool_connect("GET /hold" POOL_HOST "\r\n");
  CHECK(pool_wait(&pool_test.held, 1));
  PinoTcpStream* queued = pool_connect("");
  pool_wait_accepts(base + 2);
  CHECK(raise(SIGTERM) == 0);
  pool_expect_closed(queued);
  pino_atomic_add_fetch(&pool_test.stop, 1); /* fallback if the signal was lost */
  pino_sleep_ms(150);
  pino_atomic_add_fetch(&pool_test.resume, 1);
  pool_expect_closed(active);
  pool_test_join(owner);
  CHECK(signal(SIGTERM, previous) == SIG_IGN);
  CHECK(pool_test.handled == 1);
}

static void test_http_pool(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoHttpPoolOptions o = PINO_HTTP_POOL_DEFAULTS;
  CHECK(pino_net_test_open_sockets() == 0);
  o.workers = INT64_MAX;
  PinoNetResult r = pino_http_serve_pool(LIT("127.0.0.1:0"), &o, &pool_test_callbacks, 0, NULL);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN && !pool_test.made);
  pino_str_release(r.err_msg);
  o.workers = 4;
  r = pino_http_serve_pool(LIT("127.0.0.1:0"), &o, &pool_test_callbacks, 1, NULL);
  CHECK(r.err_kind == PINO_IOERR_PERMISSION_DENIED && str_is(r.err_msg, "The second worker could not build its handler."));
  CHECK(pool_test.made == 4 && pool_test.dropped == 4 && !pool_test.ready);
  pino_str_release(r.err_msg);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);

  o.idle_timeout_ms = 150;
  o.read_timeout_ms = 600;
  o.max_keepalive_requests = 4;
  PinoTask* owner = pool_test_start(o);
  pool_test_requests();
  pino_atomic_add_fetch(&pool_test.stop, 1);
  pool_test_join(owner);

  o.idle_timeout_ms = 10000;
  o.read_timeout_ms = 5000;
  o.queue_capacity = 1;
  owner = pool_test_start(o);
  pool_test_backpressure();
  pino_atomic_add_fetch(&pool_test.stop, 1);
  pool_test_join(owner);

  owner = pool_test_start(o);
  r = pino_http_serve_pool(LIT("127.0.0.1:0"), &o, &pool_test_callbacks, 0, NULL);
  CHECK(r.err_kind == PINO_IOERR_GREMLIN && str_is(r.err_msg, "An HTTP pool is already running."));
  pino_str_release(r.err_msg);
  PinoTcpStream* idle = pool_connect(POOL_GET);
  pool_expect(idle, POOL_KEEP "3\r\n\r\nGET");
  PinoTcpStream* active = pool_connect("GET /hold" POOL_HOST "\r\n");
  CHECK(pool_wait(&pool_test.held, 1));
  pino_atomic_add_fetch(&pool_test.stop, 1);
  pool_expect_closed(idle); /* wakes well before the 10-second idle deadline */
  pino_atomic_add_fetch(&pool_test.resume, 1);
  pool_expect(active, POOL_CLOSE "3\r\n\r\nGET");
  pool_expect_closed(active);
  pool_test_join(owner);
  CHECK(pool_test.handled == 2);
  pool_test_full_stop(o);
  CHECK(pino_net_test_open_sockets() == 0);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
#undef POOL_KEEP
#undef POOL_CLOSE
#undef POOL_END
#undef POOL_HOST
#undef POOL_GET
#endif

#ifdef PINO_TEST_THREADS
/* Only the parent uses CHECK. Workers report through their own result slots. */
static void thread_fatal(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  (void)result;
  (void)panic;
  PINO_FRAME_PUSH("worker frame");
  pino_panic_cstr_at("worker failed", PINO_HERE);
  PINO_FRAME_POP();
}

static void thread_value(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  if (pino_frame_top != NULL || pino_cur_alloc != &pino_sys_alloc) {
    *panic = LIT("inherited parent state");
    return;
  }
  PINO_FRAME_PUSH("local frame");
  pino_rand_seed(77);
  double first = pino_rand_float();
  /* Exercise all six slab classes and local RC while other workers run. */
  for (int i = 0; i < 128; i++) {
    size_t n = (size_t)i + 1;
    void* p = PINO_ALLOC(pino_cur_alloc, n, "worker block");
    p = PINO_REALLOC(pino_cur_alloc, p, n, n + 1, "worker block");
    pino_dealloc(pino_cur_alloc, p, n + 1);
  }
  pino_rand_seed(77);
  if (first != pino_rand_float() || pino_frame_top->prev != NULL) {
    *panic = LIT("corrupted worker state");
  } else {
    PinoString value = pino_str_to_owned(LIT("a heap string returned from a worker"));
    PinoString copy = pino_str_retain(value);
    *(PinoStringPacket**)result = pino_pack_string(copy);
    pino_str_release(copy);
    pino_str_release(value);
  }
  PINO_FRAME_POP();
}

static void thread_diagnostic(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  (void)result;
  *panic = pino_str_to_owned(LIT("a diagnostic from the worker heap"));
}

#ifdef PINO_DEBUG_RC
static void thread_leak(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  (void)result;
  (void)panic;
  (void)PINO_ALLOC(pino_cur_alloc, 8, "leaked worker block");
}
#endif

static void thread_eprint_worker(void* ctx, void* result, PinoString* panic) {
  (void)result;
  (void)panic;
  int id = *(const int*)ctx;
  for (int j = 0; j < 16; j++) {
    char buf[40];
    int n = snprintf(buf, sizeof buf, "SYNC:W%d:%02d:0123456789abcdef", id, j);
    PinoString line = pino_str_from_bytes(buf, n);
    pino_eprint_line_sync(line);
    pino_str_release(line);
  }
}

static void thread_child(const char* name) {
  if (!strcmp(name, "thread_eprint_sync")) {
    int ids[4] = {0, 1, 2, 3};
    PinoTask* tasks[4];
    for (int i = 0; i < 4; i++) tasks[i] = pino_task_spawn(thread_eprint_worker, &ids[i], 0, NULL);
    for (int i = 0; i < 4; i++) {
      pino_task_join(tasks[i], NULL, NULL);
      pino_task_release(tasks[i]);
    }
    return;
  }
  if (!strcmp(name, "thread_zero")) pino_chan_new(0, sizeof(int), NULL);
  if (!strcmp(name, "thread_negative")) pino_chan_new(-1, sizeof(int), NULL);
  if (!strcmp(name, "thread_overflow")) pino_chan_new(INT64_MAX, sizeof(int), NULL);
  if (!strcmp(name, "thread_join")) {
    PinoTask* t = pino_task_spawn(thread_value, NULL, sizeof(PinoStringPacket*), pino_drop_string_packet);
    pino_task_join(t, NULL, NULL);
    pino_task_join(t, NULL, NULL);
    pino_task_release(t);
  }
  if (!strcmp(name, "thread_fatal")) {
    PINO_FRAME_PUSH("parent frame");
    pino_task_release(pino_task_spawn(thread_fatal, NULL, 0, NULL));
    PINO_FRAME_POP();
  }
#ifdef PINO_DEBUG_RC
  if (!strcmp(name, "thread_packet_leak")) {
    putenv("PINO_FAIL_ON_LEAK=1");
    (void)pino_pack_string(LIT("discarded"));
  }
  if (!strcmp(name, "thread_leak")) {
    putenv("PINO_FAIL_ON_LEAK=1");
    pino_task_release(pino_task_spawn(thread_leak, NULL, 0, NULL));
  }
#endif
}

static int thread_drops;

static void count_string_drop(void* slot) {
  thread_drops++;
  pino_drop_string_packet(slot);
}

static void test_task_lifetime(void) {
  char err[4096];
  CHECK(run_child("thread_join", err, sizeof err) == 101);
  CHECK(contains(err, "This task was already joined."));
  CHECK(run_child("thread_fatal", err, sizeof err) == 101);
  CHECK(contains(err, "thread 'worker' panicked at 'worker failed'"));
  CHECK(contains(err, "0: worker frame") && !contains(err, "parent frame"));
#ifdef PINO_DEBUG_RC
  CHECK(run_child("thread_leak", err, sizeof err) == 102);
  CHECK(contains(err, "LEAK: leaked worker block"));
  CHECK(run_child("thread_packet_leak", err, sizeof err) == 102);
  CHECK(contains(err, "LEAK: 1 task or channel allocation"));
#endif

  PINO_FRAME_PUSH("parent frame");
  pino_rand_seed(123);
  double expected = pino_rand_float();
  pino_rand_seed(123);
  /* Debug quarantine may call this allocator after the function returns. */
  static PinoAlloc parent_alloc;
  parent_alloc = pino_sys_alloc;
  pino_cur_alloc = &parent_alloc;
  PinoTask* tasks[8];
  for (int i = 0; i < 8; i++) {
    tasks[i] = pino_task_spawn(thread_value, NULL, sizeof(PinoStringPacket*), pino_drop_string_packet);
  }
  for (int i = 0; i < 8; i++) {
    PinoStringPacket* packet;
    PinoString panic;
    bool ok = pino_task_join(tasks[i], &packet, &panic);
    pino_task_release(tasks[i]);
    CHECK(ok && pino_str_len(&panic) == 0);
    pino_str_release(panic);
    if (ok) {
      PinoString value = pino_unpack_string(packet);
      CHECK(str_is(value, "a heap string returned from a worker"));
      CHECK(!pino_str_is_inline(&value) && value.u.heap.owner->hdr.rc == 1);
      pino_str_release(value);
    }
  }
  CHECK(pino_cur_alloc == &parent_alloc);
  pino_cur_alloc = &pino_sys_alloc;
  CHECK(pino_rand_float() == expected);
  CHECK(pino_frame_top == &pino_frame_self_);
  PINO_FRAME_POP();

  PinoTask* task = pino_task_spawn(thread_diagnostic, NULL, sizeof(int), count_string_drop);
  PinoString panic;
  int untouched = 42;
  CHECK(!pino_task_join(task, &untouched, &panic));
  CHECK(untouched == 42 && str_is(panic, "a diagnostic from the worker heap"));
  pino_str_release(panic);
  pino_task_release(task);
  task = pino_task_spawn(thread_value, NULL, sizeof(PinoStringPacket*), count_string_drop);
  pino_task_retain(task);
  pino_task_release(task);
  CHECK(thread_drops == 0);
  pino_task_release(task); /* waits and drops the unclaimed result exactly once */
  CHECK(thread_drops == 1);
}

static void blocked_send(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  int value = 3;
  *(bool*)result = pino_chan_send(ctx, &value);
  pino_chan_release(ctx);
}

static void blocked_recv(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  int value;
  *(bool*)result = pino_chan_recv(ctx, &value);
  pino_chan_release(ctx);
}

static void test_channel_close(bool full) {
  PinoChannel* ch = pino_chan_new(2, sizeof(int), NULL);
  int one = 1, two = 2, out = 0;
  if (full) {
    CHECK(pino_chan_send(ch, &one));
    CHECK(pino_chan_send(ch, &two));
  }
  PinoTask* blocked[3];
  for (int i = 0; i < 3; i++) {
    pino_chan_retain(ch);
    blocked[i] = pino_task_spawn(full ? blocked_send : blocked_recv, ch, sizeof(bool), NULL);
  }
  /* Observe actual waits, independent of scheduling and spurious wakeups. */
  for (int i = 0; i < 2000 && pino_chan_waiter_count(ch) != 3; i++) pino_sleep(1);
  CHECK(pino_chan_waiter_count(ch) == 3);
  pino_chan_close(ch);
  pino_chan_close(ch);
  for (int i = 0; i < 3; i++) {
    bool success = true;
    CHECK(pino_task_join(blocked[i], &success, NULL) && !success);
    pino_task_release(blocked[i]);
  }
  CHECK(!pino_chan_send(ch, &one));
  if (full) {
    CHECK(pino_chan_recv(ch, &out) && out == 1);
    CHECK(pino_chan_recv(ch, &out) && out == 2);
  }
  CHECK(!pino_chan_recv(ch, &out));
  pino_chan_release(ch);
}

enum { PRODUCERS = 4, MESSAGES = 200, TOTAL_MESSAGES = PRODUCERS * MESSAGES };
typedef struct Producer {
  PinoChannel* ch;
  int base;
} Producer;

static void produce(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  Producer* producer = ctx;
  int i;
  for (i = 0; i < MESSAGES; i++) {
    int value = producer->base + i;
    if (!pino_chan_send(producer->ch, &value)) break;
  }
  *(int*)result = i;
  pino_chan_release(producer->ch);
}

typedef struct Received {
  int seen[TOTAL_MESSAGES];
  int invalid;
} Received;

static void consume(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  Received* counts = result;
  memset(counts, 0, sizeof *counts);
  int value;
  while (pino_chan_recv(ctx, &value)) {
    if (value < 0 || value >= TOTAL_MESSAGES) counts->invalid++;
    else counts->seen[value]++;
  }
  pino_chan_release(ctx);
}

static void test_channel_stress(void) {
  PinoChannel* ch = pino_chan_new(2, sizeof(int), NULL);
  /* One producer gives an unambiguous order across repeated ring wraps. */
  Producer single = {ch, 0};
  pino_chan_retain(ch);
  PinoTask* task = pino_task_spawn(produce, &single, sizeof(int), NULL);
  for (int i = 0; i < MESSAGES; i++) {
    int value;
    CHECK(pino_chan_recv(ch, &value) && value == i);
  }
  int total;
  CHECK(pino_task_join(task, &total, NULL) && total == MESSAGES);
  pino_task_release(task);

  Producer producers[PRODUCERS];
  PinoTask* senders[PRODUCERS];
  PinoTask* receivers[2];
  for (int i = 0; i < PRODUCERS; i++) {
    producers[i].ch = ch;
    producers[i].base = i * MESSAGES;
    pino_chan_retain(ch);
    senders[i] = pino_task_spawn(produce, &producers[i], sizeof(int), NULL);
  }
  for (int i = 0; i < 2; i++) {
    pino_chan_retain(ch);
    receivers[i] = pino_task_spawn(consume, ch, sizeof(Received), NULL);
  }
  for (int i = 0; i < PRODUCERS; i++) {
    int sent = 0;
    CHECK(pino_task_join(senders[i], &sent, NULL) && sent == MESSAGES);
    pino_task_release(senders[i]);
  }
  pino_chan_close(ch);
  pino_chan_release(ch);
  Received counts[2] = {0};
  for (int i = 0; i < 2; i++) {
    CHECK(pino_task_join(receivers[i], &counts[i], NULL) && !counts[i].invalid);
    pino_task_release(receivers[i]);
  }
  for (int i = 0; i < TOTAL_MESSAGES; i++) CHECK(counts[0].seen[i] + counts[1].seen[i] == 1);
}

typedef struct {
  uint64_t v[8];
} TaskInline64;

typedef struct {
  uint64_t v[16];
} TaskLarge128;

static int g_task_slot_drops;

static void count_slot_drop(void* slot) {
  (void)slot;
  g_task_slot_drops++;
}

static void task_ret_i64(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  if (((uintptr_t)result & 7u) != 0u) {
    *panic = LIT("unaligned inline i64 slot");
    return;
  }
  *(int64_t*)result = 0x123456789ABCDEF0LL;
}

static void task_ret_64(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  if (((uintptr_t)result & 7u) != 0u) {
    *panic = LIT("unaligned inline 64B slot");
    return;
  }
  TaskInline64* out = (TaskInline64*)result;
  for (int i = 0; i < 8; i++) out->v[i] = 0xA000000000000000ull + (uint64_t)i * 17u;
}

static void task_ret_128(void* ctx, void* result, PinoString* panic) {
  (void)ctx;
  (void)panic;
  TaskLarge128* out = (TaskLarge128*)result;
  for (int i = 0; i < 16; i++) out->v[i] = 0xB000000000000000ull + (uint64_t)i * 31u;
}

static void test_task_inline_results(void) {
  CHECK(sizeof(TaskInline64) == 64u);
  CHECK(sizeof(TaskLarge128) == 128u);
  g_task_slot_drops = 0;

  /* 1. Scalar int64_t (8 B): stored inline inside PinoTask (1 alloc, 1 free). */
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  PinoTask* t_i64 = pino_task_spawn(task_ret_i64, NULL, sizeof(int64_t), NULL);
  int64_t got_i64 = 0;
  PinoString panic = PINO_STR_EMPTY;
  CHECK(pino_task_join(t_i64, &got_i64, &panic) && pino_str_len(&panic) == 0);
  CHECK(got_i64 == 0x123456789ABCDEF0LL);
  pino_str_release(panic);
  pino_task_release(t_i64);
  CHECK(pino_stat_alloc_count - a0 == 1u && pino_stat_dealloc_count - f0 == 1u);

  /* 2. Exact 64 B struct: stored inline inside PinoTask (1 alloc, 1 free). */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  PinoTask* t64 = pino_task_spawn(task_ret_64, NULL, sizeof(TaskInline64), count_slot_drop);
  TaskInline64 got64 = {{0}};
  CHECK(pino_task_join(t64, &got64, &panic) && pino_str_len(&panic) == 0);
  for (int i = 0; i < 8; i++) CHECK(got64.v[i] == 0xA000000000000000ull + (uint64_t)i * 17u);
  pino_str_release(panic);
  pino_task_release(t64);
  CHECK(g_task_slot_drops == 0);
  CHECK(pino_stat_alloc_count - a0 == 1u && pino_stat_dealloc_count - f0 == 1u);

  /* 3. Unclaimed 64 B inline task: drop callback runs once, still 1 alloc / 1 free. */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  PinoTask* t64_drop = pino_task_spawn(task_ret_64, NULL, sizeof(TaskInline64), count_slot_drop);
  pino_task_release(t64_drop);
  CHECK(g_task_slot_drops == 1);
  CHECK(pino_stat_alloc_count - a0 == 1u && pino_stat_dealloc_count - f0 == 1u);

  /* 4. Out-of-line 128 B struct: separate packet alloc/free (2 allocs, 2 frees). */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  PinoTask* t128 = pino_task_spawn(task_ret_128, NULL, sizeof(TaskLarge128), count_slot_drop);
  TaskLarge128 got128 = {{0}};
  CHECK(pino_task_join(t128, &got128, &panic) && pino_str_len(&panic) == 0);
  for (int i = 0; i < 16; i++) CHECK(got128.v[i] == 0xB000000000000000ull + (uint64_t)i * 31u);
  pino_str_release(panic);
  pino_task_release(t128);
  CHECK(g_task_slot_drops == 1);
  CHECK(pino_stat_alloc_count - a0 == 2u && pino_stat_dealloc_count - f0 == 2u);

  /* 5. Unclaimed 128 B out-of-line task: drop callback runs once, 2 allocs / 2 frees. */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  PinoTask* t128_drop = pino_task_spawn(task_ret_128, NULL, sizeof(TaskLarge128), count_slot_drop);
  pino_task_release(t128_drop);
  CHECK(g_task_slot_drops == 2);
  CHECK(pino_stat_alloc_count - a0 == 2u && pino_stat_dealloc_count - f0 == 2u);
}

static void match_shared_regex(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  bool ok = true;
  for (int i = 0; i < 500 && ok; i++) {
    ok = pino_regex_has_match(ctx, LIT("abc12345")) && !pino_regex_has_match(ctx, LIT("abc12"));
  }
  *(bool*)result = ok;
}

typedef struct DelayedChanOp {
  PinoChannel* ch;
  int64_t delay_ms;
  int64_t value;
  bool close_only;
} DelayedChanOp;

static void delayed_chan_worker(void* ctx, void* result, PinoString* panic) {
  (void)result;
  (void)panic;
  DelayedChanOp* op = (DelayedChanOp*)ctx;
  pino_sleep_ms(op->delay_ms);
  if (op->close_only) {
    pino_chan_close(op->ch);
  } else {
    (void)pino_chan_send(op->ch, &op->value);
  }
  pino_chan_release(op->ch);
}

static void test_channel_try_and_timeout(void) {
  uint64_t a0 = pino_stat_alloc_count, f0 = pino_stat_dealloc_count;
  PinoChannel* ch = pino_chan_new(2, sizeof(int64_t), NULL);
  int64_t got = 0;

  /* Empty open channel: try_recv and <= 0 timeout return 0 immediately. */
  CHECK(pino_chan_try_recv(ch, &got) == 0);
  CHECK(pino_chan_recv_timeout(ch, &got, 0) == 0);
  CHECK(pino_chan_recv_timeout(ch, &got, -10) == 0);

  /* Send one item: try_recv returns 1 and empties channel. */
  int64_t sent = 12345;
  CHECK(pino_chan_send(ch, &sent));
  CHECK(pino_chan_try_recv(ch, &got) == 1 && got == 12345);
  CHECK(pino_chan_try_recv(ch, &got) == 0);

  /* Timeout on empty open channel returns 0 after deadline. */
  int64_t t0 = pino_monotonic_ms();
  CHECK(pino_chan_recv_timeout(ch, &got, 35) == 0);
  CHECK(pino_monotonic_ms() - t0 >= 15);

  /* Producer wakes timed waiter with item -> returns 1. */
  DelayedChanOp send_op = {ch, 25, 987654, false};
  pino_chan_retain(ch);
  PinoTask* sender = pino_task_spawn(delayed_chan_worker, &send_op, 0, NULL);
  got = 0;
  CHECK(pino_chan_recv_timeout(ch, &got, 2000) == 1 && got == 987654);
  CHECK(pino_task_join(sender, NULL, NULL));
  pino_task_release(sender);

  /* Producer closes empty channel while waiter sleeps -> returns -1. */
  DelayedChanOp close_op = {ch, 25, 0, true};
  pino_chan_retain(ch);
  PinoTask* closer = pino_task_spawn(delayed_chan_worker, &close_op, 0, NULL);
  CHECK(pino_chan_recv_timeout(ch, &got, 2000) == -1);
  CHECK(pino_task_join(closer, NULL, NULL));
  pino_task_release(closer);

  /* Already-closed channel returns -1 immediately even with positive timeout. */
  CHECK(pino_chan_try_recv(ch, &got) == -1);
  CHECK(pino_chan_recv_timeout(ch, &got, 500) == -1);
  pino_chan_release(ch);

  /* Closing with buffered item drains item (1) before returning -1. */
  PinoChannel* ch2 = pino_chan_new(2, sizeof(int64_t), NULL);
  sent = 77;
  CHECK(pino_chan_send(ch2, &sent));
  pino_chan_close(ch2);
  got = 0;
  CHECK(pino_chan_try_recv(ch2, &got) == 1 && got == 77);
  CHECK(pino_chan_try_recv(ch2, &got) == -1);
  CHECK(pino_chan_recv_timeout(ch2, &got, 200) == -1);
  pino_chan_release(ch2);

  CHECK(pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0);
}

static void test_threads(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  test_task_lifetime();
  test_task_inline_results();
  test_channel_try_and_timeout();
  const char* cases[] = {"thread_zero", "thread_negative", "thread_overflow"};
  for (int i = 0; i < 3; i++) {
    char err[4096];
    CHECK(run_child(cases[i], err, sizeof err) == 101);
    CHECK(contains(err, "Channel capacity must be positive and fit in memory."));
  }
  test_channel_close(true);
  test_channel_close(false);
  test_channel_stress();

  /* Keep one owner alive across all workers, including cold DFA transitions. */
  PinoRegex* shared = pino_regex_compile(LIT("[a-z]+[0-9]{3}"), PINO_HERE);
  PinoTask* matches[4];
  for (int i = 0; i < 4; i++) matches[i] = pino_task_spawn(match_shared_regex, shared, sizeof(bool), NULL);
  for (int i = 0; i < 4; i++) {
    bool ok = false;
    CHECK(pino_task_join(matches[i], &ok, NULL) && ok);
    pino_task_release(matches[i]);
  }
  pino_regex_release(shared);

  /* Wrap the ring, then leave two owned packets buffered on final drop. */
  PinoChannel* ch = pino_chan_new(2, sizeof(PinoStringPacket*), count_string_drop);
  PinoStringPacket* item = pino_pack_string(LIT("first"));
  bool full = true;
  CHECK(pino_chan_send_ex(ch, &item, &full) && !full);
  item = pino_pack_string(LIT("second"));
  CHECK(pino_chan_send_ex(ch, &item, &full) && full);
  CHECK(pino_chan_recv(ch, &item));
  PinoString first = pino_unpack_string(item);
  CHECK(str_is(first, "first"));
  pino_str_release(first);
  item = pino_pack_string(LIT("third"));
  CHECK(pino_chan_send_ex(ch, &item, &full) && full);
  pino_chan_close(ch);
  item = pino_pack_string(LIT("rejected"));
  CHECK(!pino_chan_send_ex(ch, &item, &full) && !full);
  pino_drop_string_packet(&item);
  pino_chan_release(ch);
  CHECK(thread_drops == 3);

  /* Multi-threaded pino_eprint_line_sync: 4 workers x 16 lines, no interleaving. */
  {
    char err[4096];
    CHECK(run_child("thread_eprint_sync", err, sizeof err) == 0);
    int seen[4][16];
    memset(seen, 0, sizeof seen);
    int total_lines = 0;
    const char* p = err;
    while (*p != '\0') {
      const char* nl = strchr(p, '\n');
      size_t len = nl ? (size_t)(nl - p) : strlen(p);
      if (len > 0 && p[len - 1] == '\r') len--;
#ifdef PINO_STATS
      if (len >= 11 && memcmp(p, "PINO_STATS ", 11) == 0) {
        if (!nl) break;
        p = nl + 1;
        continue;
      }
#endif
      CHECK(len == 27 && memcmp(p, "SYNC:W", 6) == 0 && p[7] == ':' && p[10] == ':' &&
            memcmp(p + 11, "0123456789abcdef", 16) == 0);
      int w = p[6] - '0';
      int j = (p[8] - '0') * 10 + (p[9] - '0');
      CHECK(w >= 0 && w < 4 && j >= 0 && j < 16);
      if (w >= 0 && w < 4 && j >= 0 && j < 16) seen[w][j]++;
      total_lines++;
      if (!nl) break;
      p = nl + 1;
    }
    CHECK(total_lines == 64);
    for (int w = 0; w < 4; w++) {
      for (int j = 0; j < 16; j++) CHECK(seen[w][j] == 1);
    }
  }

  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
  printf("test_threads: allocs=%llu frees=%llu\n", (unsigned long long)(pino_stat_alloc_count - allocs),
         (unsigned long long)(pino_stat_dealloc_count - frees));
}
#endif

int main(int argc, char** argv) {
  g_argv0 = argv[0];
  if (argc >= 2 && strcmp(argv[1], "--process-tiny") == 0) {
    fwrite("a\0b\xc3\xa9", 1, 5, stdout);
    fwrite("tiny-err-22-bytes-ok!!", 1, 22, stderr);
    return 19;
  }
  if (argc >= 2 && strcmp(argv[1], "--process-child") == 0) {
    if (argc != 7 || strcmp(argv[2], "two words") || strcmp(argv[3], "") ||
        strcmp(argv[4], "a\\\"b") || strcmp(argv[5], "ends with \\") ||
        strcmp(argv[6], "$HOME & * | ;") || getchar() != EOF) return 1;
    char buf[4096];
    for (int i = 0; i < 16; i++) {
      memset(buf, 'e', sizeof buf);
      fwrite(buf, 1, sizeof buf, stderr);
      memset(buf, 'o', sizeof buf);
      fwrite(buf, 1, sizeof buf, stdout);
    }
    return 37;
  }
  if (argc >= 3 && strcmp(argv[1], "--child") == 0) {
    return child_main(argv[2]);
  }

  test_layout();
  test_rc_and_allocator();
  test_small_freelist();
  test_freelist_slab_reclaim();
  test_strings();
  test_utf8_swar_boundaries();
  test_byte_helpers();
  test_string_append_owned();
  test_sso();
  test_string_hash();
  test_formatting();
  test_regex();
  test_regex_count();
  test_regex_prefilters();
#ifdef PINO_TEST_JSON
  test_json();
#endif
#ifdef PINO_TEST_NET
  test_net();
#endif
#ifdef PINO_TEST_HTTP
  test_http();
#ifdef PINO_THREADS
  test_http_pool();
#endif
#endif
  test_math();
  test_system();
  test_os();
  test_process_and_temp();
  test_directory();
  test_files();
  test_file_stream();
  test_string_builder();
  test_clocks_paths();
#ifdef PINO_TEST_ENCODING
  test_encoding();
#endif
  test_panics();
#ifdef PINO_TEST_THREADS
  test_threads();
#endif
#ifdef PINO_DEBUG_RC
  test_debug_mode();
  CHECK(pino_debug_live_count() == 0);
#endif
#ifdef PINO_STATS
  test_stats_mode();
  CHECK(pino_stat_live_bytes == 0);
  CHECK(pino_stat_peak_live_bytes > 0);
  CHECK(pino_stat_realloc_count > 0);
  CHECK(pino_stat_rc_inc_count > 0);
  CHECK(pino_stat_rc_dec_count > 0);
#endif
  CHECK(pino_stat_alloc_count == pino_stat_dealloc_count); /* nothing leaked in normal mode either */

  if (g_failures == 0) {
    printf("OK: %d checks passed.\n", g_checks);
    return 0;
  }
  printf("FAILED: %d of %d checks failed.\n", g_failures, g_checks);
  return 1;
}
