#!/bin/sh
# san-suite.sh — the suite and the program corpora under an instrumented
# runtime: every report a sanitizer makes, grouped by site.
#
#   sh tools/san-suite.sh OUT MODE        (from the checkout root)
#
# MODE is address (AddressSanitizer and LeakSanitizer), undefined
# (UndefinedBehaviorSanitizer) or thread (ThreadSanitizer). The runtime is
# built with that instrumentation (runtime/build.sh --sanitize=MODE) and
# every program the steps compile links it (AVANT_RUNTIME_SANITIZE=MODE);
# the programs' own code and the compiler are not instrumented. The
# sanitizers write each process's reports into OUT/reports/STEP/ (their
# log_path), not on the program's standard error, and a report changes no
# exit status (a memory error still stops the process): the steps' own
# verdicts are the programs' behaviour, the reports are read apart. The
# steps, in order (SAN_SUITE_STEPS to choose):
#
#   build     the instrumented runtime
#   suite     address, undefined: `avant test` over every test file;
#             thread: the test files that run tasks, channels, gates and
#             the pool (SAN_THREAD_TESTS), the gate hammer's pool sizes
#             among them, the HTTP server's several-loop tests, and the
#             heap matrix's threaded cells (test_heap_atomic.av: two threads
#             meeting each word the collector's mutator paths change without
#             a common lock), the threaded cells in Avant alone
#             (test_heap_tasks.av: tasks of ordinary code meeting those
#             words, with no C of their own), and the fault table with the
#             crash paths (test_os_faults.av: its fault handlers must end
#             the program under this runtime's own exit too)
#   goldens   the run goldens' examples and fixtures (tools/run-goldens.sh,
#             compared with their goldens) plain, then under
#             AVANT_GC_VERIFY=1 and under AVANT_GC_STRESS=1 (three steps:
#             goldens, goldens-verify, goldens-stress); thread: the
#             threads set only
#   la        the LangArena programs (tools/la-modes.sh) plain and under
#             AVANT_GC_VERIFY=1 (address, undefined)
#   self      the compiler built against the instrumented runtime
#             (OUT/avant-san-MODE), then writing the compiler's LLVM IR
#             with a collection at every allocation (AVANT_GC_STRESS=1, as
#             tools/d-stress.sh), compared with the one C' writes
#             (address, undefined)
#
# Suppressions: tests/san/lsan.supp, ubsan.supp and tsan.supp, each line
# with its reason in words above it; a report they match is counted
# apart ("suppressed"). A check that cannot pass with an instrumented
# runtime (a test that puts its own malloc or clock in front of the C
# library's, which the sanitizer's own replaces; one that measures the
# resident set, which the sanitizer's shadow and quarantine grow) is
# listed in tests/san/expected.txt (`MODE FILE TEXT`: the failed checks of
# FILE whose name holds TEXT, a golden's differing part for a program;
# MODE `*` for every mode), its reason above it: the suite step is green
# when every failed check is listed there, and the listed ones that
# failed are counted. OUT/summary.txt has one line per step (its
# verdict, its time), then tools/san-report.py's table of every report
# left, by site. Each step is one run of SAN_SUITE_RUNNER (the lock
# runner's command words, as tools/suite-modes.sh's SUITE_MODES_RUNNER),
# each under about ten minutes on this machine. A word of the runner that
# is `@CPUS@` becomes the CPUs the step uses (`--cpus @CPUS@`), so the shared
# budget counts each step as it is and not the busiest one: the build 3
# (make's jobs; 2.3 to 2.9 measured), the suite SAN_SUITE_JOBS (12.3 to 17.1
# used at 16; the thread mode's six files 2, 1.6 to 1.7 used), the goldens
# SAN_SUITE_JOBS (their own pool, 7.1 to 12.4 used at 16), la half of
# SAN_SUITE_JOBS rounded up (4.9 to 7.5 used at 16: its programs are short),
# self 1 (0.94 to 1.0: one compile). A runner without the word is used as it is.
#
# Environment:
#   SAN_SUITE_RUNNER  the runner's command words for each step
#   SAN_SUITE_JOBS    test processes at once, also the goldens' and the
#                     programs' (default: half the CPUs)
#   SAN_SUITE_STEPS   the steps (default: those of MODE, above)
#   SAN_THREAD_TESTS  the thread mode's test files
#   SAN_SYMBOLIZER    the llvm-symbolizer the sanitizers name frames with
#                     (default: the one beside the runtime's clang, else on
#                     the PATH; the build step is red without one)
#   SAN_SUITE_CODE=1  the programs' own code instrumented too
#                     (AVANT_CODE_SANITIZE=MODE; address and thread)
# Set for the steps of address and thread (the caller's value is replaced):
# GEN_RUN_VMEM_KB=0, since an instrumented runtime reserves terabytes of
# address space and cannot start under the 8 GiB cap the generated
# programs' differential puts on each program otherwise.
#
# Status 0 when every step's programs behaved and no report is left, 1
# otherwise, 2 on a usage error. C' (bin/avant-c-llvm) must be built.
# Stdin from /dev/null.
set -u
step=""
if [ "${1:-}" = --step ]; then step=${2:-}; shift 2; fi
[ $# -eq 2 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1")
mode=$2
case "$mode" in
  address) all="build suite goldens goldens-verify goldens-stress la self" ;;
  undefined) all="build suite goldens goldens-verify goldens-stress la self" ;;
  thread) all="build suite goldens goldens-verify goldens-stress" ;;
  *) echo "san-suite.sh: MODE is address, undefined or thread" >&2; exit 2 ;;
esac
steps=${SAN_SUITE_STEPS:-$all}
jobs=${SAN_SUITE_JOBS:-$(( $(nproc 2> /dev/null || echo 2) / 2 ))}
[ "$jobs" -ge 1 ] || jobs=1
runner=${SAN_SUITE_RUNNER:-}
thread_tests=${SAN_THREAD_TESTS:-tests/cases/test_tasks.av tests/cases/test_task_results.av tests/cases/test_threads.av tests/cases/test_threads_llvm.av tests/cases/test_std_http.av tests/cases/test_heap_atomic.av tests/cases/test_heap_tasks.av tests/cases/test_os_faults.av tests/cases/test_ffi_callback_stress.av tests/cases/test_ffi_gc_concurrency.av tests/cases/test_perf_primitives.av tests/cases/test_enum_adt.av tests/cases/test_ffi_blocking.av tests/cases/test_ffi_net_ergonomics.av tests/cases/test_reliability_hardening.av tests/cases/test_security_hardening.av}
supp=$root/tests/san

# The sanitizers' settings, for every process of a step (rep: the step's
# report directory). The runtime's own signal handlers stay in place (the
# crash and stack-overflow tests check what they print), a huge malloc
# returns null as it does unsanitized (the C boundary's tests ask for one
# on purpose), and AddressSanitizer keeps a small quarantine (its default
# 256 MiB per process times the suite's processes fills the machine).
san_env() {
  rep=$1
  sig="handle_segv=0:handle_sigbus=0:handle_sigfpe=0:handle_sigill=0:handle_abort=0${sym:+:external_symbolizer_path=$sym}"
  case "$mode" in
    address)
      echo "ASAN_OPTIONS=log_path=$rep/asan:$sig:allocator_may_return_null=1:detect_stack_use_after_return=0:quarantine_size_mb=16:malloc_context_size=12:detect_leaks=1"
      echo "LSAN_OPTIONS=suppressions=$supp/lsan.supp:print_suppressions=1:exitcode=0" ;;
    undefined)
      echo "UBSAN_OPTIONS=log_path=$rep/ubsan:$sig:print_stacktrace=1:halt_on_error=0:suppressions=$supp/ubsan.supp" ;;
    thread)
      echo "TSAN_OPTIONS=log_path=$rep/tsan:$sig:allocator_may_return_null=1:exitcode=0:second_deadlock_stack=1:suppressions=$supp/tsan.supp:print_suppressions=1" ;;
  esac
}

# The symbolizer that names a report's frames: llvm-symbolizer beside the
# runtime's clang, else on the PATH. A sanitizer without one falls back on
# addr2line, whose warnings about LLVM's line tables land on the program's
# own standard error (a test that reads its child's error lines then
# fails), and a report with no names matches no suppression: the build
# step is red without one.
# SAN_SYMBOLIZER names another.
sym=${SAN_SYMBOLIZER:-$(dirname "$(sh runtime/build.sh --cc 2> /dev/null)")/llvm-symbolizer}
[ -x "$sym" ] || sym=$(command -v llvm-symbolizer 2> /dev/null) || sym=""

# The CPUs a step uses (the comment on SAN_SUITE_RUNNER has the measures).
step_cpus() {
  case "$1" in
    build) echo 3 ;;
    suite) if [ "$mode" = thread ] && [ "$jobs" -gt 2 ]; then echo 2; else echo "$jobs"; fi ;;
    goldens|goldens-verify|goldens-stress) echo "$jobs" ;;
    la) echo $(( (jobs + 1) / 2 )) ;;
    *) echo 1 ;;
  esac
}

do_step() {
  n=$1
  rep=$out/reports/$n
  rm -rf "$rep" "$out/tmp-$n"; mkdir -p "$rep" "$out/tmp-$n"
  t=$out/tmp-$n
  set -- TMPDIR="$t"
  for w in $(san_env "$rep"); do set -- "$@" "$w"; done
  export AVANT_RUNTIME_SANITIZE="$mode"
  # The generated programs' differential caps each program's address space
  # (GEN_RUN_VMEM_KB); an address or thread runtime reserves terabytes of
  # shadow at its start and cannot start under any cap, so the cap is lifted
  # for those modes, whatever the caller set.
  case "$mode" in address|thread) export GEN_RUN_VMEM_KB=0 ;; esac
  if [ "${SAN_SUITE_CODE:-0}" = 1 ] && [ "$mode" != undefined ]; then export AVANT_CODE_SANITIZE="$mode"; fi
  log=$out/$n.log
  start=$(date +%s)
  case "$n" in
    build)
      if [ -z "$sym" ]; then echo "san-suite.sh: no llvm-symbolizer beside $(sh runtime/build.sh --cc 2> /dev/null) or on the PATH: a report would name no function, and match no suppression (tools/install-llvm.sh installs one)" > "$log"; ( exit 1 )
      else echo "symbolizer: $sym" > "$log"; sh runtime/build.sh --sanitize="$mode" >> "$log" 2>&1; fi ;;
    suite)
      files=""
      [ "$mode" = thread ] && files=$thread_tests
      # shellcheck disable=SC2086
      env -u AVANT_BACKEND -u AVANT_COMPILER "$@" ./bin/avant-c-llvm test --jobs "$jobs" --junit "$out/junit-$n.xml" $files > "$log" 2>&1 ;;
    goldens|goldens-verify|goldens-stress)
      ge=""
      case "$n" in goldens-verify) ge=AVANT_GC_VERIFY=1 ;; goldens-stress) ge=AVANT_GC_STRESS=1 ;; esac
      sets=examples,fixtures
      [ "$mode" = thread ] && sets=threads
      # The goldens' runner passes GOLDEN_ENV to each compile and run.
      env -u AVANT_BACKEND "$@" GOLDEN_JOBS="$jobs" GOLDEN_ENV="$ge" GOLDEN_OUT="$out/goldens-$n" sh tools/run-goldens.sh --set "$sets" > "$log" 2>&1 ;;
    la)
      env -u AVANT_BACKEND "$@" LA_MODES="plain AVANT_GC_VERIFY=1" LA_MODES_JOBS="$jobs" sh tools/la-modes.sh "$out/la" > "$log" 2>&1 ;;
    self)
      # The compiler against the instrumented runtime, built by C' as the
      # letters build D'; then that compiler writes the compiler's LLVM IR
      # with a collection at every allocation (AVANT_GC_STRESS=1, the
      # compiler's whole heap traffic, as tools/d-stress.sh), which must be
      # the one C' writes, byte for byte (the fixed point's comparison: the
      # executables' would differ by the instrumented runtime alone). It
      # takes C′'s record of the library it reads, so the source paths
      # it writes are C′'s.
      san_c=$out/avant-san-$mode
      env -u AVANT_BACKEND -u AVANT_ROOT AVANT_VERIFY=1 TMPDIR="$t" ./bin/avant-c-llvm compile compiler/main.av "$san_c" --debug --cpu=baseline runtime/build/avant_llvm.o > "$log" 2>&1 &&
        cp bin/avant-c-llvm.versions.txt "$san_c.versions.txt" &&
        env -u AVANT_BACKEND -u AVANT_ROOT TMPDIR="$t" ./bin/avant-c-llvm __emit-ll compiler/main.av "$out/main-c.ll" >> "$log" 2>&1 &&
        env -u AVANT_BACKEND -u AVANT_ROOT "$@" AVANT_GC_STRESS=1 "$san_c" __emit-ll compiler/main.av "$out/main-san.ll" >> "$log" 2>&1 &&
        cmp "$out/main-c.ll" "$out/main-san.ll" >> "$log" 2>&1 && echo "self: the IR the instrumented compiler writes under stress is the one C' writes" >> "$log"
      rc=$?
      rm -f "$out/main-c.ll" "$out/main-san.ll"
      ( exit $rc ) ;;
    *) echo "san-suite.sh: no step $n" >&2; exit 2 ;;
  esac
  rc=$?
  if [ "$n" != build ] && [ "$n" != self ] && [ "$n" != la ] && [ $rc -ne 0 ]; then
    # Every failed check listed for this mode: the step is green (a test
    # file's failed check, FILE NAME; a golden's difference, PROGRAM WHAT).
    { sed -n 's/^  ● \(tests\/[^ ]*\.av\) › \(.*\)$/\1 \2/p' "$log"
      sed -n 's/^DIFFERENT \([^:]*\): \(.*\)$/\1 \2/p' "$log"; } > "$out/failed-$n.txt"
    awk -v m="$mode" 'FILENAME == ARGV[1] { if ($0 !~ /^[ \t]*(#|$)/ && ($1 == m || $1 == "*")) { f[++k] = $2; x = $0; sub(/^[^ ]+ [^ ]+ /, "", x); t[k] = x }; next }
      { ok = 0; file = $1; name = $0; sub(/^[^ ]+ /, "", name)
        for (i = 1; i <= k; i++) if (f[i] == file && index(name, t[i]) > 0) ok = 1
        if (ok) known++; else { print "unexpected: " $0; bad++ } }
      END { print "expected failures: " known + 0 ", unexpected: " bad + 0; exit bad > 0 }' "$supp/expected.txt" "$out/failed-$n.txt" > "$out/expected-$n.txt"
    erc=$?
    cat "$out/expected-$n.txt" >> "$log"
    [ -s "$out/failed-$n.txt" ] && [ $erc -eq 0 ] && rc=0
  fi
  end=$(date +%s)
  echo "rc=$rc" >> "$log"
  left=$(find "$t" -mindepth 1 2> /dev/null | wc -l)
  [ "$left" -eq 0 ] && rmdir "$t"
  echo "$n $rc $((end - start)) $(find "$rep" -type f | wc -l) $left" > "$out/step-$n.txt"
  [ $rc -eq 0 ]
}

case "$step" in
  "") ;;
  *) do_step "$step"; exit $? ;;
esac
[ -x bin/avant-c-llvm ] || { echo "san-suite.sh: no C' (bin/avant-c-llvm) in $root" >&2; exit 2; }
[ -e "$out" ] && { echo "san-suite.sh: $out exists" >&2; exit 2; }
mkdir -p "$out/reports" || exit 2
for n in $steps; do
  if [ -n "$runner" ]; then
    words=$(printf '%s' "$runner" | sed "s/@CPUS@/$(step_cpus "$n")/g")
    # shellcheck disable=SC2086
    $words sh "$0" --step "$n" "$out" "$mode" < /dev/null
  else sh "$0" --step "$n" "$out" "$mode" < /dev/null; fi
  [ "$n" = build ] && ! [ -f "$out/step-build.txt" ] && break
  [ "$n" = build ] && read -r _ brc _ < "$out/step-build.txt" && [ "$brc" != 0 ] && break
done
bad=0
: > "$out/summary.txt"
echo "san-suite: $mode at $(git rev-parse --short=8 HEAD 2> /dev/null), jobs $jobs" >> "$out/summary.txt"
for n in $steps; do
  [ -f "$out/step-$n.txt" ] || { echo "$n: did not run" >> "$out/summary.txt"; bad=$((bad + 1)); continue; }
  read -r _ rc secs files left < "$out/step-$n.txt"
  [ "$rc" = 0 ] || bad=$((bad + 1))
  extra=$(grep -E 'failed, .* passed|^expected failures:|^la-modes:|^run-goldens:|^PASS|^FAIL [0-9]|differ' "$out/$n.log" 2> /dev/null | tail -n 2 | tr '\n' ' ' | cut -c1-200)
  printf '%s: rc=%s %ss report-files=%s left-in-tmp=%s %s\n' "$n" "$rc" "$secs" "$files" "$left" "$extra" >> "$out/summary.txt"
done
python3 -I "$here/san-report.py" "$out"/reports/* > "$out/report.txt"
[ $? -eq 0 ] || bad=$((bad + 1))
grep '^reports:' "$out/report.txt" >> "$out/summary.txt"
grep -c '^suppressed:' "$out/report.txt" | sed 's/^/suppression lines used: /' >> "$out/summary.txt"
cat "$out/summary.txt"
if [ "$bad" -eq 0 ]; then echo "san-suite: $mode clean"; exit 0; fi
echo "san-suite: $mode red (reports: $out/report.txt)"; exit 1
