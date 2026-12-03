#!/bin/sh
# http-seam.sh — the HTTP and WebSocket parsing of runtime/avant_http.c on
# buffers, with no socket: the parser's cases, its differential against a
# second parser, and its fuzz targets (tests/fuzz/http/).
#
#   sh tools/http-seam.sh check OUT          build into OUT, then run the
#                                            cases and replay the corpora:
#                                            the suite's form (a few seconds)
#   sh tools/http-seam.sh diff OUT N [SEED]  build, then the differential
#                                            on N generated requests
#   sh tools/http-seam.sh fuzz OUT TARGET SECONDS [CORPUS]
#                                            build the libFuzzer form of
#                                            TARGET (request, stream, ws,
#                                            response) and run it for
#                                            SECONDS on one CPU, its corpus
#                                            in CORPUS (default
#                                            OUT/corpus-TARGET, seeded from
#                                            the checked-in one)
#   sh tools/http-seam.sh build OUT          the build alone
#
# OUT is a scratch directory (created; outside the checkout or in a place
# of it that holds no tracked file). The build compiles tests/fuzz/http/seam.c, which
# includes runtime/avant_http.c itself, so the cases and the targets call
# the server's and the clients' own parsing functions; it links them
# with the runtime's other objects (runtime/build/, built first by
# runtime/build.sh, which this tool does not run) in place of
# avant_http.o. The seam and the drivers are compiled with AddressSanitizer
# and UndefinedBehaviorSanitizer (the runtime's other objects are not
# instrumented), so a read out of bounds or an overflow in the parsing is
# a failure of every mode. llhttp (tests/third_party/llhttp, a second
# HTTP/1 parser sharing no code with picohttpparser) is compiled here
# only: it is never linked into the runtime and never packaged.
#
# The differential (diff) reads each request with both parsers: whether it
# is refused, where it ends, its body's length and whether the connection
# stays open. tests/fuzz/http/requests.txt holds the hand-written cases
# with Avant's verdict and, for each disagreement, its reading (Avant
# wrong, llhttp lenient, or a choice of Avant's); check fails when either
# changes. The generated form reduces each disagreement to the fewest
# parts that keep it and counts the reduced shapes (a table on stdout).
#
# The compiler is the runtime's (sh runtime/build.sh --cc). Status 0 when
# every case and property holds, 1 when one fails, 2 on usage.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
usage() {
  sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//' >&2
  exit 2
}
[ $# -ge 2 ] || usage
mode=$1
out=$2
shift 2
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
# OUT may lie inside the checkout (a run's results folder, a suite pass's
# temporary directory under it) as long as it holds no tracked file, so the
# build can never overwrite a source; where that cannot be told (no git
# metadata of its own, as in an unpacked archive), only a place outside the
# checkout is accepted.
case "$out" in
  "$root"|"$root"/*)
    top=$(git -C "$root" rev-parse --show-toplevel 2> /dev/null) || top=
    if [ -z "$top" ] || [ "$(CDPATH= cd -- "$top" && pwd -P)" != "$(CDPATH= cd -- "$root" && pwd -P)" ] \
      || ! tracked=$(git -C "$root" ls-files -- "$out" 2> /dev/null) || [ -n "$tracked" ] || [ "$out" = "$root" ]; then
      echo "http-seam.sh: OUT must be outside the checkout, or inside it holding no tracked file ($out)" >&2
      exit 2
    fi ;;
esac
src=$root/tests/fuzz/http
ll=$root/tests/third_party/llhttp
rt=$root/runtime
cc=$(sh "$rt/build.sh" --cc)
san="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
# A compiler without the sanitizers' runtimes (a gcc without libasan) builds
# the same drivers uninstrumented, and says so.
printf 'int main(void) { return 0; }\n' > "$out/probe.c"
if ! "$cc" $san -o "$out/probe" "$out/probe.c" > "$out/probe.log" 2>&1; then
  echo "http-seam.sh: $cc cannot link with $san: the drivers are built without sanitizers" >&2
  san=
fi
inc="-I$rt -I$rt/third_party/yyjson -I$rt/third_party/uSockets/src -I$rt/third_party/picohttpparser -DLIBUS_NO_SSL"
cflags="-O1 -g -std=c11 -pthread -fno-omit-frame-pointer"

for o in avant_rt.o avant_tls.o; do
  [ -f "$rt/build/$o" ] || { echo "http-seam.sh: runtime/build/$o is missing: run sh runtime/build.sh first" >&2; exit 1; }
done

# The runtime's objects but avant_http.o (the seam's copy replaces it) and
# the compiler's LLVM object, as one archive: a driver takes only the
# members it needs.
build_common() {
  rm -f "$out/rt.a"
  ar rcs "$out/rt.a" $(ls "$rt"/build/*.o | grep -v -e '/avant_http\.o$' -e '/avant_llvm\.o$')
  "$cc" $cflags $san $inc -c -o "$out/seam.o" "$src/seam.c"
  "$cc" $cflags $san $inc -c -o "$out/pico.o" "$rt/third_party/picohttpparser/picohttpparser.c"
}

build_diff() {
  for f in api http llhttp; do
    "$cc" $cflags $san -I"$ll/include" -c -o "$out/llhttp_$f.o" "$ll/src/$f.c"
  done
  "$cc" $cflags $san -I"$ll/include" -I"$src" -c -o "$out/diff.o" "$src/diff.c"
  "$cc" $san -pthread -o "$out/diff" "$out/diff.o" "$out"/llhttp_*.o "$out/seam.o" "$out/pico.o" "$out/rt.a" -lm
}

targets="request stream ws response"

build_replay() {
  "$cc" $cflags -c -o "$out/replay.o" "$src/replay.c"
  for t in $targets; do
    "$cc" $cflags $san -I"$src" -c -o "$out/fuzz_$t.o" "$src/fuzz_$t.c"
    "$cc" $san -pthread -o "$out/replay_$t" "$out/fuzz_$t.o" "$out/replay.o" "$out/seam.o" "$out/pico.o" "$out/rt.a" -lm
  done
}

build_fuzz() {
  t=$1
  "$cc" $cflags -fsanitize=address,undefined,fuzzer-no-link -fno-sanitize-recover=undefined $inc -c -o "$out/seam_fz.o" "$src/seam.c"
  "$cc" $cflags -fsanitize=address,undefined,fuzzer-no-link -fno-sanitize-recover=undefined $inc -c -o "$out/pico_fz.o" "$rt/third_party/picohttpparser/picohttpparser.c"
  "$cc" $cflags -fsanitize=address,undefined,fuzzer-no-link -fno-sanitize-recover=undefined -I"$src" -c -o "$out/fuzz_${t}_fz.o" "$src/fuzz_$t.c"
  "$cc" -fsanitize=address,undefined,fuzzer -pthread -o "$out/fuzz_$t" "$out/fuzz_${t}_fz.o" "$out/seam_fz.o" "$out/pico_fz.o" "$out/rt.a" -lm
}

replay_all() {
  replay_status=0
  for t in $targets; do
    if [ -d "$src/corpus/$t" ]; then
      "$out/replay_$t" "$src/corpus/$t" > "$out/replay_$t.log" 2>&1 || replay_status=1
      printf 'replay %s: %s\n' "$t" "$(tail -n 1 "$out/replay_$t.log")"
    fi
  done
  return $replay_status
}

case "$mode" in
  build)
    build_common
    build_diff
    build_replay
    ;;
  check)
    build_common
    build_diff
    build_replay
    status=0
    "$out/diff" check "$src/requests.txt" || status=1
    replay_all || status=1
    exit $status
    ;;
  diff)
    [ $# -ge 1 ] || usage
    build_common
    build_diff
    "$out/diff" cases "$src/requests.txt"
    "$out/diff" gen "$1" "${2:-0}"
    ;;
  fuzz)
    [ $# -ge 2 ] || usage
    t=$1
    secs=$2
    case " $targets " in *" $t "*) ;; *) echo "http-seam.sh: no target $t (one of: $targets)" >&2; exit 2 ;; esac
    corpus=${3:-$out/corpus-$t}
    mkdir -p "$corpus"
    if [ -d "$src/corpus/$t" ] && [ -z "$(ls -A "$corpus")" ]; then
      cp "$src/corpus/$t"/* "$corpus"/
    fi
    build_common
    build_fuzz "$t"
    mkdir -p "$out/artifacts-$t"
    ASAN_OPTIONS=${ASAN_OPTIONS:-quarantine_size_mb=16:detect_leaks=1} \
      "$out/fuzz_$t" -max_total_time="$secs" -print_final_stats=1 -max_len=8192 \
      -artifact_prefix="$out/artifacts-$t/" "$corpus"
    ;;
  *)
    usage
    ;;
esac
