#!/bin/sh
set -e
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
dir="$root/bench/sqlite"
out="${SQLITE_BENCH_OUT:-/tmp/avant-bench-sqlite}"
mkdir -p "$out"
avant="${AVANT_COMPILER:-$root/bin/avant-c-release}"
sq_obj="$root/runtime/build/sqlite_cache/sqlite3_amalg.o"
sq_inc="$root/runtime/third_party/sqlite"

ar rcs "$out/libsqlite3.a" "$sq_obj"
echo "Building bench/sqlite (Avant, C, Rust, Go, Crystal against vendored SQLite 3.54.1)..."
"$avant" compile "$dir/main.av" "$out/sqlite_avant" --release --cpu=v3
clang -O3 -march=x86-64-v3 -I"$sq_inc" "$dir/main.c" "$sq_obj" -pthread -lm -o "$out/sqlite_c"
rustc -C opt-level=3 -C target-cpu=x86-64-v3 "$dir/main.rs" -C link-arg="$sq_obj" -C link-arg=-pthread -C link-arg=-lm -o "$out/sqlite_rs"
CGO_ENABLED=1 CGO_CFLAGS="-O3 -I$sq_inc" CGO_LDFLAGS="-L$out -lsqlite3 -pthread -lm" go build -o "$out/sqlite_go" "$dir/main.go"
crystal build --release --no-debug --mcpu=x86-64-v3 --link-flags="$sq_obj -pthread -lm" "$dir/main.cr" -o "$out/sqlite_cr"

echo ""
for lang in avant c rs go cr; do
  echo "=== $lang ==="
  /usr/bin/time -f "rss_kb=%M wall_s=%e" "$out/sqlite_$lang" "$out/wal_$lang.db"
done
