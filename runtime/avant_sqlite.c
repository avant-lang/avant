/* std.sqlite's runtime: vendored SQLite amalgamation wrapped for Avant.
 * Built into avant_sqlite.o with only avant_* symbols global, and linked
 * on demand when a program imports std.sqlite (pipeline.av fill_std_link). */
#include "avant_rt.h"
#include "sqlite3.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static __thread char g_sqlite_err[512];

static void set_err_str(const char *msg) {
  if (!msg) {
    g_sqlite_err[0] = 0;
    return;
  }
  size_t n = strlen(msg);
  if (n >= sizeof(g_sqlite_err)) {
    n = sizeof(g_sqlite_err) - 1;
  }
  memcpy(g_sqlite_err, msg, n);
  g_sqlite_err[n] = 0;
}

static void set_err_db(sqlite3 *db, int rc) {
  if (db) {
    sqlite3_mutex *mx = sqlite3_db_mutex(db);
    if (mx) {
      sqlite3_mutex_enter(mx);
    }
    set_err_str(sqlite3_errmsg(db));
    if (mx) {
      sqlite3_mutex_leave(mx);
    }
  } else {
    set_err_str(sqlite3_errstr(rc));
  }
}

static int sqlite_has_nul(const char *s) {
  size_t n = 0;
  const char *p;
  if (!s) {
    return 0;
  }
  p = avant_str_bytes(s, &n);
  return n > 0 && memchr(p, 0, n) != NULL;
}

/* Blocking: may touch filesystem / locks. Returns db pointer or NULL.
 * Error code written to *out_rc (0 on success). */
void *avant_sqlite_open(const char *path, int32_t *out_rc) {
  if (sqlite_has_nul(path)) {
    set_err_str("SQLite path contains NUL byte");
    if (out_rc) {
      *out_rc = SQLITE_MISUSE;
    }
    return NULL;
  }
  sqlite3 *db = NULL;
  int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
  int rc = sqlite3_open_v2(path ? path : ":memory:", &db, flags, NULL);
  if (rc != SQLITE_OK) {
    set_err_db(db, rc);
    if (db) {
      sqlite3_close_v2(db);
    }
    if (out_rc) {
      *out_rc = (int32_t)rc;
    }
    return NULL;
  }
  g_sqlite_err[0] = 0;
  if (out_rc) {
    *out_rc = 0;
  }
  return (void *)db;
}

int32_t avant_sqlite_close(void *db_ptr) {
  if (!db_ptr) {
    return 0;
  }
  sqlite3 *db = (sqlite3 *)db_ptr;
  int rc = sqlite3_close_v2(db);
  if (rc != SQLITE_OK) {
    set_err_str(sqlite3_errstr(rc));
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_exec(void *db_ptr, const char *sql) {
  if (!db_ptr) {
    set_err_str("database is closed");
    return SQLITE_MISUSE;
  }
  if (sqlite_has_nul(sql)) {
    set_err_str("SQL contains NUL byte");
    return SQLITE_MISUSE;
  }
  sqlite3 *db = (sqlite3 *)db_ptr;
  char *errmsg = NULL;
  int rc = sqlite3_exec(db, sql ? sql : "", NULL, NULL, &errmsg);
  if (rc != SQLITE_OK) {
    if (errmsg) {
      set_err_str(errmsg);
      sqlite3_free(errmsg);
    } else {
      set_err_db(db, rc);
    }
  } else {
    g_sqlite_err[0] = 0;
  }
  return (int32_t)rc;
}

void *avant_sqlite_prepare(void *db_ptr, const char *sql, int32_t *out_rc) {
  if (!db_ptr) {
    set_err_str("database is closed");
    if (out_rc) {
      *out_rc = SQLITE_MISUSE;
    }
    return NULL;
  }
  if (sqlite_has_nul(sql)) {
    set_err_str("SQL contains NUL byte");
    if (out_rc) {
      *out_rc = SQLITE_MISUSE;
    }
    return NULL;
  }
  sqlite3 *db = (sqlite3 *)db_ptr;
  sqlite3_stmt *stmt = NULL;
  int rc = sqlite3_prepare_v2(db, sql ? sql : "", -1, &stmt, NULL);
  if (rc != SQLITE_OK) {
    set_err_db(db, rc);
    if (out_rc) {
      *out_rc = (int32_t)rc;
    }
    return NULL;
  }
  if (!stmt) {
    set_err_str("empty SQL statement");
    if (out_rc) {
      *out_rc = SQLITE_MISUSE;
    }
    return NULL;
  }
  g_sqlite_err[0] = 0;
  if (out_rc) {
    *out_rc = 0;
  }
  return (void *)stmt;
}

int32_t avant_sqlite_finalize(void *stmt_ptr) {
  if (!stmt_ptr) {
    return 0;
  }
  int rc = sqlite3_finalize((sqlite3_stmt *)stmt_ptr);
  if (rc != SQLITE_OK) {
    set_err_str(sqlite3_errstr(rc));
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_reset(void *stmt_ptr) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  int rc = sqlite3_reset(stmt);
  if (rc != SQLITE_OK) {
    set_err_db(sqlite3_db_handle(stmt), rc);
  }
  (void)sqlite3_clear_bindings(stmt);
  return (int32_t)rc;
}

/* Returns 1 for SQLITE_ROW, 0 for SQLITE_DONE, or negative (-rc) on error. */
int32_t avant_sqlite_step(void *stmt_ptr) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return -SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  int rc = sqlite3_step(stmt);
  if (rc == SQLITE_ROW) {
    return 1;
  }
  if (rc == SQLITE_DONE) {
    return 0;
  }
  set_err_db(sqlite3_db_handle(stmt), rc);
  return -(int32_t)rc;
}

int32_t avant_sqlite_bind_null(void *stmt_ptr, int32_t idx) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  int rc = sqlite3_bind_null(stmt, idx);
  if (rc != SQLITE_OK) {
    set_err_db(sqlite3_db_handle(stmt), rc);
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_bind_int(void *stmt_ptr, int32_t idx, int64_t val) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  int rc = sqlite3_bind_int64(stmt, idx, (sqlite3_int64)val);
  if (rc != SQLITE_OK) {
    set_err_db(sqlite3_db_handle(stmt), rc);
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_bind_float(void *stmt_ptr, int32_t idx, double val) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  int rc = sqlite3_bind_double(stmt, idx, val);
  if (rc != SQLITE_OK) {
    set_err_db(sqlite3_db_handle(stmt), rc);
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_bind_text(void *stmt_ptr, int32_t idx, const char *s) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  size_t n = 0;
  const char *p = avant_str_bytes(s, &n);
  int rc = sqlite3_bind_text64(stmt, idx, p ? p : "", (sqlite3_uint64)n,
                               SQLITE_TRANSIENT, SQLITE_UTF8);
  if (rc != SQLITE_OK) {
    set_err_db(sqlite3_db_handle(stmt), rc);
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_bind_blob(void *stmt_ptr, int32_t idx, const char *b) {
  if (!stmt_ptr) {
    set_err_str("statement is closed");
    return SQLITE_MISUSE;
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  size_t n = 0;
  const char *p = avant_str_bytes(b, &n);
  int rc = sqlite3_bind_blob64(stmt, idx, p ? (const void *)p : (const void *)"",
                               (sqlite3_uint64)n, SQLITE_TRANSIENT);
  if (rc != SQLITE_OK) {
    set_err_db(sqlite3_db_handle(stmt), rc);
  }
  return (int32_t)rc;
}

int32_t avant_sqlite_column_count(void *stmt_ptr) {
  if (!stmt_ptr) {
    return 0;
  }
  return (int32_t)sqlite3_column_count((sqlite3_stmt *)stmt_ptr);
}

int32_t avant_sqlite_column_type(void *stmt_ptr, int32_t col) {
  if (!stmt_ptr) {
    return SQLITE_NULL;
  }
  return (int32_t)sqlite3_column_type((sqlite3_stmt *)stmt_ptr, col);
}

char *avant_sqlite_column_name(void *stmt_ptr, int32_t col) {
  const char *name = stmt_ptr ? sqlite3_column_name((sqlite3_stmt *)stmt_ptr, col) : NULL;
  if (!name) {
    return avant_str_from_c("", 0);
  }
  return avant_str_from_c_nul(name);
}

int64_t avant_sqlite_column_int(void *stmt_ptr, int32_t col) {
  if (!stmt_ptr) {
    return 0;
  }
  return (int64_t)sqlite3_column_int64((sqlite3_stmt *)stmt_ptr, col);
}

double avant_sqlite_column_float(void *stmt_ptr, int32_t col) {
  if (!stmt_ptr) {
    return 0.0;
  }
  return sqlite3_column_double((sqlite3_stmt *)stmt_ptr, col);
}

char *avant_sqlite_column_text(void *stmt_ptr, int32_t col) {
  if (!stmt_ptr) {
    return avant_str_from_c("", 0);
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  const unsigned char *p = sqlite3_column_text(stmt, col);
  int n = sqlite3_column_bytes(stmt, col);
  if (!p || n <= 0) {
    return avant_str_from_c("", 0);
  }
  return avant_str_from_c(p, (avant_int)n);
}

/* gc-lint: holds nothing (p is SQLite C memory; no heap ref held across alloc). */
char *avant_sqlite_column_blob(void *stmt_ptr, int32_t col) {
  if (!stmt_ptr) {
    return avant_str_from_c("", 0);
  }
  sqlite3_stmt *stmt = (sqlite3_stmt *)stmt_ptr;
  const void *p = sqlite3_column_blob(stmt, col);
  int n = sqlite3_column_bytes(stmt, col);
  if (!p || n <= 0) {
    return avant_str_from_c("", 0);
  }
  char *out = avant_str_alloc((size_t)n);
  memcpy(out, p, (size_t)n);
  out[n] = 0;
  avant_str_tag(out);
  return out;
}

int64_t avant_sqlite_changes(void *db_ptr) {
  if (!db_ptr) {
    return 0;
  }
  return (int64_t)sqlite3_changes64((sqlite3 *)db_ptr);
}

int64_t avant_sqlite_last_insert_rowid(void *db_ptr) {
  if (!db_ptr) {
    return 0;
  }
  return (int64_t)sqlite3_last_insert_rowid((sqlite3 *)db_ptr);
}

int32_t avant_sqlite_busy_timeout(void *db_ptr, int32_t ms) {
  if (!db_ptr) {
    set_err_str("database is closed");
    return SQLITE_MISUSE;
  }
  sqlite3 *db = (sqlite3 *)db_ptr;
  int rc = sqlite3_busy_timeout(db, ms);
  if (rc != SQLITE_OK) {
    set_err_db(db, rc);
  }
  return (int32_t)rc;
}

char *avant_sqlite_last_err(void) {
  return avant_str_from_c_nul(g_sqlite_err);
}

int32_t avant_sqlite_bind_parameter_index(void *stmt_ptr, const char *name) {
  if (!stmt_ptr || !name || sqlite_has_nul(name)) {
    return 0;
  }
  return (int32_t)sqlite3_bind_parameter_index((sqlite3_stmt *)stmt_ptr, name);
}
