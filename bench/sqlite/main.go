package main

/*
#include "sqlite3.h"
#include <stdlib.h>
static int bind_text_t(sqlite3_stmt *s, int i, const char *p, int n) {
  return sqlite3_bind_text(s, i, p, n, SQLITE_TRANSIENT);
}
static int bind_blob_t(sqlite3_stmt *s, int i, const void *p, int n) {
  return sqlite3_bind_blob(s, i, p, n, SQLITE_TRANSIENT);
}
*/
import "C"
import (
	"fmt"
	"os"
	"strconv"
	"time"
	"unsafe"
)

func execSQL(db *C.sqlite3, sql string) C.int {
	cs := C.CString(sql)
	defer C.free(unsafe.Pointer(cs))
	return C.sqlite3_exec(db, cs, nil, nil, nil)
}

func prepSQL(db *C.sqlite3, sql string) *C.sqlite3_stmt {
	cs := C.CString(sql)
	defer C.free(unsafe.Pointer(cs))
	var st *C.sqlite3_stmt
	C.sqlite3_prepare_v2(db, cs, -1, &st, nil)
	return st
}

func colString(st *C.sqlite3_stmt, col C.int) string {
	p := C.sqlite3_column_text(st, col)
	n := C.sqlite3_column_bytes(st, col)
	if p == nil || n <= 0 {
		return ""
	}
	return C.GoStringN((*C.char)(unsafe.Pointer(p)), n)
}

func colBlob(st *C.sqlite3_stmt, col C.int) []byte {
	p := C.sqlite3_column_blob(st, col)
	n := C.sqlite3_column_bytes(st, col)
	if p == nil || n <= 0 {
		return nil
	}
	return C.GoBytes(p, n)
}

func main() {
	walPath := "/tmp/bench_sqlite_go.db"
	if len(os.Args) > 1 {
		walPath = os.Args[1]
	}
	_ = os.Remove(walPath)
	tTotal := time.Now()

	var db *C.sqlite3
	cmem := C.CString(":memory:")
	C.sqlite3_open_v2(cmem, &db, C.SQLITE_OPEN_READWRITE|C.SQLITE_OPEN_CREATE|C.SQLITE_OPEN_FULLMUTEX, nil)
	C.free(unsafe.Pointer(cmem))
	execSQL(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, cat INTEGER, name TEXT, score REAL, data BLOB, note TEXT)")

	t0 := time.Now()
	ins := prepSQL(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (?1, ?2, ?3, ?4, ?5, ?6)")
	payload := []byte("blob-payload-0123456789")
	execSQL(db, "BEGIN")
	for i := int64(1); i <= 100000; i++ {
		name := "item-" + strconv.FormatInt(i, 10)
		C.sqlite3_bind_int64(ins, 1, C.sqlite3_int64(i))
		C.sqlite3_bind_int64(ins, 2, C.sqlite3_int64(i%17))
		cname := C.CString(name)
		C.bind_text_t(ins, 3, cname, C.int(len(name)))
		C.free(unsafe.Pointer(cname))
		C.sqlite3_bind_double(ins, 4, C.double(float64(i)*0.25))
		C.bind_blob_t(ins, 5, unsafe.Pointer(&payload[0]), C.int(len(payload)))
		if i%3 == 0 {
			C.sqlite3_bind_null(ins, 6)
		} else {
			note := "note-" + strconv.FormatInt(i%100, 10)
			cnote := C.CString(note)
			C.bind_text_t(ins, 6, cnote, C.int(len(note)))
			C.free(unsafe.Pointer(cnote))
		}
		C.sqlite3_step(ins)
		C.sqlite3_reset(ins)
		C.sqlite3_clear_bindings(ins)
	}
	execSQL(db, "COMMIT")
	C.sqlite3_finalize(ins)
	tBulk := time.Since(t0).Milliseconds()

	t0 = time.Now()
	sel := prepSQL(db, "SELECT id, cat, name, score, data, note FROM items WHERE id = ?1")
	var checksum int64
	for i := int64(0); i < 50000; i++ {
		key := ((i * 2654435761) & 0x7fffffff) % 100000 + 1
		C.sqlite3_bind_int64(sel, 1, C.sqlite3_int64(key))
		if C.sqlite3_step(sel) == C.SQLITE_ROW {
			s := colString(sel, 2)
			b := colBlob(sel, 4)
			checksum += int64(C.sqlite3_column_int64(sel, 0)) + int64(C.sqlite3_column_int64(sel, 1)) + int64(len(s)) + int64(C.sqlite3_column_double(sel, 3)) + int64(len(b))
			if C.sqlite3_column_type(sel, 5) != C.SQLITE_NULL {
				checksum += int64(len(colString(sel, 5)))
			}
		}
		C.sqlite3_reset(sel)
		C.sqlite3_clear_bindings(sel)
	}
	C.sqlite3_finalize(sel)
	tLookup := time.Since(t0).Milliseconds()

	t0 = time.Now()
	scan := prepSQL(db, "SELECT id, cat, name, score, data, note FROM items")
	var rows int64
	for C.sqlite3_step(scan) == C.SQLITE_ROW {
		rows++
		s := colString(scan, 2)
		b := colBlob(scan, 4)
		checksum += int64(C.sqlite3_column_int64(scan, 0)) + int64(C.sqlite3_column_int64(scan, 1)) + int64(len(s)) + int64(C.sqlite3_column_double(scan, 3)) + int64(len(b))
		if C.sqlite3_column_type(scan, 5) != C.SQLITE_NULL {
			checksum += int64(len(colString(scan, 5)))
		}
	}
	C.sqlite3_finalize(scan)
	tScan := time.Since(t0).Milliseconds()

	t0 = time.Now()
	upd := prepSQL(db, "UPDATE items SET score = ?1 WHERE id = ?2")
	execSQL(db, "BEGIN")
	for i := int64(1); i <= 20000; i++ {
		C.sqlite3_bind_double(upd, 1, C.double(float64(i)*0.5))
		C.sqlite3_bind_int64(upd, 2, C.sqlite3_int64(i))
		C.sqlite3_step(upd)
		C.sqlite3_reset(upd)
		C.sqlite3_clear_bindings(upd)
	}
	execSQL(db, "COMMIT")
	C.sqlite3_finalize(upd)
	execSQL(db, "BEGIN")
	execSQL(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (200001, 1, 'tmp', 1.0, X'01', NULL)")
	if execSQL(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (1, 1, 'dup', 1.0, X'01', NULL)") != C.SQLITE_OK {
		execSQL(db, "ROLLBACK")
		checksum += 1
	}
	cnt := prepSQL(db, "SELECT COUNT(*) FROM items")
	if C.sqlite3_step(cnt) == C.SQLITE_ROW {
		checksum += int64(C.sqlite3_column_int64(cnt, 0))
	}
	C.sqlite3_finalize(cnt)
	C.sqlite3_close_v2(db)
	tUpd := time.Since(t0).Milliseconds()

	t0 = time.Now()
	var wdb *C.sqlite3
	cwal := C.CString(walPath)
	C.sqlite3_open_v2(cwal, &wdb, C.SQLITE_OPEN_READWRITE|C.SQLITE_OPEN_CREATE|C.SQLITE_OPEN_FULLMUTEX, nil)
	C.free(unsafe.Pointer(cwal))
	C.sqlite3_busy_timeout(wdb, 2000)
	execSQL(wdb, "PRAGMA journal_mode=WAL")
	execSQL(wdb, "PRAGMA synchronous=NORMAL")
	execSQL(wdb, "CREATE TABLE logs (id INTEGER PRIMARY KEY, msg TEXT, val INTEGER)")
	wins := prepSQL(wdb, "INSERT INTO logs (id, msg, val) VALUES (?1, ?2, ?3)")
	execSQL(wdb, "BEGIN")
	for i := int64(1); i <= 10000; i++ {
		msg := "log-entry-" + strconv.FormatInt(i, 10)
		C.sqlite3_bind_int64(wins, 1, C.sqlite3_int64(i))
		cmsg := C.CString(msg)
		C.bind_text_t(wins, 2, cmsg, C.int(len(msg)))
		C.free(unsafe.Pointer(cmsg))
		C.sqlite3_bind_int64(wins, 3, C.sqlite3_int64(i*3))
		C.sqlite3_step(wins)
		C.sqlite3_reset(wins)
		C.sqlite3_clear_bindings(wins)
	}
	execSQL(wdb, "COMMIT")
	C.sqlite3_finalize(wins)
	wscan := prepSQL(wdb, "SELECT id, msg, val FROM logs")
	for C.sqlite3_step(wscan) == C.SQLITE_ROW {
		m := colString(wscan, 1)
		checksum += int64(C.sqlite3_column_int64(wscan, 0)) + int64(len(m)) + int64(C.sqlite3_column_int64(wscan, 2))
	}
	C.sqlite3_finalize(wscan)
	C.sqlite3_close_v2(wdb)
	tWal := time.Since(t0).Milliseconds()

	total := time.Since(tTotal).Milliseconds()
	fmt.Printf("checksum=%d rows=%d bulk_ms=%d lookup_ms=%d scan_ms=%d upd_ms=%d wal_ms=%d total_ms=%d\n",
		checksum, rows, tBulk, tLookup, tScan, tUpd, tWal, total)
	_ = os.Remove(walPath)
}
