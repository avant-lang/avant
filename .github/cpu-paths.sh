#!/bin/sh
# The CPU paths a CI job tests: which x86-64 level `avant test` compiles the
# test programs at on this runner, and which code each vendored library with
# a CPU dispatch runs here. Hosted runners differ (some have AVX-512, some
# not), so a job's log says which code its suite tested.
#
#   sh .github/cpu-paths.sh COMPILER
#
# The level is the machine's highest x86-64 level (`avant test` compiles at
# it, as the compiler's runtime/avant_llvm.c reads it: GCC's
# __builtin_cpu_supports, the same here). std.base64's codec is the one the
# runtime reports it uses (a program compiled by COMPILER asks it), and so
# are std.digest's paths (the CRC-32 fold, which needs PCLMULQDQ and
# SSE4.1; SHA-256's SHA extensions, which need SSE4.1 and SSSE3 too);
# PCRE2's JIT always emits SSE2 and CMOV, and its SIMD forms take AVX or AVX2
# where the CPU has them. Prints the lines and appends them to
# $GITHUB_STEP_SUMMARY when set.
set -eu
[ "$#" -eq 1 ] || { echo "usage: sh .github/cpu-paths.sh COMPILER" >&2; exit 2; }
compiler=$(realpath -m "$1")
w=$(mktemp -d "${TMPDIR:-/tmp}/cpu-paths-XXXXXX")
trap 'rm -rf "$w"' EXIT
cat > "$w/level.c" << 'EOF'
#include <stdio.h>
int main(void) {
  __builtin_cpu_init();
  puts(__builtin_cpu_supports("x86-64-v4") ? "v4" : __builtin_cpu_supports("x86-64-v3") ? "v3"
       : __builtin_cpu_supports("x86-64-v2") ? "v2" : "baseline");
  return 0;
}
EOF
cc -O1 -o "$w/level" "$w/level.c"
cat > "$w/b64.av" << 'EOF'
import std.base64
import std.digest

lib b64paths {
  fun avant_base64_codec: Int
}

lib digestpaths {
  fun avant_digest_paths: Int
}

fn main {
  names = ["plain", "ssse3", "sse41", "sse42", "avx", "avx2"]
  puts(names[b64paths.avant_base64_codec()])
  p = digestpaths.avant_digest_paths()
  crc = "table"
  if p & 2 != 0 {
    crc = "PCLMULQDQ fold"
  }
  sha = "portable"
  if p & 4 != 0 {
    sha = "SHA extensions"
  }
  puts("CRC-32 ${crc}, SHA-256 ${sha}")
}
EOF
(cd "$w" && env -u AVANT_COVERAGE "$compiler" compile b64.av b64 < /dev/null > b64.log 2>&1) || { cat "$w/b64.log" >&2; exit 1; }
flags=" $(sed -n 's/^flags[[:space:]]*: *//p' /proc/cpuinfo | head -n 1) "
has() { case "$flags" in *" $1 "*) return 0 ;; esac; return 1; }
simd=SSE2; has avx && simd="SSE2, AVX"; has avx2 && simd="SSE2, AVX, AVX2"
avx512=no; has avx512f && avx512="yes ($(for f in avx512f avx512bw avx512vl avx512vbmi; do has $f && printf '%s ' $f; done | sed 's/ $//'))"
{
  echo "cpu: $(sed -n 's/^model name[[:space:]]*: *//p' /proc/cpuinfo | head -n 1), AVX-512: $avx512"
  echo "avant test compiles the test programs at --cpu=$("$w/level") (this runner's highest x86-64 level)"
  echo "std.base64 codec: $("$w/b64" | sed -n 1p)"
  echo "std.digest: $("$w/b64" | sed -n 2p)"
  echo "PCRE2 JIT: $simd"
} | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"
