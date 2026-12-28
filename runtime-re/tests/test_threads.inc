/* OS task and bounded FIFO channel stress and ownership tests (D-198). */
/* Included under #ifdef PINO_TEST_THREADS from test_runtime.c. */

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
