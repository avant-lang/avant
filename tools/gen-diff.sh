#!/bin/sh
# The differential over generated programs: N programs from
# tests/gen/gen.av, each compiled --debug, --release and bare and each
# binary run plain and under AVANT_GC_STRESS=1, AVANT_YOUNG_MB=1,
# AVANT_GC_VERIFY=1, AVANT_NURSERY=0 and AVANT_GC_STRESS=1 with
# AVANT_GC_STRESS_AGE=16 (every object kept young and moved through its
# first 16 collections); every side must print the same
# stdout and give the same status and trap line, and a side that fails
# names its stage (front end, MIR verifier, emitter, LLVM, link, the
# compiler, a trap, a status, a signal, the time limit), so two sides
# failing at different stages disagree.
#
#   sh tools/gen-diff.sh N SEED OUT       (from anywhere inside the checkout)
#
# The programs are seeds SEED .. SEED+N-1: each one is reproduced by
#   avant run tests/gen/gendiff.av -- gen SEED FILE
# OUT gets summary.txt (the counts: programs, compiles, runs, agreements,
# refusals, compile failures, disagreements; the traps by kind; the
# programs using each feature), results.tsv (one line per program) and,
# for every program that is not an agreement, p<seed>/ with its source,
# its compile logs, each side's outputs and sides.txt. Each disagreement,
# and each program that fails to compile on every side past the front end,
# is then reduced (tests/gen/gendiff.av's reduce: whole statements and
# blocks removed, blocks unwrapped, while the same two sides still disagree
# in the same stages, or the compile still fails at its stage) into
# OUT/reduced/<seed>/reduced.av; GEN_REDUCE=0 skips that. When one of the
# two sides ran past its time limit, the candidates' runs get four times
# the other side's time (5 s at least), so a reduction takes minutes.
#
# Settings: GEN_COMPILER, the compiler under test (default bin/avant-c-llvm,
# C' of tools/letters.sh), which also builds the driver; GEN_JOBS, the
# programs checked at once (default: LEDGER_CPUS when ledger run granted
# CPUs, else 4); GEN_KEEP=1 keeps every program's directory;
# GEN_DRIVER_COMPILER and GEN_DRIVER_ROOT, the compiler and the AVANT_ROOT
# the driver is built with (default: GEN_COMPILER and the environment's);
# GEN_RUN_VMEM_KB, each run's address-space limit in KiB (default 8 GiB;
# 0 for none, as a runtime built with a sanitizer needs); GEN_STRESS16=0
# leaves out the sixth side (the suite's fixed sample does).
#
# Cost: about 3.7 CPU-seconds a program on this machine (three compiles in
# the verify mode, AVANT_VERIFY=1, and twelve runs; the bare binary is the
# --release one, byte for byte, and its runs are not repeated); about 2.9
# with GEN_STRESS16=0.
#
# Exit status: 0 when every program agrees; 1 when one disagrees, fails to
# compile on every side, or is refused; 2 on a usage or build error.
set -u
if [ $# -lt 3 ]; then
  sed -n '2,/^set -u/p' "$0" | sed '$d'
  exit 2
fi
n=$1; seed=$2; out=$3
top=$(git rev-parse --show-toplevel 2>/dev/null) || top=$(pwd)
cd "$top" || exit 2
compiler=${GEN_COMPILER:-bin/avant-c-llvm}
compiler=$(realpath -m "$compiler")
if [ ! -x "$compiler" ]; then
  echo "gen-diff: no compiler at $compiler (sh tools/letters.sh builds C')"; exit 2
fi
jobs=${GEN_JOBS:-${LEDGER_CPUS:-4}}
mkdir -p "$out" || exit 2
out=$(realpath -m "$out")
# The driver itself is built by GEN_DRIVER_COMPILER with GEN_DRIVER_ROOT as
# its AVANT_ROOT when they are set: a planted compiler or runtime under test
# then reaches only the generated programs, not the program judging them.
driver_compiler=${GEN_DRIVER_COMPILER:-$compiler}
if [ -n "${GEN_DRIVER_ROOT:-}" ]; then
  AVANT_ROOT=$GEN_DRIVER_ROOT "$driver_compiler" compile tests/gen/gendiff.av "$out/gendiff" --release > "$out/build.log" 2>&1
else
  "$driver_compiler" compile tests/gen/gendiff.av "$out/gendiff" --release > "$out/build.log" 2>&1
fi || {
  echo "gen-diff: the driver does not build: $out/build.log"; exit 2
}
AVANT_COMPILER=$compiler "$out/gendiff" diff "$n" "$seed" "$out" "$jobs" < /dev/null > "$out/diff.log" 2>&1
rc=$?
cat "$out/summary.txt" 2>/dev/null || cat "$out/diff.log"
if [ "${GEN_REDUCE:-1}" = 1 ] && [ -f "$out/results.tsv" ]; then
  # A disagreement's verdict names its sides (SIDE:STAGE vs SIDE:STAGE,...):
  # the first two are given to the reducer, which then does not run the
  # program on every side again.
  awk -F'\t' '$3 == "disagree" || $3 == "compile-failed" { d = $7; sub(/,.*/, "", d); sub(/ vs /, " ", d); if ($3 != "disagree" || d !~ /^[^ ]+:[^ ]+ [^ ]+:[^ ]+$/) d = ""; print $2, d }' "$out/results.tsv" | while read -r s pair; do
    d="$out/reduced/$s"
    mkdir -p "$d"
    # shellcheck disable=SC2086
    AVANT_COMPILER=$compiler "$out/gendiff" reduce "$out/p$s/g$s.av" "$d" $pair < /dev/null > "$d/log.txt" 2>&1
    echo "reduced $s: $(cat "$d/reduce.txt" 2>/dev/null || tail -1 "$d/log.txt")"
  done
fi
rm -f "$out/gendiff"
[ $rc -le 1 ] || exit 2
exit $rc
