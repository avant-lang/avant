#!/bin/sh
# path-sweep.sh — one command at a sweep of path lengths:
#
#   sh tools/path-sweep.sh [-n MAX] [-j JOBS] [-s STATUS] OUT -- COMMAND [ARG...]
#
# A crash that a gate meets and a loop of the same command does not can be
# a layout effect, not a load effect: the paths a program reads (its
# working directory, TMPDIR, a file's name) move the heap's first
# allocations with their lengths, and the gate's scratch path is longer
# than a loop's. Before calling a failure load-dependent, run it here.
#
# For each K in 1..MAX (default 48) the command runs once in a new
# directory OUT/runs/D whose last name is K letters long, as its working
# directory and its TMPDIR, with every `@DIR@` in COMMAND and its arguments
# replaced by that directory; stdin from /dev/null. A run fails when its
# status is not STATUS (default 0). JOBS runs at once (default 8). Each
# failed run's output stays in OUT/fail-K.log; the passing ones' are
# removed. Prints one line, `lengths MAX, failed N: K K ...` (`failed 0`
# alone when none failed), and exits 1
# when any run failed, 0 when none did, 2 on a usage error.
set -u
max=48; jobs=8; want=0
usage() { echo "usage: sh tools/path-sweep.sh [-n MAX] [-j JOBS] [-s STATUS] OUT -- COMMAND [ARG...]" >&2; exit 2; }
while [ $# -gt 0 ]; do
  case "$1" in
    -n) [ $# -ge 2 ] || usage; max=$2; shift 2 ;;
    -j) [ $# -ge 2 ] || usage; jobs=$2; shift 2 ;;
    -s) [ $# -ge 2 ] || usage; want=$2; shift 2 ;;
    --) usage ;;
    -*) usage ;;
    *) break ;;
  esac
done
[ $# -ge 3 ] && [ "$2" = -- ] || usage
for v in "$max" "$jobs" "$want"; do case "$v" in ''|*[!0-9]*) usage ;; esac; done
[ "$max" -ge 1 ] && [ "$jobs" -ge 1 ] || usage
out=$(realpath -m "$1"); shift 2
mkdir -p "$out/runs" || exit 2
rm -f "$out"/fail-*.log "$out/failed"

one() { # K COMMAND...
  k=$1; shift
  d=$out/runs/$(printf '%*s' "$k" '' | tr ' ' x)
  rm -rf "$d"; mkdir -p "$d"
  # The command's words with @DIR@ replaced, as positional parameters.
  n=$#; i=0
  while [ $i -lt $n ]; do
    a=$1; shift
    while :; do
      case "$a" in *@DIR@*) a=${a%%@DIR@*}$d${a#*@DIR@} ;; *) break ;; esac
    done
    set -- "$@" "$a"; i=$((i + 1))
  done
  (cd "$d" && TMPDIR=$d "$@" < /dev/null > "$out/log-$k" 2>&1)
  rc=$?
  if [ "$rc" -ne "$want" ]; then
    echo "status $rc" >> "$out/log-$k"
    mv "$out/log-$k" "$out/fail-$k.log"
    echo "$k" >> "$out/failed"
  else
    rm -f "$out/log-$k"
  fi
  rm -rf "$d"
}

k=1
while [ "$k" -le "$max" ]; do
  j=0
  while [ "$j" -lt "$jobs" ] && [ "$k" -le "$max" ]; do
    one "$k" "$@" &
    k=$((k + 1)); j=$((j + 1))
  done
  wait
done
fails=$(sort -n "$out/failed" 2> /dev/null | tr '\n' ' ' | sed 's/ $//')
nf=0; [ -n "$fails" ] && nf=$(echo "$fails" | wc -w | tr -d ' ')
if [ "$nf" -eq 0 ]; then echo "lengths $max, failed 0"; else echo "lengths $max, failed $nf: $fails"; fi
[ "$nf" -eq 0 ]
