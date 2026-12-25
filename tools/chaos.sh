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
#   CHAOS_LIMIT       seconds of CPU time a run's process tree may use
#                     (default 180; 600 under stress); a run that uses
#                     them, or whose tree does not move (no CPU time used,
#                     no process started or ended) for that long or 300 s,
#                     whichever is less, or that runs four times that long
#                     on the clock, is a hang, as the test runner bounds a
#                     test file. CPU time, not the wall clock: on a
#                     machine loaded to several processes a CPU a run takes
#                     that many times longer, and a wall bound read slow
#                     runs as hangs.
#   CHAOS_SEED        mixed into every run's seed (default 0)
#   CHAOS_TEST_JOBS   --jobs of each `avant test` of the tests step
#                     (default 2); CHAOS_TEST_LIMIT its bound, as
#                     CHAOS_LIMIT's (default 900 s of CPU time)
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
# Programs whose stderr golden names the thread stack size run under an
# explicit 8 MiB limit, matching tools/run-goldens.sh (GitHub Actions runners
# default to a 16 MiB stack limit while most Linux hosts default to 8 MiB).
stack_of() {
  case "$1" in
    tests/fixtures/heap/stack_overflow.av | tests/fixtures/heap/stack_overflow_clone.av | \
      tests/fixtures/threads/stack_overflow_task.av | tests/fixtures/ffi/stack_overflow_thread.av | \
      tests/fixtures/ffi/stack_overflow_thread_leaf.av | tests/fixtures/ffi/stack_overflow_thread_spawn.av) echo 8192 ;;
  esac
}
now() { date +%s.%N; }
secs() { awk -v a="$1" -v b="$2" 'BEGIN { printf "%.2f", b - a }'; }
seed_of() { printf '%s' "$*" | cksum | cut -d' ' -f1; }

# The CPU time of PID's process tree in clock ticks (each process's own,
# and its children's that it has waited for) and the tree's members, as
# "TICKS PID,PID,...". A process gone meanwhile counts nothing.
tree_cpu() {
  bw_t=0 bw_mark="" bw_todo=$1
  while :; do
    # shellcheck disable=SC2086 # the pids are words
    set -- $bw_todo
    [ $# -gt 0 ] || break
    bw_p=$1
    shift
    bw_todo=$*
    bw_st=$(cat "/proc/$bw_p/stat" 2> /dev/null) || continue
    # The fields after the command's name (which may hold spaces).
    bw_st=${bw_st##*) }
    # shellcheck disable=SC2086 # the fields are words
    set -- $bw_st
    [ $# -ge 15 ] || continue
    shift 11
    bw_t=$((bw_t + $1 + $2 + $3 + $4))
    bw_mark="$bw_mark,$bw_p"
    bw_kids=$(cat /proc/"$bw_p"/task/*/children 2> /dev/null)
    bw_todo="$bw_todo $bw_kids"
  done
  echo "$bw_t $bw_mark"
}

# Stops PID's process tree: TERM, then KILL what is left after 5 s.
tree_stop() {
  bw_spid=$1
  bw_pids=$(tree_cpu "$bw_spid" | cut -d' ' -f2 | tr ',' ' ')
  # shellcheck disable=SC2086 # pids are words
  [ -n "$bw_pids" ] && kill -TERM $bw_pids 2> /dev/null
  bw_k=0
  while [ $bw_k -lt 50 ] && kill -0 "$bw_spid" 2> /dev/null; do
    sleep 0.1
    bw_k=$((bw_k + 1))
  done
  # shellcheck disable=SC2086 # pids are words
  [ -n "$bw_pids" ] && kill -KILL $bw_pids 2> /dev/null
}

# Waits for the run PID (a child of this shell) under a bound of LIMIT
# seconds (CHAOS_LIMIT's rule, above); its status is the run's, and
# bound_why says why the run was stopped ("" when it ended by itself).
bound_wait() {
  bw_pid=$1
  bw_lim=$2
  bw_stall=$bw_lim
  [ "$bw_stall" -gt 300 ] && bw_stall=300
  bw_hz=$(getconf CLK_TCK 2> /dev/null || echo 100)
  bound_why=""
  bw_start=$(date +%s)
  bw_moved=$bw_start
  bw_last=""
  bw_nap=0.02
  while kill -0 "$bw_pid" 2> /dev/null; do
    sleep "$bw_nap"
    case "$bw_nap" in 0.02) bw_nap=0.05 ;; 0.05) bw_nap=0.1 ;; 0.1) bw_nap=0.25 ;; 0.25) bw_nap=0.5 ;; *) bw_nap=1 ;; esac
    [ "$bw_nap" = 1 ] || continue
    bw_now_s=$(date +%s)
    bw_cur=$(tree_cpu "$bw_pid")
    [ "$bw_cur" = "$bw_last" ] || { bw_last=$bw_cur; bw_moved=$bw_now_s; }
    bw_ticks=${bw_cur%% *}
    if [ "$bw_ticks" -ge $((bw_lim * bw_hz)) ]; then
      bound_why="used ${bw_lim}s of CPU time"
    elif [ $((bw_now_s - bw_moved)) -ge "$bw_stall" ]; then
      bound_why="did not move for ${bw_stall}s"
    elif [ $((bw_now_s - bw_start)) -ge $((4 * bw_lim)) ]; then
      bound_why="no end in $((4 * bw_lim))s, four times the limit"
    fi
    if [ -n "$bound_why" ]; then
      tree_stop "$bw_pid"
      break
    fi
  done
  wait "$bw_pid"
}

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
  stk=$(stack_of "$p")
  tsan=""
  [ "$rt" = chaos-thread ] && tsan="TSAN_OPTIONS=log_path=$out/tsan/$name.$m.$b.$i:exitcode=0:second_deadlock_stack=1:suppressions=$root/tests/san/tsan.supp"
  t0=$(now)
  if [ -n "$stk" ] && ! (ulimit -s "$stk") 2> /dev/null; then
    : > "$d/out"
    printf 'chaos: cannot set stack limit to %s KiB\n' "$stk" > "$d/err"
    rc=1
    bound_why=""
  else
    # shellcheck disable=SC2086 # envw and tsan are words
    (cd "$d/run" && { [ -z "$stk" ] || ulimit -s "$stk"; } && exec env -u AVANT_CHAOS_VERBOSE TMPDIR="$d/tmp" AVANT_CHAOS_SEED="$seed" \
      ${CHAOS_YIELD:+AVANT_CHAOS_YIELD=$CHAOS_YIELD} ${CHAOS_SLEEP:+AVANT_CHAOS_SLEEP=$CHAOS_SLEEP} \
      ${CHAOS_SLEEP_US:+AVANT_CHAOS_SLEEP_US=$CHAOS_SLEEP_US} $envw $tsan \
      "$bin" > "$d/out" 2> "$d/err" < /dev/null) &
    bound_wait $! "$limit"
    rc=$?
  fi
  t1=$(now)
  want=$(awk -v p="$p" '$1 == p { print $2 }' "$G/status.txt")
  why=""
  verdict=ok
  if [ -n "$bound_why" ]; then
    verdict=hang
    why=$bound_why
  else
    [ "$rc" = "$want" ] || why="status $rc, golden $want"
    cmp -s "$d/out" "$G/$k.out" || why="$why${why:+, }stdout"
    if [ -f "$G/$k.err" ]; then
      awk '
        /^  backtrace:$/ { in_bt = 1; next }
        in_bt && /^    #/ { next }
        { in_bt = 0; print }
      ' "$d/err" > "$d/err.norm"
      cmp -s "$d/err.norm" "$G/$k.err" || why="$why${why:+, }stderr"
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
    AVANT_COMPILER="$comp" "$comp" test --jobs "${CHAOS_TEST_JOBS:-2}" "$f" > "$d/log" 2>&1 < /dev/null) &
  bound_wait $! "${CHAOS_TEST_LIMIT:-900}"
  rc=$?
  t1=$(now)
  verdict=ok
  why=""
  if [ -n "$bound_why" ]; then
    verdict=hang; why=$bound_why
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
