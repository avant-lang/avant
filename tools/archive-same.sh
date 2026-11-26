#!/bin/sh
# archive-same.sh — whether two release archives of one tree are the same.
#
#   sh tools/archive-same.sh A.tar.gz B.tar.gz
#
# The archive is reproducible (tools/package.sh, tools/build-re2c.sh): two
# builds of one commit give the same bytes, and the last line says `the same
# bytes`. Two builds of one tree from two commits (a pull request's job builds
# GitHub's merge commit, whose tree is the head's) differ in versions.txt's
# `avant:` line (the commit) and in every entry's time (the commit's); then
# each entry's name, type, mode, owner and content (versions.txt without that
# line) are compared, and the last line says `the same files, versions.txt's
# commit line and the entries' times apart`. Otherwise each difference is
# named. Status 0 when the same, 1 when not, 2 on a usage error.
set -u
[ $# -eq 2 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
a=$(realpath -m "$1"); b=$(realpath -m "$2")
for f in "$a" "$b"; do [ -f "$f" ] || { echo "archive-same.sh: no archive $f" >&2; exit 2; }; done
if cmp -s "$a" "$b"; then echo "the same bytes ($(sha256sum < "$a" | cut -c1-16)…)"; exit 0; fi
w=$(mktemp -d "${TMPDIR:-/tmp}/avant-same-XXXXXX") || exit 2
trap 'rm -rf "$w"' EXIT
trap 'exit 143' TERM
trap 'exit 130' INT
bad=0
for s in a b; do
  eval "f=\$$s"
  mkdir -p "$w/$s"
  tar -C "$w/$s" -xzf "$f" || { echo "$f does not unpack"; exit 1; }
  # name, type and mode, owner: tar's listing without its size and time columns
  tar --numeric-owner -tvzf "$f" | awk '{ n = $6; for (i = 7; i <= NF; i++) n = n " " $i; print $1, $2, n }' | LC_ALL=C sort -k3 > "$w/$s.list"
done
if ! cmp -s "$w/a.list" "$w/b.list"; then
  echo "the entries differ (name, type, mode or owner):"; diff "$w/a.list" "$w/b.list" | head -n 20; bad=1
fi
(cd "$w/a" && find . -type f | LC_ALL=C sort) > "$w/files"
while IFS= read -r f; do
  [ -f "$w/b/$f" ] || continue
  case "$f" in
    */versions.txt)
      grep -v '^avant: ' "$w/a/$f" > "$w/va"; grep -v '^avant: ' "$w/b/$f" > "$w/vb"
      cmp -s "$w/va" "$w/vb" || { echo "differs: $f (beyond its commit line)"; diff "$w/va" "$w/vb" | head -n 6; bad=1; } ;;
    *) cmp -s "$w/a/$f" "$w/b/$f" || { echo "differs: $f"; bad=1; } ;;
  esac
done < "$w/files"
if [ $bad -eq 0 ]; then echo "the same files, versions.txt's commit line and the entries' times apart"; exit 0; fi
echo "not the same archive"
exit 1
