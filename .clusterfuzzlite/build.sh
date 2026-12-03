#!/bin/bash -eu
# The HTTP and WebSocket fuzz targets as OSS-Fuzz builds them: the seam
# (tests/fuzz/http/seam.c, which includes runtime/avant_http.c) and each
# driver compiled with the image's $CC and $CFLAGS (the sanitizer and the
# fuzzer's coverage), linked with $LIB_FUZZING_ENGINE against the runtime's
# other objects, built plain by runtime/build.sh (as tools/http-seam.sh
# links them), into $OUT/http_TARGET with its seed corpus from
# tests/fuzz/http/corpus/TARGET.
cd "$SRC/avant"
env -u CFLAGS -u CXXFLAGS -u LDFLAGS CC=clang sh runtime/build.sh
rt=runtime
src=tests/fuzz/http
w=$WORK/avant
mkdir -p "$w"
inc="-I$rt -I$rt/third_party/yyjson -I$rt/third_party/uSockets/src -I$rt/third_party/picohttpparser -DLIBUS_NO_SSL"
# shellcheck disable=SC2046 # one object a word
ar rcs "$w/rt.a" $(ls "$rt"/build/*.o | grep -v -e '/avant_http\.o$' -e '/avant_llvm\.o$')
# shellcheck disable=SC2086 # the flags' words
$CC $CFLAGS -std=c11 -pthread $inc -c -o "$w/seam.o" "$src/seam.c"
# shellcheck disable=SC2086
$CC $CFLAGS -std=c11 $inc -c -o "$w/pico.o" "$rt/third_party/picohttpparser/picohttpparser.c"
for t in request response stream ws; do
  # shellcheck disable=SC2086
  $CC $CFLAGS -std=c11 -I"$src" -c -o "$w/fuzz_$t.o" "$src/fuzz_$t.c"
  # shellcheck disable=SC2086
  $CXX $CXXFLAGS $LIB_FUZZING_ENGINE -pthread -o "$OUT/http_$t" "$w/fuzz_$t.o" "$w/seam.o" "$w/pico.o" "$w/rt.a" -lm
  if [ -d "$src/corpus/$t" ]; then (cd "$src/corpus/$t" && zip -q -r "$OUT/http_${t}_seed_corpus.zip" .); fi
done
