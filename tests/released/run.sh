#!/bin/sh
# The released defects: each program here reproduces a defect that a
# published release has, and passes on a compiler that fixed it. It is
# run by the suite (tests/cases/test_released.av) with the compiler under
# test, and by hand with a published release's compiler to say which
# releases a defect affects.
#
#   sh tests/released/run.sh AVANT WORK [NAME...]
#
# AVANT is the compiler (`AVANT compile SRC OUT FLAGS`); WORK a directory
# for the binaries and outputs; NAME a program's name without `.av`
# (default: every program here). One line per program:
#   NAME: fixed       the run gave NAME.want
#   NAME: affected    it did not (WORK/NAME.got beside NAME.want says how)
#   NAME: not built   the compiler refused the program (WORK/NAME.log): a
#                     release older than the forms the program uses
# The exit status is 0 when every program is fixed, 1 otherwise.
# RELEASED_JOBS programs build and run at once (default 4); a compile is
# stopped after RELEASED_COMPILE_LIMIT seconds (default 300) and reported
# not built.
#
# A program's header comment may hold, each on a line of its own:
#   // released-flags: FLAGS   compile flags (default --debug)
#   // released-env: VAR=v ... environment words for the run
#   // released-cpus: N        the run on the first N CPUs this process may
#                              use (taskset): a task pool's size is the
#                              CPUs it may use, in every release
#   // released-driver: FILE   a Python driver here, run as
#                              `python3 -I FILE BIN WORK` instead of the
#                              program (a server's peer); its stdout and
#                              status are what is compared
# NAME.want is what the fixed run gives: `status N`, then its stdout's
# lines each prefixed `out `, then optional `err-has TEXT` lines, each a
# text the run's stderr must contain.
set -u
[ $# -ge 2 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 2; }
avant=$1
work=$2
shift 2
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$work"
work=$(cd "$work" && pwd)
case $avant in /*) ;; *) avant=$(pwd)/$avant ;; esac
if [ $# -eq 0 ]; then
  set --
  for f in "$here"/*.av; do set -- "$@" "$(basename "$f" .av)"; done
fi
# one_case NAME writes WORK/NAME.verdict: fixed, affected or not built.
one_case() {
  name=$1
  src=$here/$name.av
  want=$here/$name.want
  hdr() { sed -n "s|^// released-$1: *||p" "$src" | head -n 1; }
  flags=$(hdr flags)
  [ -n "$flags" ] || flags=--debug
  envw=$(hdr env)
  driver=$(hdr driver)
  cpus=$(hdr cpus)
  pin=""
  if [ -n "$cpus" ]; then
    list=$(sed -n 's/^Cpus_allowed_list:[[:space:]]*//p' /proc/self/status | tr ',' '\n' | awk -F- '{ if ($2 == "") print $1; else for (i = $1; i <= $2; i++) print i }' | head -n "$cpus" | tr '\n' ',' | sed 's/,$//')
    pin="taskset -c $list"
  fi
  bin=$work/$name
  rm -f "$bin" "$work/$name.got" "$work/$name.out" "$work/$name.err" "$work/$name.verdict"
  # From WORK: an older release links a runtime found from the current
  # directory first, which must not be a checkout's.
  # shellcheck disable=SC2086
  if ! (cd "$work" && exec timeout "${RELEASED_COMPILE_LIMIT:-300}" "$avant" compile "$src" "$bin" $flags > "$work/$name.log" 2>&1 < /dev/null) || [ ! -x "$bin" ]; then
    echo "not built" > "$work/$name.verdict"
    return
  fi
  if [ -n "$driver" ]; then
    # shellcheck disable=SC2086
    (cd "$work" && exec env $envw timeout 120 python3 -I "$here/$driver" "$bin" "$work" > "$work/$name.out" 2> "$work/$name.err" < /dev/null)
  else
    # shellcheck disable=SC2086
    (cd "$work" && exec env $envw timeout 120 $pin "$bin" > "$work/$name.out" 2> "$work/$name.err" < /dev/null)
  fi
  status=$?
  { echo "status $status"; awk '{ print "out " $0 }' "$work/$name.out"; } > "$work/$name.got"
  ok=1
  grep -v '^err-has ' "$want" | cmp -s - "$work/$name.got" || ok=0
  while IFS= read -r line; do
    case $line in
      'err-has '*) grep -qF -- "${line#err-has }" "$work/$name.err" || { ok=0; echo "missing on stderr: ${line#err-has }" >> "$work/$name.got"; } ;;
    esac
  done < "$want"
  if [ $ok -eq 1 ]; then echo fixed; else echo affected; fi > "$work/$name.verdict"
}
# RELEASED_JOBS programs at once (default 4).
jobs=${RELEASED_JOBS:-4}
n=0
for name in "$@"; do
  one_case "$name" &
  n=$((n + 1))
  if [ $n -ge "$jobs" ]; then wait; n=0; fi
done
wait
bad=0
for name in "$@"; do
  v=$(cat "$work/$name.verdict" 2>/dev/null || echo "not run")
  echo "$name: $v"
  [ "$v" = fixed ] || bad=1
done
exit $bad
