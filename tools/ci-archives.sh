#!/bin/sh
# ci-archives.sh — the checks of the archives a rehearsal (tools/ci-local.sh)
# built, appended to its summary.
#
#   sh tools/ci-archives.sh OUT          (from the checkout root)
#
# OUT is a rehearsal's: its artifacts/seed-archive/dist and
# artifacts/release-archive/dist hold the archives (avant-linux-x86_64.tar.gz;
# one that is missing is not checked). With CI_LOCAL_CANON=DIR (canonical
# sources, DIR/*.av) each archive compiles every source (tools/canon-check.sh,
# `--release --cpu=v3`), and the release archive's binaries are compared with
# the seed archive's: two archives of one commit built by two workflows must
# give the same bytes, whatever the commit's runtime objects are, so this
# holds at every head, between releases too (`canon:cross:`). With
# CI_LOCAL_CANON_SUMS=FILE as well (the published tables' binaries, `SUM
# PATH/NAME`: given for the release itself, since the tables name the release's
# own bytes and no later head meets them) each archive is also compared with
# the tables (`canon:seed-archive:`, `canon:release-archive:`); without it the
# seed archive's binaries are only recorded. With CI_LOCAL_COMPARE=ARCHIVE (an
# archive of the same commit built elsewhere: the pull request's seed-archive,
# or an earlier rehearsal's) the seed archive is compared with it
# (tools/archive-same.sh): the same bytes, or the same files with only
# versions.txt's commit line and the entries' times apart.
# Appends one line per check to OUT/summary.txt (`canon:NAME: N of M equal`
# or `RED: ...`, `compare: ...`), each check's log beside it. Status 0 when
# every check ran green, 1 otherwise, 2 on a usage error.
set -u
[ $# -eq 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
out=$(realpath -m "$1")
[ -d "$out" ] || { echo "ci-archives.sh: no directory $out" >&2; exit 2; }
seed=$out/artifacts/seed-archive/dist/avant-linux-x86_64.tar.gz
rel=$out/artifacts/release-archive/dist/avant-linux-x86_64.tar.gz
bad=0
note() { echo "$1" >> "$out/summary.txt"; }
# canon NAME ARCHIVE SUMS: one check, its line
canon() {
  if sh tools/canon-check.sh "$2" "$CI_LOCAL_CANON" "$3" "$out/canon-$1" > "$out/canon-$1.log" 2>&1; then
    note "canon:$1: $(tail -n 1 "$out/canon-$1.log")"
  else
    note "canon:$1: RED: $(tail -n 1 "$out/canon-$1.log") ($out/canon-$1.log)"; bad=1
  fi
}
if [ -n "${CI_LOCAL_CANON:-}" ]; then
  if [ -f "$seed" ]; then
    # the seed archive's binaries: against the tables, or only recorded
    if [ -n "${CI_LOCAL_CANON_SUMS:-}" ]; then canon seed-archive "$seed" "$CI_LOCAL_CANON_SUMS"
    else canon seed-archive "$seed" -; fi
  fi
  if [ -f "$rel" ]; then
    [ -n "${CI_LOCAL_CANON_SUMS:-}" ] && canon release-archive "$rel" "$CI_LOCAL_CANON_SUMS"
    # the release archive's compiler against the seed archive's binaries
    if [ -f "$seed" ] && [ -s "$out/canon-seed-archive/got.sha256" ]; then canon cross "$rel" "$out/canon-seed-archive/got.sha256"; fi
  fi
fi
if [ -n "${CI_LOCAL_COMPARE:-}" ] && [ -f "$seed" ]; then
  if sh tools/archive-same.sh "$CI_LOCAL_COMPARE" "$seed" > "$out/compare.log" 2>&1; then
    note "compare: $(tail -n 1 "$out/compare.log")"
  else
    note "compare: RED: $(tail -n 1 "$out/compare.log") ($out/compare.log)"; bad=1
  fi
fi
exit $bad
