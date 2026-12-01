#!/bin/sh
# Build the re2c the release ships beside avant: the pinned upstream
# release, checked by sha256, linked fully static (re2c is a standalone
# generator: no NSS, no dlopen), so it loads nothing and adds no glibc
# floor. The release workflow runs this; run it locally the same way.
#
#   sh tools/build-re2c.sh OUT_FILE
#
# Needs curl, xz, a C++ compiler, make, and the static libstdc++ and libc
# archives (Ubuntu: build-essential). Downloads (up to five retries with a
# growing wait, any error retried: a hosting site's transient status read as a
# failed build otherwise) and builds in a temporary
# directory, removed at the end. The build is reproducible: the temporary
# directory's random name would reach the binary (its source-file strings,
# and through them its build ID), so the compiles map it to /re2c
# (-ffile-prefix-map), and the same compiler on the same sources gives the
# same bytes wherever it builds. With RE2C_TIMES=FILE, writes the seconds of
# the download, the configure and the make to FILE (`download S`,
# `configure S`, `make S`): the make, the same pinned sources and compiler
# every time, is CI's reference timing of a runner's speed
# (.github/runner-speed.sh).
set -eu

RE2C_VERSION=4.6
RE2C_SHA256=75bf2696445e831d0d44e0d9f2909eeffc18c09757f222b2fb025f7e59fe130b
RE2C_URL="https://github.com/skvadrik/re2c/releases/download/${RE2C_VERSION}/re2c-${RE2C_VERSION}.tar.xz"

if [ "$#" -ne 1 ]; then
  echo "usage: sh tools/build-re2c.sh OUT_FILE" >&2
  exit 2
fi
out=$(realpath -m "$1")
work=$(mktemp -d "${TMPDIR:-/tmp}/avant-re2c-XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 130' INT TERM

now() { date +%s.%N; }
lap() { [ -z "${RE2C_TIMES:-}" ] || awk -v n="$1" -v a="$2" -v b="$(now)" 'BEGIN { printf "%s %.2f\n", n, b - a }' >> "$RE2C_TIMES"; }
[ -z "${RE2C_TIMES:-}" ] || : > "$RE2C_TIMES"
t=$(now)
curl -fsSL --retry 5 --retry-all-errors --retry-max-time 300 -o "$work/re2c.tar.xz" "$RE2C_URL"
lap download "$t"
echo "$RE2C_SHA256  $work/re2c.tar.xz" | sha256sum -c - > /dev/null || {
  echo "build-re2c: sha256 mismatch for $RE2C_URL" >&2
  exit 1
}
mkdir "$work/src" "$work/build"
tar -C "$work/src" -xJf "$work/re2c.tar.xz"
(
  cd "$work/build"
  t=$(now)
  # `RM` is a variable configure and libtool read as the command that removes
  # files: a caller's `RM` (a directory, a path that is not rm) makes configure
  # print `Is a directory` and still exit 0 without a Makefile, and the build
  # then stops at make's `No targets specified`, a message that names nothing
  # of the cause. The build never takes the caller's.
  unset RM
  # Only re2c (C) is built; the other language front ends are on by default.
  "$work/src/re2c-$RE2C_VERSION/configure" --quiet --disable-dependency-tracking \
    --disable-dlang --disable-golang --disable-haskell --disable-java --disable-js \
    --disable-ocaml --disable-python --disable-rust --disable-swift --disable-vlang \
    --disable-zig \
    CFLAGS="-O2 -ffile-prefix-map=$work=/re2c" CXXFLAGS="-O2 -ffile-prefix-map=$work=/re2c" > "$work/configure.log" 2>&1 || {
    echo "build-re2c: configure failed; the end of its log:" >&2
    tail -40 "$work/configure.log" >&2
    exit 1
  }
  # A configure that exits 0 and leaves no Makefile failed all the same.
  [ -f Makefile ] || {
    echo "build-re2c: configure left no Makefile; the end of its log:" >&2
    tail -40 "$work/configure.log" >&2
    exit 1
  }
  lap configure "$t"; t=$(now)
  # Plain `make`: automake builds BUILT_SOURCES (the bootstrap lexer and
  # parser) only for `all`, so `make re2c` alone fails on a fresh tree.
  # The link goes through libtool, where a fully static program is
  # -all-static (given to make, not configure: plain g++ rejects it).
  make -s -j"$(nproc)" LDFLAGS="-all-static" > "$work/make.log" 2>&1 || {
    tail -40 "$work/make.log" >&2
    exit 1
  }
  lap make "$t"
)
mkdir -p "$(dirname "$out")"
install -m 755 "$work/build/re2c" "$out"
strip "$out"
if ldd "$out" > /dev/null 2>&1; then
  echo "build-re2c: $out is not static" >&2
  exit 1
fi
"$out" --version
