#!/bin/sh
# tools/plant.py's cut of a plant's test files, with a stub compiler in a
# fake checkout (no build, no plant): the base's pass measures each file's
# CPU seconds, and a plant's pass in the same campaign reads its files:
#   cut-base-measures: the base's rows carry the file's CPU seconds;
#   cut-base-multiple: a file the base measured is cut at three times its
#     CPU, never below the 60 s floor;
#   cut-spin-kills: a file stopped for its CPU at that cut on the plant
#     alone is a kill (red, `spun`);
#   cut-both-no-verdict: a file the base's own run was stopped for too has
#     no measure, so the plant's stop at the fixed cut is no verdict
#     (`timeout`, never red);
#   cut-stall-no-verdict: a stop by the stall rule is no verdict;
#   cut-fail-kills: a file that fails a check is a kill;
#   cut-no-base: with no base run in the campaign every stop is no verdict;
#   cut-reread: reread gives the same verdicts from the logs alone.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/plant-cut.sh WORK
#
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/plant-cut.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"
f=$w/avant
mkdir -p "$f/tools" "$f/tests" "$f/bin" "$w/plant/base/tests/cases" "$w/plant/p/x"
cp "$root/tools/plant.py" "$root/tools/suite-limit.sh" "$f/tools/"
echo "# no own limits" > "$f/tests/limits.txt"
# A file's text is its base CPU seconds and what the plant makes of it.
b=$w/plant/base/tests/cases
echo "100 spin" > "$b/test_spin.av"
echo "100 ok" > "$b/test_fine.av"
echo "5 ok" > "$b/test_small.av"
echo "100 both" > "$b/test_both.av"
echo "100 stall" > "$b/test_stall.av"
echo "100 fail" > "$b/test_fail.av"
# The stub: `test --jobs 1 --file-limit CUT --junit X FILE`, as the harness
# prints a file's verdict and its usage line.
cat > "$f/bin/stub" <<'STUB'
#!/bin/sh
cut=$5 file=$8
read -r cpu what < "$file"
case "$AVANT_ROOT" in */base) plant=0 ;; *) plant=1 ;; esac
out() { echo "cpu: the test programs at --cpu=x; user $1 s, sys 0.0 s; most: $file $1 s (wall 1.0 s)"; }
if [ "$what" = both ] || { [ "$plant" = 1 ] && [ "$what" = spin ]; }; then
  echo "FAIL $file: the test process used $cut s of CPU time (--file-limit)"; out "$cut"; exit 1
fi
if [ "$plant" = 1 ] && [ "$what" = stall ]; then
  echo "FAIL $file: the test process did not move for 300 s (--file-limit)"; out 1.0; exit 1
fi
if [ "$plant" = 1 ] && [ "$what" = fail ]; then
  echo "FAIL $file: the test process exited with status 1"; out "$cpu"; exit 1
fi
echo "ok $file"; out "$cpu"
STUB
chmod +x "$f/bin/stub"
say() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1: got $2, want $3"; fi; }
# det OUT ID FILES...: the gc-stress pass of the files in OUT/ID, printed as
# its verdict word.
det() {
  d_out=$1 d_id=$2; shift 2
  (cd "$w" && PLANT_DIR="$w/plant" PLANT_FILE_LIMIT=300 python3 -I -c '
import sys
sys.path.insert(0, sys.argv[1])
import plant
out, root, files = sys.argv[2], sys.argv[3], sys.argv[4:]
import os
os.makedirs(out, exist_ok=True)
rows, wall, cpu = plant.run_files(sys.argv[1] + "/../bin/stub", files, "stress", "AVANT_GC_STRESS=1", out, "gc-stress", "2", root, "gc-files-each.tsv")
v, note = plant.files_verdict(rows)
with open(os.path.join(out, "verdicts.tsv"), "a") as f:
    f.write("gc-stress\t%s\t%.1f\t%.1f\t%s\n" % (v, wall, cpu, note))
print(v)
' "$f/tools" "$d_out/$d_id" "$w/plant/$([ "$d_id" = base ] && echo base || echo p/x)" "$@" < /dev/null 2> "$w/det-$d_id.err")
}
all="tests/cases/test_spin.av tests/cases/test_fine.av tests/cases/test_small.av tests/cases/test_both.av tests/cases/test_stall.av tests/cases/test_fail.av"
c=$w/camp
# shellcheck disable=SC2086 # all is a list of words
say cut-base-pass "$(det "$c" base $all)" timeout
row() { awk -F'\t' -v f="tests/cases/$2" '$2 == f { print $3 " " $5 " " $6 " " $7 }' "$1/gc-files-each.tsv" | tail -1; }
say cut-base-measures "$(row "$c/base" test_spin.av)" "ok 100.0 900 fixed"
say cut-base-cut "$(row "$c/base" test_both.av)" "cut 900.0 900 fixed"
say cut-spin-kills "$(det "$c" p1 tests/cases/test_spin.av tests/cases/test_fine.av)" red
say cut-spin-row "$(row "$c/p1" test_spin.av)" "spun 300.0 300 base"
say cut-base-multiple "$(row "$c/p1" test_fine.av)" "ok 100.0 300 base"
say cut-floor "$(det "$c" p2 tests/cases/test_small.av) $(row "$c/p2" test_small.av)" "green ok 5.0 60 base"
say cut-both-no-verdict "$(det "$c" p3 tests/cases/test_both.av tests/cases/test_fine.av) $(row "$c/p3" test_both.av)" "timeout cut 300.0 300 fixed"
say cut-stall-no-verdict "$(det "$c" p4 tests/cases/test_stall.av) $(row "$c/p4" test_stall.av)" "timeout stall 1.0 300 base"
say cut-fail-kills "$(det "$c" p5 tests/cases/test_fail.av tests/cases/test_both.av)" red
n=$w/none
say cut-no-base "$(det "$n" p1 tests/cases/test_spin.av) $(row "$n/p1" test_spin.av)" "timeout cut 300.0 300 fixed"
rr() { (cd "$w" && python3 -I "$f/tools/plant.py" reread "$1" < /dev/null 2>&1 | sed -n 's/^[^ ]* gc-stress: \([a-z]*\).*/\1/p'); }
say cut-reread "$(rr "$c/p1") $(rr "$c/p3") $(rr "$c/p4") $(rr "$c/p5") $(rr "$n/p1")" "red timeout timeout red timeout"
echo done
