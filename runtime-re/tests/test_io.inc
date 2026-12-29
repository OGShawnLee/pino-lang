/* Math, system, OS, process/temp, directory, file, clock, path, and stdio child tests. */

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
  PinoString out = PINO_STR_EMPTY;
  uint64_t a0, f0;

  /* 1. Empty CRLF line: 0 allocs, 0 frees */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && str_is(out, "") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);
  out = PINO_STR_EMPTY;

  /* 2. 1-byte line: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, "a") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);
  out = PINO_STR_EMPTY;

  /* 3. Embedded CR and CRLF stripped: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, "hithere") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);
  out = PINO_STR_EMPTY;

  /* 4. Exact 22-byte line: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, line22) &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);
  out = PINO_STR_EMPTY;

  /* 5. Exact 23-byte line: spills directly to PinoStrBuf (single alloc), exact content, balanced alloc/free */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && !pino_str_is_inline(&out) && str_is(out, line23) &&
       pino_stat_alloc_count == a0 + 1;
  pino_str_release(out);
  out = PINO_STR_EMPTY;
  ok = ok && pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0;

  /* 6. 200-byte line (triggers PinoStrBuf realloc): single alloc in release, exact content, balanced alloc/free */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && !pino_str_is_inline(&out) && str_is(out, line200);
#ifndef PINO_DEBUG_RC
  ok = ok && pino_stat_alloc_count == a0 + 1;
#endif
  pino_str_release(out);
  out = PINO_STR_EMPTY;
  ok = ok && pino_stat_alloc_count - a0 == pino_stat_dealloc_count - f0;

  /* 7. Short line at EOF without newline: 0 allocs, 0 frees, inline */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && pino_readline(PINO_STR_EMPTY, &out) && pino_str_is_inline(&out) && str_is(out, "short") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);
  out = PINO_STR_EMPTY;

  /* 8. Immediate EOF: returns false, 0 allocs, 0 frees */
  a0 = pino_stat_alloc_count; f0 = pino_stat_dealloc_count;
  ok = ok && !pino_readline(PINO_STR_EMPTY, &out) && str_is(out, "There is no more input to read.") &&
       pino_stat_alloc_count == a0 && pino_stat_dealloc_count == f0;
  pino_str_release(out);
  out = PINO_STR_EMPTY;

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

static int handle_process_child_mode(int argc, char** argv) {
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
  return -1;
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

#if defined(PINO_THREADS) && defined(PINO_TEST_THREADS)
static void proc_concurrent_worker(void* ctx, void* result, PinoString* panic) {
  (void)panic;
  PinoString command = pino_unpack_string((PinoStringPacket*)ctx);
  PinoVec_string* args = pino_vec_string_new(1);
  pino_vec_string_push(&args, LIT("--process-tiny"));
  bool ok = true;
  for (int i = 0; i < 4; i++) {
    PinoProcessResult pr;
    PinoFileResult st = pino_exec_process(command, args, &pr);
    if (!st.ok || pr.exit_code != 19 || pino_str_len(&pr.out_text) != 5 ||
        memcmp(pino_str_data(&pr.out_text), "a\0b\xc3\xa9", 5) != 0 ||
        !str_is(pr.err_text, "tiny-err-22-bytes-ok!!")) {
      ok = false;
    }
    if (st.ok) {
      pino_str_release(pr.out_text);
      pino_str_release(pr.err_text);
    }
    pino_str_release(st.value);
  }
  pino_vec_string_release(args);
  pino_str_release(command);
  *(bool*)result = ok;
}
#endif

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
#ifdef _WIN32
  /* AEGIS-A-01: refuse direct .bat/.cmd batch targets (BatBadBut, CVE-2024-24576). */
  {
    const char* bad_cmds[] = {"test.bat", "TEST.BAT", "script.cmd", "C:\\tmp\\a.Cmd",
                              "script.bat.", "script.cmd ", "bad\rcmd", "bad\ncmd"};
    for (size_t i = 0; i < sizeof bad_cmds / sizeof bad_cmds[0]; i++) {
      PinoString bc = PINO_STR_STATIC(bad_cmds[i], (int64_t)strlen(bad_cmds[i]));
      status = pino_exec_process(bc, args, &result);
      CHECK(!status.ok && status.err_tag == PINO_IOERR_GREMLIN);
      pino_str_release(status.value);
    }
  }
  /* AEGIS-A-03: command lines >= 32767 bytes fail cleanly with E2BIG/Gremlin. */
  {
    PinoStrBuf* big_sb = pino_strbuf_alloc(33000);
    memset(big_sb->data, 'x', 33000);
    PinoString big_arg = pino_strbuf_seal_ascii(big_sb, 33000);
    PinoVec_string* big_args = pino_vec_string_new(1);
    pino_vec_string_push(&big_args, big_arg);
    status = pino_exec_process(command, big_args, &result);
    CHECK(!status.ok && status.err_tag == PINO_IOERR_GREMLIN);
    pino_str_release(status.value);
    pino_vec_string_release(big_args);
  }
#endif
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

#if defined(PINO_THREADS) && defined(PINO_TEST_THREADS)
  /* AEGIS-A-04: concurrent subprocess spawns serialize inheritable pipe handles. */
  {
    PinoTask* t1 = pino_task_spawn(proc_concurrent_worker, pino_pack_string(command), sizeof(bool), NULL);
    PinoTask* t2 = pino_task_spawn(proc_concurrent_worker, pino_pack_string(command), sizeof(bool), NULL);
    bool ok1 = false, ok2 = false;
    CHECK(pino_task_join(t1, &ok1, NULL) && ok1);
    CHECK(pino_task_join(t2, &ok2, NULL) && ok2);
    pino_task_release(t1);
    pino_task_release(t2);
  }
#endif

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

  /* AEGIS-A-05: pino_read_file must reject embedded NUL bytes instead of truncating. */
  {
    PinoString nul_path = pino_str_concat(p, LIT("\0.safe"));
    PinoFileResult nr = pino_read_file(nul_path);
    CHECK(!nr.ok && nr.err_tag == PINO_IOERR_GREMLIN);
    pino_str_release(nr.value);
    pino_str_release(nul_path);
  }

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

static void test_clocks_paths(void) {
  int64_t now = pino_now_unix_ms();
  CHECK(now > 1700000000000LL && now < 4000000000000LL);
  int64_t start = pino_monotonic_ms();
  pino_sleep_ms(-1);
  pino_sleep_ms(0);
  pino_sleep_ms(5);
  CHECK(pino_monotonic_ms() - start >= 1);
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
  CHECK(pino_str_len(&exe_base) > 0);
  if (g_argv0 != NULL && g_argv0[0] != '\0') {
    PinoString arg0 = PINO_STR_STATIC(g_argv0, (int64_t)strlen(g_argv0));
    PinoString arg0_base = pino_path_base(arg0);
    PinoString exe_low = pino_str_lower(exe_base);
    PinoString arg0_low = pino_str_lower(arg0_base);
    CHECK(pino_str_starts_with(exe_low, arg0_low));
    pino_str_release(arg0_low);
    pino_str_release(exe_low);
    pino_str_release(arg0_base);
  }
#ifdef _WIN32
  CHECK(pino_str_ends_with(exe, LIT(".exe")));
#endif
  CHECK(pino_file_exists(exe));
  pino_str_release(exe_base);
  pino_str_release(exe);
  CHECK(pino_stat_alloc_count - exe_a0 == pino_stat_dealloc_count - exe_f0);
}
