use std::ffi::{c_char, c_double, c_int, c_void, CString};
use std::time::Instant;

const SQLITE_OK: c_int = 0;
const SQLITE_ROW: c_int = 100;
const SQLITE_NULL: c_int = 5;
const SQLITE_OPEN_READWRITE: c_int = 0x00000002;
const SQLITE_OPEN_CREATE: c_int = 0x00000004;
const SQLITE_OPEN_FULLMUTEX: c_int = 0x00010000;

extern "C" {
    fn sqlite3_open_v2(filename: *const c_char, ppDb: *mut *mut c_void, flags: c_int, zVfs: *const c_char) -> c_int;
    fn sqlite3_close_v2(db: *mut c_void) -> c_int;
    fn sqlite3_exec(db: *mut c_void, sql: *const c_char, cb: *const c_void, arg: *mut c_void, errmsg: *mut *mut c_char) -> c_int;
    fn sqlite3_prepare_v2(db: *mut c_void, zSql: *const c_char, nByte: c_int, ppStmt: *mut *mut c_void, pzTail: *mut *const c_char) -> c_int;
    fn sqlite3_finalize(stmt: *mut c_void) -> c_int;
    fn sqlite3_reset(stmt: *mut c_void) -> c_int;
    fn sqlite3_clear_bindings(stmt: *mut c_void) -> c_int;
    fn sqlite3_step(stmt: *mut c_void) -> c_int;
    fn sqlite3_bind_null(stmt: *mut c_void, idx: c_int) -> c_int;
    fn sqlite3_bind_int64(stmt: *mut c_void, idx: c_int, val: i64) -> c_int;
    fn sqlite3_bind_double(stmt: *mut c_void, idx: c_int, val: c_double) -> c_int;
    fn sqlite3_bind_text(stmt: *mut c_void, idx: c_int, val: *const c_char, n: c_int, dtor: isize) -> c_int;
    fn sqlite3_bind_blob(stmt: *mut c_void, idx: c_int, val: *const c_void, n: c_int, dtor: isize) -> c_int;
    fn sqlite3_column_type(stmt: *mut c_void, col: c_int) -> c_int;
    fn sqlite3_column_int64(stmt: *mut c_void, col: c_int) -> i64;
    fn sqlite3_column_double(stmt: *mut c_void, col: c_int) -> c_double;
    fn sqlite3_column_text(stmt: *mut c_void, col: c_int) -> *const u8;
    fn sqlite3_column_blob(stmt: *mut c_void, col: c_int) -> *const u8;
    fn sqlite3_column_bytes(stmt: *mut c_void, col: c_int) -> c_int;
    fn sqlite3_busy_timeout(db: *mut c_void, ms: c_int) -> c_int;
}

const SQLITE_TRANSIENT: isize = -1;

unsafe fn col_string(stmt: *mut c_void, col: c_int) -> String {
    let p = sqlite3_column_text(stmt, col);
    let n = sqlite3_column_bytes(stmt, col) as usize;
    if p.is_null() || n == 0 {
        return String::new();
    }
    let slice = std::slice::from_raw_parts(p, n);
    String::from_utf8_lossy(slice).into_owned()
}

unsafe fn col_blob(stmt: *mut c_void, col: c_int) -> Vec<u8> {
    let p = sqlite3_column_blob(stmt, col);
    let n = sqlite3_column_bytes(stmt, col) as usize;
    if p.is_null() || n == 0 {
        return Vec::new();
    }
    std::slice::from_raw_parts(p, n).to_vec()
}

fn main() {
    let wal_path = std::env::args().nth(1).unwrap_or_else(|| "/tmp/bench_sqlite_rs.db".to_string());
    let _ = std::fs::remove_file(&wal_path);
    let t_total = Instant::now();

    unsafe {
        let mut db: *mut c_void = std::ptr::null_mut();
        let mem = CString::new(":memory:").unwrap();
        assert_eq!(sqlite3_open_v2(mem.as_ptr(), &mut db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, std::ptr::null()), SQLITE_OK);
        let ddl = CString::new("CREATE TABLE items (id INTEGER PRIMARY KEY, cat INTEGER, name TEXT, score REAL, data BLOB, note TEXT)").unwrap();
        sqlite3_exec(db, ddl.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());

        let t0 = Instant::now();
        let mut ins: *mut c_void = std::ptr::null_mut();
        let q_ins = CString::new("INSERT INTO items (id, cat, name, score, data, note) VALUES (?1, ?2, ?3, ?4, ?5, ?6)").unwrap();
        sqlite3_prepare_v2(db, q_ins.as_ptr(), -1, &mut ins, std::ptr::null_mut());
        let payload = b"blob-payload-0123456789";
        let q_begin = CString::new("BEGIN").unwrap();
        let q_commit = CString::new("COMMIT").unwrap();
        let q_rollback = CString::new("ROLLBACK").unwrap();
        sqlite3_exec(db, q_begin.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        for i in 1i64..=100_000 {
            let name = format!("item-{}", i);
            sqlite3_bind_int64(ins, 1, i);
            sqlite3_bind_int64(ins, 2, i % 17);
            sqlite3_bind_text(ins, 3, name.as_ptr() as *const c_char, name.len() as c_int, SQLITE_TRANSIENT);
            sqlite3_bind_double(ins, 4, (i as f64) * 0.25);
            sqlite3_bind_blob(ins, 5, payload.as_ptr() as *const c_void, payload.len() as c_int, SQLITE_TRANSIENT);
            if i % 3 == 0 {
                sqlite3_bind_null(ins, 6);
            } else {
                let note = format!("note-{}", i % 100);
                sqlite3_bind_text(ins, 6, note.as_ptr() as *const c_char, note.len() as c_int, SQLITE_TRANSIENT);
            }
            sqlite3_step(ins);
            sqlite3_reset(ins);
            sqlite3_clear_bindings(ins);
        }
        sqlite3_exec(db, q_commit.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        sqlite3_finalize(ins);
        let t_bulk = t0.elapsed().as_millis();

        let t0 = Instant::now();
        let mut sel: *mut c_void = std::ptr::null_mut();
        let q_sel = CString::new("SELECT id, cat, name, score, data, note FROM items WHERE id = ?1").unwrap();
        sqlite3_prepare_v2(db, q_sel.as_ptr(), -1, &mut sel, std::ptr::null_mut());
        let mut checksum: i64 = 0;
        for i in 0i64..50_000 {
            let key = ((i.wrapping_mul(2654435761)) & 0x7fffffff) % 100_000 + 1;
            sqlite3_bind_int64(sel, 1, key);
            if sqlite3_step(sel) == SQLITE_ROW {
                let s = col_string(sel, 2);
                let b = col_blob(sel, 4);
                checksum = checksum
                    .wrapping_add(sqlite3_column_int64(sel, 0))
                    .wrapping_add(sqlite3_column_int64(sel, 1))
                    .wrapping_add(s.len() as i64)
                    .wrapping_add(sqlite3_column_double(sel, 3) as i64)
                    .wrapping_add(b.len() as i64);
                if sqlite3_column_type(sel, 5) != SQLITE_NULL {
                    let n = col_string(sel, 5);
                    checksum = checksum.wrapping_add(n.len() as i64);
                }
            }
            sqlite3_reset(sel);
            sqlite3_clear_bindings(sel);
        }
        sqlite3_finalize(sel);
        let t_lookup = t0.elapsed().as_millis();

        let t0 = Instant::now();
        let mut scan: *mut c_void = std::ptr::null_mut();
        let q_scan = CString::new("SELECT id, cat, name, score, data, note FROM items").unwrap();
        sqlite3_prepare_v2(db, q_scan.as_ptr(), -1, &mut scan, std::ptr::null_mut());
        let mut rows: i64 = 0;
        while sqlite3_step(scan) == SQLITE_ROW {
            rows += 1;
            let s = col_string(scan, 2);
            let b = col_blob(scan, 4);
            checksum = checksum
                .wrapping_add(sqlite3_column_int64(scan, 0))
                .wrapping_add(sqlite3_column_int64(scan, 1))
                .wrapping_add(s.len() as i64)
                .wrapping_add(sqlite3_column_double(scan, 3) as i64)
                .wrapping_add(b.len() as i64);
            if sqlite3_column_type(scan, 5) != SQLITE_NULL {
                let n = col_string(scan, 5);
                checksum = checksum.wrapping_add(n.len() as i64);
            }
        }
        sqlite3_finalize(scan);
        let t_scan = t0.elapsed().as_millis();

        let t0 = Instant::now();
        let mut upd: *mut c_void = std::ptr::null_mut();
        let q_upd = CString::new("UPDATE items SET score = ?1 WHERE id = ?2").unwrap();
        sqlite3_prepare_v2(db, q_upd.as_ptr(), -1, &mut upd, std::ptr::null_mut());
        sqlite3_exec(db, q_begin.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        for i in 1i64..=20_000 {
            sqlite3_bind_double(upd, 1, (i as f64) * 0.5);
            sqlite3_bind_int64(upd, 2, i);
            sqlite3_step(upd);
            sqlite3_reset(upd);
            sqlite3_clear_bindings(upd);
        }
        sqlite3_exec(db, q_commit.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        sqlite3_finalize(upd);
        sqlite3_exec(db, q_begin.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        let q_rb1 = CString::new("INSERT INTO items (id, cat, name, score, data, note) VALUES (200001, 1, 'tmp', 1.0, X'01', NULL)").unwrap();
        let q_rb2 = CString::new("INSERT INTO items (id, cat, name, score, data, note) VALUES (1, 1, 'dup', 1.0, X'01', NULL)").unwrap();
        sqlite3_exec(db, q_rb1.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        if sqlite3_exec(db, q_rb2.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut()) != SQLITE_OK {
            sqlite3_exec(db, q_rollback.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
            checksum = checksum.wrapping_add(1);
        }
        let mut cnt: *mut c_void = std::ptr::null_mut();
        let q_cnt = CString::new("SELECT COUNT(*) FROM items").unwrap();
        sqlite3_prepare_v2(db, q_cnt.as_ptr(), -1, &mut cnt, std::ptr::null_mut());
        if sqlite3_step(cnt) == SQLITE_ROW {
            checksum = checksum.wrapping_add(sqlite3_column_int64(cnt, 0));
        }
        sqlite3_finalize(cnt);
        sqlite3_close_v2(db);
        let t_upd = t0.elapsed().as_millis();

        let t0 = Instant::now();
        let mut wdb: *mut c_void = std::ptr::null_mut();
        let cwal = CString::new(wal_path.as_str()).unwrap();
        sqlite3_open_v2(cwal.as_ptr(), &mut wdb, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, std::ptr::null());
        sqlite3_busy_timeout(wdb, 2000);
        let q_wal = CString::new("PRAGMA journal_mode=WAL").unwrap();
        let q_sync = CString::new("PRAGMA synchronous=NORMAL").unwrap();
        let q_logs = CString::new("CREATE TABLE logs (id INTEGER PRIMARY KEY, msg TEXT, val INTEGER)").unwrap();
        sqlite3_exec(wdb, q_wal.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        sqlite3_exec(wdb, q_sync.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        sqlite3_exec(wdb, q_logs.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        let mut wins: *mut c_void = std::ptr::null_mut();
        let q_wins = CString::new("INSERT INTO logs (id, msg, val) VALUES (?1, ?2, ?3)").unwrap();
        sqlite3_prepare_v2(wdb, q_wins.as_ptr(), -1, &mut wins, std::ptr::null_mut());
        sqlite3_exec(wdb, q_begin.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        for i in 1i64..=10_000 {
            let msg = format!("log-entry-{}", i);
            sqlite3_bind_int64(wins, 1, i);
            sqlite3_bind_text(wins, 2, msg.as_ptr() as *const c_char, msg.len() as c_int, SQLITE_TRANSIENT);
            sqlite3_bind_int64(wins, 3, i * 3);
            sqlite3_step(wins);
            sqlite3_reset(wins);
            sqlite3_clear_bindings(wins);
        }
        sqlite3_exec(wdb, q_commit.as_ptr(), std::ptr::null(), std::ptr::null_mut(), std::ptr::null_mut());
        sqlite3_finalize(wins);
        let mut wscan: *mut c_void = std::ptr::null_mut();
        let q_wscan = CString::new("SELECT id, msg, val FROM logs").unwrap();
        sqlite3_prepare_v2(wdb, q_wscan.as_ptr(), -1, &mut wscan, std::ptr::null_mut());
        while sqlite3_step(wscan) == SQLITE_ROW {
            let m = col_string(wscan, 1);
            checksum = checksum
                .wrapping_add(sqlite3_column_int64(wscan, 0))
                .wrapping_add(m.len() as i64)
                .wrapping_add(sqlite3_column_int64(wscan, 2));
        }
        sqlite3_finalize(wscan);
        sqlite3_close_v2(wdb);
        let t_wal = t0.elapsed().as_millis();

        let total = t_total.elapsed().as_millis();
        println!("checksum={} rows={} bulk_ms={} lookup_ms={} scan_ms={} upd_ms={} wal_ms={} total_ms={}",
            checksum, rows, t_bulk, t_lookup, t_scan, t_upd, t_wal, total);
    }
    let _ = std::fs::remove_file(&wal_path);
}
