#!/bin/sh
# The chaos runs: the threads fixtures built against the runtime's chaos
# copy (sh runtime/build.sh --sanitize=chaos: a random yield or short
# sleep at each lock, atomic, park and native transition of the task
# runtime, runtime/avant_chaos.h) and run many times under each collector
# mode, each run's stdout, stderr and status compared with its run golden
# (tests/goldens/runs/, as tools/run-goldens.sh compares them).
#
#   sh tools/chaos.sh [OPTION...] OUT [ROUNDS]
#
# Steps (--step, default all of them in order; each can run alone, so a
# campaign is split into runs of a few minutes):
#   build    the runtime's chaos copy (runtime/build/san/RUNTIME/)
#   compile  every program, once per build (--debug, --release), into
#            OUT/bin/RUNTIME/BUILD/
#   run      ROUNDS runs of every program x mode x build (default 200);
#            one row a run appended to OUT/runs.tsv
#   tests    ROUNDS runs (default 20) of each threads test file
#            (tests/cases/test_tasks.av, test_task_results.av,
#            test_threads.av, test_threads_llvm.av) under `avant test`,
#            whose compiles of the fixtures link the chaos copy; one row
#            a run in OUT/runs.tsv (build "test")
#   summary  OUT/summary.txt from OUT/runs.tsv: per program x mode x
#            build, the runs, failures, hangs and the seeds of the
#            failures and hangs
# Options:
#   --step STEP       one step
#   --modes LIST      collector modes, comma list of plain (none), young
#                     (AVANT_YOUNG_MB=1), verify (AVANT_GC_VERIFY=1),
#                     nursery (AVANT_NURSERY=0), stress (AVANT_GC_STRESS=1);
#                     default all five
#   --builds LIST     debug,release (default both)
#   --programs LIST   comma list of .av paths (default every
#                     tests/fixtures/threads/*.av with a main and a golden,
#                     but parallel_trap_order.av, whose trap lines follow
#                     the order in time, as run-goldens.sh skips it)
#   --first N         the first round's number (default 0): a later step
#                     with --first gets other seeds than an earlier one
# Settings (environment):
#   CHAOS_RUNTIME     chaos (default) or chaos-thread (the points under
#                     ThreadSanitizer, with tests/san/tsan.supp: a report,
#                     written to OUT/tsan/, is a failure; a stdout that
#                     tests/san/expected.txt expects to differ under
#                     thread is not)
#   CHAOS_COMPILER    the compiler (default bin/avant-c-llvm)
#   CHAOS_JOBS        runs at once (default 4)
#   CHAOS_LIMIT       seconds a run may take (default 180; 600 under
#                     stress); past it the run is a hang
#   CHAOS_SEED        mixed into every run's seed (default 0)
#   CHAOS_TEST_JOBS   --jobs of each `avant test` of the tests step
#                     (default 2); CHAOS_TEST_LIMIT its time limit
#                     (default 900 s)
#   CHAOS_YIELD, CHAOS_SLEEP, CHAOS_SLEEP_US
#                     passed as AVANT_CHAOS_YIELD, ... (the runtime's
#                     defaults when unset)
# Each run's seed (AVANT_CHAOS_SEED) is a function of CHAOS_SEED, the
# program, the mode, the build and the round, and is in its row; a failed
# or hung run keeps its stdout and stderr in OUT/fail/. Replay one with
#   cd EMPTY_DIR && AVANT_CHAOS_SEED=SEED [MODE_VAR=1] OUT/bin/RUNTIME/BUILD/NAME
# (a thread's order of arrival at its first point is the schedule's, so a
# seed makes a failure likely to repeat, not certain).
# runs.tsv columns: program, mode, build, round, seed, status, verdict
# (ok, fail, hang), seconds, why.
set -u
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)

mode_env() {
  case "$1" in
    plain) echo "" ;;
    young) echo "AVANT_YOUNG_MB=1" ;;
    verify) echo "AVANT_GC_VERIFY=1" ;;
    nursery) echo "AVANT_NURSERY=0" ;;
    stress) echo "AVANT_GC_STRESS=1" ;;
    *) echo "chaos: unknown mode $1" >&2; return 1 ;;
  esac
}
now() { date +%s.%N; }
secs() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%.2f", b - a }'; }
seed_of() { printf '%s' "$*" | cksum | cut -d' ' -f1; }

# One run: --one OUT PROGRAM MODE BUILD ROUND (xargs calls it).
if [ "${1:-}" = --one ]; then
  out=$2 p=$3 m=$4 b=$5 i=$6
  rt=${CHAOS_RUNTIME:-chaos}
  k=$(echo "$p" | sed 's|^tests/||; s|\.av$||')
  name=$(echo "$k" | tr / _)
  bin=$out/bin/$rt/$b/$name
  G=$root/tests/goldens/runs
  seed=$(seed_of "${CHAOS_SEED:-0}:$p:$m:$b:$i")
  limit=${CHAOS_LIMIT:-180}
  [ "$m" = stress ] && limit=${CHAOS_LIMIT:-600}
  d=$out/work/$name.$m.$b.$i
  rm -rf "$d"
  mkdir -p "$d/run" "$d/tmp"
  envw=$(mode_env "$m")
  tsan=""
  [ "$rt" = chaos-thread ] && tsan="TSAN_OPTIONS=log_path=$out/tsan/$name.$m.$b.$i:exitcode=0:second_deadlock_stack=1:suppressions=$root/tests/san/tsan.supp"
  t0=$(now)
  # shellcheck disable=SC2086 # envw and tsan are words
  (cd "$d/run" && exec env -u AVANT_CHAOS_VERBOSE TMPDIR="$d/tmp" AVANT_CHAOS_SEED="$seed" \
    ${CHAOS_YIELD:+AVANT_CHAOS_YIELD=$CHAOS_YIELD} ${CHAOS_SLEEP:+AVANT_CHAOS_SLEEP=$CHAOS_SLEEP} \
    ${CHAOS_SLEEP_US:+AVANT_CHAOS_SLEEP_US=$CHAOS_SLEEP_US} $envw $tsan \
    timeout -k 5 "$limit" "$bin" > "$d/out" 2> "$d/err" < /dev/null)
  rc=$?
  t1=$(now)
  want=$(awk -v p="$p" '$1 == p { print $2 }' "$G/status.txt")
  why=""
  verdict=ok
  if [ $rc -eq 124 ] || [ $rc -eq 137 ]; then
    verdict=hang
    why="no end in ${limit}s"
  else
    [ "$rc" = "$want" ] || why="status $rc, golden $want"
    cmp -s "$d/out" "$G/$k.out" || why="$why${why:+, }stdout"
    if [ -f "$G/$k.err" ]; then
      cmp -s "$d/err" "$G/$k.err" || why="$why${why:+, }stderr"
    else
      [ -s "$d/err" ] && why="$why${why:+, }stderr"
    fi
    # A check the instrumented runtime cannot pass by its construction
    # (tests/san/expected.txt's thread lines: the program measures its
    # resident set, which ThreadSanitizer's shadow memory grows).
    if [ -n "$tsan" ] && [ "$why" = stdout ] && grep -q "^thread $p stdout\$" "$root/tests/san/expected.txt"; then
      why=""
    fi
    if [ -n "$tsan" ] && ls "$out/tsan/$name.$m.$b.$i".* > /dev/null 2>&1; then
      why="$why${why:+, }tsan report"
    fi
    [ -n "$why" ] && verdict=fail
  fi
  if [ "$verdict" != ok ]; then
    mkdir -p "$out/fail"
    head -c 65536 "$d/out" > "$out/fail/$name.$m.$b.$i.$seed.out"
    head -c 65536 "$d/err" > "$out/fail/$name.$m.$b.$i.$seed.err"
  fi
  rm -rf "$d"
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$p" "$m" "$b" "$i" "$seed" "$rc" "$verdict" "$(secs "$t0" "$t1")" "$why" >> "$out/runs.tsv"
  exit 0
fi

# One run of a test file: --one-test OUT FILE ROUND.
if [ "${1:-}" = --one-test ]; then
  out=$2 f=$3 i=$4
  rt=${CHAOS_RUNTIME:-chaos}
  name=$(basename "$f" .av)
  seed=$(seed_of "${CHAOS_SEED:-0}:$f:test:$i")
  d=$out/work/$name.test.$i
  rm -rf "$d"
  mkdir -p "$d/tmp"
  comp=$(realpath -m "${CHAOS_COMPILER:-$root/bin/avant-c-llvm}")
  t0=$(now)
  (cd "$root" && exec env -u AVANT_CHAOS_VERBOSE TMPDIR="$d/tmp" AVANT_RUNTIME_SANITIZE="$rt" AVANT_CHAOS_SEED="$seed" \
    AVANT_COMPILER="$comp" timeout -k 5 "${CHAOS_TEST_LIMIT:-900}" "$comp" test --jobs "${CHAOS_TEST_JOBS:-2}" "$f" > "$d/log" 2>&1 < /dev/null)
  rc=$?
  t1=$(now)
  verdict=ok
  why=""
  if [ $rc -eq 124 ] || [ $rc -eq 137 ]; then
    verdict=hang; why="no end in ${CHAOS_TEST_LIMIT:-900}s"
  elif [ $rc -ne 0 ]; then
    verdict=fail; why="avant test exited $rc"
  fi
  if [ "$verdict" != ok ]; then
    mkdir -p "$out/fail"
    head -c 262144 "$d/log" > "$out/fail/$name.test.$i.$seed.log"
  fi
  rm -rf "$d"
  printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$f" plain test "$i" "$seed" "$rc" "$verdict" "$(secs "$t0" "$t1")" "$why" >> "$out/runs.tsv"
  exit 0
fi

step=all
modes=plain,young,verify,nursery,stress
builds=debug,release
programs=""
first=0
while [ $# -gt 0 ]; do
  case "$1" in
    --step) step=$2; shift 2 ;;
    --modes) modes=$2; shift 2 ;;
    --builds) builds=$2; shift 2 ;;
    --programs) programs=$2; shift 2 ;;
    --first) first=$2; shift 2 ;;
    -h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
    -*) echo "chaos: unknown option $1" >&2; exit 2 ;;
    *) break ;;
  esac
done
[ $# -ge 1 ] || { echo "usage: sh tools/chaos.sh [--step STEP] [--modes LIST] [--builds LIST] [--programs LIST] [--first N] OUT [ROUNDS]" >&2; exit 2; }
out=$(realpath -m "$1")
rounds=${2:-}
case "$out/" in "$root"/*) echo "chaos: OUT must be outside the checkout" >&2; exit 2 ;; esac
mkdir -p "$out/work" "$out/tsan" || exit 2
rt=${CHAOS_RUNTIME:-chaos}
case "$rt" in chaos|chaos-thread) ;; *) echo "chaos: CHAOS_RUNTIME is chaos or chaos-thread" >&2; exit 2 ;; esac
comp=$(realpath -m "${CHAOS_COMPILER:-$root/bin/avant-c-llvm}")
jobs=${CHAOS_JOBS:-4}
G=$root/tests/goldens/runs

if [ -z "$programs" ]; then
  for f in "$root"/tests/fixtures/threads/*.av; do
    p=${f#"$root"/}
    case "$p" in tests/fixtures/threads/parallel_trap_order.av) continue ;; esac
    grep -q '^fn main' "$f" || continue
    k=$(echo "$p" | sed 's|^tests/||; s|\.av$||')
    [ -f "$G/$k.out" ] || continue
    programs="$programs${programs:+,}$p"
  done
fi
plist=$(echo "$programs" | tr ',' ' ')
mlist=$(echo "$modes" | tr ',' ' ')
blist=$(echo "$builds" | tr ',' ' ')
for m in $mlist; do mode_env "$m" > /dev/null || exit 2; done

do_build() {
  t0=$(now)
  sh "$root/runtime/build.sh" --sanitize="$rt" > "$out/build-$rt.log" 2>&1 || { echo "chaos: the runtime's $rt copy did not build ($out/build-$rt.log)" >&2; exit 1; }
  echo "build: runtime/build/san/$rt in $(secs "$t0" "$(now)")s"
}

do_compile() {
  t0=$(now)
  bad=0
  for b in $blist; do
    mkdir -p "$out/bin/$rt/$b"
    for p in $plist; do
      name=$(echo "$p" | sed 's|^tests/||; s|\.av$||' | tr / _)
      env AVANT_RUNTIME_SANITIZE="$rt" TMPDIR="$out/work" timeout -k 10 300 "$comp" compile "$root/$p" "$out/bin/$rt/$b/$name" "--$b" \
        > "$out/bin/$rt/$b/$name.clog" 2>&1 < /dev/null || { echo "chaos: $p --$b did not compile ($out/bin/$rt/$b/$name.clog)" >&2; bad=1; }
    done
  done
  echo "compile: $(echo "$plist" | wc -w) programs x $(echo "$blist" | wc -w) builds in $(secs "$t0" "$(now)")s"
  [ $bad -eq 0 ] || exit 1
}

do_run() {
  n=${rounds:-200}
  t0=$(now)
  touch "$out/runs.tsv"
  before=$(wc -l < "$out/runs.tsv")
  i=$first
  last=$((first + n))
  : > "$out/work/jobs"
  while [ $i -lt $last ]; do
    for m in $mlist; do
      for b in $blist; do
        for p in $plist; do
          echo "$p $m $b $i" >> "$out/work/jobs"
        done
      done
    done
    i=$((i + 1))
  done
  # shellcheck disable=SC2016
  xargs -P "$jobs" -L 1 sh -c 'exec sh "$0" --one "$1" "$2" "$3" "$4" "$5"' "$root/tools/chaos.sh" "$out" < "$out/work/jobs"
  after=$(wc -l < "$out/runs.tsv")
  t=$(secs "$t0" "$(now)")
  echo "run: $((after - before)) runs in ${t}s ($(awk -v t="$t" -v n="$((after - before))" -v j="$jobs" 'BEGIN { if (n > 0) printf "%.3f", t * j / n }') s a run at $jobs at once)"
}

do_tests() {
  n=${rounds:-20}
  t0=$(now)
  : > "$out/work/tjobs"
  i=$first
  while [ $i -lt $((first + n)) ]; do
    for f in tests/cases/test_tasks.av tests/cases/test_task_results.av tests/cases/test_threads.av tests/cases/test_threads_llvm.av; do
      echo "$f $i" >> "$out/work/tjobs"
    done
    i=$((i + 1))
  done
  # shellcheck disable=SC2016
  xargs -P "$jobs" -L 1 sh -c 'exec sh "$0" --one-test "$1" "$2" "$3"' "$root/tools/chaos.sh" "$out" < "$out/work/tjobs"
  echo "tests: $(wc -l < "$out/work/tjobs") runs in $(secs "$t0" "$(now)")s"
}

do_summary() {
  [ -f "$out/runs.tsv" ] || { echo "chaos: no runs in $out" >&2; exit 1; }
  awk -F '\t' '
    { key = $1 "\t" $2 "\t" $3; if (!(key in runs)) order[++n] = key; runs[key]++; t[key] += $8
      if ($7 == "fail") { fail[key]++; seeds[key] = seeds[key] " f:" $5 }
      if ($7 == "hang") { hang[key]++; seeds[key] = seeds[key] " h:" $5 }
      R++; F += ($7 == "fail"); H += ($7 == "hang"); T += $8 }
    END {
      printf "%-48s %-8s %-8s %6s %6s %6s %8s  %s\n", "program", "mode", "build", "runs", "fails", "hangs", "s/run", "seeds"
      for (i = 1; i <= n; i++) { k = order[i]; split(k, a, "\t")
        printf "%-48s %-8s %-8s %6d %6d %6d %8.2f %s\n", a[1], a[2], a[3], runs[k], fail[k] + 0, hang[k] + 0, t[k] / runs[k], seeds[k] }
      printf "total: %d runs, %d failures, %d hangs, %.1f run-seconds\n", R, F, H, T }' "$out/runs.tsv" > "$out/summary.txt"
  tail -n 1 "$out/summary.txt"
}

case "$step" in
  build) do_build ;;
  compile) do_compile ;;
  run) do_run ;;
  tests) do_tests ;;
  summary) do_summary ;;
  all) do_build; do_compile; do_run; do_summary ;;
  *) echo "chaos: unknown step $step" >&2; exit 2 ;;
esac
