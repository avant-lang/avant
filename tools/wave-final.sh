#!/bin/sh
# A wave's final evidence in one run (owner, 2026-11-09: fewer
# hand-written end-of-wave scripts, the same checks). Run it last, on the
# final committed head with a clean tree, in the background:
#
#   sh tools/wave-final.sh OUT [BASE_STATS]      (from the checkout root)
#
# The machine lock: with WAVE_RUNNER (the runner's command words, such as
# `python3 -I PATH/ledger run`), each step that builds or runs a program
# goes through it, every one on the lock's shared side but the LangArena
# timing (step 6's prod pass and LR re-measure), the only one that holds
# the whole machine (`--timed`): the gate, the goldens, the statistics,
# the smoke test and the neutrality are verdicts that do not depend on
# time, so they run beside other work. Each run is named `final: STEP`
# (the runner's --step) with WAVE_RUN_KIND as its --kind (default new);
# the runner's log and wave come from its own environment. Started this
# way the script itself is not run under the runner. Without WAVE_RUNNER
# every step runs as it is: the caller holds the lock (the whole run under
# one `--timed` run, as before). SUMMARY.txt's `lock:` line says which,
# and the LangArena line how long the whole machine was held. A run started
# inside an exclusive `ledger run` (the old form: LEDGER_LOCK_HELD, which
# the runner exports to its command, names an exclusive lock) holds the
# whole machine for every step whatever WAVE_RUNNER says: the `lock:` line
# and the script's first line on stdout say so.
#
# The CPUs a step declares: a word of the runner that is `@CPUS@` becomes the
# CPUs the step uses (`--cpus @CPUS@`: the runner's own queue counts each
# shared run's declared CPUs against its budget, so a step that declares 1 and
# uses 12 lets the budget hold far more than it says). Each step names its
# own, the CPUs it used on average in the finals of the last rounds (the gate
# 11 to 18, the goldens' passes 3 to 11, the neutrality 1 to 4, the cases'
# check 13, a build 1 to 2, the stress pass of d-stress 1 to 2, the
# LangArena counts 3). A runner without `@CPUS@` declares nothing, as before.
#
# WAVE_GROUP=1 (with WAVE_RUNNER): the shared steps from 1b to 5c run in one
# runner call, `final: shared steps` (the script calling itself with
# WAVE_PART=shared), instead of one call each: the lock is taken once, so
# another lane's whole-machine run that arrives meanwhile waits for the
# whole shared part rather than going first at the next step (the lock's
# turnstile). One lane's wall shrinks by those waits; the other lane's
# grows by as much. SUMMARY.txt gains a `shared steps:` line with that
# call's wall and wait; the steps' own walls then have no wait beside them.
#
# WAVE_ONLY=stats,la (any of cases, gate, goldens, stats, smoke, neutral,
# dstress, instruments, la; unset: every step): run only those steps, after the head's provenance,
# the letters' hashes and the nm check. A run without the gate builds C' first
# (tools/letters.sh runtime b c-llvm, one shared run `final: build`;
# WAVE_BUILD=0 when bin/ is current). Its last line reads `WAVE PARTIAL GREEN`
# or `WAVE PARTIAL RED`, never `WAVE FINAL GREEN`: it is not a final. The use:
# a statistics base of the base's own tree (the layout step compares times and
# counts of one tree) for the cost of the statistics and the LangArena
# timing, about seven minutes, not a whole final: check out WAVE_BASE's commit,
# `WAVE_ONLY=stats,la WAVE_LA=1 ...`, and name its OUT as BASE_STATS.
#
# WAVE_BESIDE (default 1; WAVE_BESIDE=0 runs them in turn after the gate, the
# serial form): the goldens, the statistics, the smoke test and the
# neutrality run beside the gate instead of after it: a detached worktree of
# HEAD (OUT/beside-tree/avant, LangArena beside it, removed at the end) gets a
# second wave-final.sh of its own (WAVE_ONLY those steps, OUT/beside/, its own
# build of C', stepping through WAVE_RUNNER as ever), and its lines join
# SUMMARY.txt where the steps would have been. Same checks, same verdicts; the
# C' they ran is the copy's, and a `beside:` line says whether its B, C' and
# runtime are the gate's byte for byte (a tree built in another directory
# gives the same bytes), red when not. The stress pass keeps run-goldens.sh's limits there
# (WAVE_BESIDE_STRESS_LIMIT sets another): its one slow fixture has its own
# limit in tests/goldens/runs/limits.txt. The shared part's wall drops by about
# the goldens' stress pass and the rest of the steps; the gate runs beside
# more load, so its own wall is not comparable with a gate that ran alone.
# On a machine running nothing else it gave identical verdicts with the shared
# part 29% shorter (797 s against 1,117 s in turn), hence the default.
#
# OUT is a new directory under results/ or outside the repository. Steps, in
# order, each logged under OUT; a red step is reported and the later steps
# still run, so one run gives the whole picture:
#
#   1. head.txt (HEAD, its tree and `git status --short`, which must be
#      empty; red outside a git checkout of its own), governor.txt,
#      tmp-before.txt
#   1b. cases-check: every tests/cases/test_*.av through C''s __emit-ll
#      (tools/cases-check.sh, under a minute): OUT/cases, cases.log; red
#      with the first refused file and its message, the line printed at
#      once on stdout too; with WAVE_CASES_STOP=1 a red one ends the run
#      there (the gate's suites would only say it again, later)
#   2. the gate (tools/gate.sh) with the standard GC list (overlapping
#      two at a time, the gate's default): OUT/gate, gate.out, gate-wall.txt.
#      The list is the stress mode, the young generation of 1 MiB, the
#      verifier and the nursery off, and, in a final that touches the
#      collector, the runtime or the compiler, the sixth pass: the stress
#      mode with every object kept young, and moved, through its first 16
#      collections (AVANT_GC_STRESS=1 AVANT_GC_STRESS_AGE=16), which finds a
#      runtime call that keeps an argument made several allocations before
#      it without a handle where the stress mode alone cannot. "Touches":
#      a file under runtime/ or compiler/ differs from WAVE_BASE's merge
#      base; without WAVE_BASE every final runs it. WAVE_SIXTH=1 runs it
#      whatever the files, WAVE_SIXTH=0 never (WAVE_STRESS_AGE: another age);
#      SUMMARY.txt's `sixth:` line says which and why
#   3. letters.txt: sha256 of B, C', D' and avant_rt.o; nm.txt: the global
#      symbols of avant_rt.o against runtime/avant_rt.exports
#   4. the run goldens with C' in --debug, bare and --release, and once
#      under the full AVANT_GC_STRESS=1 (--debug): OUT/goldens-*, goldens.txt;
#      red unless the checkout is laid out for the harness: its directory is
#      named avant, LangArena/ is its sibling and the untracked langarena/
#      harness is copied in (create a worktree as SCRATCH/side/avant beside
#      SCRATCH/side/LangArena), or the 50 LangArena goldens are skipped
#   5. the GC-statistics set (tools/gcstats.sh: the three churn fixtures
#      in three modes, under the default environment, AVANT_NURSERY=0,
#      AVANT_GC_VERIFY=1 and AVANT_YOUNG_MB=1, AVANT_GC_STATS=1: 36 .out
#      and 36 .err files): OUT/gcstats; with BASE_STATS (an earlier run's
#      OUT/gcstats, or that run's own OUT, whose gcstats/ or beside/gcstats/
#      is read), else the base cache's set when WAVE_BASE is given
#      (of the merge base, as 5c),
#      stats.txt compares every file with the pause_*_ns fields removed
#   5b. the smoke test: tools/package.sh packs C' (bin/avant-c-llvm, with
#      runtime) into OUT/smoke, tools/smoke.sh runs the tarball's cases:
#      smoke.log; red on a failed case. Then the archive checks only CI ran
#      before (WAVE_ARCHIVE=0 skips them): tools/isa-check.sh --run on the
#      unpacked tarball (qemu as an older x86-64; WAVE_QEMU_LD_PREFIX is
#      its QEMU_LD_PREFIX when this machine's C library needs a newer
#      x86-64), and install.sh from the tarball into a private HOME with
#      the smoke cases on the installed compiler: archive.txt,
#      isa-check.log, install-check.log; red when either fails
#   5d. d-stress: the compiler built by itself under the full stress mode
#      (tools/d-stress.sh: D' must be C' byte for byte), and, when the sixth
#      pass runs (step 2), again under its variant: OUT/dstress,
#      OUT/dstress-age, dstress.log; red when a D' differs or a build fails.
#      One thread each, beside the gate with WAVE_BESIDE
#   5e. the instruments the change calls for (tools/instruments.sh: the
#      per-final parts of the AddressSanitizer, UndefinedBehaviorSanitizer
#      and ThreadSanitizer passes, the checked verdicts over the suite and
#      tools/la-modes.sh, the v4 pass under Intel SDE, the runtime's coverage
#      with its floors hard), chosen by the files changed since WAVE_BASE's
#      merge base (tools/instruments.sh --select, whose header names the
#      paths of each); every one without WAVE_BASE; WAVE_INSTRUMENTS=all,
#      none or a comma list decides instead. They start once C' is built
#      (beside the gate, in the beside run's copy, with WAVE_BESIDE) and run
#      at once, each step through WAVE_RUNNER with its own CPUs: OUT/instruments
#      (or OUT/beside/instruments), one `instruments:` line per instrument,
#      red when one is (a sanitizer report, a failed or verdict-trapped
#      check, a v4 difference, a coverage floor missed). The step is bounded
#      by the instruments' work, not the wall (tools/cpu-bound.py): red when
#      their process tree uses more CPU time than the sum of each one's
#      budget, or when nothing of it moves (no CPU time, no process started
#      or ended) for WAVE_INSTRUMENTS_STALL seconds (default 600, twice the
#      test runner's own stall bound, so a stuck test file is named by the
#      runner first). A step waiting in the lock runner's queue (for the
#      CPU budget, or behind a whole-machine request) is neither: under a
#      timing hold or a load of 150 the steps' waits took longer than the
#      instruments' work, and a wall bound of two hours stopped them with
#      every instrument green so far. Each budget is about three times the
#      CPU time (user and system) the instrument's runner steps used in six
#      finals at loads of 35 to 160, rounded up: address 13,000 s (4,230
#      measured), undefined 11,000 (3,430), thread 2,000 (305), checked
#      8,000 (the suite's 2,270 and la-modes' 300), v4 3,000 (980),
#      coverage 52,000 (17,130), mutate 2,500; WAVE_INSTRUMENTS_CPU gives the whole
#      budget instead. A stop names its cause in the `instruments:` line
#   5c. only with WAVE_BASE (a revision, such as the branch the wave starts
#      from): the neutrality, tools/neutral.sh with the base cache's entry
#      of the base (tools/base-cache.sh, built when missing) as the base,
#      the files changed since the base (`git diff --name-only`) as
#      NEUTRAL_CHANGED: OUT/neutral; a program outside them that moved is
#      named in the line (a difference is explained in the record, not
#      red). The base is where HEAD left WAVE_BASE (`git merge-base`): a
#      branch that moved on since is not this head's base.
#   6. only with WAVE_LA=1, and only when no earlier step is red (a red final
#      runs again on a fixed head, so its timing would hold the whole machine
#      for nothing; WAVE_LA_ON_RED=1 times it anyway): LangArena prod once
#      with C' (the harness binary
#      of tools/la-harness.sh, built once per checkout), then the LR table
#      (tools/lr-table.sh), OUT/la. The tasks are timed on the whole
#      machine, one after another, as the references were; the pure-Avant
#      twins then on the NUMA nodes at once (tools/la-twins.py: each twin's
#      prod run and LR re-measure, one run a node, pinned with its memory),
#      their rows merged where the sequential passes wrote them and the
#      harness's reports written again (la/twins.tsv, la/twins.log); on a
#      machine with one node, without numactl, or with
#      WAVE_LA_TWINS_AT_ONCE=0, the twins run after the tasks in the same
#      passes, as before; needs WAVE_LA_SIDE (a directory holding
#      this checkout's copy as avant/ and LangArena/ side by side, the layout
#      the harness expects) and this machine's LR reference (the results
#      directory the other languages were measured into): WAVE_LR_REFERENCE,
#      else the directory named on the first line of WAVE_LR_DEFAULT
#      (default ~/.config/avant/lr-reference); red when its machine.txt is
#      missing or names another CPU or thread count than this machine's.
#      The LR re-measure runs every task under the undisturbed rule
#      (tools/lr-table.sh); a row still disturbed after its retries is
#      named in the step's line
#      and the floor (tools/floor.py): floor.md beside SUMMARY.txt,
#      with the base's floor beside it when WAVE_FLOOR_BASE names a base
#      la/table.md, else the la/table.md beside BASE_STATS when there is one
#      (its column headed by WAVE_FLOOR_BASE_LABEL, else by its path)
#   6b. with WAVE_LA=1 and WAVE_BASE, when the floor's base table is of the
#      base cache entry's tree (or of a tree whose compiler/, runtime/, lib/,
#      tests/fixtures/ and langarena/ are the entry's, as a base branch moved
#      by a commit of tests or tools only): the head's instruction counts of the base
#      cache's stitched programs (tools/la-count.sh, shared), and the tasks
#      whose time moved beyond 3% and 0.02 s at counts within 0.1% named
#      (tools/layout-flag.py), each then timed again with its code at four
#      whole-line shifts and three within its lines (tools/layout-check.sh:
#      the build shared, the timing --timed,
#      la/layout-check/): it stays "layout?" only when the base's time lies
#      within the head's range across its layouts, else "beyond"; a
#      `layout:` line, la/layout.tsv and a "Layout?" section in floor.md
#   7. tmp-after.txt (red on an entry this run left in /tmp, tmp-new.txt;
#      an entry another program removed meanwhile is listed in
#      tmp-gone.txt, not red), and SUMMARY.txt: one line per step
#
# The timed step (LangArena) assumes nothing else runs and the governor is
# `performance` (governor.txt records it; the script does not stop on it).
# The gate's wall time is recorded, and compared only when it ran alone.
# Every child runs under timeout (the instruments under tools/cpu-bound.py, 5e)
# with stdin from /dev/null.
#
# Stopping it: a TERM, INT or HUP (the outer
# `timeout -k 10 N` firing, or a signal by hand) stops the running step and
# every process under it, its children's children included, before the
# script exits (status 128 + the signal's number), so that `ledger run`
# releases the machine lock only when nothing of the run is left.
# SUMMARY.txt then ends with a `stopped:` line naming the signal and the
# step. Each step's own `timeout` puts it in a process group of its own,
# which the outer timeout's signal does not reach; and a shell runs a trap
# only after its foreground command ends: so each step runs in the
# background, the script waits for it, and the trap stops its whole tree
# (frozen with SIGSTOP while it is listed, then TERM; KILL after 5 s for
# whatever is left). A step started through WAVE_RUNNER is first sent the
# signal alone, for the runner to stop its own tree and free the lock (up to
# 5 s), then treated the same. The waits are measured in elapsed time, not
# in rounds, and the whole stop has a budget of 6 s from the signal, so that
# it ends within the outer timeout's 10 s on a loaded machine too: what is
# alive when the budget is spent is killed at once.
# Exit status: 0 when every step is green, 1 otherwise, 2 on a usage error.
set -u
# stitched_list DIR: the stitched LangArena programs in DIR (SLUG.av and its
# SLUG.cfg.av) with their sha256, one per line, by name; the `// file:` lines
# that name where the harness was are read from langarena/ on, so the same
# programs stitched in two checkouts read the same.
stitched_list() { (cd "$1" 2> /dev/null && ls | grep '\.av$' | LC_ALL=C sort | while IFS= read -r sl_f; do printf '%s  %s\n' "$(sed 's#^// file: .*/langarena/#// file: langarena/#' "$sl_f" | sha256sum | cut -c1-64)" "$sl_f"; done); }

# --stats-base PREV_OUT [REV]: whether an earlier final (or a WAVE_ONLY=stats,la
# run) PREV_OUT is a statistics base for REV (default HEAD): its gcstats/ and
# la/table.md are there, the compiler/, runtime/, lib/ and tests/fixtures/
# trees of its head are REV's, and the LangArena programs it timed
# (la/stitched.txt) are the ones this checkout's harness stitches for REV
# (the base cache's LangArena part, tools/base-cache.sh --la REV): the
# statistics and the times are functions of those alone, so a base commit
# that only adds a seed switch, tools or the second half needs no run of
# its own. Prints `stats base: yes ...` (status 0) or `stats base: no
# (why)` (status 1).
if [ "${1:-}" = --stats-base ]; then
  [ $# -ge 2 ] && [ $# -le 3 ] || { echo "wave-final: usage: sh tools/wave-final.sh --stats-base PREV_OUT [REV]" >&2; exit 2; }
  root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd); cd "$root" || exit 2
  sp=$(realpath -m "$2"); srev=${3:-HEAD}
  sno() { echo "stats base: no ($1)"; exit 1; }
  # (a final that ran its statistics beside the gate keeps them in beside/gcstats)
  { [ -d "$sp/gcstats" ] || [ -d "$sp/beside/gcstats" ]; } && [ -s "$sp/la/table.md" ] || sno "$sp has no gcstats/ (or beside/gcstats/) or la/table.md"
  tail -n 1 "$sp/SUMMARY.txt" 2> /dev/null | grep -q '^WAVE \(FINAL\|PARTIAL\) GREEN' || sno "$sp did not end green"
  sptree=$(sed -n '2p' "$sp/head.txt" 2> /dev/null)
  srtree=$(git rev-parse -q --verify "$srev^{tree}") || sno "no commit $srev"
  git cat-file -e "$sptree^{tree}" 2> /dev/null || sno "its head's tree ${sptree:-unknown} is not in this repository"
  for sb_p in compiler runtime lib tests/fixtures; do
    [ "$(git rev-parse -q --verify "$sptree:$sb_p")" = "$(git rev-parse -q --verify "$srtree:$sb_p")" ] || sno "$sb_p/ differs from $srev's"
  done
  [ -s "$sp/la/stitched.txt" ] || sno "$sp names no stitched programs (la/stitched.txt: a final from before this check)"
  slap=$(sh tools/base-cache.sh --la "$srev" 2> /dev/null < /dev/null) || sno "tools/base-cache.sh --la $srev failed"
  stitched_list "$slap/avant/langarena/tmp" | cmp -s - "$sp/la/stitched.txt" || sno "the LangArena programs differ from the ones this checkout's harness stitches for $srev ($slap)"
  echo "stats base: yes ($sp: compiler/, runtime/, lib/, tests/fixtures/ are $srev's; its $(wc -l < "$sp/la/stitched.txt") stitched programs are $slap's)"
  exit 0
fi

[ $# -ge 1 ] && [ $# -le 2 ] || { echo "wave-final: usage: sh tools/wave-final.sh OUT [BASE_STATS]" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root" || exit 2
out=$(realpath -m "$1")
base=${2:+$(realpath -m "$2")}
# BASE_STATS is an earlier run's gcstats directory, or the run's own
# directory (its gcstats/, or beside/gcstats/ when its statistics ran beside
# the gate). `base_final` is the directory of that run: its la/ is there.
if [ -n "$base" ]; then
  if [ -d "$base/gcstats" ]; then base=$base/gcstats
  elif [ -d "$base/beside/gcstats" ]; then base=$base/beside/gcstats; fi
fi
base_final() { bf=$(dirname "$base"); if [ "$(basename "$bf")" = beside ] && [ ! -d "$bf/la" ]; then bf=$(dirname "$bf"); fi; echo "$bf"; }
# (OUT is made before the private /tmp, to be bound into it: the run inside
# finds it made.)
[ "${WAVE_IN_PRIVATE_TMP:-}" != 1 ] && [ -e "$out" ] && { echo "wave-final: $out exists" >&2; exit 2; }
case "$out/" in "$root"/results/*) ;; "$root"/*) echo "wave-final: OUT must be under results/ or outside the repository" >&2; exit 2 ;; esac
# The private /tmp (WAVE_PRIVATE_TMP, default 1; not with WAVE_TMP): the
# script runs itself again in a mount namespace of its own, on a tmpfs
# /tmp, as tools/gate.sh does, so the litter check sees what this run
# leaves and nothing another lane does beside its shared steps. The
# checkout, OUT, BASE_STATS, WAVE_LA_SIDE, WAVE_LR_REFERENCE and
# WAVE_FLOOR_BASE's directory, when under /tmp, are bound into it at the
# same paths; any other path under /tmp the steps are given is not seen
# from outside (WAVE_PRIVATE_TMP=0 for that). A machine that refuses the namespace snapshots the real
# /tmp, said in the `tmp:` line (another lane's entry can then read red);
# `require` stops there instead. 0 snapshots the real /tmp.
pt_mode=${WAVE_PRIVATE_TMP_MODE:-}
if [ -z "${WAVE_TMP:-}" ] && [ "${WAVE_IN_PRIVATE_TMP:-}" != 1 ]; then
  case "${WAVE_PRIVATE_TMP:-1}" in
    0) pt_mode="the real /tmp, snapshotted (WAVE_PRIVATE_TMP=0)" ;;
    1|require)
      if pt_why=$(unshare --user --map-current-user --mount --keep-caps sh -c 'mount -t tmpfs tmpfs /tmp' < /dev/null 2>&1); then
        # shellcheck disable=SC2016 # expanded by the inner shell
        mkdir -p "$out" || exit 2
        export WF_ROOT="$root" WF_OUT="$out" WF_BASE="$base" WF_FLOOR="${WAVE_FLOOR_BASE:+$(dirname "$WAVE_FLOOR_BASE")}"
        exec unshare --user --map-current-user --mount --keep-caps sh -c '
          self=$1; shift
          exec 9< /tmp
          mount -t tmpfs tmpfs /tmp || exit 2
          for p in "$WF_ROOT" "$WF_OUT" "$WF_BASE" "${WAVE_LA_SIDE:-}" "${WAVE_LR_REFERENCE:-}" "$WF_FLOOR"; do
            case "$p" in
              /tmp/*) [ -d "/proc/self/fd/9${p#/tmp}" ] || continue
                mkdir -p "$p" && mount --no-canonicalize --rbind "/proc/self/fd/9${p#/tmp}" "$p" || exit 2 ;;
            esac
          done
          exec 9<&-
          exec setpriv --inh-caps=-all --ambient-caps=-all --bounding-set=-all env -u WF_ROOT -u WF_OUT -u WF_BASE -u WF_FLOOR WAVE_IN_PRIVATE_TMP=1 \
            WAVE_PRIVATE_TMP_MODE="a tmpfs in a mount namespace of its own" sh "$self" "$@"
        ' wave-final "$root/tools/wave-final.sh" "$@" < /dev/null
      fi
      pt_why=$(printf '%s' "$pt_why" | tail -n 1)
      if [ "${WAVE_PRIVATE_TMP:-1}" = require ]; then echo "wave-final: cannot make a private /tmp ($pt_why); WAVE_PRIVATE_TMP=require stops here" >&2; exit 2; fi
      pt_mode="the real /tmp, snapshotted: this machine refuses the namespace ($pt_why)" ;;
    *) echo "wave-final: WAVE_PRIVATE_TMP must be 0, 1 or require" >&2; exit 2 ;;
  esac
fi
unset WAVE_IN_PRIVATE_TMP WAVE_PRIVATE_TMP_MODE
[ -n "${WAVE_TMP:-}" ] && pt_mode="WAVE_TMP, snapshotted"
mkdir -p "$out"
red=""
step() { echo "$1" >> "$out/SUMMARY.txt"; case "$1" in *": red"*) red="$red ${1%%:*}" ;; esac; }
now() { date +%s.%N; }
wall() { awk -v a="$1" -v b="$2" 'BEGIN{printf "%.1f", b-a}'; }

# The running step: run CMD... starts it in the background, records
# its PID in $cur and waits for it; its status is the command's.
cur=""; curname=""; beside_pid=""; beside_tree=""; beside_used=""
# A command a non-interactive shell starts in the background ignores SIGINT
# and SIGQUIT; env --default-signal gives the step the dispositions it had
# in the foreground (a test that sends SIGINT to a child expects it to act).
# Every step's environment carries the run's mark, WAVE_FINAL_RUN (this
# script's PID and start time; a run started inside another one's step, such
# as the shared part of WAVE_GROUP=1 or the beside run, appends its own to the
# one it inherited): the stop finds the step's processes by it too, not only
# by a listing of the step's tree, so a process the listing missed (a `ps`
# that failed, a process reparented away) is still stopped.
run_start=""
if { read -r run_start < /proc/$$/stat; } 2>/dev/null; then
  run_start=${run_start##*) }
  # shellcheck disable=SC2086
  run_start=$(set -- $run_start; shift 19; echo "$1")
fi
[ -n "$run_start" ] || run_start=$(date +%s%N)
run_mark=${WAVE_FINAL_RUN:+$WAVE_FINAL_RUN/}$$-$run_start
run() { env --default-signal=INT,QUIT WAVE_FINAL_RUN="$run_mark" "$@" & cur=$!; wait "$cur"; rc_run=$?; cur=""; return $rc_run; }
# lk shared[/CPUS]|timed STEP CMD...: run CMD through WAVE_RUNNER on that side of
# the machine lock, as `final: STEP`; without WAVE_RUNNER, run it as it is.
# CPUS (shared only) is what the step uses: it replaces a word `@CPUS@` of the
# runner; a step that names none, or a timed one (it holds the whole machine),
# runs without `--cpus @CPUS@`, whatever the runner's own default is.
runner=${WAVE_RUNNER:-}
via=""
lk() {
  l_side=${1%%/*} l_cpus=""; case "$1" in */*) l_cpus=${1#*/} ;; esac
  l_step=$2; shift 2
  lk_start=""; rm -f "$out/.lk-start.$$"
  if [ -n "$runner" ]; then
    via=1
    if [ -n "$l_cpus" ] && [ "$l_side" = shared ]; then l_runner=$(printf '%s' "$runner" | sed "s/@CPUS@/$l_cpus/g")
    else l_runner=$(printf '%s' "$runner" | sed 's/ *--cpus @CPUS@//'); fi
    # The command's own start, the lock granted, in OUT/.lk-start: a step's
    # wall leaves the lock's wait out (lk_wait).
    # shellcheck disable=SC2086,SC2016
    run $l_runner --"$l_side" --step "final: $l_step" --kind "${WAVE_RUN_KIND:-new}" -- sh -c 'date +%s.%N > "$0"; exec "$@"' "$out/.lk-start.$$" "$@"
  else run "$@"; fi
  l_rc=$?; via=""
  [ -s "$out/.lk-start.$$" ] && lk_start=$(cat "$out/.lk-start.$$"); rm -f "$out/.lk-start.$$"
  return $l_rc
}
# own T0 T1: the step's wall from T0 (its start, or the lock's grant
# through the runner) to T1, and the lock's wait when there was one.
own() {
  if [ -n "$lk_start" ]; then echo "$(wall "$lk_start" "$2") s (waited $(wall "$1" "$lk_start") s for the lock)"
  else echo "$(wall "$1" "$2") s"; fi
}
# The PIDs given and every descendant of them, one per line: one listing of
# every process's parent (a `ps` for each process of the tree took seconds
# on a loaded machine); a `ps` that fails leaves the PIDs given alone.
tree() {
  ps -e -o pid= -o ppid= 2>/dev/null | awk -v roots="$*" '
    BEGIN { n = split(roots, r, " "); for (i = 1; i <= n; i++) want[r[i]] = 1 }
    { p[NR] = $1; q[NR] = $2 }
    END { do { more = 0; for (i = 1; i <= NR; i++) if (!(p[i] in want) && (q[i] in want)) { want[p[i]] = 1; more = 1 } } while (more)
          for (k in want) print k }'
}
# False only when PID is known gone: no /proc entry, or a zombie (a dead
# child not yet reaped). Read from /proc with the shell's own `read`, no
# process started; when /proc cannot say, `ps`; when that fails too, the
# state is unknown and reads as alive (a stop never takes an unknown process
# for a stopped one).
alive() {
  if { read -r t_st < "/proc/$1/stat"; } 2>/dev/null; then
    t_st=${t_st##*) }
    case "$t_st" in Z*|X*) return 1 ;; esac
    return 0
  fi
  if [ -d /proc/self ]; then [ -e "/proc/$1" ] || return 1; fi
  t_st=$(ps -o stat= -p "$1" 2>/dev/null); t_rc=$?
  case "$t_rc:$t_st" in 0:Z*) return 1 ;; 0:?*) return 0 ;; 1:) return 1 ;; esac
  return 0
}
# This script and its ancestors: never stopped by the sweep.
self_line() {
  s_p=$$; s_l=" $$ "
  while [ "$s_p" -gt 1 ] 2>/dev/null && { read -r s_st < "/proc/$s_p/stat"; } 2>/dev/null; do
    s_st=${s_st##*) }
    # shellcheck disable=SC2086
    s_p=$(set -- $s_st; echo "$2")
    s_l="$s_l$s_p "
  done
  echo "$s_l"
}
# The live processes of this user whose environment carries the run's mark
# (or a mark that begins with it), parents first by PID; never this script
# or an ancestor of it.
marked() {
  m_self=$(self_line)
  grep -lsz -E "^WAVE_FINAL_RUN=$run_mark(/.*)?\$" /proc/[0-9]*/environ 2>/dev/null | while IFS=/ read -r _ _ m_p _; do
    case "$m_self" in *" $m_p "*) continue ;; esac
    [ -O "/proc/$m_p" ] && alive "$m_p" && echo "$m_p"
  done | LC_ALL=C sort -nu | tr '\n' ' '
}
# The stop's own clock. The outer `timeout -k 10` kills this script 10 s
# after its TERM, and a stop that counted its waits in loop rounds (a round
# is a `sleep 0.1` plus the processes started to look) overran that bound
# when the machine was loaded: each round took several times its nominal
# 0.1 s. Every wait below is bounded by elapsed time instead, read as
# hundredths of a second from /proc/uptime with the shell's own `read` (no
# process started), and the whole stop has a budget (t_budget, 6 s): once
# it is spent, every process still alive is killed at once, without
# freezing or a grace.
now_cs() {
  if { read -r t_up _ < /proc/uptime; } 2>/dev/null && [ -n "$t_up" ]; then
    t_up=${t_up%.*}${t_up#*.}
    while [ "${t_up#0}" != "$t_up" ]; do t_up=${t_up#0}; done
    t_cs=${t_up:-0}
  else t_cs=$(( $(date +%s) * 100 )); fi
}
t_sig=0; t_budget=600
# stop_late: true once the stop has used its budget.
stop_late() { now_cs; [ $((t_cs - t_sig)) -ge $t_budget ]; }
# stop_wait_over T0 GRACE: true when GRACE hundredths of a second have
# passed since T0, or the stop's budget is spent.
stop_wait_over() { now_cs; [ $((t_cs - $1)) -ge "$2" ] || [ $((t_cs - t_sig)) -ge $t_budget ]; }
stop_left=""; t_grace=500
stop_step() {
  if [ -n "$cur" ]; then stop_tree; fi
  # The sweep: whatever still carries the run's mark, the step's tree or
  # not, stopped the same way (frozen, TERM, KILL after 1 s, within the
  # outer timeout's 10 s); `stopped:` says every process stopped only when
  # it then finds nothing.
  t_k=0
  while :; do
    t_m=$(marked)
    [ -z "$t_m" ] && break
    [ $t_k -ge 2 ] && break
    t_roots=$t_m; t_grace=100; stop_freeze; t_grace=500
    t_k=$((t_k + 1))
  done
  stop_left=$t_m
  if [ -n "$cur" ]; then wait "$cur" 2>/dev/null; fi
  cur=""
}
stop_tree() {
  t_roots=$cur
  if [ -n "$via" ]; then
    # The runner stops its own tree and frees the lock: give it 5 s, then
    # stop whatever of the tree it had then is left, and whatever carries
    # the mark.
    t_list=$(tree "$cur" | tr '\n' ' ')
    kill -TERM "$cur" 2>/dev/null
    now_cs; t_w0=$t_cs
    while alive "$cur" && ! stop_wait_over "$t_w0" 500; do sleep 0.1; done
    t_roots=""
    for t_p in $t_list $(marked); do alive "$t_p" && t_roots="$t_roots $t_p"; done
    if [ -z "$t_roots" ]; then return 0; fi
  fi
  stop_freeze
}
# Stop t_roots and their trees, with whatever carries the mark.
stop_freeze() {
  # The budget already spent (the beside run took it): no freezing, no TERM,
  # no grace.
  if stop_late; then
    # shellcheck disable=SC2086
    kill -KILL $(tree $t_roots $(marked)) 2>/dev/null
    sleep 0.2
    return 0
  fi
  # Freeze the tree until a listing finds nothing new: a stopped process
  # neither forks nor dies, so none of the tree is reparented away from it.
  t_all=""
  while :; do
    t_now=$(tree $t_roots $(marked) | LC_ALL=C sort -nu | tr '\n' ' ')
    # shellcheck disable=SC2086
    kill -STOP $t_now 2>/dev/null
    [ "$t_now" = "$t_all" ] && break
    t_all=$t_now
    # A listing that keeps finding more past the budget: stop looking.
    stop_late && break
  done
  # shellcheck disable=SC2086
  kill -TERM $t_all 2>/dev/null; kill -CONT $t_all 2>/dev/null
  now_cs; t_w0=$t_cs
  while :; do
    t_left=""
    for t_p in $t_all; do alive "$t_p" && t_left="$t_left $t_p"; done
    [ -z "$t_left" ] && break
    if stop_wait_over "$t_w0" "$t_grace"; then
      # What is left, and anything it started meanwhile.
      for t_p in $t_left; do
        # shellcheck disable=SC2086
        kill -KILL $(tree "$t_p") 2>/dev/null
      done
      sleep 0.2
      break
    fi
    sleep 0.1
  done
}
on_signal() { # NAME NUMBER
  trap '' TERM INT HUP
  now_cs; t_sig=$t_cs
  if [ -n "$beside_pid" ]; then
    # The beside run stops its own tree on the same signal; give it up to
    # 4 s of the budget (what is left of it is swept below, with the step).
    kill -TERM "$beside_pid" 2>/dev/null
    while alive "$beside_pid" && ! stop_wait_over "$t_sig" 400; do sleep 0.1; done
    alive "$beside_pid" || { wait "$beside_pid" 2>/dev/null; beside_pid=""; }
  fi
  stop_step
  if [ -n "$beside_pid" ]; then wait "$beside_pid" 2>/dev/null; beside_pid=""; fi
  [ -n "$beside_tree" ] && { git worktree remove --force "$beside_tree/avant" > /dev/null 2>&1; rm -rf "$beside_tree"; }
  if [ -z "$stop_left" ]; then
    echo "stopped: SIG$1 during ${curname:-no step}; every process of the step stopped" >> "$out/SUMMARY.txt"
  else
    s_what=""; for t_p in $stop_left; do s_what="$s_what $t_p ($(tr '\0' ' ' < "/proc/$t_p/cmdline" 2>/dev/null | cut -c1-80))"; done
    echo "stopped: red: SIG$1 during ${curname:-no step}; still alive after the stop, carrying the run's mark:$s_what" >> "$out/SUMMARY.txt"
  fi
  exit $((128 + $2))
}
trap 'on_signal TERM 15' TERM
trap 'on_signal INT 2' INT
trap 'on_signal HUP 1' HUP

# The lock this run is under. `ledger run` exports LEDGER_LOCK_HELD
# (MODE:LOCKFILE) to its command: a final started inside an exclusive one
# (the old form, the whole run under `ledger run --timed`) holds the whole
# machine for every step, gate and goldens included, which the steps' own
# runner calls cannot undo. It still runs, and says so first.
# (A run under another lock file, LEDGER_LOCK set to another path than the
# one held, is not inside it: the runner takes that other lock.)
held_mode=""
case "${LEDGER_LOCK_HELD:-}" in exclusive:*|shared:*|slot:*) held_mode=${LEDGER_LOCK_HELD%%:*} ;; esac
[ -n "${LEDGER_LOCK:-}" ] && [ "$(realpath -m "$LEDGER_LOCK")" != "$(realpath -m "${LEDGER_LOCK_HELD#*:}")" ] && held_mode=""
if [ -n "$runner" ]; then
  lock_line="lock: through WAVE_RUNNER ($runner): shared for every step but the LangArena timing, the whole machine for that"
  [ "${WAVE_GROUP:-0}" = 1 ] && lock_line="$lock_line; the shared steps from the cases to the neutrality in one runner call (WAVE_GROUP=1)"
else lock_line="lock: the caller's (WAVE_RUNNER unset: every step runs under the lock the run was started with)"; fi
case "$held_mode" in
  exclusive) lock_line="$lock_line; but the whole run is inside an exclusive \`ledger run\` (LEDGER_LOCK_HELD), which holds the whole machine for every step: the old form; start wave-final.sh outside ledger run, with WAVE_RUNNER, to hold it only for the LangArena timing" ;;
  shared|slot) [ -n "$runner" ] && lock_line="$lock_line; but the whole run is inside a $held_mode \`ledger run\` (LEDGER_LOCK_HELD): its LangArena timing cannot take the whole machine there (start wave-final.sh outside ledger run)" ;;
esac
[ "${WAVE_PART:-}" = shared ] || echo "wave-final: $lock_line"
# want STEP: whether WAVE_ONLY (a comma-separated list of cases, gate,
# goldens, stats, smoke, neutral, dstress, la; unset: all) names the step.
# beside_steps: the steps the beside run (WAVE_BESIDE, below) takes once it is
# started (beside_used set; beside_pid is its process until it is waited for):
# this instance neither runs nor reports them itself.
beside_steps=goldens,stats,smoke,neutral,dstress,instruments
want() {
  [ -n "$beside_used" ] && case ",$beside_steps," in *",$1,"*) return 1 ;; esac
  [ -z "${WAVE_ONLY:-}" ] && return 0; case ",$WAVE_ONLY," in *",$1,"*) return 0 ;; esac; return 1
}
# skipped STEP LINE: the step's line, unless the beside run reports it.
skipped() { [ -n "$beside_used" ] && case ",$beside_steps," in *",$1,"*) return 0 ;; esac; step "$2: skipped (WAVE_ONLY=$WAVE_ONLY)"; }
partial=""
if [ -n "${WAVE_ONLY:-}" ]; then
  partial=1
  for w_x in $(echo "$WAVE_ONLY" | tr ',' ' '); do
    case "$w_x" in cases|gate|goldens|stats|smoke|neutral|dstress|instruments|la) ;; *) echo "wave-final: WAVE_ONLY names '$w_x': one of cases, gate, goldens, stats, smoke, neutral, dstress, instruments, la" >&2; exit 2 ;; esac
  done
fi
# The sixth collector pass (step 2) and the d-stress under it (5d): in a
# final that touches runtime/ or compiler/ since WAVE_BASE's merge base, in
# every final without WAVE_BASE; WAVE_SIXTH=1 or 0 decides it instead (the
# beside run is given this run's choice).
stress_age=${WAVE_STRESS_AGE:-16}
case "${WAVE_SIXTH:-}" in
  1) sixth=1; sixth_why="WAVE_SIXTH=1" ;;
  0) sixth=0; sixth_why="WAVE_SIXTH=0" ;;
  *) if [ -z "${WAVE_BASE:-}" ]; then sixth=1; sixth_why="WAVE_BASE unset"
     else
       s_base=$(git merge-base "$WAVE_BASE" HEAD 2> /dev/null) || s_base=$WAVE_BASE
       s_n=$(git diff --name-only "$s_base" HEAD -- runtime compiler 2> /dev/null | wc -l)
       if [ "$s_n" -gt 0 ]; then sixth=1; sixth_why="$s_n files under runtime/ or compiler/ changed since $(git rev-parse --short=8 "$s_base" 2> /dev/null)"
       else sixth=0; sixth_why="no file under runtime/ or compiler/ changed since $(git rev-parse --short=8 "$s_base" 2> /dev/null)"; fi
     fi ;;
esac
# The instruments (step 5e): the ones the files changed since WAVE_BASE's
# merge base call for (tools/instruments.sh --select), every one without
# WAVE_BASE; WAVE_INSTRUMENTS (all, none, or a comma list) decides instead
# (the beside run is given this run's list).
inst_all="address undefined thread checked v4 coverage mutate"
case "${WAVE_INSTRUMENTS:-}" in
  "") if [ -z "${WAVE_BASE:-}" ]; then inst_list=$inst_all; inst_why="WAVE_BASE unset: every one"
      elif inst_sel=$(sh tools/instruments.sh --select "$WAVE_BASE" HEAD 2> /dev/null < /dev/null); then
        inst_list=$(printf '%s\n' "$inst_sel" | sed -n 's/^\([a-z0-9]*\): run .*/\1/p' | tr '\n' ' ' | sed 's/ $//')
        inst_why="by the paths changed since $WAVE_BASE's merge base: $(printf '%s\n' "$inst_sel" | tr '\n' ';' | sed 's/;$//')"
      else inst_list=$inst_all; inst_why="tools/instruments.sh --select $WAVE_BASE failed: every one"; fi ;;
  all) inst_list=$inst_all; inst_why="WAVE_INSTRUMENTS=all" ;;
  none) inst_list=""; inst_why="WAVE_INSTRUMENTS=none" ;;
  *) inst_list=$(printf '%s' "$WAVE_INSTRUMENTS" | tr ',' ' '); inst_why="WAVE_INSTRUMENTS=$WAVE_INSTRUMENTS" ;;
esac
# (the beside run says why its caller chose the list)
[ -n "${WAVE_INSTRUMENTS_WHY:-}" ] && inst_why=$WAVE_INSTRUMENTS_WHY
for i_x in $inst_list; do
  case " $inst_all " in *" $i_x "*) ;; *) echo "wave-final: WAVE_INSTRUMENTS names '$i_x': one of $inst_all, all or none" >&2; exit 2 ;; esac
done
# The steps on the shared side, 1b to 5c: run step by step, each through
# the runner, or (WAVE_GROUP=1, with WAVE_RUNNER) by the script itself
# called again (WAVE_PART=shared) under one runner call.
shared_steps() {
# 1b. the test files compile: a minute's check before the gate's suites.
if want cases; then
curname=cases
lk shared/13 cases timeout -k 10 900 sh tools/cases-check.sh "$out/cases" < /dev/null > "$out/cases.log" 2>&1
crc=$?
if [ -f "$out/cases/summary.txt" ]; then cases_line=$(head -n 1 "$out/cases/summary.txt")
else cases_line="cases: red (rc=$crc, no summary: cases.log)"; fi
step "$cases_line"
echo "wave-final: $cases_line"
case "$cases_line" in
  *": red"*) if [ "${WAVE_CASES_STOP:-0}" = 1 ]; then : > "$out/.cases-stop"; return 0; fi ;;
esac
else skipped cases cases; fi

# 1c. WAVE_BESIDE (default 1): the goldens, the statistics, the smoke test and the
# neutrality (the steps that read only C') run in a copy of the checkout, a
# second wave-final.sh of its own (WAVE_ONLY those steps, its own build of C'),
# while the gate runs here. They are the same checks; what they prove is the
# copy's C', which step 3's sha256 check against the gate's own C' makes the
# one the gate proved. The wall drops by the goldens' stress pass and the rest.
if [ "${WAVE_BESIDE:-1}" = 1 ] && want gate && { want goldens || want stats || want smoke || want neutral || want dstress || want instruments; }; then
  bo=""; for b_x in goldens stats smoke neutral dstress instruments; do if want "$b_x"; then bo="$bo${bo:+,}$b_x"; fi; done
  beside_tree=$out/beside-tree
  if mkdir -p "$beside_tree" && git worktree add -q --detach "$beside_tree/avant" HEAD < /dev/null > "$out/beside-setup.log" 2>&1 \
     && mkdir -p "$beside_tree/avant/bin" && { for b_s in bin/v*; do [ -e "$b_s" ] && cp -a "$b_s" "$beside_tree/avant/bin/"; done; true; } \
     && { [ ! -d langarena ] || cp -a langarena "$beside_tree/avant/langarena"; } \
     && ln -s "$(realpath "$root/../LangArena" 2>/dev/null || echo /nonexistent)" "$beside_tree/LangArena"; then
    rm -rf "$beside_tree/avant/langarena/tmp"
    (cd "$beside_tree/avant" && exec env WAVE_FINAL_RUN="$run_mark" WAVE_ONLY="$bo" WAVE_SIXTH="$sixth" WAVE_INSTRUMENTS="$(echo "${inst_list:-none}" | tr ' ' ',')" WAVE_INSTRUMENTS_WHY="$inst_why" WAVE_BESIDE=0 WAVE_GROUP=0 WAVE_PART= WAVE_LA=0 ${WAVE_BESIDE_STRESS_LIMIT:+GOLDEN_RUN_LIMIT_STRESS=$WAVE_BESIDE_STRESS_LIMIT} sh tools/wave-final.sh "$out/beside" ${base:+"$base"} < /dev/null > "$out/beside.log" 2>&1) &
    beside_pid=$!; beside_used=1
    echo "wave-final: $bo run beside the gate in $beside_tree/avant (WAVE_BESIDE=1, the default; WAVE_BESIDE=0 runs them after it), pid $beside_pid"
  else
    step "beside: red (the copy of the checkout could not be made: beside-setup.log)"
    git worktree remove --force "$beside_tree/avant" > /dev/null 2>&1; rm -rf "$beside_tree"; beside_tree=""
  fi
fi

# 2. the gate
if want gate || want dstress; then step "sixth: $([ "$sixth" = 1 ] && echo "the stress pass that keeps objects young (AVANT_GC_STRESS_AGE=$stress_age) runs" || echo "not run") ($sixth_why)"; fi
if want gate; then
t0=$(now); curname=gate
gc_list='AVANT_GC_STRESS=1;AVANT_YOUNG_MB=1;AVANT_GC_VERIFY=1;AVANT_NURSERY=0'
[ "$sixth" = 1 ] && gc_list="AVANT_GC_STRESS=1;AVANT_GC_STRESS=1 AVANT_GC_STRESS_AGE=$stress_age;AVANT_YOUNG_MB=1;AVANT_GC_VERIFY=1;AVANT_NURSERY=0"
lk shared/16 gate env GATE_OUT="$out/gate" GATE_GC_ENV="$gc_list" \
  timeout -k 10 3600 sh tools/gate.sh < /dev/null > "$out/gate.out" 2>&1
rc=$?; t1=$(now); echo "wall $(own "$t0" "$t1")" > "$out/gate-wall.txt"
if [ $rc -eq 0 ] && grep -q '^GATE PASS' "$out/gate.out"; then step "gate: pass, $(cat "$out/gate-wall.txt")"; else step "gate: red (rc=$rc; $(tail -1 "$out/gate.out"))"; fi
# The start order of the suite against this run's times (report only): a
# file of 30 s or more that [test] first does not hold starts at its
# alphabetical place and can end the pass late.
if [ -s "$out/gate/junit-c-llvm.xml" ]; then step "$(sh tools/test-order.sh --check "$out/gate/junit-c-llvm.xml" 30 2>&1 | head -n 1)"; fi
else
  skipped gate gate
  # The steps that remain run C' (and the statistics' fixtures, the smoke
  # test's archive), which the gate builds: build it here, once
  # (WAVE_BUILD=0: the checkout's bin/ is current).
  if [ "${WAVE_BUILD:-1}" != 0 ] && { want gate || want goldens || want stats || want smoke || want neutral || want instruments || want la; }; then
    t0=$(now); curname=build
    lk shared/2 build timeout -k 10 1800 sh tools/letters.sh runtime b c-llvm < /dev/null > "$out/build.log" 2>&1
    rc=$?; t1=$(now)
    if [ $rc -eq 0 ] && [ -x bin/avant-c-llvm ]; then step "build: C' built by the letters (runtime, b, c-llvm), $(own "$t0" "$t1")"; else step "build: red (rc=$rc: build.log)"; fi
  fi
fi

# 5e (started). The instruments, once C' is built: in the background, each
# step through the runner on its own, so they run beside the steps below
# (and, in the beside run, beside the gate); their lines come at 5e.
inst_pid=""
if want instruments; then
  if [ -n "$inst_list" ] && [ -x bin/avant-c-llvm ]; then
    # shellcheck disable=SC2086 # one word per instrument
    # (each step on the shared side, with this run's kind; the runner's own
    # `--cpus @CPUS@` is kept for the tools to fill in)
    # bounded by the instruments' CPU time and a stall, not the wall (see 5e in the header)
    inst_cpu=${WAVE_INSTRUMENTS_CPU:-0}
    if [ "$inst_cpu" -le 0 ] 2> /dev/null; then
      inst_cpu=0
      for i_x in $inst_list; do
        case $i_x in address) inst_cpu=$((inst_cpu + 13000)) ;; undefined) inst_cpu=$((inst_cpu + 11000)) ;; thread) inst_cpu=$((inst_cpu + 2000)) ;;
          checked) inst_cpu=$((inst_cpu + 8000)) ;; v4) inst_cpu=$((inst_cpu + 3000)) ;; coverage) inst_cpu=$((inst_cpu + 52000)) ;; mutate) inst_cpu=$((inst_cpu + 2500)) ;; esac
      done
    fi
    env INSTRUMENTS_RUNNER="${runner:+$runner --shared --kind ${WAVE_RUN_KIND:-new}}" WAVE_FINAL_RUN="$run_mark" \
      python3 -I tools/cpu-bound.py --stall "${WAVE_INSTRUMENTS_STALL:-600}" "$inst_cpu" -- \
      sh tools/instruments.sh "$out/instruments" $inst_list < /dev/null > "$out/instruments.log" 2>&1 &
    inst_pid=$!
  fi
fi

# 3. letters and exports
sha256sum $(for f in bin/avant-b bin/avant-c-llvm bin/avant-d-llvm runtime/build/avant_rt.o; do if [ -f "$f" ] || want gate; then echo "$f"; fi; done) > "$out/letters.txt" 2>&1
nm -g --defined-only runtime/build/avant_rt.o 2>/dev/null | awk '{print $3}' | LC_ALL=C sort > "$out/nm.txt"
grep -v '^#' runtime/avant_rt.exports | sed '/^$/d' | LC_ALL=C sort > "$out/exports.txt"
if cmp -s "$out/nm.txt" "$out/exports.txt"; then step "nm: equals runtime/avant_rt.exports ($(wc -l < "$out/nm.txt") symbols)"; else step "nm: red (differs from runtime/avant_rt.exports; diff in nm.diff)"; diff "$out/exports.txt" "$out/nm.txt" > "$out/nm.diff"; fi

# 3b. the beside run (1c): its steps' lines here, in their place, and the
# proof that its C' is the gate's.
if [ -n "$beside_pid" ]; then
  curname=beside
  wait "$beside_pid"; brc=$?; beside_pid=""
  # Its steps' lines (not its provenance, the skipped steps, nor its final line).
  grep '^\(build\|goldens\|gcstats\|archive\|smoke\|neutral\|d-stress\|instruments\):' "$out/beside/SUMMARY.txt" 2>/dev/null | grep -v ': skipped (WAVE_ONLY' > "$out/beside-lines.txt"
  while IFS= read -r b_l; do step "$b_l"; done < "$out/beside-lines.txt"
  # The copy's C' is the gate's: the same bytes (a tree built in another directory gives them).
  b_bad=""
  for b_f in bin/avant-b bin/avant-c-llvm runtime/build/avant_rt.o; do
    b_a=$(awk -v f="$b_f" '$2 == f { print $1 }' "$out/letters.txt" 2>/dev/null); b_b=$(awk -v f="$b_f" '$2 == f { print $1 }' "$out/beside/letters.txt" 2>/dev/null)
    [ -n "$b_a" ] && [ "$b_a" = "$b_b" ] || b_bad="$b_bad $b_f"
  done
  if [ -z "$b_bad" ] && [ -s "$out/beside/SUMMARY.txt" ]; then step "beside: the copy's B, C' and runtime are the gate's, byte for byte (sha256 in letters.txt and beside/letters.txt); its run's status $brc"
  else step "beside: red (the copy's$b_bad differ from the gate's, or its run left no summary, status $brc: beside.log)"; fi
  git worktree remove --force "$beside_tree/avant" > /dev/null 2>&1; rm -rf "$beside_tree"; beside_tree=""
fi

# 4. the run goldens
if want goldens; then
# golden_cpus NAME: the CPUs a goldens pass uses (the finals' averages: debug 3 to 5, bare 7 to 10, release 7 to 11, stress 4 to 10).
golden_cpus() { case "$1" in debug) echo 5 ;; bare) echo 8 ;; release) echo 11 ;; stress) echo 6 ;; *) echo 4 ;; esac; }
golden() { # NAME MODE ENV
  t0=$(now); curname="goldens $1"
  lk shared/$(golden_cpus "$1") "goldens $1" env GOLDEN_COMPILER=bin/avant-c-llvm GOLDEN_ENV="$3" GOLDEN_MODE="$2" GOLDEN_OUT="$out/goldens-$1" \
    timeout -k 10 3600 sh tools/run-goldens.sh < /dev/null > "$out/goldens-$1.log" 2>&1
  rc=$?; t1=$(now)
  line=$(grep -iE 'same|different|skipped' "$out/goldens-$1.log" | tail -1)
  echo "$1: rc=$rc $line wall=$(own "$t0" "$t1")" >> "$out/goldens.txt"
  [ $rc -eq 0 ] || red_goldens=1
}
red_goldens=0
# The goldens' LangArena set needs the harness layout (langarena/harness/measure.cr
# finds avant/ and LangArena/ as siblings of its checkout): the checkout's
# directory is named avant, LangArena/ sits beside it, and the untracked
# langarena/ harness is copied in. Without it the runner skips 50 tasks.
if [ "$(basename "$root")" != avant ] || [ ! -d "$root/../LangArena" ] || [ ! -f "$root/langarena/harness/measure.cr" ]; then
  red_goldens=1
  echo "layout: the checkout must be .../avant beside .../LangArena with langarena/ copied in (the LangArena goldens need it)" >> "$out/goldens.txt"
fi
golden debug --debug ""
golden bare "" ""
golden release --release ""
golden stress --debug "AVANT_GC_STRESS=1"
if [ $red_goldens -eq 0 ]; then step "goldens: green ($(tr '\n' ';' < "$out/goldens.txt"))"; else step "goldens: red ($(tr '\n' ';' < "$out/goldens.txt"))"; fi
else skipped goldens goldens; fi

# 5. the GC-statistics set
g="$out/gcstats"; curname=gcstats
# The base cache's entry of WAVE_BASE's tree (built when missing), for the
# statistics' base and the neutrality.
entry=""; entry_why=""
if [ -n "${WAVE_BASE:-}" ] && { want stats || want neutral || want la; }; then
  wbase=$(git merge-base "$WAVE_BASE" HEAD 2>/dev/null) || wbase=$WAVE_BASE
  curname="base cache"
  if lk shared/2 "base cache" sh -c 'sh tools/base-cache.sh "$1" > "$2/base-cache.txt" 2> "$2/base-cache.log" < /dev/null' base-cache "$wbase" "$out"; then
    entry=$(cat "$out/base-cache.txt")
    # Held shared while the steps read it: tools/base-cache.sh --prune
    # removes no entry a run holds.
    exec 7>> "$entry.lock" && flock -s 7
  else entry_why="tools/base-cache.sh $wbase failed (base-cache.log)"; fi
  curname=gcstats
fi
[ -z "$base" ] && [ -n "$entry" ] && base=$entry/gcstats
if want stats; then
lk shared/1 gcstats timeout -k 10 1800 sh tools/gcstats.sh . "$g" < /dev/null > "$out/gcstats.log" 2>&1
cfail=$?
files=$(ls "$g"/*.out "$g"/*.err 2>/dev/null | wc -l)
if [ $cfail -ne 0 ]; then step "gcstats: red (a fixture did not compile; logs in gcstats/bin)"
elif [ -n "$base" ]; then
  same=0; differ=0
  strip() { sed -E 's/ pause_[a-z_]+_ns=[0-9]+//g' "$1"; }
  for f in "$g"/*.out "$g"/*.err; do
    n=$(basename "$f")
    if [ -f "$base/$n" ] && [ "$(strip "$f")" = "$(strip "$base/$n")" ]; then same=$((same+1)); else differ=$((differ+1)); echo "DIFF $n" >> "$out/stats.txt"; fi
  done
  echo "same=$same differ=$differ" >> "$out/stats.txt"
  step "gcstats: $files files; against $base: same=$same differ=$differ (stats.txt; a difference is explained in the record, not red)"
else step "gcstats: $files files (no base given)"; fi
else skipped stats gcstats; fi

# 5b. the smoke test: the head's C' packed, the tarball's cases run.
if want smoke; then
curname=smoke
# shellcheck disable=SC2016
lk shared/1 smoke sh -c 'sh tools/package.sh "$1/smoke" bin/avant-c-llvm < /dev/null > "$1/package.log" 2>&1 || exit 3
  t=$(sed -n "s/^package: \(.*\.tar\.gz\)\$/\1/p" "$1/package.log" | tail -n 1)
  [ -n "$t" ] || exit 4
  timeout -k 10 1200 sh tools/smoke.sh "$t" < /dev/null > "$1/smoke.log" 2>&1; r=$?
  # 5b2. The archive checks CI runs on the same tarball: the release
  # layout on an older x86-64 (tools/isa-check.sh --run, qemu) and the
  # install (install.sh from the tarball into a private HOME, then the
  # smoke cases on the installed compiler). WAVE_ARCHIVE=0 skips them.
  if [ "${WAVE_ARCHIVE:-1}" != 0 ]; then
    x=$1/smoke/unpacked; h=$1/smoke/home; mkdir -p "$x" "$h" && : > "$h/.bashrc"
    tar -xzf "$t" -C "$x" && env ${WAVE_QEMU_LD_PREFIX:+QEMU_LD_PREFIX=$WAVE_QEMU_LD_PREFIX} timeout -k 10 1800 sh tools/isa-check.sh --run "$x/avant-linux-x86_64" < /dev/null > "$1/isa-check.log" 2>&1
    echo "isa-check $?" > "$1/archive.txt"
    env HOME="$h" SHELL=/bin/bash AVANT_INTERNAL_DOWNLOAD_BASE="file://$(dirname "$t")" timeout -k 10 600 bash install.sh < /dev/null > "$1/install-check.log" 2>&1 \
      && grep -q "^# avant\$" "$h/.bashrc" && env HOME="$h" timeout -k 10 1200 sh tools/smoke.sh "$h/.avant" < /dev/null >> "$1/install-check.log" 2>&1
    echo "install-check $?" >> "$1/archive.txt"
  fi
  exit $r' smoke "$out"
src=$?
rm -rf "$out/smoke"
if [ "${WAVE_ARCHIVE:-1}" != 0 ]; then
  curname=archive
  ia=$(awk '$1 == "isa-check" { print $2 }' "$out/archive.txt" 2>/dev/null); ic=$(awk '$1 == "install-check" { print $2 }' "$out/archive.txt" 2>/dev/null)
  if [ "$ia" = 0 ] && [ "$ic" = 0 ]; then step "archive: isa-check --run and install-check passed (isa-check.log, install-check.log)"
  else step "archive: red (isa-check rc=${ia:-none}, install-check rc=${ic:-none}: isa-check.log, install-check.log)"; fi
fi
sp=$(grep -c '^ok ' "$out/smoke.log" 2>/dev/null); sf=$(grep -c '^FAIL' "$out/smoke.log" 2>/dev/null)
case $src in
  0) step "smoke: ${sp:-0} passed, ${sf:-0} failed (smoke.log)" ;;
  3|4) step "smoke: red (tools/package.sh failed: package.log)" ;;
  *) step "smoke: red (rc=$src; ${sp:-0} passed, ${sf:-0} failed: smoke.log)" ;;
esac
else skipped smoke smoke; fi

# 5c. the neutrality against the base cache (WAVE_BASE).
if ! want neutral; then skipped neutral neutral
elif [ -n "${WAVE_BASE:-}" ]; then
  if [ -z "$entry" ]; then step "neutral: red ($entry_why)"
  else
    curname=neutral
    git diff --name-only "$wbase" HEAD > "$out/changed.txt" 2>/dev/null
    lk shared/4 neutral env NEUTRAL_CHANGED="$out/changed.txt" timeout -k 10 1800 sh tools/neutral.sh "$entry" . "$out/neutral" < /dev/null > "$out/neutral.log" 2>&1
    nrc=$?
    if [ ! -f "$out/neutral/summary.txt" ]; then step "neutral: red (rc=$nrc, no summary: neutral.log)"
    else
      # The programs outside the change that moved, counted by kind (the
      # sources corpus and LangArena's stitched programs), the first five named.
      nsrc=$(grep -h -c '^\(LL-DIFF\|STATUS\|refused-msg\)' "$out/neutral/result.txt" 2>/dev/null); nla=$(grep -h -c '^\(LL-DIFF\|STATUS\|refused-msg\)' "$out/neutral/la-result.txt" 2>/dev/null)
      nmoved=$(( ${nsrc:-0} + ${nla:-0} ))
      moved=$(grep -h '^\(LL-DIFF\|STATUS\|refused-msg\)' "$out/neutral/result.txt" "$out/neutral/la-result.txt" 2>/dev/null | awk '{ print $NF }' | head -n 5 | tr '\n' ' ')
      [ "$nmoved" -gt 0 ] && moved="$nmoved moved ($nsrc sources, $nla LangArena), the first $([ "$nmoved" -gt 5 ] && echo five || echo "$nmoved"): $moved"
      step "neutral: against $WAVE_BASE's $(git rev-parse --short=8 "$wbase") ($entry): $(tr '\n' ';' < "$out/neutral/summary.txt")${moved:+ outside the change: $moved}(neutral/; a difference is explained in the record, not red)"
    fi
  fi
else step "neutral: skipped (WAVE_BASE unset)"; fi

# 5d. d-stress: D' built under the full stress mode, and under the sixth
# pass's variant when that pass runs, each C' byte for byte.
if want dstress; then
  curname=d-stress; ds_line=""; ds_red=""
  for ds_m in plain age; do
    [ "$ds_m" = age ] && [ "$sixth" != 1 ] && continue
    ds_out=$out/dstress; ds_env=""
    [ "$ds_m" = age ] && { ds_out=$out/dstress-age; ds_env="AVANT_GC_STRESS_AGE=$stress_age"; }
    t0=$(now)
    # shellcheck disable=SC2086
    lk shared/$([ "$ds_m" = age ] && echo 2 || echo 1) "d-stress $ds_m" env -u AVANT_GC_STRESS_AGE $ds_env timeout -k 10 3600 sh tools/d-stress.sh "$ds_out" < /dev/null >> "$out/dstress.log" 2>&1
    ds_rc=$?; t1=$(now)
    ds_l=$(tail -n 1 "$ds_out/d-stress.txt" 2> /dev/null)
    [ $ds_rc -eq 0 ] || ds_red=1
    ds_line="$ds_line${ds_line:+; }${ds_l:-no line (rc=$ds_rc: dstress.log)}, $(own "$t0" "$t1")"
  done
  if [ -z "$ds_red" ]; then step "d-stress: green ($ds_line)"; else step "d-stress: red ($ds_line)"; fi
else skipped dstress d-stress; fi

# 5e. the instruments' verdicts (started after the build, above).
if want instruments; then
  curname=instruments
  if [ -z "$inst_list" ]; then step "instruments: none run ($inst_why)"
  elif [ -z "$inst_pid" ]; then step "instruments: red (not started: no C' at bin/avant-c-llvm)"
  else
    t0=$(now); wait "$inst_pid"; irc=$?; inst_pid=""
    step "instruments: $(echo "$inst_list" | tr ' ' ',') ($inst_why)"
    if [ -s "$out/instruments/summary.txt" ]; then
      grep -E '^[a-z0-9]+: ' "$out/instruments/summary.txt" | grep -v '^instruments: ' | while IFS= read -r i_l; do echo "instruments: $i_l"; done > "$out/instruments-lines.txt"
      while IFS= read -r i_l; do step "$i_l"; done < "$out/instruments-lines.txt"
      [ $irc -eq 0 ] || grep -q ': red' "$out/instruments-lines.txt" || step "instruments: red (status $irc: instruments.log)"
    else step "instruments: red (status $irc, no summary$(sed -n 's/^cpu-bound: stopped: \([^:]*\):.*/: \1/p' "$out/instruments.log" | head -n 1): instruments.log)"; fi
  fi
else skipped instruments instruments; fi
}

if [ "${WAVE_PART:-}" = shared ]; then shared_steps; exit 0; fi

# 1. provenance
# The /tmp the litter check reads (WAVE_TMP, for the tool's own tests).
tmpd=${WAVE_TMP:-/tmp}
cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor 2>/dev/null | sort | uniq -c > "$out/governor.txt"
find "$tmpd" -mindepth 1 -maxdepth 1 | LC_ALL=C sort > "$out/tmp-before.txt"
if ! head_rev=$(git rev-parse --verify -q HEAD 2>/dev/null) || [ "$(git rev-parse --show-toplevel 2>/dev/null)" != "$(pwd -P)" ]; then
  echo "not a git checkout of its own: $root" > "$out/head.txt"
  step "head: red (not a git checkout: no commit to name)"
elif ! git status --short > "$out/status.txt" 2>&1; then
  { echo "$head_rev"; cat "$out/status.txt"; } > "$out/head.txt"
  step "head: red (git status failed: $(tail -1 "$out/status.txt"))"
else
  { echo "$head_rev"; git rev-parse 'HEAD^{tree}'; cat "$out/status.txt"; } > "$out/head.txt"
  if [ -s "$out/status.txt" ]; then step "head: red (the tree is not clean)"; else step "head: $head_rev clean (tree $(git rev-parse 'HEAD^{tree}'))"; fi
fi
rm -f "$out/status.txt"
step "$lock_line"

# 1d. WAVE_REUSE=INT_OUT (a release): the integration's green final INT_OUT
# stands for this head when the head changes only what no compile reads,
# checked here: INT_OUT's head is an ancestor of HEAD, every path changed
# since is README.md, CHANGELOG.md, BENCHMARKS.md or avant.toml (its
# `version = "..."` line alone), and B, C' and avant_rt.o built here are
# INT_OUT's byte for byte (letters.txt; the version is read from a
# compiler's versions.txt, not compiled in). Then only what those files
# reach runs: the documents' checks (tools/readme-check.sh on README.md,
# CONTRIBUTING.md and DESIGN.md, tools/readme-links.sh on those and
# BENCHMARKS.md, tools/no-ledger-refs.sh, tools/format-check.sh), the test
# files that name README, CHANGELOG, BENCHMARKS or avant.toml on C', and
# the smoke test (step 5b) of the package; the last line reads `WAVE FINAL
# GREEN (carried over from INT_OUT ...)`. Any condition that fails is named
# in a `reuse: refused` line and the whole final runs.
reuse_ok=""
if [ -n "${WAVE_REUSE:-}" ] && [ "${WAVE_PART:-}" != shared ]; then
  ro=$(realpath -m "$WAVE_REUSE"); rwhy=""; curname=reuse
  ihead=$(sed -n '1p' "$ro/head.txt" 2>/dev/null)
  if ! tail -n 1 "$ro/SUMMARY.txt" 2>/dev/null | grep -q '^WAVE FINAL GREEN'; then rwhy="$ro is not a green final"
  elif [ -z "$ihead" ] || ! git merge-base --is-ancestor "$ihead" HEAD 2>/dev/null; then rwhy="its head ${ihead:-unknown} is not an ancestor of HEAD"
  else
    git diff --name-only "$ihead" HEAD > "$out/reuse-changed.txt"
    rother=$(grep -v -x -e README.md -e CHANGELOG.md -e BENCHMARKS.md -e avant.toml "$out/reuse-changed.txt" | head -n 5 | tr '\n' ' ')
    if [ -n "$rother" ]; then rwhy="the head changes ${rother}since it (only README.md, CHANGELOG.md, BENCHMARKS.md and avant.toml's version may change)"
    elif git diff -U0 "$ihead" HEAD -- avant.toml | grep '^[-+]' | grep -v '^\(---\|+++\) ' | grep -q -v '^[-+]version = "[^"]*"$'; then rwhy="avant.toml changes more than its version line"
    fi
  fi
  if [ -z "$rwhy" ]; then
    t0=$(now)
    if lk shared/2 build timeout -k 10 1800 sh tools/letters.sh runtime b c-llvm < /dev/null > "$out/build.log" 2>&1; then
      step "build: C' built by the letters (runtime, b, c-llvm), $(own "$t0" "$(now)")"
      sha256sum bin/avant-b bin/avant-c-llvm runtime/build/avant_rt.o > "$out/letters.txt" 2>&1
      for r_f in bin/avant-b bin/avant-c-llvm runtime/build/avant_rt.o; do
        r_a=$(awk -v f="$r_f" '$2 == f { print $1 }' "$out/letters.txt"); r_b=$(awk -v f="$r_f" '$2 == f { print $1 }' "$ro/letters.txt" 2>/dev/null)
        [ -n "$r_a" ] && [ "$r_a" = "$r_b" ] || rwhy="$rwhy${rwhy:+, }$r_f is not the integration's"
      done
    else rwhy="the letters did not build (build.log)"; fi
  fi
  if [ -n "$rwhy" ]; then step "reuse: refused ($rwhy): the whole final runs"
  else
    reuse_ok=1
    step "reuse: $ro (head $ihead) stands for this head: $(wc -l < "$out/reuse-changed.txt") files changed since, all documents ($(tr '\n' ' ' < "$out/reuse-changed.txt")); B, C' and avant_rt.o are its byte for byte"
    # The documents' checks, as the gate runs them, on C'.
    curname=documents
    # shellcheck disable=SC2016
    lk shared/1 documents sh -c 'cc=$1/bin/avant-c-llvm; d=$2; bad=""; mkdir -p "$d"
      for m in README.md CONTRIBUTING.md DESIGN.md; do
        [ "$m" = DESIGN.md ] && ! grep -q "^\`\`\`" DESIGN.md && continue
        env -u AVANT_BACKEND AVANT_COMPILER="$cc" timeout -k 10 900 sh tools/readme-check.sh "$m" > "$d/check-$m.log" 2>&1 < /dev/null || bad="$bad check:$m"
      done
      for m in README.md CONTRIBUTING.md DESIGN.md BENCHMARKS.md; do
        timeout -k 10 300 sh tools/readme-links.sh "$m" > "$d/links-$m.log" 2>&1 < /dev/null || bad="$bad links:$m"
      done
      sh tools/no-ledger-refs.sh > "$d/no-ledger-refs.log" 2>&1 < /dev/null || bad="$bad no-ledger-refs"
      fs=$(sed -n "s/^FORMAT_SKIP=\"\(.*\)\"\$/\1/p" tools/gate.sh | head -n 1)
      env -u AVANT_BACKEND AVANT_COMPILER="$cc" timeout -k 10 300 sh tools/format-check.sh $fs > "$d/format-check.log" 2>&1 < /dev/null || bad="$bad format"
      [ -z "$bad" ] || { echo "$bad" > "$d/red.txt"; exit 1; }' documents "$root" "$out/documents" < /dev/null > "$out/documents.log" 2>&1
    drc=$?
    if [ $drc -eq 0 ]; then step "documents: green (README, CONTRIBUTING and DESIGN checked and their links, BENCHMARKS' links, no ledger references, format: documents/)"
    else step "documents: red ($(cat "$out/documents/red.txt" 2>/dev/null || echo "rc=$drc"): documents/)"; fi
    # The test files that read the documents or avant.toml, on C'.
    git grep -l -E 'README|CHANGELOG|BENCHMARKS|avant\.toml' -- 'tests/cases/test_*.av' > "$out/reuse-tests.txt" 2>/dev/null
    curname="document tests"
    # shellcheck disable=SC2046
    lk shared/8 "document tests" env -u AVANT_BACKEND -u AVANT_COMPILER timeout -k 10 1800 ./bin/avant-c-llvm test --junit "$out/reuse-tests.xml" $(cat "$out/reuse-tests.txt") < /dev/null > "$out/reuse-tests.log" 2>&1
    trc=$?
    if [ $trc -eq 0 ]; then step "document tests: $(grep -E 'failed, .* passed' "$out/reuse-tests.log" | tail -n 1) ($(wc -l < "$out/reuse-tests.txt") files naming the documents or avant.toml: reuse-tests.txt)"
    else step "document tests: red (rc=$trc; $(grep -E 'failed, .* passed' "$out/reuse-tests.log" | tail -n 1): reuse-tests.log)"; fi
    # The package and its smoke test (step 5b) alone.
    WAVE_ONLY=smoke; WAVE_BUILD=0; WAVE_BESIDE=0; export WAVE_ONLY WAVE_BUILD WAVE_BESIDE
  fi
fi

rm -f "$out/.cases-stop"
if [ -n "$runner" ] && [ "${WAVE_GROUP:-0}" = 1 ]; then
  # One runner call for the shared steps: the lock is taken once, so a
  # whole-machine run of another lane that arrives meanwhile waits for the
  # whole shared part instead of going first at the next step. The script
  # itself runs them (WAVE_PART=shared), in this private /tmp; its lines go
  # to SUMMARY.txt as the steps end.
  t0=$(now); curname="shared steps"
  lk shared/24 "shared steps" env WAVE_PART=shared WAVE_RUNNER= WAVE_IN_PRIVATE_TMP=1 WAVE_PRIVATE_TMP_MODE="$pt_mode" \
    sh "$root/tools/wave-final.sh" "$out" ${base:+"$base"} < /dev/null
  grc=$?; t1=$(now)
  # What the steps left for the later ones: the verdicts, the base cache's entry.
  red=""
  while IFS= read -r sl; do case "$sl" in *": red"*) red="$red ${sl%%:*}" ;; esac; done < "$out/SUMMARY.txt"
  entry=""; [ -s "$out/base-cache.txt" ] && entry=$(cat "$out/base-cache.txt")
  [ -z "$base" ] && [ -n "$entry" ] && base=$entry/gcstats
  if [ $grc -eq 0 ]; then step "shared steps: one runner call, wall $(own "$t0" "$t1")"
  else step "shared steps: red (the runner call's rc=$grc, wall $(own "$t0" "$t1"))"; fi
else shared_steps; fi
if [ -f "$out/.cases-stop" ]; then
  rm -f "$out/.cases-stop"
  step "WAVE ${partial:+PARTIAL }FINAL RED:$red (stopped after the cases: WAVE_CASES_STOP=1)"; cat "$out/SUMMARY.txt"; exit 1
fi

# 6. LangArena (optional)
# This machine's LR reference: WAVE_LR_REFERENCE, else the directory named
# in WAVE_LR_DEFAULT (default ~/.config/avant/lr-reference, one line, kept
# on the machine itself). Its machine.txt must name this machine's CPU and
# thread count: a reference measured elsewhere makes every ratio wrong.
la_ref() {
  ref=${WAVE_LR_REFERENCE:-}
  cfg=${WAVE_LR_DEFAULT:-${HOME:-/nonexistent}/.config/avant/lr-reference}
  if [ -z "$ref" ] && [ -f "$cfg" ]; then ref=$(sed -n '1p' "$cfg"); ref_from=" (from $cfg)"; fi
  [ -n "$ref" ] || { ref_why="no LR reference: set WAVE_LR_REFERENCE, or write this machine's reference directory into $cfg"; return 1; }
  [ -d "$ref" ] || { ref_why="the LR reference $ref is not a directory"; return 1; }
  [ -f "$ref/machine.txt" ] || { ref_why="the LR reference $ref has no machine.txt: which machine measured it cannot be checked"; return 1; }
  here_cpu=$(sed -n 's/^model name[[:space:]]*: *//p' "${WAVE_CPUINFO:-/proc/cpuinfo}" | head -n 1)
  here_n=$(getconf _NPROCESSORS_ONLN)
  # machine.txt may add a note in parentheses after the CPU's name; the
  # name's own parentheses (Intel(R) Xeon(R) ...) stay.
  ref_cpu=$(sed -n 's/^cpu: *//p' "$ref/machine.txt" | sed 's/ ([^()]*)$//' | head -n 1)
  ref_n=$(sed -n 's/^threads: *//p' "$ref/machine.txt" | head -n 1)
  if [ "$ref_cpu" != "$here_cpu" ] || [ "$ref_n" != "$here_n" ]; then
    ref_why="the LR reference $ref was measured on another machine ($ref_cpu, $ref_n threads; this one: $here_cpu, $here_n threads)"
    return 1
  fi
}
# The LR re-measure's rows the undisturbed rule still called disturbed after
# their retries (lr-table.sh's last column), named in the step's line.
la_disturbed() {
  awk -F'\t' '!/^#/ && $1 != "task" && $13 ~ /^no/ { n++; t = t (t == "" ? "" : ", ") $1 }
    END { if (n) printf "; %d disturbed after retries, not evidence: %s", n, t }' "$la/lr-avant.tsv" 2>/dev/null
}
if [ "${WAVE_LA:-0}" = 1 ] && ! want la; then step "langarena: skipped (WAVE_ONLY=$WAVE_ONLY)"
elif [ "${WAVE_LA:-0}" = 1 ] && [ -n "$red" ] && [ "${WAVE_LA_ON_RED:-0}" != 1 ]; then
  # A red step means the head changes and the final runs again: its
  # LangArena timing would hold the whole machine for numbers no one uses.
  step "langarena: skipped (a step is red:$red; the final runs again on the fixed head; WAVE_LA_ON_RED=1 times it anyway)"
elif [ "${WAVE_LA:-0}" = 1 ]; then
  side=${WAVE_LA_SIDE:-}; ref_from=""; ref_why=""
  if [ -z "$side" ] || [ ! -d "$side/avant" ] || [ ! -d "$side/LangArena" ]; then
    step "langarena: red (set WAVE_LA_SIDE with avant/ and LangArena/)"
  elif ! la_ref; then
    step "langarena: red ($ref_why)"
  else
    echo "$ref$ref_from" > "$out/lr-reference.txt"
    la="$out/la"; mkdir -p "$la"
    curname=langarena
    # The harness binary of that checkout, built once (tools/la-harness.sh):
    # a build, on the shared side.
    # shellcheck disable=SC2016
    lk shared/2 "langarena harness" sh -c 'cd "$1" && h=$(sh tools/la-harness.sh 2> "$2/harness-build.log" < /dev/null) && echo "$h" > "$2/harness.txt"' la-harness "$side/avant" "$la"
    # The twins at once on the NUMA nodes (tools/la-twins.py), where the
    # machine has two or more and numactl: the estimates that order them
    # are the base's twin times when BASE_STATS's final has them.
    twins_at_once=0
    if [ "${WAVE_LA_TWINS_AT_ONCE:-1}" != 0 ] && command -v numactl > /dev/null 2>&1 \
      && [ "$(ls -d /sys/devices/system/node/node[0-9]* 2>/dev/null | wc -l)" -ge 2 ]; then twins_at_once=1; fi
    est=""; [ -n "$base" ] && [ -f "$(base_final)/la/lr-avant-pure.tsv" ] && est=$(base_final)/la/lr-avant-pure.tsv
    # The timing alone holds the whole machine: the prod pass, then the LR
    # re-measure of its binaries (the tasks; with the twins at once, then
    # the twins on the nodes and the harness's reports again). Its own
    # start and end (timed.txt) give the time it held the machine, the
    # lock's wait left out.
    # shellcheck disable=SC2016
    lk timed langarena sh -c 'date +%s.%N > "$2/timed.txt"; h=$(cat "$2/harness.txt" 2>/dev/null) || exit 3; echo "harness: $h" > "$2/la-prod.log"
      t0=$(date +%s.%N)
      tw=; [ "$7" = 1 ] && tw=0
      cd "$1" && env AVANT_COMPILER="$3/bin/avant-c-llvm" AVANT_CODEGEN=release AVANT_RESULTS_DIR="$2" ${tw:+AVANT_TWINS=0} \
        timeout -k 10 2700 "$h" prod < /dev/null >> "$2/la-prod.log" 2>&1
      echo "prod $? $t0 $(date +%s.%N)" > "$2/prod.txt"
      env ${tw:+LR_TWINS=0} sh tools/lr-table.sh avant "$4/langarena/tmp" "$5/LangArena/run.js" "$2/lr-avant.tsv" < /dev/null > "$2/lr-avant.log" 2>&1
      lrc=$?
      if [ "$7" = 1 ]; then
        t1=$(date +%s.%N)
        AVANT_COMPILER="$3/bin/avant-c-llvm" AVANT_CODEGEN=release timeout -k 10 2700 python3 -I tools/la-twins.py "$2" "$h" "$5/LangArena/run.js" ${8:+--estimates "$8"} < /dev/null > "$2/twins.log" 2>&1
        echo "twins $? $t1 $(date +%s.%N)" > "$2/twins.txt"
        # the reports again, with the twins merged in: a pass that measures nothing
        AVANT_COMPILER="$3/bin/avant-c-llvm" AVANT_CODEGEN=release AVANT_RESULTS_DIR="$2" AVANT_TASK_LIST=- \
          timeout -k 10 300 "$h" prod < /dev/null >> "$2/la-prod.log" 2>&1 || lrc=4
      fi
      [ $lrc -eq 0 ] && sh tools/lr-table.sh table "$6" "$2" "$5/LangArena/results/2026-10-21-kostya-ms7c37.js" < /dev/null > "$2/table.md" 2> "$2/table.log"
      lrc=$?; date +%s.%N >> "$2/timed.txt"; exit $lrc' la-timed "$side/avant" "$la" "$root" "$root" "$side" "$ref" "$twins_at_once" "$est"
    lrc=$?; curname=floor
    # The programs this timing measured, by content (the stitched sources):
    # a later final's layout step takes this one as its base only when its
    # own programs are these (same_built, below).
    stitched_list "$root/langarena/tmp" > "$la/stitched.txt"
    rc=$(awk '{ print $2 }' "$la/prod.txt" 2>/dev/null); [ -n "$rc" ] || rc=none
    pw=$(awk '{ printf "%.1f", $4 - $3 }' "$la/prod.txt" 2>/dev/null)
    twl=""
    if [ $twins_at_once = 1 ]; then
      trc=$(awk '{ print $2 }' "$la/twins.txt" 2>/dev/null); [ -n "$trc" ] || trc=none
      [ "$trc" = 0 ] || rc="$rc, twins rc=$trc"
      twl="; the twins on the NUMA nodes at once: $(sed -n 's/^la-twins: //p' "$la/twins.log" 2>/dev/null | head -n 1) (la/twins.tsv)"
    fi
    if [ -n "$runner" ]; then held_what="the whole machine held"; else held_what="the timed part took"; fi
    held=$(awk 'NR == 1 { a = $1 } NR == 2 { printf "%.1f", $1 - a }' "$la/timed.txt" 2>/dev/null)
    if [ "$rc" = 0 ] && [ $lrc -eq 0 ]; then step "langarena: prod rc=0 wall=$pw s$twl; LR table la/table.md against $ref$ref_from$(la_disturbed); $held_what ${held:-?} s"; else step "langarena: red (prod rc=$rc, LR table rc=$lrc)"; fi
    # The floor: tools/floor.py on la/table.md, beside the base's.
    fbase=${WAVE_FLOOR_BASE:-}
    [ -z "$fbase" ] && [ -n "$base" ] && [ -f "$(base_final)/la/table.md" ] && fbase=$(base_final)/la/table.md
    if [ $lrc -eq 0 ]; then
      {
        echo "# The floor: tasks where Avant is behind Crystal or Go, in time or memory"
        echo
        echo "Re-derived by \`tools/floor.py\` from \`la/table.md\` (the combined table's \"vs Crystal\" and \"vs Go\" columns, a ratio above 1.00)${fbase:+, beside the base's \`$fbase\`}; the totals from \`la/runtime.tsv\`."
        echo
        python3 -I tools/floor.py "$la/table.md" --runtime "$la/runtime.tsv" ${fbase:+--base "$fbase"} ${WAVE_FLOOR_BASE_LABEL:+--base-label "$WAVE_FLOOR_BASE_LABEL"} 2> "$out/floor.err"
      } > "$out/floor.md"
      frc=$?
      if [ $frc -eq 0 ]; then step "floor: $(grep -E '^[0-9]+ tasks' "$out/floor.md" | head -1) (floor.md)"; else step "floor: red (tools/floor.py rc=$frc; floor.err)"; fi
    else step "floor: red (no LR table)"; fi
    # Layout?: a task whose time moved against the base's LR re-measure
    # while its instruction count (the head's C' and the base cache's, on
    # the same stitched programs) did not is named, here and in floor.md,
    # and judged by its own layouts below. Only when the base's table and the base cache are of one
    # tree, so the times and the counts are of one base.
    curname=layout
    # Two trees are one base for the times and the counts when what the
    # programs are built from is the same in both: a base branch moved by a
    # commit that touches only tests or tools is still the base. A tree this
    # repository does not hold is only equal to itself.
    # langarena/ is not tracked in this repository (its tree compares equal):
    # the programs are compared by content too, the base final's stitched
    # sources (la/stitched.txt) against this run's.
    same_built() {
      [ -n "$1" ] && [ -n "$2" ] && git cat-file -e "$1^{tree}" 2> /dev/null && git cat-file -e "$2^{tree}" 2> /dev/null || return 1
      for sb_p in compiler runtime lib tests/fixtures langarena; do
        [ "$(git rev-parse -q --verify "$1:$sb_p" 2> /dev/null)" = "$(git rev-parse -q --verify "$2:$sb_p" 2> /dev/null)" ] || return 1
      done
      bst=$(dirname "$(dirname "$fbase")")/la/stitched.txt
      if [ -s "$bst" ] && [ -s "$la/stitched.txt" ]; then cmp -s "$bst" "$la/stitched.txt" || return 1; fi
      return 0
    }
    blr=${fbase:+$(dirname "$fbase")/lr-avant.tsv}
    btree=""; [ -n "$fbase" ] && btree=$(sed -n '2p' "$(dirname "$(dirname "$fbase")")/head.txt" 2>/dev/null)
    if [ $lrc -ne 0 ]; then :
    elif [ -z "$entry" ]; then step "layout: skipped (WAVE_BASE unset: no base instruction counts)"
    elif [ -z "$blr" ] || [ ! -f "$blr" ]; then step "layout: skipped (no base LR re-measure: lr-avant.tsv beside the floor's base table)"
    elif [ "$btree" != "$(basename "$entry")" ] && ! same_built "$btree" "$(basename "$entry")"; then step "layout: skipped (the floor's base table is of tree ${btree:-unknown}, the base cache's entry of $(basename "$entry"), which differ in what the programs are built from (compiler/, runtime/, lib/, tests/fixtures/, langarena/, or the stitched programs, la/stitched.txt): times and counts of two bases; a statistics base of that tree: check out $WAVE_BASE (tree $(basename "$entry")), run WAVE_ONLY=stats,la WAVE_LA=1 sh tools/wave-final.sh there, and name its OUT as BASE_STATS)"
    else
      # shellcheck disable=SC2016
      lk shared/3 "langarena counts" sh -c 'lap=$(BASE_CACHE=$(dirname "$1") sh tools/base-cache.sh --la "$(basename "$1")" 2> "$2/ins-head.log" < /dev/null) || exit 3
        echo "$lap" > "$2/la-part.txt"
        sh tools/la-count.sh . "$lap" "$2/ins-head.tsv" < /dev/null >> "$2/ins-head.log" 2>&1; exit 0' la-counts "$entry" "$la"
      if [ -s "$la/ins-head.tsv" ] && [ -s "$la/la-part.txt" ]; then
        ll=$(python3 -I tools/layout-flag.py "$la/lr-avant.tsv" "$blr" "$la/ins-head.tsv" "$(cat "$la/la-part.txt")/ins.tsv" "$la/layout.tsv" 2> "$la/layout.err")
        # Each task so flagged is timed again across its own layouts (the
        # head's program at several code shifts, tools/layout-check.sh):
        # it stays layout? only when the base's time lies within that
        # spread; one beyond it moved more than its address moves it.
        spread=""
        if [ -n "$ll" ] && [ "$(wc -l < "$la/layout.tsv")" -gt 1 ]; then
          # shellcheck disable=SC2046
          lk shared/3 "layout check build" sh tools/layout-check.sh build "$(cat "$la/la-part.txt")" "$la/layout-check" $(awk -F'\t' 'NR > 1 { print $2 }' "$la/layout.tsv") < /dev/null > "$la/layout-check.log" 2>&1 \
            && lk timed "layout check" sh tools/layout-check.sh time "$la/layout-check" "$side/LangArena/run.js" < /dev/null >> "$la/layout-check.log" 2>&1 \
            && spread=$(python3 -I tools/layout-flag.py --spread "$la/layout.tsv" "$la/layout-check/rounds" 2>> "$la/layout.err")
          [ -n "$spread" ] && ll=$spread || ll="$ll; the check across layouts failed (la/layout-check.log), so every one stays layout?"
        fi
        if [ -n "$ll" ]; then
          step "$ll (la/layout.tsv)"
          if [ -f "$out/floor.md" ]; then
            {
              echo
              echo "## Layout?"
              echo
              echo "Tasks whose time moved against the base's (\`$blr\`) while their instruction count did not (the head's C' and the base cache's, \`la/ins-head.tsv\` and the part's \`ins.tsv\`), each timed again with its code at several shifts (\`tools/layout-check.sh\`, \`la/layout-check/\`): **layout?** when the base's time lies within the head's range across its layouts (the address alone covers the difference), **beyond** when it lies outside (the change, or noise in the one-pass times)."
              echo
              if [ "$(wc -l < "$la/layout.tsv")" -gt 1 ]; then
                echo "| Task | Base s | Head s | Time | Instructions | Head across layouts s | Verdict | On the floor |"
                echo "| --- | ---: | ---: | ---: | ---: | ---: | --- | --- |"
                awk -F'\t' 'FILENAME == ARGV[1] { if ($0 ~ /^\| [A-Z]/) { split($0, c, " \\| "); sub(/^\| /, "", c[1]); fl[c[1]] = 1 }; next }
                  FNR > 1 { printf "| %s | %.3f | %.3f | %s%% | %s%% | %s | %s | %s |\n", $1, $3, $4, $5, $6, (NF >= 10 ? $7 "–" $8 : "—"), (NF >= 10 ? $10 : "layout?"), ($1 in fl) ? "yes" : "no" }' "$out/floor.md" "$la/layout.tsv"
              else echo "None: $ll."; fi
            } >> "$out/floor.md"
          fi
        else step "layout: red (tools/layout-flag.py failed: la/layout.err)"; fi
      else step "layout: red (no head instruction counts: la/ins-head.log)"; fi
    fi
  fi
else step "langarena: skipped (WAVE_LA unset)"; fi

# 7. litter and summary
# Litter is an entry this run's steps left in /tmp: one there after and
# not before. An entry gone during the run is another program removing
# its own (a lane's temporary directory, a daemon's socket): listed, not
# red. (The gate checks its own litter in a private /tmp.)
curname=""
find "$tmpd" -mindepth 1 -maxdepth 1 | LC_ALL=C sort > "$out/tmp-after.txt"
LC_ALL=C comm -13 "$out/tmp-before.txt" "$out/tmp-after.txt" > "$out/tmp-new.txt"
LC_ALL=C comm -23 "$out/tmp-before.txt" "$out/tmp-after.txt" > "$out/tmp-gone.txt"
gone=$(wc -l < "$out/tmp-gone.txt")
if [ -s "$out/tmp-new.txt" ]; then step "tmp: red ($(wc -l < "$out/tmp-new.txt") new in $tmpd, tmp-new.txt: $(head -3 "$out/tmp-new.txt" | tr '\n' ' '); $pt_mode)"
elif [ "$gone" -gt 0 ]; then step "tmp: nothing new ($gone gone during the run, removed by their owners: tmp-gone.txt; $pt_mode)"
else step "tmp: unchanged ($pt_mode)"; fi
if [ -n "$partial" ]; then
  # Not a final: only the named steps ran (WAVE_ONLY), so no line reads as one.
  if [ -z "$red" ]; then step "WAVE PARTIAL GREEN (only: $WAVE_ONLY; not a final)"; cat "$out/SUMMARY.txt"; exit 0; fi
  step "WAVE PARTIAL RED:$red (only: $WAVE_ONLY; not a final)"; cat "$out/SUMMARY.txt"; exit 1
fi
if [ -n "$reuse_ok" ]; then
  if [ -z "$red" ]; then step "WAVE FINAL GREEN (carried over from $ro, the final of $ihead: this head changes only its documents, which ran here)"; cat "$out/SUMMARY.txt"; exit 0; fi
  step "WAVE FINAL RED:$red (the documents' steps of a carried-over final, $ro)"; cat "$out/SUMMARY.txt"; exit 1
fi
if [ -z "$red" ]; then step "WAVE FINAL GREEN"; cat "$out/SUMMARY.txt"; exit 0; fi
step "WAVE FINAL RED:$red"; cat "$out/SUMMARY.txt"; exit 1
