#!/bin/sh
set -e
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
dir="$root/bench/tls"
out="${TLS_BENCH_OUT:-/tmp/avant-bench-tls}"
mkdir -p "$out"
avant="${AVANT_COMPILER:-$root/bin/avant-c-release}"

if [ ! -f "$out/cert.pem" ] || [ ! -f "$out/key.pem" ]; then
  openssl req -x509 -newkey rsa:2048 -keyout "$out/key.pem" -out "$out/cert.pem" \
    -days 1 -nodes -subj "/CN=127.0.0.1" -addext "subjectAltName=IP:127.0.0.1,DNS:localhost" 2>/dev/null
fi

echo "Building bench/tls (Avant, C, Rust, Go, Crystal against OpenSSL 3.5 / Go crypto/tls)..."
"$avant" compile "$dir/main.av" "$out/tls_avant" --release --cpu=v3
clang -O3 -march=x86-64-v3 "$dir/main.c" -lssl -lcrypto -pthread -o "$out/tls_c"
rustc -C opt-level=3 -C target-cpu=x86-64-v3 "$dir/main.rs" -l ssl -l crypto -o "$out/tls_rs"
go build -o "$out/tls_go" "$dir/main.go"
crystal build --release --no-debug --mcpu=x86-64-v3 "$dir/main.cr" -o "$out/tls_cr"

echo ""
for lang in avant c rs go cr; do
  echo "=== $lang ==="
  /usr/bin/time -f "rss_kb=%M wall_s=%e" "$out/tls_$lang" "$out/cert.pem" "$out/key.pem"
done
