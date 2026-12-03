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
#   canon-got-as-sums: a run's got.sha256 names its binaries as the sums do, so
#     it is another run's sums: the same archive against it reads `3 of 3 equal`;
#   canon-record: sums `-` only records: `3 of 3 compiled`, status 0;
#   ci-cross-green, ci-cross-red, ci-tables, ci-compare, ci-nothing: the
#     checks tools/ci-archives.sh adds to a rehearsal's summary on a fake OUT
#     holding a seed and a release archive: without the tables the release
#     archive's compiler against the seed archive's binaries (`canon:cross:`,
#     green with one compiler, red with another), and the seed archive only
#     recorded; with the tables (the release itself) each archive against
#     them too; with CI_LOCAL_COMPARE the seed archive against another build;
#     with none of the variables no line;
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

sh "$root/tools/canon-check.sh" "$w/arch1/a.tar.gz" "$w/bench/new" "$w/c1/got.sha256" "$w/c4" > "$w/c4.log" 2>&1; rc=$?
[ $rc -eq 0 ] && [ "$(tail -n 1 "$w/c4.log")" = "3 of 3 equal" ] && grep -q '  new/p1$' "$w/c1/got.sha256"; say canon-got-as-sums $? "status $rc: $(tr '\n' ';' < "$w/c4.log") $(head -n 1 "$w/c1/got.sha256")"
sh "$root/tools/canon-check.sh" "$w/arch1/a.tar.gz" "$w/bench/new" - "$w/c5" > "$w/c5.log" 2>&1; rc=$?
[ $rc -eq 0 ] && [ "$(tail -n 1 "$w/c5.log")" = "3 of 3 compiled" ] && cmp -s "$w/c1/got.sha256" "$w/c5/got.sha256"; say canon-record $? "status $rc: $(tr '\n' ';' < "$w/c5.log")"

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
# the rehearsal's archive checks: a seed archive (arch1), a release archive of
# another build of it (arch2: the same compiler), one of another compiler (arch6)
cp -a "$w/a" "$w/e"; printf '#!/bin/sh\n[ "$1" = compile ] || exit 2\n{ echo "$2"; cat "$2"; echo other; } > "$3"\n' > "$w/e/$n/avant"
mkdir -p "$w/arch6"; pack "$w/e" 1000 "$w/arch6/e.tar.gz"
ciout() { # NAME SEEDARCHIVE RELEASEARCHIVE
  mkdir -p "$w/$1/artifacts/seed-archive/dist" "$w/$1/artifacts/release-archive/dist"
  cp "$2" "$w/$1/artifacts/seed-archive/dist/avant-linux-x86_64.tar.gz"
  cp "$3" "$w/$1/artifacts/release-archive/dist/avant-linux-x86_64.tar.gz"
  : > "$w/$1/summary.txt"
}
cia() { # NAME VAR=value...: tools/ci-archives.sh on $w/NAME, its status in $rc
  n_=$1; shift
  (cd "$root" && env -u CI_LOCAL_CANON -u CI_LOCAL_CANON_SUMS -u CI_LOCAL_COMPARE "$@" sh tools/ci-archives.sh "$w/$n_" < /dev/null > "$w/$n_.log" 2>&1); rc=$?
}
ciout ci1 "$w/arch1/a.tar.gz" "$w/arch2/b.tar.gz"
cia ci1 CI_LOCAL_CANON="$w/bench/new"
[ $rc -eq 0 ] && [ "$(cat "$w/ci1/summary.txt")" = "canon:seed-archive: 3 of 3 compiled
canon:cross: 3 of 3 equal" ]; say ci-cross-green $? "status $rc: $(tr '\n' ';' < "$w/ci1/summary.txt")"
ciout ci2 "$w/arch1/a.tar.gz" "$w/arch6/e.tar.gz"
cia ci2 CI_LOCAL_CANON="$w/bench/new"
[ $rc -eq 1 ] && grep -q '^canon:cross: RED: 0 of 3 equal' "$w/ci2/summary.txt"; say ci-cross-red $? "status $rc: $(tr '\n' ';' < "$w/ci2/summary.txt")"
ciout ci3 "$w/arch1/a.tar.gz" "$w/arch2/b.tar.gz"
cia ci3 CI_LOCAL_CANON="$w/bench/new" CI_LOCAL_CANON_SUMS="$w/sums"
[ $rc -eq 0 ] && [ "$(tr '\n' ';' < "$w/ci3/summary.txt")" = "canon:seed-archive: 3 of 3 equal;canon:release-archive: 3 of 3 equal;canon:cross: 3 of 3 equal;" ]; say ci-tables $? "status $rc: $(tr '\n' ';' < "$w/ci3/summary.txt")"
ciout ci4 "$w/arch1/a.tar.gz" "$w/arch2/b.tar.gz"
cia ci4 CI_LOCAL_COMPARE="$w/arch2/b.tar.gz"
[ $rc -eq 0 ] && [ "$(cat "$w/ci4/summary.txt")" = "compare: the same files, versions.txt's commit line and the entries' times apart" ]; say ci-compare $? "status $rc: $(tr '\n' ';' < "$w/ci4/summary.txt")"
ciout ci5 "$w/arch1/a.tar.gz" "$w/arch2/b.tar.gz"
cia ci5
[ $rc -eq 0 ] && [ ! -s "$w/ci5/summary.txt" ]; say ci-nothing $? "status $rc: $(tr '\n' ';' < "$w/ci5/summary.txt")"

[ -z "$(ls -A "$w/tmp")" ]; say no-litter $? "left in TMPDIR: $(ls "$w/tmp" | tr '\n' ' ')"
echo done
