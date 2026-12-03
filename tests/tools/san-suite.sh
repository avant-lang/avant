#!/bin/sh
# tools/san-suite.sh and tools/http-seam.sh in fake checkouts with stub
# programs: the settings the sanitizer passes depend on. Run by
# tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/san-suite.sh WORK
#
#   san-vmem-address, san-vmem-thread: a step of the address and the thread
#     modes runs with GEN_RUN_VMEM_KB=0 whatever the caller set (an
#     instrumented runtime cannot start under the generated programs'
#     address-space cap);
#   san-vmem-undefined: the undefined mode leaves the caller's value alone;
#   san-cpus-address, san-cpus-thread: SAN_SUITE_RUNNER's `@CPUS@` is each
#     step's own count (the build 3, the suite, goldens and goldens' two
#     variants SAN_SUITE_JOBS, la half of it rounded up, self 1; the thread
#     suite 2);
#   san-runner-plain: a runner without the word is called as before;
#   san-goldens-jobs: the goldens' pool is SAN_SUITE_JOBS;
#   report-tsan-suppressed: tools/san-report.py counts the suppressions
#     ThreadSanitizer says it matched (`Matched N suppressions`, then `COUNT
#     PATTERN`), as it counts LeakSanitizer's;
#   seam-out-tracked, seam-out-root: tools/http-seam.sh refuses an OUT that
#     holds a tracked file or is the checkout;
#   seam-out-untracked, seam-out-outside: it accepts an OUT inside the
#     checkout that holds no tracked file (a results folder, a suite
#     pass's temporary directory) and one outside it;
#   seam-out-no-git: without git metadata only an OUT outside is accepted.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/san-suite.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
unset SAN_SUITE_RUNNER SAN_SUITE_JOBS SAN_SUITE_STEPS SAN_THREAD_TESTS SAN_SUITE_CODE GEN_RUN_VMEM_KB GIT_DIR GIT_WORK_TREE
r=$w/fake
mkdir -p "$r/tools" "$r/bin" "$r/runtime" "$r/tests/san" "$r/tests/tools" || exit 2
cp "$root/tools/san-suite.sh" "$root/tools/san-report.py" "$r/tools/"
: > "$r/tests/san/expected.txt"
cat > "$r/bin/avant-c-llvm" <<'STUB'
#!/bin/sh
# test: record the cap the generated programs' differential would see; compile: succeed
echo "$1 vmem=${GEN_RUN_VMEM_KB-unset}" >> "$CALLS"
exit 0
STUB
cat > "$r/runtime/build.sh" <<'STUB'
#!/bin/sh
exit 0
STUB
# a symbolizer for the stub runs (a machine without llvm-symbolizer, such as a
# CI container, has none to find)
printf '#!/bin/sh\nexit 0\n' > "$r/bin/llvm-symbolizer"; chmod +x "$r/bin/llvm-symbolizer"
export SAN_SYMBOLIZER="$r/bin/llvm-symbolizer"
cat > "$r/tools/run-goldens.sh" <<'STUB'
#!/bin/sh
echo "goldens vmem=${GEN_RUN_VMEM_KB-unset} jobs=${GOLDEN_JOBS-unset}" >> "$CALLS"
exit 0
STUB
cat > "$r/tools/la-modes.sh" <<'STUB'
#!/bin/sh
echo "la vmem=${GEN_RUN_VMEM_KB-unset} jobs=${LA_MODES_JOBS-unset}" >> "$CALLS"
exit 0
STUB
chmod +x "$r/bin/avant-c-llvm"
# A runner that records its first word (the CPUs) and the step.
cat > "$w/rec-runner" <<'STUB'
#!/bin/sh
cpus=$1; shift
echo "$4 $cpus" >> "$CALLS_CPUS"
exec "$@"
STUB
ss() { # NAME MODE [VAR=value...]: san-suite.sh in the fake into $w/NAME
  n=$1; m=$2; shift 2
  rm -f "$w/$n.calls" "$w/$n.cpus"
  (cd "$r" && env CALLS="$w/$n.calls" CALLS_CPUS="$w/$n.cpus" "$@" sh tools/san-suite.sh "$w/$n" "$m" < /dev/null > "$w/$n.log" 2>&1); rc=$?
}

ss vm-a address SAN_SUITE_STEPS=suite GEN_RUN_VMEM_KB=8388608
[ "$(cat "$w/vm-a.calls" 2> /dev/null)" = "test vmem=0" ]
say san-vmem-address $? "$(cat "$w/vm-a.calls" 2> /dev/null) $(tail -n 2 "$w/vm-a.log" | tr '\n' ';')"
ss vm-t thread SAN_SUITE_STEPS=suite
[ "$(cat "$w/vm-t.calls" 2> /dev/null)" = "test vmem=0" ]
say san-vmem-thread $? "$(cat "$w/vm-t.calls" 2> /dev/null)"
ss vm-u undefined SAN_SUITE_STEPS=suite GEN_RUN_VMEM_KB=8388608
[ "$(cat "$w/vm-u.calls" 2> /dev/null)" = "test vmem=8388608" ]
say san-vmem-undefined $? "$(cat "$w/vm-u.calls" 2> /dev/null)"

ss cp-a address SAN_SUITE_JOBS=10 SAN_SUITE_RUNNER="sh $w/rec-runner @CPUS@"
got=$(tr '\n' ';' < "$w/cp-a.cpus" 2> /dev/null)
[ "$got" = "build 3;suite 10;goldens 10;goldens-verify 10;goldens-stress 10;la 5;self 1;" ]
say san-cpus-address $? "$got"
ss cp-t thread SAN_SUITE_JOBS=10 SAN_SUITE_RUNNER="sh $w/rec-runner @CPUS@"
got=$(tr '\n' ';' < "$w/cp-t.cpus" 2> /dev/null)
[ "$got" = "build 3;suite 2;goldens 10;goldens-verify 10;goldens-stress 10;" ]
say san-cpus-thread $? "$got"

printf '#!/bin/sh\necho "plain: $*" >> "$CALLS_CPUS"\nexec "$@"\n' > "$w/plain-runner"
ss plain address SAN_SUITE_STEPS=suite SAN_SUITE_RUNNER="sh $w/plain-runner"
got=$(sed 's/ [^ ]*\/cp-a\|--step suite .*//' "$w/plain.cpus" 2> /dev/null | tr '\n' ';')
grep -q '^plain: sh .*san-suite.sh --step suite ' "$w/plain.cpus" 2> /dev/null && [ "$(wc -l < "$w/plain.cpus")" = 1 ]
say san-runner-plain $? "$(cat "$w/plain.cpus" 2> /dev/null)"

ss gj address SAN_SUITE_STEPS="goldens la" SAN_SUITE_JOBS=6
got=$(tr '\n' ';' < "$w/gj.calls" 2> /dev/null)
[ "$got" = "goldens vmem=0 jobs=6;la vmem=0 jobs=6;" ]
say san-goldens-jobs $? "$got"

# tools/san-report.py: ThreadSanitizer's matched suppressions.
mkdir -p "$w/rep/a" || exit 2
printf 'ThreadSanitizer: Matched 1 suppressions (pid=1):\n1 race:avant_out_whole\n' > "$w/rep/a/tsan.1"
printf 'ThreadSanitizer: Matched 2 suppressions (pid=2):\n2 race:avant_out_whole\n1 race:other\n' > "$w/rep/a/tsan.2"
got=$(python3 -I "$root/tools/san-report.py" "$w/rep/a" 2>&1 | grep -v '^reports: ' | tr -s ' ' | tr '\n' ';')
[ "$got" = "suppressed: 3 race:avant_out_whole;suppressed: 1 race:other;" ]
say report-tsan-suppressed $? "$got"

# tools/http-seam.sh: where OUT may lie.
s=$w/seam
mkdir -p "$s/tools" "$s/runtime" "$s/tracked" "$s/results" || exit 2
cp "$root/tools/http-seam.sh" "$s/tools/"
printf '#!/bin/sh\necho true\n' > "$s/runtime/build.sh"
echo x > "$s/tracked/file"
(cd "$s" && git init -q . && git add tracked/file tools runtime) > /dev/null 2>&1
seam() { # NAME OUT: http-seam.sh build into OUT, its status in $rc, its words in $w/NAME.log
  (cd "$s" && sh tools/http-seam.sh build "$2" < /dev/null > "$w/$1.log" 2>&1); rc=$?
}
seam seam-tracked "$s/tracked"
[ $rc = 2 ] && grep -q 'OUT must be outside the checkout' "$w/seam-tracked.log"
say seam-out-tracked $? "rc=$rc $(head -c 200 "$w/seam-tracked.log")"
seam seam-root "$s"
[ $rc = 2 ] && grep -q 'OUT must be outside the checkout' "$w/seam-root.log"
say seam-out-root $? "rc=$rc $(head -c 200 "$w/seam-root.log")"
# Past the guard the fake has no runtime objects: that is the message it stops with.
seam seam-untracked "$s/results/pass/tmp"
[ $rc = 1 ] && grep -q 'runtime/build/avant_rt.o is missing' "$w/seam-untracked.log"
say seam-out-untracked $? "rc=$rc $(head -c 200 "$w/seam-untracked.log")"
seam seam-outside "$w/outside"
[ $rc = 1 ] && grep -q 'runtime/build/avant_rt.o is missing' "$w/seam-outside.log"
say seam-out-outside $? "rc=$rc $(head -c 200 "$w/seam-outside.log")"
rm -rf "$s/.git"
seam seam-nogit "$s/results/pass/tmp"
[ $rc = 2 ] && grep -q 'OUT must be outside the checkout' "$w/seam-nogit.log"
say seam-out-no-git $? "rc=$rc $(head -c 200 "$w/seam-nogit.log")"
echo done
