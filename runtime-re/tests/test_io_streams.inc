/* Opaque binary file stream tests and helpers. */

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
