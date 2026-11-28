#!/bin/sh
# exports-count.sh — the runtime object's global symbols against the exports
# list, counted: the list parser's reading of runtime/avant_rt.exports and
# what `nm` and `readelf` say of the object.
#
#   sh tools/exports-count.sh [DIR [EXPORTS]]
#
# DIR holds avant_rt.o (default runtime/build), EXPORTS the list (default
# runtime/avant_rt.exports): an ABI section (default visibility), then, after
# the line `# runtime-internal`, the runtime-internal names (hidden); other
# `#` lines and blank lines are comments. The same reading runtime/build.sh
# takes when it builds the object. Prints one line,
#
#   exports: N names in avant_rt.exports (A ABI, I runtime-internal); avant_rt.o defines the same N globally (H of them hidden)
#
# and exits 0 when the object's global definitions are exactly the list's
# names, the ABI ones with default visibility and the internal ones hidden;
# otherwise prints `exports: avant_rt.o differs from avant_rt.exports` and
# one line per name (`not defined: NAME`, `not listed: NAME`, `wrong
# visibility: NAME (listed as ABI|runtime-internal)`) and exits 1; 2 on a
# usage error. The gate prints this line after it builds the runtime.
set -u
[ $# -le 2 ] || { echo "usage: sh tools/exports-count.sh [DIR [EXPORTS]]" >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
dir=${1:-$here/../runtime/build}
exports=${2:-$here/../runtime/avant_rt.exports}
[ -f "$dir/avant_rt.o" ] || { echo "exports-count.sh: no avant_rt.o in $dir" >&2; exit 2; }
[ -f "$exports" ] || { echo "exports-count.sh: no exports list $exports" >&2; exit 2; }
t=$(mktemp -d "${TMPDIR:-/tmp}/exports-count.XXXXXX") || exit 2
trap 'rm -rf "$t"' EXIT
trap 'exit 130' INT TERM
sed -n '/^# runtime-internal$/q; /^[^#]/p' "$exports" | sed '/^$/d' | LC_ALL=C sort > "$t/abi"
sed -n '/^# runtime-internal$/,$p' "$exports" | sed -n '/^[^#]/p' | sed '/^$/d' | LC_ALL=C sort > "$t/int"
LC_ALL=C nm -g --defined-only "$dir/avant_rt.o" | awk '{ print $3 }' | LC_ALL=C sort > "$t/have"
LC_ALL=C readelf -sW "$dir/avant_rt.o" | awk '$5 == "GLOBAL" && $7 != "UND" && $6 == "HIDDEN" { print $8 }' | LC_ALL=C sort > "$t/hidden"
LC_ALL=C sort "$t/abi" "$t/int" > "$t/want"
{
  LC_ALL=C comm -23 "$t/want" "$t/have" | sed 's/^/not defined: /'
  LC_ALL=C comm -13 "$t/want" "$t/have" | sed 's/^/not listed: /'
  # a name both sides have, with the other visibility than its section says
  LC_ALL=C comm -12 "$t/abi" "$t/hidden" | sed 's/$/ (listed as ABI)/; s/^/wrong visibility: /'
  LC_ALL=C comm -23 "$t/int" "$t/hidden" | LC_ALL=C comm -12 - "$t/have" | sed 's/$/ (listed as runtime-internal)/; s/^/wrong visibility: /'
} > "$t/diff"
a=$(wc -l < "$t/abi" | tr -d ' '); i=$(wc -l < "$t/int" | tr -d ' '); n=$(wc -l < "$t/want" | tr -d ' ')
if [ -s "$t/diff" ]; then
  echo "exports: avant_rt.o differs from avant_rt.exports ($n names listed: $a ABI, $i runtime-internal; $(wc -l < "$t/have" | tr -d ' ') defined globally)"
  cat "$t/diff"
  exit 1
fi
echo "exports: $n names in avant_rt.exports ($a ABI, $i runtime-internal); avant_rt.o defines the same $(wc -l < "$t/have" | tr -d ' ') globally ($(wc -l < "$t/hidden" | tr -d ' ') of them hidden)"
