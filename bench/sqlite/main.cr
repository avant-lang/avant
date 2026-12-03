lib LibSQLite
  fun sqlite3_open_v2(filename : LibC::Char*, pp_db : Void**, flags : LibC::Int, z_vfs : LibC::Char*) : LibC::Int
  fun sqlite3_close_v2(db : Void*) : LibC::Int
  fun sqlite3_exec(db : Void*, sql : LibC::Char*, cb : Void*, arg : Void*, errmsg : LibC::Char**) : LibC::Int
  fun sqlite3_prepare_v2(db : Void*, z_sql : LibC::Char*, n_byte : LibC::Int, pp_stmt : Void**, pz_tail : LibC::Char**) : LibC::Int
  fun sqlite3_finalize(stmt : Void*) : LibC::Int
  fun sqlite3_reset(stmt : Void*) : LibC::Int
  fun sqlite3_clear_bindings(stmt : Void*) : LibC::Int
  fun sqlite3_step(stmt : Void*) : LibC::Int
  fun sqlite3_bind_null(stmt : Void*, idx : LibC::Int) : LibC::Int
  fun sqlite3_bind_int64(stmt : Void*, idx : LibC::Int, val : Int64) : LibC::Int
  fun sqlite3_bind_double(stmt : Void*, idx : LibC::Int, val : Float64) : LibC::Int
  fun sqlite3_bind_text(stmt : Void*, idx : LibC::Int, val : LibC::Char*, n : LibC::Int, dtor : Pointer(Void)) : LibC::Int
  fun sqlite3_bind_blob(stmt : Void*, idx : LibC::Int, val : Void*, n : LibC::Int, dtor : Pointer(Void)) : LibC::Int
  fun sqlite3_column_type(stmt : Void*, col : LibC::Int) : LibC::Int
  fun sqlite3_column_int64(stmt : Void*, col : LibC::Int) : Int64
  fun sqlite3_column_double(stmt : Void*, col : LibC::Int) : Float64
  fun sqlite3_column_text(stmt : Void*, col : LibC::Int) : UInt8*
  fun sqlite3_column_blob(stmt : Void*, col : LibC::Int) : UInt8*
  fun sqlite3_column_bytes(stmt : Void*, col : LibC::Int) : LibC::Int
  fun sqlite3_busy_timeout(db : Void*, ms : LibC::Int) : LibC::Int
end

SQLITE_OK = 0
SQLITE_ROW = 100
SQLITE_NULL = 5
SQLITE_OPEN_FLAGS = 0x00000002 | 0x00000004 | 0x00010000
SQLITE_TRANSIENT = Pointer(Void).new(UInt64::MAX)

def col_str(st, col) : String
  p = LibSQLite.sqlite3_column_text(st, col)
  n = LibSQLite.sqlite3_column_bytes(st, col)
  return "" if p.null? || n <= 0
  String.new(p, n)
end

def col_blob(st, col) : Bytes
  p = LibSQLite.sqlite3_column_blob(st, col)
  n = LibSQLite.sqlite3_column_bytes(st, col)
  return Bytes.empty if p.null? || n <= 0
  Bytes.new(n) { |i| p[i] }
end

wal_path = ARGV[0]? || "/tmp/bench_sqlite_cr.db"
File.delete?(wal_path)
t_total = Time.instant

db = Pointer(Void).null
LibSQLite.sqlite3_open_v2(":memory:", pointerof(db), SQLITE_OPEN_FLAGS, nil)
LibSQLite.sqlite3_exec(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, cat INTEGER, name TEXT, score REAL, data BLOB, note TEXT)", nil, nil, nil)

t0 = Time.instant
ins = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (?1, ?2, ?3, ?4, ?5, ?6)", -1, pointerof(ins), nil)
payload = "blob-payload-0123456789".to_slice
LibSQLite.sqlite3_exec(db, "BEGIN", nil, nil, nil)
(1_i64..100_000_i64).each do |i|
  name = "item-#{i}"
  LibSQLite.sqlite3_bind_int64(ins, 1, i)
  LibSQLite.sqlite3_bind_int64(ins, 2, i % 17)
  LibSQLite.sqlite3_bind_text(ins, 3, name.to_unsafe, name.bytesize, SQLITE_TRANSIENT)
  LibSQLite.sqlite3_bind_double(ins, 4, i.to_f64 * 0.25)
  LibSQLite.sqlite3_bind_blob(ins, 5, payload.to_unsafe.as(Void*), payload.size, SQLITE_TRANSIENT)
  if i % 3 == 0
    LibSQLite.sqlite3_bind_null(ins, 6)
  else
    note = "note-#{i % 100}"
    LibSQLite.sqlite3_bind_text(ins, 6, note.to_unsafe, note.bytesize, SQLITE_TRANSIENT)
  end
  LibSQLite.sqlite3_step(ins)
  LibSQLite.sqlite3_reset(ins)
  LibSQLite.sqlite3_clear_bindings(ins)
end
LibSQLite.sqlite3_exec(db, "COMMIT", nil, nil, nil)
LibSQLite.sqlite3_finalize(ins)
t_bulk = (Time.instant - t0).total_milliseconds.to_i64

t0 = Time.instant
sel = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(db, "SELECT id, cat, name, score, data, note FROM items WHERE id = ?1", -1, pointerof(sel), nil)
checksum = 0_i64
50_000_i64.times do |i|
  key = ((i &* 2654435761_i64) & 0x7fffffff_i64) % 100_000_i64 + 1_i64
  LibSQLite.sqlite3_bind_int64(sel, 1, key)
  if LibSQLite.sqlite3_step(sel) == SQLITE_ROW
    s = col_str(sel, 2)
    b = col_blob(sel, 4)
    checksum = checksum &+ LibSQLite.sqlite3_column_int64(sel, 0) &+ LibSQLite.sqlite3_column_int64(sel, 1) &+ s.bytesize.to_i64 &+ LibSQLite.sqlite3_column_double(sel, 3).to_i64 &+ b.size.to_i64
    if LibSQLite.sqlite3_column_type(sel, 5) != SQLITE_NULL
      checksum = checksum &+ col_str(sel, 5).bytesize.to_i64
    end
  end
  LibSQLite.sqlite3_reset(sel)
  LibSQLite.sqlite3_clear_bindings(sel)
end
LibSQLite.sqlite3_finalize(sel)
t_lookup = (Time.instant - t0).total_milliseconds.to_i64

t0 = Time.instant
scan = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(db, "SELECT id, cat, name, score, data, note FROM items", -1, pointerof(scan), nil)
rows = 0_i64
while LibSQLite.sqlite3_step(scan) == SQLITE_ROW
  rows += 1
  s = col_str(scan, 2)
  b = col_blob(scan, 4)
  checksum = checksum &+ LibSQLite.sqlite3_column_int64(scan, 0) &+ LibSQLite.sqlite3_column_int64(scan, 1) &+ s.bytesize.to_i64 &+ LibSQLite.sqlite3_column_double(scan, 3).to_i64 &+ b.size.to_i64
  if LibSQLite.sqlite3_column_type(scan, 5) != SQLITE_NULL
    checksum = checksum &+ col_str(scan, 5).bytesize.to_i64
  end
end
LibSQLite.sqlite3_finalize(scan)
t_scan = (Time.instant - t0).total_milliseconds.to_i64

t0 = Time.instant
upd = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(db, "UPDATE items SET score = ?1 WHERE id = ?2", -1, pointerof(upd), nil)
LibSQLite.sqlite3_exec(db, "BEGIN", nil, nil, nil)
(1_i64..20_000_i64).each do |i|
  LibSQLite.sqlite3_bind_double(upd, 1, i.to_f64 * 0.5)
  LibSQLite.sqlite3_bind_int64(upd, 2, i)
  LibSQLite.sqlite3_step(upd)
  LibSQLite.sqlite3_reset(upd)
  LibSQLite.sqlite3_clear_bindings(upd)
end
LibSQLite.sqlite3_exec(db, "COMMIT", nil, nil, nil)
LibSQLite.sqlite3_finalize(upd)
LibSQLite.sqlite3_exec(db, "BEGIN", nil, nil, nil)
LibSQLite.sqlite3_exec(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (200001, 1, 'tmp', 1.0, X'01', NULL)", nil, nil, nil)
if LibSQLite.sqlite3_exec(db, "INSERT INTO items (id, cat, name, score, data, note) VALUES (1, 1, 'dup', 1.0, X'01', NULL)", nil, nil, nil) != SQLITE_OK
  LibSQLite.sqlite3_exec(db, "ROLLBACK", nil, nil, nil)
  checksum = checksum &+ 1_i64
end
cnt = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM items", -1, pointerof(cnt), nil)
if LibSQLite.sqlite3_step(cnt) == SQLITE_ROW
  checksum = checksum &+ LibSQLite.sqlite3_column_int64(cnt, 0)
end
LibSQLite.sqlite3_finalize(cnt)
LibSQLite.sqlite3_close_v2(db)
t_upd = (Time.instant - t0).total_milliseconds.to_i64

t0 = Time.instant
wdb = Pointer(Void).null
LibSQLite.sqlite3_open_v2(wal_path, pointerof(wdb), SQLITE_OPEN_FLAGS, nil)
LibSQLite.sqlite3_busy_timeout(wdb, 2000)
LibSQLite.sqlite3_exec(wdb, "PRAGMA journal_mode=WAL", nil, nil, nil)
LibSQLite.sqlite3_exec(wdb, "PRAGMA synchronous=NORMAL", nil, nil, nil)
LibSQLite.sqlite3_exec(wdb, "CREATE TABLE logs (id INTEGER PRIMARY KEY, msg TEXT, val INTEGER)", nil, nil, nil)
wins = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(wdb, "INSERT INTO logs (id, msg, val) VALUES (?1, ?2, ?3)", -1, pointerof(wins), nil)
LibSQLite.sqlite3_exec(wdb, "BEGIN", nil, nil, nil)
(1_i64..10_000_i64).each do |i|
  msg = "log-entry-#{i}"
  LibSQLite.sqlite3_bind_int64(wins, 1, i)
  LibSQLite.sqlite3_bind_text(wins, 2, msg.to_unsafe, msg.bytesize, SQLITE_TRANSIENT)
  LibSQLite.sqlite3_bind_int64(wins, 3, i * 3)
  LibSQLite.sqlite3_step(wins)
  LibSQLite.sqlite3_reset(wins)
  LibSQLite.sqlite3_clear_bindings(wins)
end
LibSQLite.sqlite3_exec(wdb, "COMMIT", nil, nil, nil)
LibSQLite.sqlite3_finalize(wins)
wscan = Pointer(Void).null
LibSQLite.sqlite3_prepare_v2(wdb, "SELECT id, msg, val FROM logs", -1, pointerof(wscan), nil)
while LibSQLite.sqlite3_step(wscan) == SQLITE_ROW
  m = col_str(wscan, 1)
  checksum = checksum &+ LibSQLite.sqlite3_column_int64(wscan, 0) &+ m.bytesize.to_i64 &+ LibSQLite.sqlite3_column_int64(wscan, 2)
end
LibSQLite.sqlite3_finalize(wscan)
LibSQLite.sqlite3_close_v2(wdb)
t_wal = (Time.instant - t0).total_milliseconds.to_i64

total = (Time.instant - t_total).total_milliseconds.to_i64
puts "checksum=#{checksum} rows=#{rows} bulk_ms=#{t_bulk} lookup_ms=#{t_lookup} scan_ms=#{t_scan} upd_ms=#{t_upd} wal_ms=#{t_wal} total_ms=#{total}"
File.delete?(wal_path)
