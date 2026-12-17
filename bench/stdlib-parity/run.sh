#!/bin/sh
# Stdlib Parity benchmark harness: compares pure-Avant standard library
# candidates directly against their vendored C baselines on identical
# deterministic corpora, verifying checksums on every run.
#
# Usage: sh bench/stdlib-parity/run.sh [AVANT_BIN] [TASK]
set -eu

root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
avant=${1:-"$root/bin/avant-b"}
task=${2:-all}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

run_http_parse() {
  echo "=== Stdlib Parity: http_parse (std.http_parse vs picohttpparser) ==="
  cc -O3 -o "$tmp/pico_base" \
    "$root/bench/stdlib-parity/http_parse/baseline_pico.c" \
    "$root/runtime/third_party/picohttpparser/picohttpparser.c"
  cc -O3 -march=x86-64-v3 -o "$tmp/pico_v3" \
    "$root/bench/stdlib-parity/http_parse/baseline_pico.c" \
    "$root/runtime/third_party/picohttpparser/picohttpparser.c"
  "$avant" compile "$root/bench/stdlib-parity/http_parse/bench_avant.av" "$tmp/avant_base" --release --cpu=baseline
  "$avant" compile "$root/bench/stdlib-parity/http_parse/bench_avant.av" "$tmp/avant_v3" --release --cpu=v3

  echo "--- Baseline x86-64 (SSE2): C picohttpparser ---"
  "$tmp/pico_base"
  echo "--- Baseline x86-64 (SSE2): Pure Avant (std.http_parse + std.simd) ---"
  "$tmp/avant_base"
  echo "--- x86-64-v3 (AVX2): C picohttpparser ---"
  "$tmp/pico_v3"
  echo "--- x86-64-v3 (AVX2): Pure Avant (std.http_parse + std.simd) ---"
  "$tmp/avant_v3"
}

run_lz4_codec() {
  echo "=== Stdlib Parity: lz4_codec (pure Avant lz4 vs vendored lz4 v1.11.1) ==="
  cc -O3 -o "$tmp/lz4_base" \
    "$root/bench/stdlib-parity/lz4_codec/baseline_lz4.c" \
    "$root/runtime/third_party/lz4/lz4.c" \
    "$root/runtime/third_party/lz4/lz4hc.c" \
    "$root/runtime/third_party/lz4/lz4frame.c" \
    "$root/runtime/third_party/lz4/xxhash.c"
  "$avant" compile "$root/bench/stdlib-parity/lz4_codec/bench_avant.av" "$tmp/avant_lz4_base" --release --cpu=baseline
  "$avant" compile "$root/bench/stdlib-parity/lz4_codec/bench_avant.av" "$tmp/avant_lz4_v3" --release --cpu=v3
  echo "--- Baseline x86-64: C lz4 v1.11.1 ---"
  "$tmp/lz4_base"
  echo "--- Baseline x86-64: Pure Avant lz4 ---"
  "$tmp/avant_lz4_base"
  echo "--- x86-64-v3: Pure Avant lz4 ---"
  "$tmp/avant_lz4_v3"
}

run_digest_hash() {
  echo "=== Stdlib Parity: digest_hash (pure Avant CRC-32/SHA-256 vs vendored C) ==="
  "$avant" compile "$root/bench/stdlib-parity/digest_hash/bench_avant.av" "$tmp/avant_dig_base" --release --cpu=baseline
  "$avant" compile "$root/bench/stdlib-parity/digest_hash/bench_avant.av" "$tmp/avant_dig_v3" --release --cpu=v3
  echo "--- Baseline x86-64 (runtime CPUID dispatch) ---"
  "$tmp/avant_dig_base"
  echo "--- x86-64-v3 ---"
  "$tmp/avant_dig_v3"
}

case "$task" in
  all) run_http_parse; run_lz4_codec; run_digest_hash ;;
  http_parse) run_http_parse ;;
  lz4_codec) run_lz4_codec ;;
  digest_hash) run_digest_hash ;;
  *) echo "unknown task: $task" >&2; exit 2 ;;
esac
