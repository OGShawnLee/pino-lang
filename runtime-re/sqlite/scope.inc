/* One worker owns the connection and its synchronous stack of callbacks. */
struct PinoSQLiteTx {
  int32_t rc;
  PinoSQLiteDB* db;
  uint64_t gen;
  int32_t depth;
};

enum {
  PINO_SQL_DENY = 1, PINO_SQL_DELETE = 9, PINO_SQL_INSERT = 18,
  PINO_SQL_PRAGMA = 19, PINO_SQL_TRANSACTION = 22, PINO_SQL_UPDATE = 23,
  PINO_SQL_ATTACH = 24, PINO_SQL_DETACH = 25, PINO_SQL_SAVEPOINT = 32
};

/* This stays installed through step (including SQLite's automatic reprepare).
 * All user PRAGMAs are denied. Only private control SQL gets an exception. */
static int sqlite_authorize(void* ctx, int action, const char* a, const char* b,
                            const char* schema, const char* source) {
  PinoSQLiteDB* db = ctx;
  (void)a; (void)b; (void)schema;
  db->saw_action = true;
  switch (action) {
    case PINO_SQL_INSERT:
    case PINO_SQL_DELETE:
    case PINO_SQL_UPDATE:
      if (!source) db->direct_write = true;
      return 0;
    case PINO_SQL_TRANSACTION:
    case PINO_SQL_SAVEPOINT:
      return db->in_wrapper_sql ? 0 : PINO_SQL_DENY;
    case PINO_SQL_ATTACH:
    case PINO_SQL_DETACH:
    case PINO_SQL_PRAGMA:
      return PINO_SQL_DENY;
    default: return 0;
  }
}

static PinoSQLiteStatus sqlite_expired(void) {
  return sqlite_error(PINO_SQLITE_ERR_SCOPE, "This transaction has ended.");
}

/* A conflict can roll back the entire transaction, even inside a savepoint.
 * Check before each use so catching that error cannot allow an autocommit write. */
static PinoSQLiteStatus sqlite_scope_check(PinoSQLiteDB* db, uint64_t gen) {
  if (pino_sqlite_db_is_closed(db)) return sqlite_error(PINO_SQLITE_ERR_CLOSED, "The database is closed.");
  if (db->tainted) return sqlite_error(PINO_SQLITE_ERR_SCOPE, "Rollback failed. Close the database.");
  if ((!gen && db->scope_depth) || gen != db->scope_gens[db->scope_depth])
    return sqlite_error(PINO_SQLITE_ERR_SCOPE, "Use the active transaction.");
  if (gen && db->api->get_autocommit(db->raw)) return sqlite_expired();
  return pino_sqlite_status_ok();
}

void pino_sqlite_tx_retain(PinoSQLiteTx* tx) {
  if (!tx) return;
  if (tx->rc == INT32_MAX) pino_panic_cstr_at("Too many transaction references.", PINO_HERE);
  tx->rc++;
}

void pino_sqlite_tx_release(PinoSQLiteTx* tx) {
  if (!tx || --tx->rc) return;
  PinoSQLiteDB* db = tx->db;
  pino_dealloc(db->alloc, tx, sizeof *tx);
  pino_sqlite_db_release(db);
}

/* A parent is still live during a child callback, but scope_check rejects
 * its generation until the child has finished. */
static bool sqlite_tx_live(PinoSQLiteTx* tx) {
  return tx && tx->depth && tx->depth <= tx->db->scope_depth &&
         tx->gen == tx->db->scope_gens[tx->depth];
}

PinoSQLiteStatus pino_sqlite_tx_prepare(PinoSQLiteTx* tx, PinoString sql, PinoSQLiteStmt** out) {
  if (!sqlite_tx_live(tx)) {
    if (out) *out = NULL;
    return sqlite_expired();
  }
  return sqlite_prepare(tx->db, tx->gen, sql, PINO_SQL_PERSISTENT, out);
}

PinoSQLiteStatus pino_sqlite_tx_exec(PinoSQLiteTx* tx, PinoString sql, const PinoSQLiteValue* params,
                                     size_t count, PinoSQLiteChange* change) {
  if (!sqlite_tx_live(tx)) {
    if (change) *change = (PinoSQLiteChange){0};
    return sqlite_expired();
  }
  return sqlite_execute(NULL, tx->db, tx->gen, sql, params, count, change, NULL);
}

PinoSQLiteStatus pino_sqlite_tx_query(PinoSQLiteTx* tx, PinoString sql, const PinoSQLiteValue* params,
                                      size_t count, PinoSQLiteRows* rows) {
  if (!sqlite_tx_live(tx)) {
    if (rows) *rows = (PinoSQLiteRows){0};
    return sqlite_expired();
  }
  return sqlite_execute(NULL, tx->db, tx->gen, sql, params, count, NULL, rows);
}

/* Only constant commands and private decimal generations reach exec. */
static int sqlite_control(PinoSQLiteDB* db, const char* command, uint64_t savepoint) {
  char sql[80];
  if (savepoint) {
    snprintf(sql, sizeof sql, "%s pino_sp_%llu;", command, (unsigned long long)savepoint);
    command = sql;
  }
  db->in_wrapper_sql = true;
  int rc = db->api->exec(db->raw, command, NULL, NULL, NULL);
  db->in_wrapper_sql = false;
  return rc;
}

static void sqlite_rollback(PinoSQLiteDB* db, uint64_t sp, PinoSQLiteStatus* s) {
  if (db->api->get_autocommit(db->raw)) return;
  int rc = sqlite_control(db, sp ? "ROLLBACK TO SAVEPOINT" : "ROLLBACK;", sp);
  /* Never release a savepoint whose rollback failed. Unwind the outer
   * transaction instead, even if its callback tries to return success. */
  if (!rc && sp) rc = sqlite_control(db, "RELEASE SAVEPOINT", sp);
  if (rc) {
    db->tainted = true;
    PinoString msg = sp ? PINO_STR_LIT("Could not roll back the savepoint.")
                        : PINO_STR_LIT("Could not roll back the transaction.");
    if (pino_str_len(&s->cleanup)) {
      PinoString old = s->cleanup;
      PinoString prefix = pino_str_concat(old, PINO_STR_LIT(" "));
      s->cleanup = pino_str_concat(prefix, msg);
      pino_str_release(prefix);
      pino_str_release(old);
    } else s->cleanup = msg;
  }
}

static PinoSQLiteStatus sqlite_scoped(PinoSQLiteDB* db, uint64_t parent, PinoSQLiteTxFn body, void* ctx) {
  PinoSQLiteStatus s = sqlite_scope_check(db, parent);
  if (s.kind) return s;
  if (!body) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected a transaction body.");
  if (db->scope_depth >= 33) return sqlite_error(PINO_SQLITE_ERR_LIMIT, "Cannot nest more than 32 savepoints.");
  if (db->next_gen == UINT64_MAX) return sqlite_error(PINO_SQLITE_ERR_LIMIT, "Too many transaction scopes.");

  uint64_t gen = db->next_gen++;
  uint64_t sp = parent ? gen : 0;
  int rc = sqlite_control(db, sp ? "SAVEPOINT" : "BEGIN IMMEDIATE;", sp);
  if (rc) return sqlite_stmt_error(db, rc);

  pino_sqlite_db_retain(db);
  db->scope_gens[++db->scope_depth] = gen;
  PinoSQLiteTx* tx = PINO_ALLOC(db->alloc, sizeof *tx, "SQLite transaction");
  *tx = (PinoSQLiteTx){1, db, gen, db->scope_depth};
  s = body(tx, ctx);
  if (!s.kind) pino_sqlite_status_drop(&s);

  /* Child statements form a prefix. Finalizing unlinks without consuming
   * references held by callers. Escaped aliases see closed handles. */
  while (db->scoped_stmts && db->scoped_stmts->scope_gen == gen)
    sqlite_finalize(db->scoped_stmts, &s);
  tx->depth = 0;
  db->scope_gens[db->scope_depth--] = 0;

  if (!s.kind) {
    if (db->tainted) s = sqlite_error(PINO_SQLITE_ERR_SCOPE, "Rollback failed. Close the database.");
    else if (db->api->get_autocommit(db->raw)) s = sqlite_expired();
    else {
      rc = sqlite_control(db, sp ? "RELEASE SAVEPOINT" : "COMMIT;", sp);
      if (rc) s = sqlite_stmt_error(db, rc);
    }
  }
  if (s.kind && (!sp || !db->tainted)) sqlite_rollback(db, sp, &s);
  pino_sqlite_tx_release(tx);
  return s;
}

PinoSQLiteStatus pino_sqlite_transaction(PinoSQLiteDB* db, PinoSQLiteTxFn body, void* ctx) {
  return sqlite_scoped(db, 0, body, ctx);
}

PinoSQLiteStatus pino_sqlite_savepoint(PinoSQLiteTx* parent, PinoSQLiteTxFn body, void* ctx) {
  if (!sqlite_tx_live(parent)) return sqlite_expired();
  return sqlite_scoped(parent->db, parent->gen, body, ctx);
}
