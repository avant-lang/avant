#!/bin/sh
# canon-check.sh — the canonical binaries of a built archive: every program the
# published tables were measured with, compiled by the archive's own compiler,
# compared byte for byte with the binaries those tables name.
#
#   sh tools/canon-check.sh ARCHIVE SRCDIR SUMS OUT
#
# ARCHIVE is an avant-linux-x86_64.tar.gz (its .sha256 beside it is checked
# when there); SRCDIR holds the programs (SRCDIR/*.av); SUMS their binaries'
# sha256 lines (`SUM  DIR/NAME`, as sha256sum writes them from SRCDIR's
# parent: NAME is the program's name without .av, DIR SRCDIR's own name; a
# line of another directory, such as the other side's binaries, is not read). The archive is unpacked in a
# directory of its own under TMPDIR and each program compiled with
# `--release --cpu=v3` (the tables' build), AVANT_ROOT unset, from SRCDIR's
# parent as `DIR/NAME.av` (DIR SRCDIR's own name): the path a program is
# compiled by is part of its binary (its messages name it), and the tables'
# binaries were built that way. SRCDIR's parent must hold no runtime/build, so
# the archive links its own runtime. CANON_JOBS at once (default 4). OUT gets the binaries' sha256 (OUT/got.sha256), the differences
# (OUT/diff.txt) and each compile's log. The last line says `N of M equal`.
# OUT/got.sha256 names each binary as the SUMS do (`SUM  DIR/NAME`), so one
# run's binaries are another run's SUMS: the cross-check of two archives of
# one commit, the second archive's compiler against the first one's binaries.
# SUMS `-` records only (no table to compare with): the last line says `N of
# M compiled`, status 0 when every program compiled.
# Status 0 when every program compiled to its listed bytes, 1 otherwise, 2 on
# a usage error.
set -u
[ $# -eq 4 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
tgz=$(realpath -m "$1"); src=$(realpath -m "$2"); sums=$(realpath -m "$3"); out=$(realpath -m "$4")
[ -f "$tgz" ] || { echo "canon-check.sh: no archive $tgz" >&2; exit 2; }
[ "$3" = - ] || [ -f "$sums" ] || { echo "canon-check.sh: no sums file $sums" >&2; exit 2; }
ls "$src"/*.av > /dev/null 2>&1 || { echo "canon-check.sh: no programs in $src" >&2; exit 2; }
jobs=${CANON_JOBS:-4}
mkdir -p "$out/logs" || exit 2
if [ -f "$tgz.sha256" ]; then
  (cd "$(dirname "$tgz")" && sha256sum -c "$(basename "$tgz").sha256") > "$out/archive-sha256.log" 2>&1 \
    || { echo "canon-check: the archive does not match its .sha256 file"; echo "0 of 0 equal"; exit 1; }
fi
w=$(mktemp -d "${TMPDIR:-/tmp}/avant-canon-XXXXXX") || exit 2
trap 'rm -rf "$w"' EXIT
trap 'exit 143' TERM
trap 'exit 130' INT
tar -C "$w" -xzf "$tgz" || { echo "canon-check: the archive does not unpack"; echo "0 of 0 equal"; exit 1; }
a=$w/avant-linux-x86_64
[ -x "$a/avant" ] || { echo "canon-check: the archive holds no avant"; echo "0 of 0 equal"; exit 1; }
mkdir -p "$w/bin"
cd "$(dirname "$src")" || exit 2
[ ! -e runtime/build ] || { echo "canon-check.sh: $(pwd) holds runtime/build, which a compile there would link" >&2; exit 2; }
d=$(basename "$src")
# one compile per program, CANON_JOBS at once
for f in "$d"/*.av; do echo "$f"; done | xargs -P "$jobs" -I{} sh -c '
  n=$(basename "$1" .av)
  env -u AVANT_ROOT "$2/avant" compile "$1" "$3/bin/$n" --release --cpu=v3 < /dev/null > "$4/logs/$n.log" 2>&1 \
    || echo "did not compile" >> "$4/logs/$n.log"' canon {} "$a" "$w" "$out"
(cd "$w/bin" && for b in *; do [ -f "$b" ] && sha256sum "$b"; done) | sed "s#^\([0-9a-f]*\)  #\1  $d/#" | sort -k2 > "$out/got.sha256"
# the listed sums of this directory's programs, by name
total=0; same=0; : > "$out/diff.txt"
if [ "$3" = - ]; then
  for f in "$src"/*.av; do
    n=$(basename "$f" .av); total=$((total + 1))
    if awk -v n="$d/$n" '$2 == n { f = 1 } END { exit !f }' "$out/got.sha256"; then same=$((same + 1)); else echo "$n: did not compile ($out/logs/$n.log)" >> "$out/diff.txt"; fi
  done
  cat "$out/diff.txt"
  echo "$same of $total compiled"
  [ "$same" -eq "$total" ]
  exit
fi
awk -v d="$d" '{ p = $2; sub(/^\.\//, "", p); n = p; sub(/.*\//, "", n); if (p == d "/" n) print $1 "  " n }' "$sums" | sort -k2 > "$out/want-all.sha256"
for f in "$src"/*.av; do
  n=$(basename "$f" .av); total=$((total + 1))
  want=$(awk -v n="$n" '$2 == n { print $1; exit }' "$out/want-all.sha256")
  got=$(awk -v n="$d/$n" '$2 == n { print $1; exit }' "$out/got.sha256")
  if [ -z "$want" ]; then echo "$n: not listed in $sums" >> "$out/diff.txt"
  elif [ -z "$got" ]; then echo "$n: did not compile ($out/logs/$n.log)" >> "$out/diff.txt"
  elif [ "$want" != "$got" ]; then echo "$n: $got, listed $want" >> "$out/diff.txt"
  else same=$((same + 1)); fi
done
cat "$out/diff.txt"
echo "$same of $total equal"
[ "$same" -eq "$total" ]
