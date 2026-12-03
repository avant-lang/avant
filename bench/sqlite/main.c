#define _POSIX_C_SOURCE 200809L
#include "sqlite3.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int64_t now_us(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

int main(int argc, char **argv) {
  const char *wal_path = argc > 1 ? argv[1] : "/tmp/bench_sqlite_c.db";
  unlink(wal_path);
  int64_t t_total = now_us();

  sqlite3 *db = NULL;
  if (sqlite3_open_v2(":memory:", &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL) != SQLITE_OK) {
    return 1;
  }
  sqlite3_exec(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, cat INTEGER, name TEXT, score REAL, data BLOB, note TEXT)", NULL, NULL, NULL);

  int64_t t0 = now_us();
  sqlite3_stmt *ins = NULL;
  sqlite3_prepare_v2(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (?1, ?2, ?3, ?4, ?5, ?6)", -1, &ins, NULL);
  const char *payload = "blob-payload-0123456789";
  int payload_len = (int)strlen(payload);
  sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
  char name_buf[32];
  char note_buf[32];
  for (int64_t i = 1; i <= 100000; i++) {
    int nlen = snprintf(name_buf, sizeof(name_buf), "item-%lld", (long long)i);
    sqlite3_bind_int64(ins, 1, i);
    sqlite3_bind_int64(ins, 2, i % 17);
    sqlite3_bind_text(ins, 3, name_buf, nlen, SQLITE_TRANSIENT);
    sqlite3_bind_double(ins, 4, (double)i * 0.25);
    sqlite3_bind_blob(ins, 5, payload, payload_len, SQLITE_TRANSIENT);
    if (i % 3 == 0) {
      sqlite3_bind_null(ins, 6);
    } else {
      int mlen = snprintf(note_buf, sizeof(note_buf), "note-%lld", (long long)(i % 100));
      sqlite3_bind_text(ins, 6, note_buf, mlen, SQLITE_TRANSIENT);
    }
    sqlite3_step(ins);
    sqlite3_reset(ins);
    sqlite3_clear_bindings(ins);
  }
  sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
  sqlite3_finalize(ins);
  int64_t t_bulk = now_us() - t0;

  t0 = now_us();
  sqlite3_stmt *sel = NULL;
  sqlite3_prepare_v2(db, "SELECT id, cat, name, score, data, note FROM items WHERE id = ?1", -1, &sel, NULL);
  uint64_t checksum = 0;
  for (int64_t i = 0; i < 50000; i++) {
    int64_t key = ((i * 2654435761LL) & 0x7fffffffLL) % 100000 + 1;
    sqlite3_bind_int64(sel, 1, key);
    if (sqlite3_step(sel) == SQLITE_ROW) {
      int64_t id = sqlite3_column_int64(sel, 0);
      int64_t cat = sqlite3_column_int64(sel, 1);
      int tlen = sqlite3_column_bytes(sel, 2);
      (void)sqlite3_column_text(sel, 2);
      int64_t sc = (int64_t)sqlite3_column_double(sel, 3);
      int blen = sqlite3_column_bytes(sel, 4);
      (void)sqlite3_column_blob(sel, 4);
      checksum += (uint64_t)id + (uint64_t)cat + (uint64_t)tlen + (uint64_t)sc + (uint64_t)blen;
      if (sqlite3_column_type(sel, 5) != SQLITE_NULL) {
        int nlen = sqlite3_column_bytes(sel, 5);
        (void)sqlite3_column_text(sel, 5);
        checksum += (uint64_t)nlen;
      }
    }
    sqlite3_reset(sel);
    sqlite3_clear_bindings(sel);
  }
  sqlite3_finalize(sel);
  int64_t t_lookup = now_us() - t0;

  t0 = now_us();
  sqlite3_stmt *scan = NULL;
  sqlite3_prepare_v2(db, "SELECT id, cat, name, score, data, note FROM items", -1, &scan, NULL);
  int64_t rows = 0;
  while (sqlite3_step(scan) == SQLITE_ROW) {
    rows++;
    int64_t id = sqlite3_column_int64(scan, 0);
    int64_t cat = sqlite3_column_int64(scan, 1);
    int tlen = sqlite3_column_bytes(scan, 2);
    (void)sqlite3_column_text(scan, 2);
    int64_t sc = (int64_t)sqlite3_column_double(scan, 3);
    int blen = sqlite3_column_bytes(scan, 4);
    (void)sqlite3_column_blob(scan, 4);
    checksum += (uint64_t)id + (uint64_t)cat + (uint64_t)tlen + (uint64_t)sc + (uint64_t)blen;
    if (sqlite3_column_type(scan, 5) != SQLITE_NULL) {
      int nlen = sqlite3_column_bytes(scan, 5);
      (void)sqlite3_column_text(scan, 5);
      checksum += (uint64_t)nlen;
    }
  }
  sqlite3_finalize(scan);
  int64_t t_scan = now_us() - t0;

  t0 = now_us();
  sqlite3_stmt *upd = NULL;
  sqlite3_prepare_v2(db, "UPDATE items SET score = ?1 WHERE id = ?2", -1, &upd, NULL);
  sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
  for (int64_t i = 1; i <= 20000; i++) {
    sqlite3_bind_double(upd, 1, (double)i * 0.5);
    sqlite3_bind_int64(upd, 2, i);
    sqlite3_step(upd);
    sqlite3_reset(upd);
    sqlite3_clear_bindings(upd);
  }
  sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
  sqlite3_finalize(upd);
  sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
  sqlite3_exec(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (200001, 1, 'tmp', 1.0, X'01', NULL)", NULL, NULL, NULL);
  if (sqlite3_exec(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (1, 1, 'dup', 1.0, X'01', NULL)", NULL, NULL, NULL) != SQLITE_OK) {
    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    checksum += 1;
  }
  sqlite3_stmt *cnt = NULL;
  sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM items", -1, &cnt, NULL);
  if (sqlite3_step(cnt) == SQLITE_ROW) {
    checksum += (uint64_t)sqlite3_column_int64(cnt, 0);
  }
  sqlite3_finalize(cnt);
  sqlite3_close_v2(db);
  int64_t t_upd = now_us() - t0;

  t0 = now_us();
  sqlite3 *wdb = NULL;
  sqlite3_open_v2(wal_path, &wdb, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
  sqlite3_busy_timeout(wdb, 2000);
  sqlite3_exec(wdb, "PRAGMA journal_mode=WAL", NULL, NULL, NULL);
  sqlite3_exec(wdb, "PRAGMA synchronous=NORMAL", NULL, NULL, NULL);
  sqlite3_exec(wdb, "CREATE TABLE logs (id INTEGER PRIMARY KEY, msg TEXT, val INTEGER)", NULL, NULL, NULL);
  sqlite3_stmt *wins = NULL;
  sqlite3_prepare_v2(wdb, "INSERT INTO logs (id, msg, val) VALUES (?1, ?2, ?3)", -1, &wins, NULL);
  sqlite3_exec(wdb, "BEGIN", NULL, NULL, NULL);
  for (int64_t i = 1; i <= 10000; i++) {
    int mlen = snprintf(name_buf, sizeof(name_buf), "log-entry-%lld", (long long)i);
    sqlite3_bind_int64(wins, 1, i);
    sqlite3_bind_text(wins, 2, name_buf, mlen, SQLITE_TRANSIENT);
    sqlite3_bind_int64(wins, 3, i * 3);
    sqlite3_step(wins);
    sqlite3_reset(wins);
    sqlite3_clear_bindings(wins);
  }
  sqlite3_exec(wdb, "COMMIT", NULL, NULL, NULL);
  sqlite3_finalize(wins);
  sqlite3_stmt *wscan = NULL;
  sqlite3_prepare_v2(wdb, "SELECT id, msg, val FROM logs", -1, &wscan, NULL);
  while (sqlite3_step(wscan) == SQLITE_ROW) {
    int64_t id = sqlite3_column_int64(wscan, 0);
    int mlen = sqlite3_column_bytes(wscan, 1);
    (void)sqlite3_column_text(wscan, 1);
    int64_t val = sqlite3_column_int64(wscan, 2);
    checksum += (uint64_t)id + (uint64_t)mlen + (uint64_t)val;
  }
  sqlite3_finalize(wscan);
  sqlite3_close_v2(wdb);
  int64_t t_wal = now_us() - t0;

  int64_t total = now_us() - t_total;
  printf("checksum=%lld rows=%lld bulk_ms=%lld lookup_ms=%lld scan_ms=%lld upd_ms=%lld wal_ms=%lld total_ms=%lld\n",
         (long long)(int64_t)checksum, (long long)rows,
         (long long)(t_bulk / 1000), (long long)(t_lookup / 1000),
         (long long)(t_scan / 1000), (long long)(t_upd / 1000),
         (long long)(t_wal / 1000), (long long)(total / 1000));
  unlink(wal_path);
  return 0;
}
