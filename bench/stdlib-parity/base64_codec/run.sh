#!/bin/sh
set -eu
dir="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$dir/../../.." && pwd)"
compiler="${AVANT_COMPILER:-$root/bin/avant-c-llvm}"
out="${TMPDIR:-/tmp}/avant-base64-bench"
mkdir -p "$out"

echo "=== baseline (portable x86-64, runtime AVX2 dispatch) ==="
"$compiler" compile "$dir/bench_avant.av" "$out/bench-base" --release --cpu=baseline
"$out/bench-base"

echo "=== --cpu=v3 ==="
"$compiler" compile "$dir/bench_avant.av" "$out/bench-v3" --release --cpu=v3
"$out/bench-v3"

rm -rf "$out"
