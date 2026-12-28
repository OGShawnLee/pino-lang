/* Shared test harness helpers and assertions for test_runtime.c. */
#ifndef PINO_TEST_HARNESS_H
#define PINO_TEST_HARNESS_H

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

static void check_owned_string(PinoString s, const char* expected) {
  CHECK(str_is(s, expected));
  pino_str_release(s);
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

#endif /* PINO_TEST_HARNESS_H */
