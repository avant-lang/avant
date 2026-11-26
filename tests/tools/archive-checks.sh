#!/bin/sh
# tools/canon-check.sh and tools/archive-same.sh on fake archives. Run by
# tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/archive-checks.sh WORK
#
# The fake archive's `avant` is a script whose `compile SRC OUT` writes the
# source's path as given and its text into OUT, so a binary's bytes depend on
# both, as a real one's do.
#   canon-equal: every program compiles to its listed bytes: status 0,
#     `3 of 3 equal`, the other directory's lines of the sums not read;
#   canon-differ: one listed sum changed: status 1, that program named;
#   canon-sha256: an archive whose .sha256 file does not match: status 1;
#   same-bytes: one archive twice: `the same bytes`, status 0;
#   same-files: the same files packed at another time, versions.txt's commit
#     line changed: status 0, the files message;
#   differ-file: a file changed: status 1, the file named;
#   differ-version: versions.txt changed beyond its commit line: status 1;
#   no-litter: neither tool leaves anything in TMPDIR.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/archive-checks.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"; mkdir -p "$w/tmp" || exit 2
export TMPDIR="$w/tmp"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
n=avant-linux-x86_64
# pack DIR TIME OUT: DIR/$n as OUT (and OUT.sha256), its entries at TIME
pack() {
  tar -C "$1" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$2" --format=gnu -cf - "$n" | gzip -n > "$3"
  (cd "$(dirname "$3")" && sha256sum "$(basename "$3")" > "$(basename "$3").sha256")
}
a=$w/a/$n; mkdir -p "$a/lib"
printf '#!/bin/sh\n[ "$1" = compile ] || exit 2\n{ echo "$2"; cat "$2"; } > "$3"\n' > "$a/avant"; chmod 755 "$a/avant"
printf 'version: 0.0.1\navant: 1111111111111111111111111111111111111111\n' > "$a/versions.txt"
echo 'library' > "$a/lib/x.av"
mkdir -p "$w/arch1" "$w/arch2" "$w/arch3" "$w/arch4" "$w/arch5"
pack "$w/a" 1000 "$w/arch1/a.tar.gz"

# the programs, and their sums as the tables list them (and another side's)
mkdir -p "$w/bench/new" "$w/bench/old"
for p in p1 p2 p3; do echo "fn main { puts(\"$p\") }" > "$w/bench/new/$p.av"; echo "old $p" > "$w/bench/old/$p.av"; done
(cd "$w/bench" && for p in p1 p2 p3; do { echo "new/$p.av"; cat "new/$p.av"; } > "$w/bin-$p"; printf '%s  new/%s\n' "$(sha256sum < "$w/bin-$p" | cut -d' ' -f1)" "$p"; printf '%s  old/%s\n' "$(echo old | sha256sum | cut -d' ' -f1)" "$p"; done) > "$w/sums"
sh "$root/tools/canon-check.sh" "$w/arch1/a.tar.gz" "$w/bench/new" "$w/sums" "$w/c1" > "$w/c1.log" 2>&1; rc=$?
[ $rc -eq 0 ] && [ "$(tail -n 1 "$w/c1.log")" = "3 of 3 equal" ]; say canon-equal $? "status $rc: $(tr '\n' ';' < "$w/c1.log")"
sed 's/^\([0-9a-f]*\)  new\/p2$/0000000000000000000000000000000000000000000000000000000000000000  new\/p2/' "$w/sums" > "$w/sums2"
sh "$root/tools/canon-check.sh" "$w/arch1/a.tar.gz" "$w/bench/new" "$w/sums2" "$w/c2" > "$w/c2.log" 2>&1; rc=$?
[ $rc -eq 1 ] && grep -q '^p2: [0-9a-f]*, listed 0000' "$w/c2.log" && [ "$(tail -n 1 "$w/c2.log")" = "2 of 3 equal" ]; say canon-differ $? "status $rc: $(tr '\n' ';' < "$w/c2.log")"
cp "$w/arch1/a.tar.gz" "$w/arch5/a.tar.gz"; echo "0000  a.tar.gz" > "$w/arch5/a.tar.gz.sha256"
sh "$root/tools/canon-check.sh" "$w/arch5/a.tar.gz" "$w/bench/new" "$w/sums" "$w/c3" > "$w/c3.log" 2>&1; rc=$?
[ $rc -eq 1 ] && grep -q 'does not match its .sha256' "$w/c3.log"; say canon-sha256 $? "status $rc: $(tr '\n' ';' < "$w/c3.log")"

sh "$root/tools/archive-same.sh" "$w/arch1/a.tar.gz" "$w/arch1/a.tar.gz" > "$w/s1.log" 2>&1; rc=$?
[ $rc -eq 0 ] && grep -q '^the same bytes' "$w/s1.log"; say same-bytes $? "status $rc: $(cat "$w/s1.log")"
# another commit of the same tree: another time, another commit line
cp -a "$w/a" "$w/b"; sed -i 's/^avant: .*/avant: 2222222222222222222222222222222222222222/' "$w/b/$n/versions.txt"
pack "$w/b" 2000 "$w/arch2/b.tar.gz"
sh "$root/tools/archive-same.sh" "$w/arch1/a.tar.gz" "$w/arch2/b.tar.gz" > "$w/s2.log" 2>&1; rc=$?
[ $rc -eq 0 ] && [ "$(tail -n 1 "$w/s2.log")" = "the same files, versions.txt's commit line and the entries' times apart" ]; say same-files $? "status $rc: $(tr '\n' ';' < "$w/s2.log")"
cp -a "$w/b" "$w/c"; echo 'library, changed' > "$w/c/$n/lib/x.av"
pack "$w/c" 2000 "$w/arch3/c.tar.gz"
sh "$root/tools/archive-same.sh" "$w/arch1/a.tar.gz" "$w/arch3/c.tar.gz" > "$w/s3.log" 2>&1; rc=$?
[ $rc -eq 1 ] && grep -qx "differs: ./$n/lib/x.av" "$w/s3.log"; say differ-file $? "status $rc: $(tr '\n' ';' < "$w/s3.log")"
cp -a "$w/b" "$w/d"; echo 'glibc-floor: 2.99' >> "$w/d/$n/versions.txt"
pack "$w/d" 2000 "$w/arch4/d.tar.gz"
sh "$root/tools/archive-same.sh" "$w/arch1/a.tar.gz" "$w/arch4/d.tar.gz" > "$w/s4.log" 2>&1; rc=$?
[ $rc -eq 1 ] && grep -q "^differs: ./$n/versions.txt (beyond its commit line)" "$w/s4.log"; say differ-version $? "status $rc: $(tr '\n' ';' < "$w/s4.log")"
[ -z "$(ls -A "$w/tmp")" ]; say no-litter $? "left in TMPDIR: $(ls "$w/tmp" | tr '\n' ' ')"
echo done
