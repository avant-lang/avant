#!/bin/sh
# suite-modes.sh — the whole test suite under every collector mode, in steps
# that each fit one shared run.
#
#   sh tools/suite-modes.sh OUT     (from the checkout root)
#
# A change to the runtime, the collector or the code generator runs every
# collector mode over the whole suite, not only over the collector's own
# test files: two latent bugs of one round showed in a test no collector lane
# had run under the verifier. C' (bin/avant-c-llvm) runs `avant test` over
# every test file plain and under AVANT_YOUNG_MB=1, AVANT_GC_VERIFY=1,
# AVANT_NURSERY=0 and AVANT_GC_STRESS=1, one pass per mode, and a sixth pass,
# the stress mode with every object kept young (and moved at every
# collection) through its first 16 collections (AVANT_GC_STRESS=1
# AVANT_GC_STRESS_AGE=16; SUITE_MODES_STRESS_AGE sets another age): it finds
# a runtime call that keeps an argument made several allocations before it
# without a handle, which the plain stress mode, where an object is old
# after its second collection, cannot; the two make different heaps, so
# both run. The stress passes are the long ones (three to five times any
# other, 14 minutes in one run on a loaded machine, past the 10 minutes a
# shared run may hold the machine), so each is split into
# SUITE_MODES_SLICES slices (default 3) of the files that may run beside
# others (`--shard I/N --skip-exclusive`) and one pass of the files that
# must run alone (`--only-exclusive`): together every file once. Each pass
# is a step of its own, one shared run through SUITE_MODES_RUNNER, with its
# own TMPDIR, which must be empty afterwards.
#
#   OUT/suite-STEP.log, junit-STEP.xml, time-STEP.txt   each step's run
#   OUT/summary.txt                                     one line per step
#
# STEP is plain, young, verify, nursery, stress1 to stressN and stressx, and
# age1 to ageN and agex (the sixth pass, sliced as the stress pass). The
# last lines say whether every pass is green and whether the stress slices and
# the exclusive pass together ran the files the plain pass ran, each once,
# and the age slices the same (the depth check: a slice list that lost a
# file would be a lighter mode, not a faster one), then the suite's start order (tools/test-order.sh --check) read
# against the plain pass's times: `test order: stale` names the files of 30 s
# or more outside avant.toml's `[test] first`, so a lane sees it before its
# final (the line informs; it is not red). Status 0 when every step is green
# and the files agree, 1 otherwise, 2 on a usage error.
#
# Environment:
#   SUITE_MODES_RUNNER  the runner's command words (such as `python3 -I
#                       PATH/ledger run --shared --wave W --`): each step runs
#                       through it
#   SUITE_MODES_JOBS    avant test --jobs of each step (default: the CPUs)
#   SUITE_MODES_SLICES  slices of the stress pass (default 3; 1: not split)
#   SUITE_MODES_STEPS   the steps to run, in order (default: all)
# Each pass's limit is tools/suite-limit.sh's for its mode (tests/limits.txt;
# the age passes take the stress mode's).
# A word of the runner that is `@CPUS@` becomes the CPUs the step uses
# (`--cpus @CPUS@`): SUITE_MODES_JOBS times a factor per step, since a test
# file starts compilers and children of its own beside the jobs, and the
# modes' files differ in how long they hold the jobs busy. The factors are
# the CPUs the steps used on average in the runs of the last two rounds at 16 jobs
# (stress1 20.5, stress2 13.6, stress3 12.4, plain 15.6, young 5.2, verify
# 8.1, nursery 12.1; stressx, the files that run alone, 1.0 whatever the
# jobs): stress1 150%, stress2 and stress3 90%, plain 100%, young 35%,
# verify 55%, nursery 80%; the age slices as the stress slices. At fewer jobs the same steps use relatively more
# (stress1 16.7 at 8 jobs: its files' own compilers do not shrink). A runner
# without the word is used as it is.
# Stdin from /dev/null.
set -u
step=""
if [ "${1:-}" = --step ]; then step=${2:-}; shift 2; fi
[ $# -eq 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1")
slices=${SUITE_MODES_SLICES:-3}
case "$slices" in ''|*[!0-9]*|0) echo "suite-modes.sh: SUITE_MODES_SLICES is a number from 1" >&2; exit 2 ;; esac
jobs=${SUITE_MODES_JOBS:-$(nproc 2> /dev/null || echo 2)}
runner=${SUITE_MODES_RUNNER:-}
age=${SUITE_MODES_STRESS_AGE:-16}
case "$age" in ''|*[!0-9]*) echo "suite-modes.sh: SUITE_MODES_STRESS_AGE is a number from 2 to 255" >&2; exit 2 ;; esac
# sliced NAME: NAME1 (one slice), or NAMEx and NAME1 to NAMEn.
sliced() {
  if [ "$slices" -gt 1 ]; then
    sl="${1}x"
    k=1; while [ "$k" -le "$slices" ]; do sl="$sl $1$k"; k=$((k + 1)); done
    echo "$sl"
  else echo "${1}1"; fi
}
stress_steps=$(sliced stress)
age_steps=$(sliced age)
all_steps="$stress_steps $age_steps plain young verify nursery"
# The long steps first, as the gate's list does.
steps=${SUITE_MODES_STEPS:-$all_steps}

# step_env STEP: the environment words of a step, step_args its avant test arguments.
step_env() {
  case "$1" in
    plain) echo "" ;;
    young) echo "AVANT_YOUNG_MB=1" ;;
    verify) echo "AVANT_GC_VERIFY=1" ;;
    nursery) echo "AVANT_NURSERY=0" ;;
    stress*) echo "AVANT_GC_STRESS=1" ;;
    age*) echo "AVANT_GC_STRESS=1 AVANT_GC_STRESS_AGE=$age" ;;
    *) return 1 ;;
  esac
}
step_args() {
  case "$1" in
    stressx|agex) echo "--only-exclusive" ;;
    stress[0-9]*) if [ "$slices" -gt 1 ]; then echo "--shard ${1#stress}/$slices --skip-exclusive"; else echo ""; fi ;;
    age[0-9]*) if [ "$slices" -gt 1 ]; then echo "--shard ${1#age}/$slices --skip-exclusive"; else echo ""; fi ;;
    *) echo "" ;;
  esac
}

# The CPUs a step uses, from the factors above.
step_cpus() {
  case "$1" in
    stressx|agex) echo 1; return ;;
    stress1|age1) f=150 ;;
    stress[0-9]*|age[0-9]*) f=90 ;;
    young) f=35 ;;
    verify) f=55 ;;
    nursery) f=80 ;;
    *) f=100 ;;
  esac
  echo $(( (jobs * f + 99) / 100 ))
}

do_step() {
  n=$1
  e=$(step_env "$n") || { echo "suite-modes.sh: no step $n" >&2; exit 2; }
  a=$(step_args "$n")
  [ -x bin/avant-c-llvm ] || { echo "suite-modes.sh: no C' (bin/avant-c-llvm) in $root" >&2; exit 2; }
  # shellcheck disable=SC2086
  lim=$(sh tools/suite-limit.sh $e 2> "$out/limit-$n.txt") || { echo "suite-modes.sh: $n: $(cat "$out/limit-$n.txt")" >&2; exit 2; }
  t=$out/tmp-$n; rm -rf "$t"; mkdir -p "$t"
  # The pass's own wall bound stays behind the runner's: avant test stops a
  # file by its process tree's CPU time, by a stall, and at the latest at
  # four times --file-limit on the clock, so a loaded machine finishes.
  # shellcheck disable=SC2086
  env -u AVANT_BACKEND -u AVANT_COMPILER -u AVANT_GC_STRESS_AGE TMPDIR="$t" $e timeout -k 10 "$((4 * lim + 120))" /usr/bin/time -p -o "$out/time-$n.txt" ./bin/avant-c-llvm test --jobs "$jobs" $a --file-limit "$lim" --junit "$out/junit-$n.xml" > "$out/suite-$n.log" 2>&1 < /dev/null
  rc=$?
  echo "rc=$rc" >> "$out/suite-$n.log"
  left=$(find "$t" -mindepth 1 | wc -l)
  [ "$left" -eq 0 ] && rmdir "$t"
  echo "$n $rc $left $lim" > "$out/step-$n.txt"
  [ $rc -eq 0 ] && [ "$left" -eq 0 ]
}

case "$step" in
  "") ;;
  *) do_step "$step"; exit $? ;;
esac
[ -e "$out" ] && { echo "suite-modes.sh: $out exists" >&2; exit 2; }
mkdir -p "$out" || exit 2
bad=0
for n in $steps; do
  if [ -n "$runner" ]; then
    words=$(printf '%s' "$runner" | sed "s/@CPUS@/$(step_cpus "$n")/g")
    # shellcheck disable=SC2086
    $words sh "$0" --step "$n" "$out" < /dev/null
  else sh "$0" --step "$n" "$out" < /dev/null; fi || bad=$((bad + 1))
done
: > "$out/summary.txt"
for n in $steps; do
  [ -f "$out/step-$n.txt" ] || { echo "$n: did not run" >> "$out/summary.txt"; bad=$((bad + 1)); continue; }
  read -r _ rc left lim < "$out/step-$n.txt"
  printf '%s: rc=%s %s %s tests=%s failures=%s left-in-tmp=%s limit=%s\n' "$n" "$rc" \
    "$(grep -E 'failed, .* passed' "$out/suite-$n.log" | tail -n 1)" "$(tr '\n' ' ' < "$out/time-$n.txt" 2> /dev/null | sed 's/ $//')" \
    "$(grep -o 'tests="[0-9]*"' "$out/junit-$n.xml" 2> /dev/null | head -n 1 | tr -dc '0-9')" "$(grep -o 'failures="[0-9]*"' "$out/junit-$n.xml" 2> /dev/null | head -n 1 | tr -dc '0-9')" "$left" "$lim" >> "$out/summary.txt"
done
# The depth check: the files the stress slices and the exclusive pass ran are
# the files the plain pass ran, each once.
# (from the log's `ok FILE` and `FAIL FILE` lines: a file that records no check under a mode, as the
# tools' shell tests do under a collector mode, has no suite in the JUnit file but still runs and reports)
names_of() { sed -n 's/^\(ok\|FAIL\) \(tests\/[^: ]*\.av\).*/\2/p' "$out/suite-$1.log" 2> /dev/null; }
names_of plain | LC_ALL=C sort > "$out/files-plain.txt" 2> /dev/null
for m in stress age; do
  case " $steps " in
    *" plain "*" $m"[0-9x]*|*" $m"[0-9x]*" plain "*)
      : > "$out/files-$m.txt"
      for n in $steps; do case "$n" in "$m"[0-9x]*) names_of "$n" >> "$out/files-$m.txt" ;; esac; done
      LC_ALL=C sort -o "$out/files-$m.txt" "$out/files-$m.txt"
      if [ -s "$out/files-plain.txt" ] && cmp -s "$out/files-plain.txt" "$out/files-$m.txt"; then
        echo "depth: the $m passes ran the $(wc -l < "$out/files-plain.txt") files of the plain pass, each once" >> "$out/summary.txt"
      else
        echo "depth: DIFFERENT, the $m passes' files differ from the plain pass's ($(LC_ALL=C comm -3 "$out/files-plain.txt" "$out/files-$m.txt" | tr -d '\t' | tr '\n' ' ' | cut -c1-300))" >> "$out/summary.txt"
        bad=$((bad + 1))
      fi ;;
  esac
done
# The start order of the suite against the plain pass's times (report only,
# as the final prints it): a lane that adds or slows a test file sees the
# stale order here, before its final, and rewrites the list with
# tools/test-order.sh --write.
if [ -s "$out/junit-plain.xml" ] && [ -f "$here/test-order.sh" ]; then
  sh "$here/test-order.sh" --check "$out/junit-plain.xml" 30 2>&1 | head -n 1 >> "$out/summary.txt"
fi
cat "$out/summary.txt"
[ "$(grep -c -v ': rc=0 .* left-in-tmp=0 \|^depth: the \(stress\|age\) passes ran\|^test order: ' "$out/summary.txt")" -eq 0 ] || bad=$((bad + 1))
if [ "$bad" -eq 0 ]; then echo "suite-modes: every pass is green"; exit 0; fi
echo "suite-modes: red"; exit 1
