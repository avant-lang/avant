#!/bin/sh
# The letters, in one place: the runtime, B (the seed builds it),
# and the compilers B builds. Never compile the compiler with the compiler
# under test: B always comes from the seed, C' from B, D' from C'.
#
#   sh tools/letters.sh [STEP...]     (any directory; default: runtime b c-llvm)
#   sh tools/letters.sh --print-seed  prints the seed directory the steps use
#                                     (LETTERS_SEED or the default; the one
#                                     place the default is computed)
#
# STEP is one of:
#   runtime  sh runtime/build.sh (it also builds runtime/build/avant_llvm.o
#            through tools/build-llvm.sh, cached)
#   b        the seed compiles compiler/main.av into bin/avant-b, --debug;
#            a B that carries .llvm_stackmaps (built by a seed older than
#            v0.35.0, whose back end emitted statepoints) is refused: the
#            runtime has no stackmap walker (the
#            refused bin/avant-b is removed)
#   c-llvm   C': bin/avant-b compiles compiler/main.av
#            into bin/avant-c-llvm, --debug
#   d-llvm   D': bin/avant-c-llvm compiles compiler/main.av into
#            bin/avant-d-llvm, --debug
#   c-release  the compiler a release ships: bin/avant-b
#            compiles compiler/main.av into bin/avant-c-release, --release
#            (built once per release; the letters and the gate stay
#            --debug)
#   d-stress D' under the full stress mode: bin/avant-c-llvm compiles
#            compiler/main.av into bin/avant-d-stress, --debug, with
#            AVANT_GC_STRESS=1 (a collection at every allocation: the
#            compiler's whole runtime traffic, the largest program
#            there is, checked at each allocation) and as long a limit as
#            it needs (LETTERS_STRESS_TIMEOUT, default 1800 CPU-seconds; 4 to 10
#            minutes here); tools/d-stress.sh runs it and compares it
#            with C'
#
# Each compiler step also writes OUT.versions.txt beside the compiler it
# built (record below): what `avant version` prints for it.
#
# The names keep the letter and the back end that built it (c-llvm,
# d-llvm; the old back end's C, letter c, retired with it). C' is
# built by B and D' by C'; C' is judged only by D' and the suite (C' = D'
# byte for byte, and the pre-optimization .ll of compiler/main.av from
# both, through `avant __emit-ll`, is the fixed point;
# tools/gate.sh runs it). Every compiler B builds, and B's own compiles,
# use the tree's only back end: no AVANT_BACKEND is set (an ambient one is
# removed).
#
# The compiler links the in-process LLVM: every compiler build gets
# runtime/build/avant_llvm.o as a link argument (COMPILER_LINK below);
# a user program never does.
#
# Every compiler build runs in the verify mode (AVANT_VERIFY=1: the MIR
# verifier at stage final and LLVM's verifier, compiler/llvm/driver.av).
#
# The compilers link with mold when it is installed (LETTERS_MOLD, else
# `mold` on PATH; LETTERS_MOLD=none for GNU ld) and the compiler it linked
# starts (`OUT version`, bounded by CPU time and tried up to three times,
# each failure written to the log); a compiler that does not start is
# linked again with GNU ld, cc's default, which every later step then uses. The first
# step says which linker. mold reads the 115 MB LLVM object in a fifth of
# GNU ld's time. The compilers keep linking user
# programs with cc's default. LETTERS_MOLD_CHECK=fail makes the start
# check fail (to test the fallback).
#
# Environment:
#   LETTERS_SEED      seed directory with avant (default bin/v0.54.0, the
#                     release; a seed must emit the runtime call table, so
#                     v0.35.0 and v0.36.0 no longer build a correct B since
#                     the C-stack scans retired); relative to the checkout.
#                     Seeds older than v0.35.0
#                     (v0.34.0, bin/seeds/s28-w2) are not supported: their B
#                     carries LLVM stack maps the runtime no longer walks.
#                     A seed must also have the 64-bit `Int` (v0.41.0 or
#                     later): the runtime has one ABI, and a
#                     32-bit-`Int` seed's B would call it with the wrong
#                     widths. And it must be v0.51.0 or later: a seed
#                     must link the runtime's hot thread-locals' object
#                     (runtime/build/avant_tls.o) last by itself, which
#                     older seeds do not know, so their B does not link.
#   LETTERS_TIME_DIR  when set, each build's `/usr/bin/time -p` goes to
#                     LETTERS_TIME_DIR/time-build-<step>.txt (b, c-llvm,
#                     d-llvm, c-release, d-stress)
#
# Every child runs under `bounded` below (runtime 300 CPU-seconds, a compiler
# build 900) with stdin from /dev/null. Output goes to stdout and stderr. The
# exit status is the first failing step's (124 when stopped as hung), else 0;
# 2 on a usage error.
#
# The bound is the work's, not the wall's: a build that needs 80 CPU-seconds
# takes four minutes on a machine with a run queue of several per CPU, and a
# limit in wall seconds stopped such a build with an empty log (the same build
# finishes alone). `bounded` stops a command (and everything it started) when
# the CPU time of its whole process tree passes the limit (a spinning
# compiler), or when neither that CPU time nor the set of its processes has
# moved for LETTERS_STALL seconds (default 120: a blocked one). A loaded
# machine slows both only by the share of a CPU each process gets, never to
# none.
set -u

root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root" || exit 2
[ -f compiler/main.av ] && [ -f runtime/build.sh ] || { echo "letters: $root is not an avant checkout" >&2; exit 2; }
# One run of the letters in a checkout at a time (they write bin/ and
# runtime/build in place): a second run waits for the first.
if [ -z "${AVANT_LETTERS_LOCK:-}" ] && command -v flock > /dev/null 2>&1; then
  mkdir -p bin
  AVANT_LETTERS_LOCK=1 exec flock "$root/bin/.letters.lock" sh "$root/tools/letters.sh" "$@"
fi

COMPILER_LINK="runtime/build/avant_llvm.o"

# The default seed (a release since v0.37.0): bin/v0.54.0, the release
# archive unpacked (CI pins the same asset). The v0.36.0 release predates the runtime call table: the code it
# emits holds references in registers across runtime helpers that now
# collect, which only the conservative C-stack pin scan made safe, and the
# scan is retired, so a B it builds is wrong (the local seed
# bin/seeds/s28-w16b bridged that gap until v0.37.0). This is the one place
# the default is computed; tools/gate.sh asks --print-seed.
default_seed=bin/v0.54.0
if [ -z "${LETTERS_SEED:-}" ] && [ ! -x "$default_seed/avant" ]; then
  echo "letters: the default seed $default_seed is missing: unpack the v0.54.0 release archive there, or set LETTERS_SEED to a seed that emits the runtime call table (v0.36.0's B needs the retired C-stack scan)" >&2
  exit 2
fi
# A seed under the checkout keeps its path under the checkout even when
# bin/vX is a symbolic link to another checkout's seed (symbolic links are
# not resolved, given relative or absolute, as tools/gate.sh passes it):
# the compiler links the runtime of the tree it is started from only when
# its path lies under the working directory (compiler/pipeline.av,
# avant_root), and B must link this tree's runtime, which may export
# functions the seed's own runtime does not have yet.
seed_arg=${LETTERS_SEED:-$default_seed}
case $seed_arg in
  /*) seed=$(realpath -m -s "$seed_arg") ;;
  *) seed=$(realpath -m -s "$(pwd -P)/$seed_arg") ;;
esac
time_dir=${LETTERS_TIME_DIR:-}

if [ "${1:-}" = --print-seed ]; then
  [ $# -eq 1 ] || { echo "letters: --print-seed takes no steps" >&2; exit 2; }
  echo "$seed"
  exit 0
fi

steps="$*"
[ -n "$steps" ] || steps="runtime b c-llvm"
for s in $steps; do
  case "$s" in
    runtime|b|c-llvm|d-llvm|c-release|d-stress) ;;
    *) echo "letters: unknown step $s (runtime, b, c-llvm, d-llvm, c-release, d-stress)" >&2; exit 2 ;;
  esac
done

need_llvm() {
  [ -f "$COMPILER_LINK" ] && return 0
  echo "letters: $COMPILER_LINK is missing: run sh runtime/build.sh (it needs LLVM 22: sh tools/install-llvm.sh)" >&2
  exit 1
}

# The compilers' linker: CC (read by every compiler's link, the seed's
# too) names bin/.letters-ld/cc, which runs cc (or the CC given) with
# -fuse-ld=mold and the chosen mold first on its program path.
mold=${LETTERS_MOLD:-$(command -v mold || echo none)}
link_env=""
link_said=""
link_setup() {
  [ -n "$link_said" ] && return 0
  link_said=1
  if [ "$mold" != none ] && "$mold" --version 2> /dev/null | grep -q '^mold '; then
    d=$root/bin/.letters-ld
    mkdir -p "$d"
    ln -sf "$mold" "$d/ld.mold"
    printf '#!/bin/sh\nexec %s -B%s -fuse-ld=mold "$@"\n' "${CC:-cc}" "$d" > "$d/cc"
    chmod 755 "$d/cc"
    link_env="CC=$d/cc"
    echo "letters: the compilers link with mold ($("$mold" --version | cut -d ' ' -f 1-2))"
  else
    echo "letters: the compilers link with GNU ld (cc's default; no mold)"
  fi
}

# tree_cpu PID: "PID TICKS" for PID and every live descendant: the CPU clock
# ticks each used (user and system, with the children it has reaped).
tree_cpu() {
  t_ps=$(ps -e -o pid= -o ppid= 2> /dev/null) || return 0
  echo "$t_ps" | awk -v root="$1" '
    { p[NR] = $1; q[NR] = $2 }
    END { want[root] = 1
          do { more = 0; for (i = 1; i <= NR; i++) if (!(p[i] in want) && (q[i] in want)) { want[p[i]] = 1; more = 1 } } while (more)
          for (k in want) print k }' | while read -r t_pid; do
    { read -r t_line < "/proc/$t_pid/stat"; } 2> /dev/null || continue
    t_rest=${t_line##*) }
    # shellcheck disable=SC2086
    set -- $t_rest
    echo "$t_pid $(( ${12} + ${13} + ${14} + ${15} ))"
  done
}

# bounded CPU_SECONDS COMMAND...: COMMAND, stdin from /dev/null, stopped as
# hung (status 124, as timeout(1)) when its tree has used CPU_SECONDS of CPU
# time, or has not moved for LETTERS_STALL seconds (see above). TERM first,
# KILL 10 s later; the clock is read, not counted in rounds.
bounded() {
  b_ticks=$(getconf CLK_TCK 2> /dev/null || echo 100)
  b_limit=$(( $1 * b_ticks )); shift
  b_stall=${LETTERS_STALL:-120}
  "$@" < /dev/null &
  b_pid=$!
  b_last=""; b_why=""
  b_moved=$(date +%s); b_at=$b_moved
  while kill -0 "$b_pid" 2> /dev/null; do
    sleep 0.2
    b_now=$(date +%s)
    # a look at the tree every 2 s: a command that ends sooner is never looked at
    [ "$b_now" -ge $(( b_at + 2 )) ] || continue
    b_at=$b_now
    b_snap=$(tree_cpu "$b_pid")
    b_cpu=$(echo "$b_snap" | awk '{ s += $2 } END { print s + 0 }')
    b_sig="$b_cpu $(echo "$b_snap" | awk '{ print $1 }' | sort -n | cksum)"
    # a listing that came back empty (ps failed on a loaded machine) says nothing: not a stall
    if [ "$b_sig" != "$b_last" ] || [ -z "$b_snap" ]; then b_last=$b_sig; b_moved=$b_now; fi
    if [ "$b_cpu" -gt "$b_limit" ]; then b_why="its tree used more than $(( b_limit / b_ticks )) s of CPU time"; fi
    if [ $(( b_now - b_moved )) -ge "$b_stall" ]; then b_why="nothing of its tree moved for $b_stall s"; fi
    if [ -n "$b_why" ]; then
      echo "letters: stopped as hung: $b_why: $*" >&2
      b_all=$(echo "$b_snap" | awk '{ print $1 }' | tr '\n' ' ')
      # shellcheck disable=SC2086
      kill -TERM $b_all 2> /dev/null
      b_t0=$(date +%s)
      while kill -0 "$b_pid" 2> /dev/null && [ $(( $(date +%s) - b_t0 )) -lt 10 ]; do sleep 0.2; done
      # shellcheck disable=SC2086
      kill -KILL $b_all 2> /dev/null
      wait "$b_pid" 2> /dev/null
      return 124
    fi
  done
  wait "$b_pid"
}

# starts OUT: the compiler just built runs: `OUT version`, bounded as a
# build is (60 s of its tree's CPU time, or LETTERS_STALL of nothing
# moving), never by the clock. A probe that fails is tried again, twice,
# 5 s apart, and each failure's status and the start of its error output
# go to the step's log: a start that fails once on a loaded machine does
# not change the linker (a compiler relinked with GNU ld differs from one
# linked with mold, and the gate's C' = D' compares their bytes); only a
# compiler that fails all three probes is linked again.
# LETTERS_MOLD_CHECK=once fails the first probe only (to test the retry).
starts() {
  [ "${LETTERS_MOLD_CHECK:-}" = fail ] && return 1
  s_err="$1.start-err"
  s_try=1
  while :; do
    if [ "${LETTERS_MOLD_CHECK:-}" = once ] && [ "$s_try" -eq 1 ]; then
      echo "the first probe failed on purpose (LETTERS_MOLD_CHECK=once)" > "$s_err"; s_rc=1
    else
      bounded 60 env -u AVANT_ROOT "$1" version > /dev/null 2> "$s_err"; s_rc=$?
    fi
    if [ "$s_rc" -eq 0 ]; then
      rm -f "$s_err"
      [ "$s_try" -gt 1 ] && echo "letters: $1 started at probe $s_try of 3"
      return 0
    fi
    echo "letters: $1 did not start at probe $s_try of 3 (status $s_rc): $(head -c 300 "$s_err" | tr '\n' ' ')"
    if [ "$s_try" -ge 3 ]; then
      rm -f "$s_err"
      return 1
    fi
    s_try=$((s_try + 1))
    sleep 5
  done
}

# b_env: extra VAR=value words for one build's environment, b_timeout: its
# limit in CPU-seconds (900 when unset); both set by the step that needs them.
b_env=""
b_timeout=""
# build LETTER COMPILER OUT MODE [FLAG]
# FLAG is --cpu=baseline for every compiler: the
# avant binary stays on plain x86-64 whatever a program's artifact default
# is, so it runs wherever a developer works. B too since the v0.41.0 seed
# (older seeds predated --cpu and built plain x86-64 themselves).
build() {
  # The step's own environment and limit apply to this build only.
  be=$b_env; bt=$b_timeout; b_env=""; b_timeout=""
  need_llvm
  link_setup
  [ -x "$2" ] || { echo "letters: no compiler at $2" >&2; exit 1; }
  timer=""
  [ -n "$time_dir" ] && timer="/usr/bin/time -p -o $time_dir/time-build-$1.txt"
  rm -f "$3.versions.txt"
  # shellcheck disable=SC2086 # timer, the flag and link_env are words or empty
  bounded "${bt:-900}" env -u AVANT_BACKEND -u AVANT_ROOT AVANT_VERIFY=1 $be $link_env $timer "$2" compile compiler/main.av "$3" "$4" ${5:-} "$COMPILER_LINK" || return $?
  if [ -n "$link_env" ] && ! starts "$3"; then
    echo "letters: $3 linked by mold does not start: linked again with GNU ld, which the later steps use"
    link_env=""
    # shellcheck disable=SC2086 # timer and the flag are words or empty
    bounded "${bt:-900}" env -u AVANT_BACKEND -u AVANT_ROOT AVANT_VERIFY=1 $be $timer "$2" compile compiler/main.av "$3" "$4" ${5:-} "$COMPILER_LINK" || return $?
  fi
  record "$3" "$1"
}

# record OUT STEP: writes OUT.versions.txt, the build's record that
# `avant version` prints: avant.toml's version,
# the commit (unknown outside git), `dirty: yes` when compiler/, lib/ or
# runtime/ differ from that commit (untracked files there included), and
# the step, `lib:` the checkout's lib/ (physical path) that the
# compiler reads its standard library from when AVANT_ROOT is not set
# (so a kept or copied compiler keeps its own library, or
# says it is gone), and `runtime:` the checkout's runtime/ that it links
# and compiles against, the same way. The compiler carries none of it, so a compiler stays
# byte-identical across commits that do not change it.
record() {
  v=$(sed -n 's/^version = "\(.*\)"$/\1/p' avant.toml | head -n 1)
  c=$(git rev-parse HEAD 2>/dev/null) || c=unknown
  {
    [ -z "$v" ] || echo "version: $v"
    echo "avant: $c"
    if [ "$c" != unknown ] && [ -n "$(git status --porcelain -- compiler lib runtime 2>/dev/null)" ]; then
      echo "dirty: yes"
    fi
    echo "built: tools/letters.sh $2"
    echo "lib: $(pwd -P)/lib"
    echo "runtime: $(pwd -P)/runtime"
  } > "$1.versions.txt"
}

# B must carry no LLVM stack maps (the runtime walks none).
check_no_stackmaps() {
  if readelf -S "$1" 2>/dev/null | grep -q '\.llvm_stackmaps'; then
    echo "letters: $1 carries .llvm_stackmaps: the seed $seed is older than v0.35.0, and the runtime no longer walks stack maps (removed $1)" >&2
    rm -f "$1"
    return 1
  fi
}

for s in $steps; do
  case "$s" in
    runtime) bounded 300 sh runtime/build.sh ;;
    b) build b "$seed/avant" bin/avant-b --debug --cpu=baseline && check_no_stackmaps bin/avant-b ;;
    c-llvm) build c-llvm ./bin/avant-b bin/avant-c-llvm --debug --cpu=baseline ;;
    d-llvm) build d-llvm ./bin/avant-c-llvm bin/avant-d-llvm --debug --cpu=baseline ;;
    c-release) build c-release ./bin/avant-b bin/avant-c-release --release --cpu=baseline ;;
    d-stress) b_env="AVANT_GC_STRESS=1"; b_timeout=${LETTERS_STRESS_TIMEOUT:-1800}; build d-stress ./bin/avant-c-llvm bin/avant-d-stress --debug --cpu=baseline ;;
  esac
  rc=$?
  [ $rc -eq 0 ] || exit $rc
done
exit 0
