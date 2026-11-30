#!/bin/sh
# tools/cpu-bound.py: a command bounded by its tree's CPU time and a stall.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/cpu-bound.sh WORK
#
#   status: a command that ends by itself keeps its status;
#   queued-not-stuck: a step whose lock runner (a stub `ledger run`, no
#     child and no CPU while it "waits for the lock") waits longer than the
#     stall bound, then runs its command, ends green: the wait is no stall;
#   spin-stopped: a command that spins is stopped once its tree has used
#     the CPU budget, status 124, said so, its process gone;
#   hang-stopped: a command that sleeps (no CPU, no process started) is
#     stopped after the stall bound, status 124, said so, its process gone;
#   stuck-in-runner: a command that hangs inside a runner that holds its
#     lock (the runner has a child) is stopped as a stall all the same;
#   orphan-counted: a process left behind by a command that ended is still
#     the tree's: the bound waits for it and stops it;
#   signal-stops: a TERM to the bound stops the whole tree, status 143.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/cpu-bound.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"; mkdir -p "$w" || exit 2
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
cb="python3 -I $root/tools/cpu-bound.py"
# How many times longer than on an idle machine a bound may take: one plus
# the one-minute load per CPU (at most 20).
lf=$(awk -v n="$(nproc 2> /dev/null || echo 1)" '{ f = 1 + int($1 / n); if (f > 20) f = 20; print f }' /proc/loadavg 2> /dev/null || echo 1)
[ -n "$lf" ] || lf=1
gone() { ! kill -0 "$1" 2> /dev/null; }

# A stub lock runner, named as the real one: `ledger run [--wait S] ... -- CMD...` sleeps S seconds with no child
# (as the real one waits in flock or the CPU queue), then runs CMD as its child and ends with its status.
mkdir -p "$w/stub"
cat > "$w/stub/ledger" << 'EOF'
import subprocess, sys, time
a = sys.argv[1:]
assert a[0] == "run"
wait = float(a[a.index("--wait") + 1]) if "--wait" in a else 0
time.sleep(wait)
sys.exit(subprocess.call(a[a.index("--") + 1:]))
EOF

# status
$cb --stall 30 30 -- sh -c 'exit 3' > /dev/null 2> "$w/st.err"; rc=$?
[ $rc -eq 3 ]; say status $? "status $rc: $(cat "$w/st.err")"

# queued-not-stuck: a stall bound of 3 s, the runner waiting 16 s in all (two waits, as a step after a step)
t0=$(date +%s)
$cb --stall 3 30 -- sh -c 'python3 -I "$1/ledger" run --shared --wait 8 -- true && python3 -I "$1/ledger" run --wait 8 -- sh -c "exit 0"' q "$w/stub" > /dev/null 2> "$w/q.err"; rc=$?
t1=$(date +%s)
[ $rc -eq 0 ] && ! grep -q 'stopped' "$w/q.err" && [ $((t1 - t0)) -ge 16 ]; say queued-not-stuck $? "status $rc after $((t1 - t0)) s: $(cat "$w/q.err")"

# spin-stopped: a budget of 2 s of CPU time
t0=$(date +%s)
$cb --stall 60 2 -- sh -c 'echo $$ > "$1"; while :; do :; done' s "$w/spin.pid" > /dev/null 2> "$w/spin.err"; rc=$?
t1=$(date +%s)
[ $rc -eq 124 ] && grep -q '^cpu-bound: stopped: its tree used more than 2 s of CPU time' "$w/spin.err" && gone "$(cat "$w/spin.pid")" \
  && [ $((t1 - t0)) -lt $((30 * lf)) ]
say spin-stopped $? "status $rc after $((t1 - t0)) s: $(cat "$w/spin.err")"

# hang-stopped: a stall bound of 3 s
t0=$(date +%s)
$cb --stall 3 100 -- sh -c 'sleep 1000 & echo $! > "$1"; wait' h "$w/hang.pid" > /dev/null 2> "$w/hang.err"; rc=$?
t1=$(date +%s)
[ $rc -eq 124 ] && grep -q '^cpu-bound: stopped: nothing of its tree moved for 3 s' "$w/hang.err" && gone "$(cat "$w/hang.pid")" \
  && [ $((t1 - t0)) -ge 3 ] && [ $((t1 - t0)) -lt $((30 * lf)) ]
say hang-stopped $? "status $rc after $((t1 - t0)) s: $(cat "$w/hang.err")"

# stuck-in-runner: the runner holds its lock (its command is its child) and the command hangs
t0=$(date +%s)
$cb --stall 3 100 -- python3 -I "$w/stub/ledger" run --shared -- sh -c 'sleep 1000 & echo $! > "$1"; wait' r "$w/run.pid" > /dev/null 2> "$w/run.err"; rc=$?
t1=$(date +%s)
[ $rc -eq 124 ] && grep -q '^cpu-bound: stopped: nothing of its tree moved' "$w/run.err" && gone "$(cat "$w/run.pid")" && [ $((t1 - t0)) -lt $((30 * lf)) ]
say stuck-in-runner $? "status $rc after $((t1 - t0)) s: $(cat "$w/run.err")"

# orphan-counted: the command ends at once, its child (sleeping, in a new session) is left
t0=$(date +%s)
$cb --stall 3 100 -- sh -c 'setsid sleep 1000 > /dev/null 2>&1 < /dev/null & echo $! > "$1"' o "$w/orphan.pid" > /dev/null 2> "$w/orphan.err"; rc=$?
t1=$(date +%s)
[ $rc -eq 124 ] && grep -q 'nothing of its tree moved' "$w/orphan.err" && gone "$(cat "$w/orphan.pid")"
say orphan-counted $? "status $rc after $((t1 - t0)) s: $(cat "$w/orphan.err")"
kill "$(cat "$w/orphan.pid")" 2> /dev/null

# signal-stops
$cb --stall 60 100 -- sh -c 'sleep 1000 & echo $! > "$1"; wait' g "$w/sig.pid" > /dev/null 2> "$w/sig.err" &
cp=$!
i=0; while [ ! -s "$w/sig.pid" ] && [ $i -lt $((100 * lf)) ]; do sleep 0.1; i=$((i + 1)); done
kill -TERM $cp; wait $cp; rc=$?
i=0; while ! gone "$(cat "$w/sig.pid")" && [ $i -lt $((50 * lf)) ]; do sleep 0.1; i=$((i + 1)); done
[ $rc -eq 143 ] && gone "$(cat "$w/sig.pid")"; say signal-stops $? "status $rc: $(cat "$w/sig.err")"
echo done
