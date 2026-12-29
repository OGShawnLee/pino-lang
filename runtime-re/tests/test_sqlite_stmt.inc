/* The fixture exposes borrowed buffers, counts every cleanup call and can
 * fail independently at prepare, bind, step, reset, clear and finalize. */
static struct {
  int slots, cols, rows, steps, binds, prepares, resets, clears, finals;
  int prepare_rc, bind_rc, step_rc, reset_rc, clear_rc, final_rc, extended;
  bool bad_tail, empty;
  unsigned flags;
  const char* name;
  PinoSQLiteValue values[9];
} sq;

static int sq_prepare(struct sqlite3* db, const char* sql, int n, unsigned flags,
                      struct sqlite3_stmt** raw, const char** tail) {
  CHECK(db == sql_raw() && n > 0);
  sq.prepares++;
  sq.flags = flags;
  *raw = sq.empty ? NULL : (struct sqlite3_stmt*)&sq;
  *tail = sql + (sq.bad_tail ? 1 : n);
  return sq.prepare_rc;
}

static int sq_extended(struct sqlite3* db) { (void)db; return sq.extended; }
static int sq_length_limit = INT32_MAX;
static int sq_limit(struct sqlite3* db, int what, int n) {
  CHECK(db == sql_raw() && what == 0);
  int old = sq_length_limit;
  if (n >= 0) sq_length_limit = n;
  return old;
}
static int sq_slots(struct sqlite3_stmt* raw) { (void)raw; return sq.slots; }
static int sq_cols(struct sqlite3_stmt* raw) { (void)raw; return sq.cols; }
static int sq_final(struct sqlite3_stmt* raw) { (void)raw; sq.finals++; return sq.final_rc; }
static int sq_reset(struct sqlite3_stmt* raw) {
  CHECK(raw == (struct sqlite3_stmt*)&sq && sq.resets == sq.clears);
  sq.resets++;
  sq.steps = 0;
  return sq.reset_rc;
}
static int sq_clear(struct sqlite3_stmt* raw) {
  (void)raw;
  CHECK(sq.resets == sq.clears + 1);
  sq.clears++;
  sq.binds = 0;
  return sq.clear_rc;
}
static int sq_step(struct sqlite3_stmt* raw) {
  (void)raw;
  CHECK(sq.binds == sq.slots);
  CHECK(sq.cols ? sq_length_limit < INT32_MAX : sq_length_limit == INT32_MAX);
  if (sq.steps++ < sq.rows) return 100;
  return sq.step_rc ? sq.step_rc : 101;
}

static int sq_bind(int i, PinoSQLiteValKind kind) {
  sq.binds++;
  CHECK(i == sq.binds && sq.values[i - 1].kind == kind);
  return sq.bind_rc;
}
static int sq_null(struct sqlite3_stmt* raw, int i) { (void)raw; return sq_bind(i, PINO_SQLITE_VAL_NULL); }
static int sq_int(struct sqlite3_stmt* raw, int i, long long v) {
  (void)raw;
  CHECK(sq.values[i - 1].i == v);
  return sq_bind(i, PINO_SQLITE_VAL_INTEGER);
}
static int sq_real(struct sqlite3_stmt* raw, int i, double v) {
  (void)raw;
  CHECK(sq.values[i - 1].r == v);
  return sq_bind(i, PINO_SQLITE_VAL_REAL);
}
static int sq_text(struct sqlite3_stmt* raw, int i, const char* p, int n, PinoSQLiteDestructor d) {
  (void)raw;
  PinoString v = sq.values[i - 1].text;
  CHECK(p && d == (PinoSQLiteDestructor)(intptr_t)-1);
  CHECK(n == pino_str_len(&v) && !memcmp(p, pino_str_data(&v), (size_t)n));
  return sq_bind(i, PINO_SQLITE_VAL_TEXT);
}
static int sq_blob(struct sqlite3_stmt* raw, int i, const void* p, int n, PinoSQLiteDestructor d) {
  (void)raw;
  PinoSQLiteValue* v = &sq.values[i - 1];
  CHECK(p && d == (PinoSQLiteDestructor)(intptr_t)-1);
  CHECK((size_t)n == v->blob_len && (!n || !memcmp(p, v->blob, (size_t)n)));
  return sq_bind(i, PINO_SQLITE_VAL_BLOB);
}
static int sq_type(struct sqlite3_stmt* raw, int i) {
  static const int types[] = {5, 1, 2, 3, 4};
  (void)raw;
  return types[sq.values[i].kind];
}
static const char* sq_name(struct sqlite3_stmt* raw, int i) { (void)raw; (void)i; return sq.name; }
static long long sq_i64(struct sqlite3_stmt* raw, int i) { (void)raw; return sq.values[i].i; }
static double sq_f64(struct sqlite3_stmt* raw, int i) { (void)raw; return sq.values[i].r; }
static const unsigned char* sq_chars(struct sqlite3_stmt* raw, int i) {
  (void)raw;
  return (const unsigned char*)pino_str_data(&sq.values[i].text);
}
static const void* sq_bytes(struct sqlite3_stmt* raw, int i) { (void)raw; return sq.values[i].blob; }
static int sq_size(struct sqlite3_stmt* raw, int i) {
  (void)raw;
  PinoSQLiteValue* v = &sq.values[i];
  return v->kind == PINO_SQLITE_VAL_BLOB ? (int)v->blob_len : (int)pino_str_len(&v->text);
}
static long long sq_changes(struct sqlite3* db) { (void)db; return 3; }
static long long sq_id(struct sqlite3* db) { (void)db; return INT64_MAX; }

static void sq_expect(PinoSQLiteStatus s, PinoSQLiteErrorKind kind) {
  CHECK(s.kind == kind);
  if (kind == PINO_SQLITE_ERR_INVALID || kind == PINO_SQLITE_ERR_ENCODING || kind == PINO_SQLITE_ERR_LIMIT)
    CHECK(!s.code && !s.extended);
  pino_sqlite_status_drop(&s);
}

static void sq_scanner(PinoSQLiteDB* db) {
  PinoSQLiteStmt* stmt;
  const char* bad[] = {
    "", " \t-- nothing", "/*x*/;", "; SELECT 1", "SELECT 1; SELECT 2", "SELECT 1; junk",
    "SELECT 1;;", "SELECT :a", "SELECT @a", "SELECT $a", "SELECT #a", "SELECT ?1", "SELECT ?000",
    "SELECT 'abc", "SELECT \"abc", "SELECT `abc", "SELECT [abc", "SELECT /*", "SELECT 1; /*bad"
  };
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    sq_expect(pino_sqlite_prepare(db, PINO_STR_STATIC(bad[i], strlen(bad[i])), &stmt), PINO_SQLITE_ERR_INVALID);
    CHECK(!stmt);
  }
  sq_expect(pino_sqlite_prepare(db, LIT("SELECT \0x"), &stmt), PINO_SQLITE_ERR_INVALID);
  sq_expect(pino_sqlite_prepare(db, LIT("SELECT '\xed\xa0\x80'"), &stmt), PINO_SQLITE_ERR_ENCODING);
  char* big = PINO_ALLOC(pino_cur_alloc, 1048577, "long SQL");
  memset(big, ' ', 1048577);
  memcpy(big, "SELECT 1", 8);
  sq_expect(pino_sqlite_prepare(db, PINO_STR_STATIC(big, 1048577), &stmt), PINO_SQLITE_ERR_LIMIT);
  char slots[2007] = "SELECT ";
  for (int i = 7; i < 2007; i++) slots[i] = i % 2 ? '?' : ',';
  sq_expect(pino_sqlite_prepare(db, PINO_STR_STATIC(slots, 2006), &stmt), PINO_SQLITE_ERR_LIMIT);
  CHECK(!sq.prepares);
  sq_expect(pino_sqlite_prepare(db, PINO_STR_STATIC(big, 1048576), &stmt), PINO_SQLITE_OK);
  pino_sqlite_stmt_release(stmt);
  pino_dealloc(pino_cur_alloc, big, 1048577);
  sq.slots = 999;
  sq_expect(pino_sqlite_prepare(db, PINO_STR_STATIC(slots, 2004), &stmt), PINO_SQLITE_OK);
  pino_sqlite_stmt_release(stmt);
  sq.slots = 1;
  PinoString sql = LIT("SELECT a$b, 'a''?;', \"a\"\"?\", `a``?`, [?], -- ?\n ? /* ? */; \r\n/*ok*/ -- ?");
  sq_expect(pino_sqlite_prepare(db, sql, &stmt), PINO_SQLITE_OK);
  CHECK(sq.flags == 1 && db->live_stmts == 1);
  pino_sqlite_stmt_release(stmt);
  sq.slots = 0;
  sq_expect(pino_sqlite_prepare(db, sql, &stmt), PINO_SQLITE_ERR_INVALID);
  sq.bad_tail = true;
  sq_expect(pino_sqlite_prepare(db, LIT("SELECT 1"), &stmt), PINO_SQLITE_ERR_INVALID);
  sq.bad_tail = false;
  sq.prepare_rc = 1;
  sq.final_rc = 5;
  PinoSQLiteStatus s = pino_sqlite_prepare(db, LIT("private"), &stmt);
  CHECK(s.kind == PINO_SQLITE_ERR_ENGINE && s.code == 1 && pino_str_len(&s.cleanup));
  CHECK(!contains(pino_str_data(&s.message), "private"));
  pino_sqlite_status_drop(&s);
  sq.prepare_rc = sq.final_rc = 0;
  CHECK(sq.prepares == sq.finals && !db->live_stmts);
  sq.empty = true;
  sq_expect(pino_sqlite_prepare(db, LIT("SELECT 1"), &stmt), PINO_SQLITE_ERR_INVALID);
  sq.empty = false;
}

static double sq_nonfinite(uint64_t bits) {
  double d;
  memcpy(&d, &bits, sizeof d);
  return d;
}

static void sq_values(PinoSQLiteDB* db) {
  PinoSQLiteStmt* stmt;
  PinoSQLiteRows rows;
  PinoSQLiteChange change;
  PinoSQLiteValue* v = sq.values;
  v[0] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_NULL};
  v[1] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_TEXT};
  v[2] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_BLOB};
  v[3] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_INTEGER, .i = INT64_MIN};
  v[4] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_INTEGER, .i = INT64_MAX};
  v[5] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_REAL, .r = 1.125};
  v[6] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_TEXT, .text = LIT("a\0b\xef\xbf\xbd")};
  v[7] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_BLOB, .blob = (const uint8_t*)"x\0z", .blob_len = 3};
  v[8] = (PinoSQLiteValue){.kind = PINO_SQLITE_VAL_TEXT, .text = LIT("long enough to allocate an owned string")};
  sq.cols = sq.slots = 9;
  sq.rows = 3;
  sq.name = "same";
  sq_expect(pino_sqlite_prepare(db, LIT("SELECT ?,?,?,?,?,?,?,?,?"), &stmt), PINO_SQLITE_OK);
  int before = sq.resets;
  sq_expect(pino_sqlite_stmt_exec(stmt, v, 9, &change), PINO_SQLITE_ERR_INVALID);
  sq_expect(pino_sqlite_stmt_query(stmt, v, 8, &rows), PINO_SQLITE_ERR_INVALID);
  sq_expect(pino_sqlite_stmt_query(stmt, NULL, 9, &rows), PINO_SQLITE_ERR_INVALID);
  sq_expect(pino_sqlite_stmt_query(stmt, v, 9, &rows), PINO_SQLITE_OK);
  CHECK(sq.resets == before + 4 && sq.clears == sq.resets);
  CHECK(rows.row_count == 3 && rows.col_count == 9 && rows.row_cap >= rows.row_count);
  CHECK(str_is(rows.columns[0], "same") && str_is(rows.columns[1], "same"));
  for (int i = 0; i < 27; i++) CHECK(rows.cells[i].kind == v[i % 9].kind);
  CHECK(!pino_str_len(&rows.cells[1].text) && !rows.cells[2].blob_len);
  CHECK(rows.cells[3].i == INT64_MIN && rows.cells[4].i == INT64_MAX && rows.cells[5].r == 1.125);
  CHECK(pino_str_len(&rows.cells[6].text) == 6 && !memcmp(pino_str_data(&rows.cells[6].text), "a\0b", 3));
  CHECK(rows.cells[7].blob != v[7].blob && rows.cells[7].blob_len == 3 && !memcmp(rows.cells[7].blob, "x\0z", 3));
  CHECK(str_is(rows.cells[26].text, "long enough to allocate an owned string"));
  pino_sqlite_value_drop(&rows.cells[7]);
  pino_sqlite_rows_drop(&rows);
  pino_sqlite_rows_drop(&rows);
  uint64_t bits[] = {0x7ff8000000000001ULL, 0x7ff0000000000000ULL, 0xfff0000000000000ULL};
  for (int i = 0; i < 3; i++) {
    v[5].r = sq_nonfinite(bits[i]);
    sq_expect(pino_sqlite_stmt_query(stmt, v, 9, &rows), PINO_SQLITE_ERR_INVALID);
  }
  v[5].r = 1.125;
  v[6].text = LIT("\xc0\x80");
  sq_expect(pino_sqlite_stmt_query(stmt, v, 9, &rows), PINO_SQLITE_ERR_ENCODING);
  v[6].text = PINO_STR_STATIC("x", (int64_t)INT32_MAX + 1);
  sq_expect(pino_sqlite_stmt_query(stmt, v, 9, &rows), PINO_SQLITE_ERR_LIMIT);
  v[6].text = LIT("x");
  v[7].blob_len = SIZE_MAX;
  sq_expect(pino_sqlite_stmt_query(stmt, v, 9, &rows), PINO_SQLITE_ERR_LIMIT);
  v[7].blob_len = 3;
  sq.bind_rc = 5;
  sq_expect(pino_sqlite_stmt_query(stmt, v, 9, &rows), PINO_SQLITE_ERR_BUSY);
  sq.bind_rc = 0;
  CHECK(sq.resets == before + 11 && sq.clears == sq.resets);
  pino_sqlite_stmt_release(stmt);
  sq.slots = 0;
}

static void sq_query_case(PinoSQLiteDB* db, PinoSQLiteErrorKind kind) {
  PinoSQLiteRows rows;
  int resets = sq.resets, finals = sq.finals;
  sq_expect(pino_sqlite_db_query(db, LIT("SELECT * FROM t"), NULL, 0, &rows), kind);
  CHECK(sq.resets == resets + 1 && sq.clears == sq.resets && sq.finals == finals + 1);
  CHECK(!sq.flags && !db->live_stmts);
  CHECK(sq_length_limit == INT32_MAX);
  if (kind) CHECK(!rows.row_count && !rows.cells && !rows.columns && !rows.col_count);
  else CHECK(rows.row_count == (size_t)sq.rows && rows.col_count == (size_t)sq.cols);
  pino_sqlite_rows_drop(&rows);
}

static void sq_partial(PinoSQLiteDB* db) {
  PinoSQLiteOptions saved = db->opts;
  db->opts.max_rows = 2;
  sq_query_case(db, PINO_SQLITE_ERR_LIMIT);
  sq.rows = 2;
  size_t names = 9 * (sizeof(PinoString) + 4);
  size_t row = 9 * sizeof(PinoSQLiteValue) + 1 + 3 + (size_t)pino_str_len(&sq.values[8].text);
  db->opts.max_bytes = (int64_t)(names + 2 * row);
  sq_query_case(db, PINO_SQLITE_OK);
  db->opts.max_bytes--;
  sq_query_case(db, PINO_SQLITE_ERR_LIMIT);
  db->opts.max_bytes = (int64_t)(names - 1);
  sq_query_case(db, PINO_SQLITE_ERR_LIMIT);
  db->opts = saved;
  sq.cols = INT32_MAX;
  sq_query_case(db, PINO_SQLITE_ERR_LIMIT);
  sq.cols = 9;
  sq.name = "\xff";
  sq_query_case(db, PINO_SQLITE_ERR_ENCODING);
  sq.name = "a long column name that must be released";
  sq.values[8].text = LIT("\xf0\x90");
  sq_query_case(db, PINO_SQLITE_ERR_ENCODING);
  sq.values[8].text = LIT("an owned payload that must be released");
  sq.values[5].r = sq_nonfinite(0x7ff0000000000000ULL);
  sq_query_case(db, PINO_SQLITE_ERR_INVALID);
  sq.values[5].r = 2;
  sq.step_rc = 19;
  sq_query_case(db, PINO_SQLITE_ERR_CONSTRAINT);
  sq.step_rc = 0;
  sq.clear_rc = 6;
  sq_query_case(db, PINO_SQLITE_ERR_LOCKED);
  sq.clear_rc = 0;
  sq.final_rc = 8;
  sq_query_case(db, PINO_SQLITE_ERR_READ_ONLY);
  sq.final_rc = 0;
  sq.rows = 0;
  sq_query_case(db, PINO_SQLITE_OK);
  sq.cols = 0;
  sq_query_case(db, PINO_SQLITE_ERR_INVALID);
}

static void sq_lifetime(PinoSQLiteDB* db) {
  PinoSQLiteStmt* stmt;
  PinoSQLiteChange c;
  sq_expect(pino_sqlite_prepare(db, LIT("INSERT INTO t VALUES (1)"), &stmt), PINO_SQLITE_OK);
  pino_sqlite_stmt_retain(stmt);
  CHECK(db->rc == 2 && db->live_stmts == 1);
  sq_expect(pino_sqlite_close(db), PINO_SQLITE_ERR_BUSY);
  int codes[] = {5, 262, 19, 8};
  PinoSQLiteErrorKind kinds[] = {PINO_SQLITE_ERR_BUSY, PINO_SQLITE_ERR_LOCKED,
                                PINO_SQLITE_ERR_CONSTRAINT, PINO_SQLITE_ERR_READ_ONLY};
  int before = sq.resets;
  sq.reset_rc = 1;
  sq.clear_rc = 5;
  for (int i = 0; i < 4; i++) {
    sq.step_rc = codes[i];
    sq.extended = i == 2 ? 2067 : codes[i];
    PinoSQLiteStatus s = pino_sqlite_stmt_exec(stmt, NULL, 0, &c);
    CHECK(s.kind == kinds[i] && s.code == (codes[i] & 255) && s.extended == sq.extended);
    CHECK(str_is(s.cleanup, "Could not reset the statement.") && !c.changes);
    pino_sqlite_status_drop(&s);
  }
  sq.step_rc = sq.extended = sq.reset_rc = sq.clear_rc = 0;
  sq_expect(pino_sqlite_stmt_exec(stmt, NULL, 0, &c), PINO_SQLITE_OK);
  CHECK(c.changes == 3 && c.last_insert_rowid == INT64_MAX);
  CHECK(sq.resets == before + 5 && sq.clears == sq.resets);
  sq_expect(pino_sqlite_db_exec(db, LIT("CREATE TABLE u(x)"), NULL, 0, &c), PINO_SQLITE_OK);
  CHECK(!c.changes && c.last_insert_rowid == INT64_MAX && !sq.flags);
  int finals = sq.finals;
  sq_expect(pino_sqlite_stmt_close(stmt), PINO_SQLITE_OK);
  pino_sqlite_stmt_release(stmt);
  CHECK(pino_sqlite_stmt_is_closed(stmt) && db->rc == 1 && !db->live_stmts);
  sq_expect(pino_sqlite_stmt_close(stmt), PINO_SQLITE_OK);
  sq_expect(pino_sqlite_stmt_exec(stmt, NULL, 0, &c), PINO_SQLITE_ERR_CLOSED);
  pino_sqlite_stmt_release(stmt);
  CHECK(sq.finals == finals + 1);
  sq_expect(pino_sqlite_close(db), PINO_SQLITE_OK);
  sq_expect(pino_sqlite_prepare(db, LIT("SELECT 1"), &stmt), PINO_SQLITE_ERR_CLOSED);
  pino_sqlite_db_release(db);

  sql_open_reset("disk.db");
  sq_expect(pino_sqlite_open(LIT("disk.db"), pino_sqlite_default_options(), &db), PINO_SQLITE_OK);
  sq_expect(pino_sqlite_prepare(db, LIT("DELETE FROM t"), &stmt), PINO_SQLITE_OK);
  pino_sqlite_db_release(db);
  CHECK(!sql_open_fake.closes);
  sq_expect(pino_sqlite_stmt_exec(stmt, NULL, 0, &c), PINO_SQLITE_OK);
  pino_sqlite_stmt_release(stmt);
  CHECK(sql_open_fake.closes == 1);
}

static void test_sqlite_stmt_all(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoSQLiteApi api = sql_fake_api;
  api.open_v2 = sql_open_raw;
  api.close_v2 = sql_open_close;
  api.exec = sql_open_exec;
  api.extended_result_codes = sql_open_extended;
  api.busy_timeout = sql_open_timeout;
  api.extended_errcode = sq_extended;
  api.limit = sq_limit;
  api.errmsg = sql_open_message;
  api.prepare_v3 = sq_prepare;
  api.bind_parameter_count = sq_slots;
  api.bind_null = sq_null;
  api.bind_int64 = sq_int;
  api.bind_double = sq_real;
  api.bind_text = sq_text;
  api.bind_blob = sq_blob;
  api.column_count = sq_cols;
  api.column_type = sq_type;
  api.column_name = sq_name;
  api.column_int64 = sq_i64;
  api.column_double = sq_f64;
  api.column_text = sq_chars;
  api.column_blob = sq_bytes;
  api.column_bytes = sq_size;
  api.step = sq_step;
  api.reset = sq_reset;
  api.clear_bindings = sq_clear;
  api.finalize = sq_final;
  api.changes64 = sq_changes;
  api.last_insert_rowid = sq_id;
  pino_sqlite_provider_set_test_override(&api);
  PinoSQLiteDB* db;
  sql_open_reset("disk.db");
  strcpy(sql_open_fake.message, "private");
  sq_expect(pino_sqlite_open(LIT("disk.db"), pino_sqlite_default_options(), &db), PINO_SQLITE_OK);
  sq_scanner(db);
  sq_values(db);
  sq_partial(db);
  sq_lifetime(db);
  pino_sqlite_provider_set_test_override(NULL);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
