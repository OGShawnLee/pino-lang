/*
 * test_runtime.c - standalone test hub for runtime-re/ (single compiled .c entry point).
 * Domain suites live in test_*.inc and share test_harness.h. Compile with -Iruntime-re and
 * optional -DPINO_DEBUG_RC, -DPINO_STATS, -DPINO_TEST_ENCODING, -DPINO_TEST_JSON,
 * -DPINO_TEST_NET, -DPINO_TEST_HTTP, or -DPINO_THREADS -DPINO_TEST_THREADS.
 * Child cases (`--child <case>`) stay here so __FILE__ matches "test_runtime.c:".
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
#ifdef PINO_TEST_TLS
#include "../pino_tls.h"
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

#include "test_harness.h"
#include "test_alloc.inc"
#include "test_str_1.inc"
#include "test_str_2.inc"
#include "test_str_3.inc"
#include "test_regex.inc"
#include "test_io.inc"
#include "test_io_streams.inc"
#include "test_optional.inc"
#ifdef PINO_TEST_ENCODING
#include "test_encoding.inc"
#endif
#ifdef PINO_TEST_JSON
#include "test_json_1.inc"
#include "test_json_2.inc"
#endif
#ifdef PINO_TEST_NET
#include "test_net.inc"
#endif
#ifdef PINO_TEST_TLS
#include "test_tls.inc"
#endif
#ifdef PINO_TEST_HTTP
#include "test_http.inc"
#include "test_http_2.inc"
#if defined(PINO_THREADS)
#include "test_http_pool.inc"
#endif
#endif
#ifdef PINO_TEST_THREADS
#include "test_threads.inc"
#endif

/* Keep panicking/leaking child entry points here so __FILE__ matches "test_runtime.c:". */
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
  if (!strcmp(name, "exit")) { fputs("before exit", stderr); pino_exit(42); }
  if (!strcmp(name, "div_zero")) { volatile int64_t z = 0; return (int)pino_floordiv_i64(5, z, loc); }
  else if (!strcmp(name, "mod_zero")) { volatile int64_t z = 0; return (int)pino_floormod_i64(5, z, loc); }
  else if (!strcmp(name, "div_overflow")) { volatile int64_t m = INT64_MIN; return (int)pino_floordiv_i64(m, -1, loc); }
  else if (!strcmp(name, "mod_overflow")) { volatile int64_t m = INT64_MIN; return (int)pino_floormod_i64(m, -1, loc); }
  else if (!strcmp(name, "div_zero_f64")) { volatile double z = 0.0; return (int)pino_div_f64(1.0, z, loc); }
  else if (!strcmp(name, "substring")) pino_str_substring(LIT("hello"), 3, 5, loc);
  else if (!strcmp(name, "get_rune")) pino_str_get_rune(LIT("abc"), 3, loc);
  else if (!strcmp(name, "vec_index")) pino_panic_vec_index(5, 3, loc);
  else if (!strcmp(name, "map_key")) pino_panic_map_key(LIT("\"x\""), loc);
  else if (!strcmp(name, "alias")) pino_panic_aliased_mut("enemies", "duel", loc);
  else if (!strcmp(name, "alias_fn")) pino_panic_aliased_mut("enemies", NULL, loc);
  else if (!strcmp(name, "stale")) pino_panic_stale_handle("world", loc);
  else if (!strcmp(name, "regex_bad")) pino_regex_compile(LIT("["), loc);
  else if (!strcmp(name, "user_panic")) outer_fn();
#ifdef PINO_DEBUG_RC
  if (!strcmp(name, "leak")) {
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
  }
#endif
#ifdef PINO_STATS
  if (!strcmp(name, "stats_smoke")) {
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
  }
#endif
  return 0; /* reaching this means the expected panic did not happen */
}

int main(int argc, char** argv) {
  g_argv0 = argv[0];
  int proc_rc = handle_process_child_mode(argc, argv);
  if (proc_rc >= 0) return proc_rc;
  if (argc >= 3 && strcmp(argv[1], "--child") == 0) {
    return child_main(argv[2]);
  }
  test_layout();
  test_rc_and_allocator();
  test_small_freelist();
  test_freelist_slab_reclaim();
  test_strings();
  test_split_join();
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
#ifdef PINO_TEST_TLS
  test_tls();
#endif
#ifdef PINO_TEST_HTTP
  test_http();
  test_http_2();
#ifdef PINO_THREADS
  test_http_pool();
#endif
#endif
  test_math();
  test_optional_features();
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
