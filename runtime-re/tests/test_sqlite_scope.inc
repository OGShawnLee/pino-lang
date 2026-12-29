/* Offline control log: B begin, C commit, R rollback, S savepoint,
 * U rollback to, L release. Inject failures independently of body results. */
static struct {
  PinoSQLiteAuthorizer auth;
  void* ctx;
  int install_rc, begin_rc, commit_rc, rollback_rc, undo_rc, release_rc;
  int depth, calls, step_action, prepare_action;
  bool active, auto_rollback;
  char log[128], names[32][40];
  size_t len;
  PinoSQLiteDB* db;
  PinoSQLiteTx *parent, *escaped;
  PinoSQLiteStmt *root, *outer, *inner;
} sc;

static int sc_install(struct sqlite3* raw, PinoSQLiteAuthorizer auth, void* ctx) {
  CHECK(raw == sql_raw() && auth && ctx && sql_open_fake.calls == SQL_CALL_SYNC);
  sc.auth = auth;
  sc.ctx = ctx;
  return sc.install_rc;
}

static int sc_autocommit(struct sqlite3* raw) {
  CHECK(raw == sql_raw());
  return !sc.active;
}

static int sc_auth(int action) {
  return sc.auth(sc.ctx, action, NULL, NULL, NULL, NULL);
}

static int sc_control(struct sqlite3* raw, const char* sql, PinoSQLiteCallback cb, void* ctx, char** msg) {
  if (!strncmp(sql, "PRAGMA ", 7)) return sql_open_exec(raw, sql, cb, ctx, msg);
  CHECK(raw == sql_raw() && !cb && !ctx && !msg);
  CHECK(sc_auth(22) == 0 && sc_auth(32) == 0);
  CHECK(sc_auth(19) == 1 && sc_auth(24) == 1 && sc_auth(25) == 1);
  char command;
  int rc = 0;
  if (!strcmp(sql, "BEGIN IMMEDIATE;")) {
    command = 'B';
    CHECK(!sc.active);
    rc = sc.begin_rc;
    if (!rc) sc.active = true;
  } else if (!strcmp(sql, "COMMIT;") || !strcmp(sql, "ROLLBACK;")) {
    CHECK(sc.active);
    command = sql[0];
    rc = command == 'C' ? sc.commit_rc : sc.rollback_rc;
    if (!rc) { sc.active = false; sc.depth = 0; }
  } else {
    CHECK(sc.active);
    const char* name = strstr(sql, "pino_sp_");
    CHECK(name && strlen(name) < sizeof sc.names[0]);
    if (!name || strlen(name) >= sizeof sc.names[0]) return 1;
    if (!strncmp(sql, "SAVEPOINT ", 10)) {
      command = 'S';
      CHECK(sc.depth < 32);
      if (sc.depth >= 32) return 1;
      for (int i = 0; i < sc.depth; i++) CHECK(strcmp(name, sc.names[i]));
      strcpy(sc.names[sc.depth++], name);
    } else {
      CHECK(sc.depth > 0 && !strcmp(name, sc.names[sc.depth - 1]));
      if (!strncmp(sql, "ROLLBACK TO SAVEPOINT ", 22)) {
        command = 'U';
        rc = sc.undo_rc;
      } else {
        CHECK(!strncmp(sql, "RELEASE SAVEPOINT ", 18));
        command = 'L';
        rc = sc.release_rc;
        sc.release_rc = 0;
        if (!rc) sc.depth--;
      }
    }
  }
  CHECK(sc.len < sizeof sc.log - 1);
  sc.log[sc.len++] = command;
  sc.log[sc.len] = 0;
  return rc;
}

static int sc_prepare(struct sqlite3* db, const char* sql, int n, unsigned flags,
                      struct sqlite3_stmt** raw, const char** tail) {
  CHECK(!sc.db->in_wrapper_sql);
  if (sc.prepare_action == -1) CHECK(!sc.auth(sc.ctx, 18, "t", NULL, "main", "trigger"));
  else if (sc.prepare_action && sc_auth(sc.prepare_action)) return 23;
  return sq_prepare(db, sql, n, flags, raw, tail);
}

static int sc_step(struct sqlite3_stmt* raw) {
  CHECK(!sc.db->in_wrapper_sql);
  if (sc.step_action && sc_auth(sc.step_action)) return 23;
  if (sc.auto_rollback) { sc.active = false; sc.depth = 0; return 19; }
  return sq_step(raw);
}

static void sc_open(void) {
  memset(&sc, 0, sizeof sc);
  memset(&sq, 0, sizeof sq);
  sql_open_reset("disk.db");
  sq_expect(pino_sqlite_open(LIT("disk.db"), pino_sqlite_default_options(), &sc.db), PINO_SQLITE_OK);
  CHECK(sc.ctx == sc.db && sc.db->next_gen == 1 && !sc.db->scope_gens[0]);
}

static void sc_close(void) {
  CHECK(!sc.db->scope_depth && !sc.db->scoped_stmts && !sc.db->live_stmts && !sc.db->in_wrapper_sql);
  sq_expect(pino_sqlite_close(sc.db), PINO_SQLITE_OK);
  pino_sqlite_db_release(sc.db);
  CHECK(sql_open_fake.closes == 1);
}

static void sc_authorizer(void) {
  sql_open_reset("disk.db");
  sc.install_rc = 1;
  sq_expect(pino_sqlite_open(LIT("disk.db"), pino_sqlite_default_options(), &sc.db), PINO_SQLITE_ERR_OPEN);
  CHECK(!sc.db && sql_open_fake.closes == 1);
  sc_open();
  const char* sql[] = {"BEGIN", "COMMIT", "ROLLBACK", "SAVEPOINT x", "RELEASE x", "ROLLBACK TO x",
                       "ATTACH 'db' AS a", "DETACH a", "PRAGMA foreign_keys=OFF", "PRAGMA user_version"};
  const int actions[] = {22, 22, 22, 32, 32, 32, 24, 25, 19, 19};
  PinoSQLiteStmt* stmt;
  for (size_t i = 0; i < sizeof actions / sizeof *actions; i++) {
    sc.prepare_action = actions[i];
    PinoSQLiteStatus s = pino_sqlite_prepare(sc.db, PINO_STR_STATIC(sql[i], strlen(sql[i])), &stmt);
    CHECK(!stmt && s.code == 23 && s.extended == 23);
    sq_expect(s, PINO_SQLITE_ERR_SCOPE);
  }
  sc.prepare_action = 18;
  sq_expect(pino_sqlite_prepare(sc.db, LIT("INSERT INTO t VALUES(1)"), &stmt), PINO_SQLITE_OK);
  PinoSQLiteChange c;
  sc.step_action = 22; /* Simulate automatic reprepare. */
  sq_expect(pino_sqlite_stmt_exec(stmt, NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sc.step_action = 18;
  sq_expect(pino_sqlite_stmt_exec(stmt, NULL, 0, &c), PINO_SQLITE_OK);
  CHECK(c.changes == 3);
  pino_sqlite_stmt_release(stmt);
  sc.prepare_action = -1;
  sq_expect(pino_sqlite_db_exec(sc.db, LIT("INSERT INTO t VALUES(1)"), NULL, 0, &c), PINO_SQLITE_OK);
  CHECK(c.changes == 0);
  sc.prepare_action = 18;
  sq_expect(pino_sqlite_db_exec(sc.db, LIT("CREATE TABLE u(x)"), NULL, 0, &c), PINO_SQLITE_OK);
  CHECK(c.changes == 0);
  sc_close();
}

static PinoSQLiteStatus sc_body(PinoSQLiteTx* tx, void* fail) {
  sc.calls++;
  CHECK(tx && sc.active && sc_auth(22) == 1 && sc_auth(32) == 1);
  PinoSQLiteStatus s = pino_sqlite_status_ok();
  if (fail) {
    s.kind = PINO_SQLITE_ERR_INVALID;
    s.message = pino_str_to_owned(LIT("The transaction callback failed."));
  }
  return s;
}

static void sc_run(PinoSQLiteTxFn body, void* ctx, PinoSQLiteErrorKind kind, const char* log) {
  sc.len = 0;
  sc.log[0] = 0;
  sc.calls = 0;
  PinoSQLiteStatus s = pino_sqlite_transaction(sc.db, body, ctx);
  CHECK(!strcmp(sc.log, log) && !sc.db->scope_depth && !sc.db->in_wrapper_sql && !sc.db->scoped_stmts);
  if (body && kind == PINO_SQLITE_ERR_INVALID) CHECK(str_is(s.message, "The transaction callback failed."));
  sq_expect(s, kind);
}

static PinoSQLiteStatus sc_child(PinoSQLiteTx* tx, void* ctx) {
  PinoSQLiteChange c;
  PinoSQLiteRows rows;
  PinoSQLiteStmt* stmt;
  sq_expect(pino_sqlite_tx_prepare(sc.parent, LIT("SELECT 1"), &stmt), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_tx_exec(sc.parent, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_savepoint(sc.parent, sc_body, NULL), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_stmt_exec(sc.outer, NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_stmt_query(sc.outer, NULL, 0, &rows), PINO_SQLITE_ERR_SCOPE);
  if (sc.escaped) {
    sq_expect(pino_sqlite_tx_query(sc.escaped, LIT("SELECT 1"), NULL, 0, &rows), PINO_SQLITE_ERR_SCOPE);
    pino_sqlite_tx_release(sc.escaped);
  }
  sc.escaped = tx;
  pino_sqlite_tx_retain(tx);
  sq_expect(pino_sqlite_tx_prepare(tx, LIT("DELETE FROM t"), &stmt), PINO_SQLITE_OK);
  sq_expect(pino_sqlite_tx_prepare(tx, LIT("DELETE FROM t"), &sc.inner), PINO_SQLITE_OK);
  pino_sqlite_stmt_release(stmt); /* Unlink a non-head node. */
  pino_sqlite_stmt_retain(sc.inner);
  sq_expect(pino_sqlite_stmt_exec(sc.inner, NULL, 0, &c), PINO_SQLITE_OK);
  return sc_body(tx, ctx);
}

static PinoSQLiteStatus sc_parent(PinoSQLiteTx* tx, void* ctx) {
  PinoSQLiteChange c;
  PinoSQLiteRows rows;
  PinoSQLiteStmt* stmt;
  (void)ctx;
  sc.parent = tx;
  pino_sqlite_tx_retain(tx);
  sq_expect(pino_sqlite_prepare(sc.db, LIT("SELECT 1"), &stmt), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_db_exec(sc.db, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_db_query(sc.db, LIT("SELECT 1"), NULL, 0, &rows), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_close(sc.db), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_transaction(sc.db, sc_body, NULL), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_stmt_exec(sc.root, NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_tx_prepare(tx, LIT("DELETE FROM t"), &sc.outer), PINO_SQLITE_OK);
  for (int i = 0; i < 2; i++) {
    sq_expect(pino_sqlite_savepoint(tx, sc_child, i ? NULL : tx), i ? PINO_SQLITE_OK : PINO_SQLITE_ERR_INVALID);
    CHECK(pino_sqlite_stmt_is_closed(sc.inner) && !pino_sqlite_stmt_is_closed(sc.outer));
    pino_sqlite_stmt_release(sc.inner);
    sq_expect(pino_sqlite_stmt_exec(sc.inner, NULL, 0, &c), PINO_SQLITE_ERR_CLOSED);
    pino_sqlite_stmt_release(sc.inner);
    sq_expect(pino_sqlite_stmt_exec(sc.outer, NULL, 0, &c), PINO_SQLITE_OK);
    sq_expect(pino_sqlite_tx_exec(sc.escaped, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  }
  sq.cols = 1;
  sq.name = "x";
  sq_expect(pino_sqlite_tx_query(tx, LIT("SELECT 1 AS x"), NULL, 0, &rows), PINO_SQLITE_OK);
  CHECK(rows.col_count == 1 && !rows.row_count);
  pino_sqlite_rows_drop(&rows);
  sq.cols = 0;
  return pino_sqlite_tx_exec(tx, LIT("DELETE FROM t"), NULL, 0, &c);
}

static PinoSQLiteStatus sc_deep(PinoSQLiteTx* tx, void* ctx) {
  (void)ctx;
  sc.calls++;
  if (sc.calls == 33) {
    sq_expect(pino_sqlite_savepoint(tx, sc_body, NULL), PINO_SQLITE_ERR_LIMIT);
    return pino_sqlite_status_ok();
  }
  return pino_sqlite_savepoint(tx, sc_deep, NULL);
}

static void sc_generations(void) {
  sc_open();
  PinoSQLiteChange c;
  sq_expect(pino_sqlite_prepare(sc.db, LIT("DELETE FROM t"), &sc.root), PINO_SQLITE_OK);
  sc_run(sc_parent, NULL, PINO_SQLITE_OK, "BSULSLC");
  CHECK(sc.calls == 2 && sc.db->live_stmts == 1 && pino_sqlite_stmt_is_closed(sc.outer));
  sq_expect(pino_sqlite_stmt_exec(sc.root, NULL, 0, &c), PINO_SQLITE_OK);
  sq_expect(pino_sqlite_savepoint(sc.parent, sc_body, NULL), PINO_SQLITE_ERR_SCOPE);
  pino_sqlite_stmt_release(sc.root);
  pino_sqlite_stmt_release(sc.outer);
  pino_sqlite_tx_release(sc.escaped);
  char log[67] = "B";
  memset(log + 1, 'S', 32);
  memset(log + 33, 'L', 32);
  log[65] = 'C';
  sc_run(sc_deep, NULL, PINO_SQLITE_OK, log);
  CHECK(sc.calls == 33 && sq.finals == sq.prepares);
  sc.db->next_gen = UINT64_MAX;
  sc_run(sc_body, NULL, PINO_SQLITE_ERR_LIMIT, "");
  sc_close();
  sq_expect(pino_sqlite_tx_exec(sc.parent, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  pino_sqlite_tx_release(sc.parent);
}

static PinoSQLiteStatus sc_automatic(PinoSQLiteTx* tx, void* ctx) {
  PinoSQLiteChange c;
  sc.auto_rollback = true;
  PinoSQLiteStatus s = pino_sqlite_tx_exec(tx, LIT("INSERT OR ROLLBACK INTO t VALUES(1)"), NULL, 0, &c);
  sc.auto_rollback = false;
  CHECK(s.kind == PINO_SQLITE_ERR_CONSTRAINT);
  sq_expect(pino_sqlite_tx_exec(tx, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  if (!ctx) return s;
  pino_sqlite_status_drop(&s);
  return pino_sqlite_status_ok();
}

static PinoSQLiteStatus sc_lost_parent(PinoSQLiteTx* tx, void* ctx) {
  PinoSQLiteChange c;
  sq_expect(pino_sqlite_savepoint(tx, sc_automatic, ctx), PINO_SQLITE_ERR_CONSTRAINT);
  sq_expect(pino_sqlite_tx_exec(tx, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_savepoint(tx, sc_body, NULL), PINO_SQLITE_ERR_SCOPE);
  return pino_sqlite_status_ok();
}

static PinoSQLiteStatus sc_recover(PinoSQLiteTx* tx, void* fail) {
  PinoSQLiteStatus s = pino_sqlite_savepoint(tx, sc_body, fail);
  CHECK(s.kind == (fail ? PINO_SQLITE_ERR_INVALID : PINO_SQLITE_ERR_BUSY));
  CHECK((pino_str_len(&s.cleanup) != 0) == sc.db->tainted);
  pino_sqlite_status_drop(&s);
  PinoSQLiteChange c;
  sq_expect(pino_sqlite_tx_exec(tx, LIT("DELETE FROM t"), NULL, 0, &c),
            sc.db->tainted ? PINO_SQLITE_ERR_SCOPE : PINO_SQLITE_OK);
  return pino_sqlite_status_ok();
}

static PinoSQLiteStatus sc_final_error(PinoSQLiteTx* tx, void* ctx) {
  (void)ctx;
  sq.final_rc = 6;
  return pino_sqlite_tx_prepare(tx, LIT("DELETE FROM t"), &sc.outer);
}

static void sc_failures(void) {
  sc_open();
  sc_run(NULL, NULL, PINO_SQLITE_ERR_INVALID, "");
  sc.begin_rc = 5;
  sc_run(sc_body, NULL, PINO_SQLITE_ERR_BUSY, "B");
  CHECK(!sc.calls);
  sc.begin_rc = 0;
  sc_run(sc_body, NULL, PINO_SQLITE_OK, "BC");
  CHECK(sc.calls == 1);
  sc_run(sc_body, sc.db, PINO_SQLITE_ERR_INVALID, "BR");
  CHECK(sc.calls == 1);
  sc.commit_rc = 787;
  sc_run(sc_body, NULL, PINO_SQLITE_ERR_CONSTRAINT, "BCR");
  sc.commit_rc = 0;
  sc_run(sc_automatic, NULL, PINO_SQLITE_ERR_CONSTRAINT, "B");
  sc_run(sc_automatic, sc.db, PINO_SQLITE_ERR_SCOPE, "B");
  sc_run(sc_lost_parent, NULL, PINO_SQLITE_ERR_SCOPE, "BS");
  sc.release_rc = 5;
  sc_run(sc_recover, NULL, PINO_SQLITE_OK, "BSLULC");
  sc_run(sc_final_error, NULL, PINO_SQLITE_ERR_LOCKED, "BR");
  CHECK(pino_sqlite_stmt_is_closed(sc.outer));
  pino_sqlite_stmt_release(sc.outer);
  sc_close();

  for (int i = 0; i < 2; i++) {
    sc_open();
    sc.undo_rc = i ? 0 : 5;
    sc.release_rc = i ? 5 : 0;
    sc_run(sc_recover, sc.db, PINO_SQLITE_ERR_SCOPE, i ? "BSULR" : "BSUR");
    CHECK(sc.db->tainted);
    sc_close();
  }

  sc_open();
  PinoSQLiteChange c;
  sq_expect(pino_sqlite_prepare(sc.db, LIT("DELETE FROM t"), &sc.root), PINO_SQLITE_OK);
  sc.rollback_rc = 1;
  PinoSQLiteStatus s = pino_sqlite_transaction(sc.db, sc_body, sc.db);
  CHECK(s.kind == PINO_SQLITE_ERR_INVALID && str_is(s.message, "The transaction callback failed."));
  CHECK(pino_str_len(&s.cleanup) && sc.db->tainted && sc.active);
  pino_sqlite_status_drop(&s);
  sc_run(sc_body, NULL, PINO_SQLITE_ERR_SCOPE, "");
  sq_expect(pino_sqlite_db_exec(sc.db, LIT("DELETE FROM t"), NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  sq_expect(pino_sqlite_stmt_exec(sc.root, NULL, 0, &c), PINO_SQLITE_ERR_SCOPE);
  pino_sqlite_stmt_release(sc.root);
  sc_close();
}

static void test_sqlite_scope_all(void) {
  uint64_t allocs = pino_stat_alloc_count, frees = pino_stat_dealloc_count;
  PinoSQLiteApi api = sql_fake_api;
  api.open_v2 = sql_open_raw;
  api.close_v2 = sql_open_close;
  api.extended_result_codes = sql_open_extended;
  api.busy_timeout = sql_open_timeout;
  api.exec = sc_control;
  api.set_authorizer = sc_install;
  api.get_autocommit = sc_autocommit;
  api.prepare_v3 = sc_prepare;
  api.column_count = sq_cols;
  api.changes64 = sq_changes;
  api.column_name = sq_name;
  api.limit = sq_limit;
  api.step = sc_step;
  api.finalize = sq_final;
  pino_sqlite_provider_set_test_override(&api);
  sc_authorizer();
  sc_generations();
  sc_failures();
  pino_sqlite_provider_set_test_override(NULL);
  CHECK(pino_stat_alloc_count - allocs == pino_stat_dealloc_count - frees);
}
