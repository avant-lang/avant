#!/bin/bash
# Intel SDE (the Software Development Emulator), which tools/v4-pass.sh runs
# the x86-64-v4 (AVX-512) programs under on a runner without AVX-512: the
# pinned kit from Intel's download mirror, checked by the sha256 Intel's
# download page lists, unpacked into DIR (sde64 at DIR/sde64). A test tool
# under Intel's licence, downloaded by the job and never shipped.
#
#   bash .github/install-sde.sh DIR
#
# DIR/sde64 already there (the job's cache) is kept as it is.
set -euo pipefail
[ $# -eq 1 ] || { echo "usage: bash .github/install-sde.sh DIR" >&2; exit 2; }
dir=$1
url=https://downloadmirror.intel.com/924984/sde-external-10.13.1-2026-07-28-lin.tar.xz
sum=94e97d623fec54385686e1e7ba65ebc9941748c05ee451423948334892bf2b50
if [ -x "$dir/sde64" ]; then echo "sde: $dir/sde64 (cached)"; exit 0; fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/sde-XXXXXX")
trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 5 --retry-all-errors --retry-max-time 300 -o "$tmp/sde.tar.xz" "$url"
echo "$sum  $tmp/sde.tar.xz" | sha256sum -c -
mkdir -p "$dir"
tar -C "$dir" --strip-components=1 -xJf "$tmp/sde.tar.xz"
test -x "$dir/sde64"
echo "sde: $("$dir/sde64" --version 2>&1 | head -n 2 | tr '\n' ' ')"
