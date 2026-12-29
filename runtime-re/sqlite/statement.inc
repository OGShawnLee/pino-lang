/* Worker-local statement handles. Each open handle owns exactly one DB pin. */
#include <limits.h>
#include <stdio.h>

struct PinoSQLiteStmt {
  int32_t rc;
  PinoAlloc* alloc;
  PinoSQLiteDB* db;
  struct sqlite3_stmt* raw;
  int slots;
  bool dml;
  uint64_t scope_gen;
  PinoSQLiteStmt *prev, *next;
};

enum {
  PINO_SQL_BUSY = 5, PINO_SQL_LOCKED = 6, PINO_SQL_NOMEM = 7, PINO_SQL_READONLY = 8,
  PINO_SQL_TOOBIG = 18, PINO_SQL_CONSTRAINT = 19, PINO_SQL_AUTH = 23,
  PINO_SQL_ROW = 100, PINO_SQL_DONE = 101,
  PINO_SQL_INTEGER = 1, PINO_SQL_FLOAT, PINO_SQL_TEXT, PINO_SQL_BLOB, PINO_SQL_NULL,
  PINO_SQL_PERSISTENT = 1, PINO_SQL_LIMIT_LENGTH = 0
};

/* Engine messages can quote SQL or data. Only expose codes and fixed messages. */
static PinoSQLiteStatus sqlite_stmt_error(PinoSQLiteDB* db, int rc) {
  int ext = db->api->extended_errcode(db->raw);
  PinoSQLiteErrorKind kind;
  switch (rc & 255) {
    case PINO_SQL_BUSY: kind = PINO_SQLITE_ERR_BUSY; break;
    case PINO_SQL_LOCKED: kind = PINO_SQLITE_ERR_LOCKED; break;
    case PINO_SQL_READONLY: kind = PINO_SQLITE_ERR_READ_ONLY; break;
    case PINO_SQL_CONSTRAINT: kind = PINO_SQLITE_ERR_CONSTRAINT; break;
    case PINO_SQL_TOOBIG: kind = PINO_SQLITE_ERR_LIMIT; break;
    case PINO_SQL_AUTH: kind = PINO_SQLITE_ERR_SCOPE; break;
    default: kind = PINO_SQLITE_ERR_ENGINE; break;
  }
  PinoSQLiteStatus s = sqlite_error(kind, kind == PINO_SQLITE_ERR_BUSY ?
      "The database is busy." : "The database could not complete the statement.");
  s.code = rc & 255;
  s.extended = (ext & 255) == rc ? ext : rc;
  return s;
}

static void sqlite_cleanup(PinoSQLiteStatus* s, PinoSQLiteDB* db, int rc, const char* msg) {
  if (!rc) return;
  if (!s->kind) *s = sqlite_stmt_error(db, rc);
  else if (!pino_str_len(&s->cleanup)) s->cleanup = pino_str_from_bytes(msg, (int64_t)strlen(msg));
}

static bool sqlite_utf8(const char* p, size_t n) {
  const char* end = p + n;
  while (p < end) {
    if ((unsigned char)*p < 128) { p++; continue; }
    int width;
    pino_utf8_decode(p, end, &width);
    if (width == 1) return false; /* A valid U+FFFD consumes three bytes. */
    p += width;
  }
  return true;
}

static PinoSQLiteStatus sqlite_encoding_error(void) {
  return sqlite_error(PINO_SQLITE_ERR_ENCODING, "Expected valid UTF-8.");
}

static PinoSQLiteStatus sqlite_invalid_sql(void) {
  return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected one SQL statement.");
}

/* Return NULL for an unclosed block comment. Line comments may end at EOF. */
static const char* sqlite_skip(const char* p, const char* end) {
  while (p < end) {
    if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '\f') p++;
    else if (end - p >= 2 && p[0] == '-' && p[1] == '-') {
      p += 2;
      while (p < end && *p != '\n') p++;
    } else if (end - p >= 2 && p[0] == '/' && p[1] == '*') {
      p += 2;
      while (end - p >= 2 && (p[0] != '*' || p[1] != '/')) p++;
      if (end - p < 2) return NULL;
      p += 2;
    } else if (end - p >= 3 && !memcmp(p, "\xef\xbb\xbf", 3)) p += 3;
    else break;
  }
  return p;
}

/* changes64 retains the previous DML count across DDL. Among zero-column
 * statements, WITH can only introduce a write. */
static bool sqlite_dml(const char* p, const char* end) {
  char word[9];
  size_t i = 0;
  while (p < end && i < sizeof word - 1) {
    char c = *p++;
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c < 'A' || c > 'Z') break;
    word[i++] = c;
  }
  word[i] = 0;
  return !strcmp(word, "INSERT") || !strcmp(word, "UPDATE") || !strcmp(word, "DELETE") ||
         !strcmp(word, "REPLACE") || !strcmp(word, "WITH");
}

static bool sqlite_id_start(unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c >= 128;
}

static PinoSQLiteStatus sqlite_scan(const char* p, const char* end, int* slots, bool* dml) {
  p = sqlite_skip(p, end);
  if (!p || p == end || *p == ';') return sqlite_invalid_sql();
  *dml = sqlite_dml(p, end);
  while (p < end) {
    char c = *p++;
    if (c == ';') {
      if (sqlite_skip(p, end) != end) return sqlite_invalid_sql();
      break;
    }
    if (c == '\'' || c == '"' || c == '`' || c == '[') {
      char close = c == '[' ? ']' : c;
      for (;;) {
        while (p < end && *p != close) p++;
        if (p == end) return sqlite_invalid_sql();
        p++;
        if (c == '[' || p == end || *p != close) break;
        p++;
      }
    } else if (sqlite_id_start((unsigned char)c)) {
      /* SQLite accepts '$' within an unquoted identifier. */
      while (p < end && (sqlite_id_start((unsigned char)*p) || *p == '$' || (*p >= '0' && *p <= '9'))) p++;
    } else if (c == ':' || c == '@' || c == '$' || c == '#' ||
               (c == '?' && p < end && *p >= '0' && *p <= '9')) {
      return sqlite_error(PINO_SQLITE_ERR_INVALID, "Only anonymous SQL parameters are allowed.");
    } else if (c == '?' && ++*slots > 999) {
      return sqlite_error(PINO_SQLITE_ERR_LIMIT, "Expected at most 999 SQL parameters.");
    }
    p = sqlite_skip(p, end);
    if (!p) return sqlite_invalid_sql();
  }
  return pino_sqlite_status_ok();
}

static PinoSQLiteStatus sqlite_prepare(PinoSQLiteDB* db, uint64_t gen, PinoString sql, unsigned flags,
                                       PinoSQLiteStmt** out) {
  if (out) *out = NULL;
  PinoSQLiteStatus s = sqlite_scope_check(db, gen);
  if (s.kind) return s;
  if (!out) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected a statement output.");
  int64_t n = pino_str_len(&sql);
  const char* p = pino_str_data(&sql);
  if (n > 1048576) return sqlite_error(PINO_SQLITE_ERR_LIMIT, "The SQL statement is too large.");
  if (n <= 0 || memchr(p, 0, (size_t)n)) return sqlite_invalid_sql();
  if (!sqlite_utf8(p, (size_t)n)) return sqlite_encoding_error();
  int slots = 0;
  bool dml = false;
  s = sqlite_scan(p, p + n, &slots, &dml);
  if (s.kind) return s;

  struct sqlite3_stmt* raw = NULL;
  const char* tail = NULL;
  const PinoSQLiteApi* api = db->api;
  db->saw_action = db->direct_write = false;
  int rc = api->prepare_v3(db->raw, p, (int)n, flags, &raw, &tail);
  /* Exclude writes made by triggers. Keep the lexical check too, as
   * schema changes can authorize writes to SQLite's catalog tables. */
  if (db->saw_action && !db->direct_write) dml = false;
  if (rc) s = sqlite_stmt_error(db, rc);
  else if (!raw || (uintptr_t)tail <= (uintptr_t)p || (uintptr_t)tail > (uintptr_t)(p + n) ||
           sqlite_skip(tail, p + n) != p + n) s = sqlite_invalid_sql();
  else if (api->bind_parameter_count(raw) != slots)
    s = sqlite_error(PINO_SQLITE_ERR_INVALID, "The SQL parameter count does not match.");
  if (s.kind) {
    if (raw) sqlite_cleanup(&s, db, api->finalize(raw), "Could not finalize the statement.");
    return s;
  }
  PinoSQLiteStmt* stmt = PINO_ALLOC(db->alloc, sizeof *stmt, "SQLite statement");
  *stmt = (PinoSQLiteStmt){.rc = 1, .alloc = db->alloc, .db = db, .raw = raw,
                           .slots = slots, .dml = dml, .scope_gen = gen};
  if (gen) {
    stmt->next = db->scoped_stmts;
    if (stmt->next) stmt->next->prev = stmt;
    db->scoped_stmts = stmt;
  }
  pino_sqlite_db_retain(db);
  db->live_stmts++;
  *out = stmt;
  return s;
}

PinoSQLiteStatus pino_sqlite_prepare(PinoSQLiteDB* db, PinoString sql, PinoSQLiteStmt** out) {
  return sqlite_prepare(db, 0, sql, PINO_SQL_PERSISTENT, out);
}

bool pino_sqlite_stmt_is_closed(const PinoSQLiteStmt* stmt) {
  return !stmt || !stmt->raw;
}

static void sqlite_finalize(PinoSQLiteStmt* stmt, PinoSQLiteStatus* s) {
  if (pino_sqlite_stmt_is_closed(stmt)) return;
  PinoSQLiteDB* db = stmt->db;
  if (stmt->scope_gen) {
    if (stmt->prev) stmt->prev->next = stmt->next;
    else db->scoped_stmts = stmt->next;
    if (stmt->next) stmt->next->prev = stmt->prev;
    stmt->prev = stmt->next = NULL;
  }
  sqlite_cleanup(s, db, db->api->finalize(stmt->raw), "Could not finalize the statement.");
  stmt->raw = NULL;
  stmt->db = NULL;
  db->live_stmts--;
  pino_sqlite_db_release(db);
}

PinoSQLiteStatus pino_sqlite_stmt_close(PinoSQLiteStmt* stmt) {
  PinoSQLiteStatus s = pino_sqlite_status_ok();
  sqlite_finalize(stmt, &s);
  return s;
}

void pino_sqlite_stmt_retain(PinoSQLiteStmt* stmt) {
  if (!stmt) return;
  if (stmt->rc == INT32_MAX) pino_panic_cstr_at("Too many statement references.", PINO_HERE);
  stmt->rc++;
}

void pino_sqlite_stmt_release(PinoSQLiteStmt* stmt) {
  if (!stmt || --stmt->rc) return;
  PinoSQLiteStatus s = pino_sqlite_stmt_close(stmt);
  pino_sqlite_status_drop(&s);
  pino_dealloc(stmt->alloc, stmt, sizeof *stmt);
}

static bool sqlite_finite(double v) {
  uint64_t bits;
  memcpy(&bits, &v, sizeof bits);
  return ((bits >> 52) & 2047u) != 2047u;
}

static PinoSQLiteStatus sqlite_bind(PinoSQLiteStmt* stmt, const PinoSQLiteValue* params, size_t count) {
  if (count != (size_t)stmt->slots || (count && !params)) {
    char msg[64];
    snprintf(msg, sizeof msg, "This statement expects %d value%s.", stmt->slots, stmt->slots == 1 ? "" : "s");
    return sqlite_error(PINO_SQLITE_ERR_INVALID, msg);
  }
  const PinoSQLiteApi* api = stmt->db->api;
  struct sqlite3_stmt* raw = stmt->raw;
  PinoSQLiteDestructor transient = (PinoSQLiteDestructor)(intptr_t)-1;
  for (int i = 1; i <= stmt->slots; i++) {
    const PinoSQLiteValue* v = &params[i - 1];
    int rc;
    switch (v->kind) {
      case PINO_SQLITE_VAL_NULL: rc = api->bind_null(raw, i); break;
      case PINO_SQLITE_VAL_INTEGER: rc = api->bind_int64(raw, i, v->i); break;
      case PINO_SQLITE_VAL_REAL:
        if (!sqlite_finite(v->r)) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected a finite number.");
        rc = api->bind_double(raw, i, v->r);
        break;
      case PINO_SQLITE_VAL_TEXT: {
        int64_t n = pino_str_len(&v->text);
        const char* p = pino_str_data(&v->text);
        if (n < 0 || n > INT_MAX) return sqlite_error(PINO_SQLITE_ERR_LIMIT, "The text is too large.");
        if (!sqlite_utf8(p, (size_t)n)) return sqlite_encoding_error();
        rc = api->bind_text(raw, i, n ? p : "", (int)n, transient);
        break;
      }
      case PINO_SQLITE_VAL_BLOB:
        if (v->blob_len > INT_MAX) return sqlite_error(PINO_SQLITE_ERR_LIMIT, "The blob is too large.");
        if (v->blob_len && !v->blob) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected blob data.");
        rc = api->bind_blob(raw, i, v->blob_len ? (const void*)v->blob : "", (int)v->blob_len, transient);
        break;
      default: return sqlite_error(PINO_SQLITE_ERR_INVALID, "Invalid SQL value.");
    }
    if (rc) return sqlite_stmt_error(stmt->db, rc);
  }
  return pino_sqlite_status_ok();
}

void pino_sqlite_value_drop(PinoSQLiteValue* v) {
  if (!v) return;
  if (v->kind == PINO_SQLITE_VAL_TEXT) pino_str_release(v->text);
  if (v->kind == PINO_SQLITE_VAL_BLOB) pino_dealloc(pino_cur_alloc, (void*)v->blob, v->blob_len);
  *v = (PinoSQLiteValue){0};
}

void pino_sqlite_rows_drop(PinoSQLiteRows* rows) {
  if (!rows) return;
  for (size_t i = 0; i < rows->col_count; i++) pino_str_release(rows->columns[i]);
  for (size_t i = 0; i < rows->row_count * rows->col_count; i++) pino_sqlite_value_drop(&rows->cells[i]);
  pino_dealloc(pino_cur_alloc, rows->columns, rows->col_count * sizeof *rows->columns);
  pino_dealloc(pino_cur_alloc, rows->cells, rows->row_cap * rows->col_count * sizeof *rows->cells);
  *rows = (PinoSQLiteRows){0};
}

static PinoSQLiteStatus sqlite_result_limit(void) {
  return sqlite_error(PINO_SQLITE_ERR_LIMIT, "The query result is too large.");
}

static PinoSQLiteStatus sqlite_cell(PinoSQLiteStmt* stmt, int i, PinoSQLiteValue* v, size_t* left) {
  struct sqlite3_stmt* raw = stmt->raw;
  const PinoSQLiteApi* api = stmt->db->api;
  int type = api->column_type(raw, i);
  switch (type) {
    case PINO_SQL_NULL: break; /* The row is zero-initialized. */
    case PINO_SQL_INTEGER:
      v->kind = PINO_SQLITE_VAL_INTEGER;
      v->i = api->column_int64(raw, i);
      break;
    case PINO_SQL_FLOAT:
      v->kind = PINO_SQLITE_VAL_REAL;
      v->r = api->column_double(raw, i);
      if (!sqlite_finite(v->r)) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected a finite number.");
      break;
    case PINO_SQL_TEXT:
    case PINO_SQL_BLOB: {
      bool text = type == PINO_SQL_TEXT;
      const void* p = text ? (const void*)api->column_text(raw, i) : api->column_blob(raw, i);
      /* Empty blobs can return NULL. Check for conversion failure before
       * column_bytes can replace the engine error. */
      if (!p && (api->errcode(stmt->db->raw) & 255) == PINO_SQL_NOMEM)
        return sqlite_stmt_error(stmt->db, PINO_SQL_NOMEM);
      int n = api->column_bytes(raw, i);
      if (n < 0 || (!p && (text || n))) return sqlite_error(PINO_SQLITE_ERR_ENGINE, "Missing column data.");
      if ((size_t)n > *left) return sqlite_result_limit();
      *left -= (size_t)n;
      if (text) {
        if (!sqlite_utf8(p, (size_t)n)) return sqlite_encoding_error();
        v->kind = PINO_SQLITE_VAL_TEXT;
        v->text = pino_str_from_bytes(p, n);
      } else {
        v->kind = PINO_SQLITE_VAL_BLOB;
        v->blob_len = (size_t)n;
        if (n) v->blob = memcpy(PINO_ALLOC(pino_cur_alloc, (size_t)n, "SQLite blob"), p, (size_t)n);
      }
      break;
    }
    default: return sqlite_error(PINO_SQLITE_ERR_ENGINE, "Unknown column type.");
  }
  return pino_sqlite_status_ok();
}

static PinoSQLiteStatus sqlite_read_rows(PinoSQLiteStmt* stmt, PinoSQLiteRows* rows) {
  PinoSQLiteDB* db = stmt->db;
  const PinoSQLiteApi* api = db->api;
  struct sqlite3_stmt* raw = stmt->raw;
  size_t left = (size_t)db->opts.max_bytes, limit = (size_t)db->opts.max_rows;
  /* The first step can automatically recompile after a schema change. Read
   * the resulting column metadata even if the result has no rows. */
  int rc = api->step(raw);
  if (rc != PINO_SQL_ROW && rc != PINO_SQL_DONE) return sqlite_stmt_error(db, rc);
  int cols = api->column_count(raw);
  if (cols <= 0) return sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected result columns.");
  if ((size_t)cols > left / sizeof *rows->columns) return sqlite_result_limit();
  size_t bytes = (size_t)cols * sizeof *rows->columns;
  left -= bytes;
  rows->columns = memset(PINO_ALLOC(pino_cur_alloc, bytes, "SQLite columns"), 0, bytes);
  rows->col_count = (size_t)cols;
  for (int i = 0; i < cols; i++) {
    const char* name = api->column_name(raw, i);
    if (!name) return sqlite_stmt_error(db, PINO_SQL_NOMEM);
    size_t n = strlen(name);
    if (n > left) return sqlite_result_limit();
    left -= n;
    if (!sqlite_utf8(name, n)) return sqlite_encoding_error();
    rows->columns[i] = pino_str_from_bytes(name, (int64_t)n);
  }
  while (rc == PINO_SQL_ROW) {
    if (rows->row_count >= limit || rows->col_count > left / sizeof *rows->cells)
      return sqlite_result_limit();
    size_t stride = rows->col_count * sizeof *rows->cells;
    if (rows->row_count == rows->row_cap) {
      /* Charge populated cells, bound spare capacity by both limits. */
      size_t cap = rows->row_cap;
      size_t add = cap ? cap : 1;
      if (add > limit - cap) add = limit - cap;
      if (add > left / stride) add = left / stride;
      rows->row_cap = cap + add;
      rows->cells = PINO_REALLOC(pino_cur_alloc, rows->cells, cap * stride,
                                 rows->row_cap * stride, "SQLite cells");
    }
    left -= stride;
    PinoSQLiteValue* row = rows->cells + rows->row_count * rows->col_count;
    memset(row, 0, stride);
    rows->row_count++; /* Include partially filled rows in cleanup. */
    for (int i = 0; i < cols; i++) {
      PinoSQLiteStatus s = sqlite_cell(stmt, i, &row[i], &left);
      if (s.kind) return s;
    }
    rc = api->step(raw);
  }
  if (rc != PINO_SQL_DONE) return sqlite_stmt_error(db, rc);
  return pino_sqlite_status_ok();
}

static PinoSQLiteStatus sqlite_run(PinoSQLiteStmt* stmt, const PinoSQLiteValue* params, size_t count,
                                   PinoSQLiteChange* change, PinoSQLiteRows* rows) {
  if (pino_sqlite_stmt_is_closed(stmt) || pino_sqlite_db_is_closed(stmt->db))
    return sqlite_error(PINO_SQLITE_ERR_CLOSED, "The statement is closed.");
  PinoSQLiteDB* db = stmt->db;
  PinoSQLiteStatus s = sqlite_scope_check(db, stmt->scope_gen);
  if (s.kind) return s;
  const PinoSQLiteApi* api = db->api;
  int cols = api->column_count(stmt->raw);
  if (!change && !rows) s = sqlite_error(PINO_SQLITE_ERR_INVALID, "Expected a statement output.");
  else if (rows ? cols <= 0 : cols != 0)
    s = sqlite_error(PINO_SQLITE_ERR_INVALID, rows ? "Expected result columns." : "Use query for result columns.");
  else s = sqlite_bind(stmt, params, count);
  if (!s.kind) {
    if (rows) {
      /* Bound engine materialization as well as our owned copies. Keep
       * any tighter kit limit and restore the connection before reuse. */
      int old = api->limit(db->raw, PINO_SQL_LIMIT_LENGTH, -1);
      if (old > db->opts.max_bytes) api->limit(db->raw, PINO_SQL_LIMIT_LENGTH, (int)db->opts.max_bytes);
      s = sqlite_read_rows(stmt, rows);
      if (old > db->opts.max_bytes) api->limit(db->raw, PINO_SQL_LIMIT_LENGTH, old);
    } else {
      int rc = api->step(stmt->raw);
      if (rc != PINO_SQL_DONE) s = sqlite_stmt_error(db, rc);
      else {
        change->changes = stmt->dml ? api->changes64(db->raw) : 0;
        change->last_insert_rowid = api->last_insert_rowid(db->raw);
      }
    }
  }
  sqlite_cleanup(&s, db, api->reset(stmt->raw), "Could not reset the statement.");
  sqlite_cleanup(&s, db, api->clear_bindings(stmt->raw), "Could not clear the bindings.");
  return s;
}

/* Publish only after reset, clear and any one-shot finalization succeed. */
static PinoSQLiteStatus sqlite_execute(PinoSQLiteStmt* stmt, PinoSQLiteDB* db, uint64_t gen, PinoString sql,
                                       const PinoSQLiteValue* params, size_t count,
                                       PinoSQLiteChange* change, PinoSQLiteRows* rows) {
  if (rows) *rows = (PinoSQLiteRows){0};
  if (change) *change = (PinoSQLiteChange){0};
  PinoSQLiteStatus s;
  if (db) {
    s = sqlite_prepare(db, gen, sql, 0, &stmt);
    if (s.kind) return s;
  }
  s = sqlite_run(stmt, params, count, change, rows);
  if (db) {
    sqlite_finalize(stmt, &s);
    pino_sqlite_stmt_release(stmt);
  }
  if (s.kind) {
    if (rows) pino_sqlite_rows_drop(rows);
    if (change) *change = (PinoSQLiteChange){0};
  }
  return s;
}

PinoSQLiteStatus pino_sqlite_stmt_exec(PinoSQLiteStmt* stmt, const PinoSQLiteValue* params,
                                       size_t count, PinoSQLiteChange* change) {
  return sqlite_execute(stmt, NULL, 0, PINO_STR_EMPTY, params, count, change, NULL);
}

PinoSQLiteStatus pino_sqlite_stmt_query(PinoSQLiteStmt* stmt, const PinoSQLiteValue* params,
                                        size_t count, PinoSQLiteRows* rows) {
  return sqlite_execute(stmt, NULL, 0, PINO_STR_EMPTY, params, count, NULL, rows);
}

PinoSQLiteStatus pino_sqlite_db_exec(PinoSQLiteDB* db, PinoString sql, const PinoSQLiteValue* params,
                                     size_t count, PinoSQLiteChange* change) {
  return sqlite_execute(NULL, db, 0, sql, params, count, change, NULL);
}

PinoSQLiteStatus pino_sqlite_db_query(PinoSQLiteDB* db, PinoString sql, const PinoSQLiteValue* params,
                                      size_t count, PinoSQLiteRows* rows) {
  return sqlite_execute(NULL, db, 0, sql, params, count, NULL, rows);
}
