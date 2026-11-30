#!/bin/sh
# Soaks: one long-lived process under a fixed load for hours, sampled every
# minute, with a table and a verdict against the soak bar.
#
#   sh tools/soak.sh KIND HOURS OUT
#   sh tools/soak.sh read OUT...     each soak's verdict read again from its
#                                    files, nothing written (a finished
#                                    soak's, or a running one's)
#
# KIND is one of:
#   http       tools/soak/server.av under tools/soak/client.py's HTTP load:
#              keep-alive, 16-deep pipelining, bodies up to 1 MiB both
#              ways, slow writers and slow readers, a connection per
#              request, answers given later by a task spawned per request,
#              handlers that allocate, the refusals (a trapping handler,
#              404, a malformed head, a body over the limit, a head that
#              stalls past its timeout, a client that drops mid-body)
#   ws         the same server under the WebSocket load: long-lived echo
#              connections (text, binary, messages up to 1 MiB), connection
#              churn with close frames, connections dropped without one,
#              fragmented messages, pings, a message over the limit
#   spawn      tools/soak/spawn.av: rounds of tasks spawned and never
#              joined, joined, trapped, nested, .parallel, and a task that
#              traps holding a mutex
#   pipeline   tools/soak/pipeline.av: rounds of a channel pipeline
#              (buffered and rendezvous channels, fan-out, reply channels
#              per request, a close that wakes a waiting receiver)
#   selfbuild  the compiler compiling compiler/main.av again and again as
#              the letters build the next compiler (--debug, the verify
#              mode; SOAK_BUILDS times, 100 by default, or HOURS, which
#              comes first), each output compared with the soaked compiler
#              itself byte for byte
# HOURS is the hours of load (a fraction is allowed) and OUT the soak's
# directory (made; the soak's files only).
#
# The process is pinned with its memory to one NUMA node (SOAK_NODE, 0 by
# default) for its whole life. The http and ws soaks run the server and
# the client in a private network namespace (their own loopback, no
# connection tracking: a load that opens hundreds of connections a second
# would fill the host's table), on port SOAK_PORT (18401) inside it, so no
# port of the host is used.
#
# The load is given in pieces of SOAK_PIECE_MIN minutes (8 by default:
# with the rest that follows, a piece holds its runner for under 10
# minutes),
# each piece one command (tools/soak/piece.py) run through SOAK_RUNNER
# when it is set (the runner's command words, such as a machine lock's
# `run` command; each piece is named `soak KIND: piece N` and declares
# --cpus SOAK_CPUS: by default 4 for spawn and pipeline, whose pool is 4,
# and 1 for the others, whose server and client use under one CPU
# together) and directly otherwise.
# Between pieces the process holds no CPU: the server has no client, and
# the spawn and pipeline programs wait between two rounds while the file
# OUT/pause exists. So a run that needs the machine to itself waits only
# for the piece in progress, never for the soak. A piece that finds the
# node taken by such a run (LEDGER_NODES, which the runner sets, not
# naming SOAK_NODE) runs nothing and the next try comes a minute later.
# The process itself is started outside the runner, waiting (the pause
# file is made first; the server starts with no client), and stopped by
# its saved PID at the end.
#
# Every minute of load appends a row to OUT/samples.tsv: the process's
# resident memory, open descriptors and threads, the operations checked,
# the failures, the unexpected lines on standard error, and the p50 and
# p99 latency of the minute (a keep-alive request for http, a small text
# echo for ws, a round for spawn and pipeline). After each piece the load
# goes away, the descriptors settle, and a row at rest goes to
# OUT/quiet.tsv (with the WebSocket connections the server still holds,
# which must be 0, and the traps the load asked for against those that
# came). The process's standard error passes through tools/soak/stderr.py
# (counts, the expected traps, and the first MiB of unexpected lines in
# OUT/unexpected.log); the client's failures go to OUT/failures.log.
# selfbuild writes a row a build to OUT/builds.tsv instead (wall, peak
# memory, status, sha256, temporary files left), keeps the first output
# and deletes the others.
#
# After each piece and at the end, tools/soak/verdict.py writes
# OUT/table.md (an hour a row) and OUT/verdict.txt: PASS when, after the
# first hour (the first quarter of a soak under four hours), the resident
# memory grows by less than 1 MB an hour, at rest and under load, the
# descriptors and threads at rest are flat, and nothing failed over the
# whole soak; INCOMPLETE while the hours are not done, or while the memory
# at rest has no slope to read (below); FAIL otherwise.
# The exit status is the verdict's: 0 PASS, 1 FAIL, 2 INCOMPLETE.
#
# The slope at rest is read on the rest rows' lower envelope: the rows
# after the first hour (quarter) in windows of 15 minutes of load, each
# window's lowest RSS, and the least-squares slope through those minima.
# A collecting process's heap swings by several MB between rest rows with
# its collector's cycle (the WebSocket server's by 4 to 8 MB: four rest rows
# of a half-hour soak read +11.6 MB an hour with nothing growing), and a
# leak raises the floor the cycle returns to, which the minima follow. A
# window with no rest row is skipped; with fewer than three windows there
# is no slope and the verdict is INCOMPLETE, never PASS: a soak of the kinds
# that sample at rest needs about an hour and a half of load for its bar,
# and a confirmation soak runs two hours. The plain fit through every rest
# row is printed beside it, for information only. Under load the slope is
# the plain fit through every row (a row a minute averages the cycle out;
# the window minima of those rows would read the floor's slow wander as
# growth). selfbuild's rows are its builds' peaks, read by the plain fit.
#
# Run again with the same OUT while its process lives, the soak goes on
# from where it stopped. A file OUT/stop stops the pieces after the current
# one and leaves the process waiting for such a run (its PID is in
# OUT/soak.json).
#
# Environment: SOAK_NODE, SOAK_PORT, SOAK_PIECE_MIN, SOAK_RUNNER,
# SOAK_CPUS, SOAK_COMPILER (the compiler that builds the soak programs and,
# for selfbuild, the one soaked; default bin/avant-c-llvm), SOAK_ENV
# (VAR=VALUE words given to the soaked process, such as AVANT_GC_VERIFY=1),
# SOAK_LOOPS (the server's loops, 4), SOAK_POOL (the programs' task pool,
# 4), SOAK_SCALE (the client's rate, 1.0), SOAK_BUILDS (100), SOAK_SEED,
# SOAK_SELF_ROOT (selfbuild: the checkout the builds run in, by default
# the one above the compiler's bin/).
#
# Cost: the soak's own HOURS of load plus about a minute of rest a piece;
# a piece of http uses about 0.5 CPU (the server 0.15, the client 0.3),
# ws about 1 (the server 0.12, the client 0.8), spawn and pipeline about 3
# (their pool of 4), selfbuild about 1 (a build in about 23 s).

set -u
if [ "${1:-}" = read ]; then
  shift
  [ $# -ge 1 ] || { echo "usage: sh tools/soak.sh read OUT..." >&2; exit 2; }
  rr=0
  for o in "$@"; do
    python3 -I "$(dirname "$0")/soak/verdict.py" "$o" --read || rr=$?
  done
  exit "$rr"
fi
kind=${1:-}
hours=${2:-}
out=${3:-}
case "$kind" in
  http|ws|spawn|pipeline|selfbuild) ;;
  *) echo "usage: sh tools/soak.sh http|ws|spawn|pipeline|selfbuild HOURS OUT" >&2; exit 2 ;;
esac
if [ -z "$hours" ] || [ -z "$out" ]; then
  echo "usage: sh tools/soak.sh KIND HOURS OUT" >&2; exit 2
fi
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$out" || exit 2
out=$(cd "$out" && pwd)
node=${SOAK_NODE:-0}
port=${SOAK_PORT:-18401}
piece_min=${SOAK_PIECE_MIN:-8}
runner=${SOAK_RUNNER:-}
compiler=${SOAK_COMPILER:-$root/bin/avant-c-llvm}
case "$compiler" in /*) ;; *) compiler=$root/$compiler ;; esac
loops=${SOAK_LOOPS:-4}
pool=${SOAK_POOL:-4}
scale=${SOAK_SCALE:-1.0}
builds=${SOAK_BUILDS:-100}
seed=${SOAK_SEED:-$(date +%s)}
case "$kind" in
  spawn|pipeline) cpus=${SOAK_CPUS:-4} ;;
  *) cpus=${SOAK_CPUS:-1} ;;
esac

# via STEP CPUS CMD...: CMD through the runner, as `soak KIND: STEP`.
via() {
  v_step=$1 v_cpus=$2; shift 2
  if [ -n "$runner" ]; then
    # shellcheck disable=SC2086
    $runner --shared --step "soak $kind: $v_step" --cpus "$v_cpus" -- "$@"
  else
    "$@"
  fi
}

say() { echo "$(date +%H:%M:%S) soak $kind: $*"; }

json_env() {
  first=1
  printf '{'
  for kv in ${SOAK_ENV:-}; do
    [ "$first" = 1 ] || printf ', '
    first=0
    printf '"%s": "%s"' "${kv%%=*}" "${kv#*=}"
  done
  printf '}'
}

pid_alive() {
  [ -n "$1" ] && [ -r "/proc/$1/cmdline" ] && tr '\0' ' ' < "/proc/$1/cmdline" | grep -q "$2"
}

resume=0
if [ -f "$out/soak.json" ]; then
  old_pid=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1])).get("pid", ""))' "$out/soak.json")
  old_name=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1])).get("name", ""))' "$out/soak.json")
  if [ "$kind" = selfbuild ] || pid_alive "$old_pid" "$old_name"; then
    resume=1
    say "resuming in $out"
  else
    echo "soak.sh: $out holds a soak whose process is gone; use a new OUT" >&2
    exit 2
  fi
fi

if [ "$resume" = 0 ]; then
  : > "$out/events.log"
  if [ "$kind" = selfbuild ]; then
    # The build is the letters' own compiler build (the next letter from
    # this compiler: --debug, plain x86-64, the verify mode, the in-process
    # LLVM linked, mold when the letters set it up), so each output must
    # be the soaked compiler byte for byte.
    # It runs in the compiler's own checkout (SOAK_SELF_ROOT, by default
    # the directory above the compiler's bin/), whose runtime/build holds
    # the in-process LLVM object the link needs.
    self_root=${SOAK_SELF_ROOT:-$(cd "$(dirname "$compiler")/.." && pwd)}
    if [ ! -f "$self_root/compiler/main.av" ] || [ ! -f "$self_root/runtime/build/avant_llvm.o" ]; then
      echo "soak.sh: $self_root has no compiler/main.av or runtime/build/avant_llvm.o (set SOAK_SELF_ROOT to the soaked compiler's checkout)" >&2
      exit 2
    fi
    ccw=""
    [ -x "$self_root/bin/.letters-ld/cc" ] && ccw="\"CC\": \"$self_root/bin/.letters-ld/cc\", "
    ref=$(sha256sum "$compiler" | cut -d ' ' -f 1)
    cat > "$out/soak.json" <<EOF
{"kind": "selfbuild", "hours": $hours, "node": $node, "piece_min": $piece_min, "builds": $builds,
 "compiler": "$compiler", "source": "compiler/main.av", "root": "$self_root", "reference": "$ref",
 "build_args": ["--debug", "--cpu=baseline", "runtime/build/avant_llvm.o"], "build_env": {${ccw}"AVANT_VERIFY": "1"},
 "env": $(json_env), "pid": 0, "name": ""}
EOF
  else
    case "$kind" in
      http|ws) prog=server; src=tools/soak/server.av ;;
      *) prog=$kind; src=tools/soak/$kind.av ;;
    esac
    say "building $src"
    if ! via build 1 "$compiler" compile "$root/$src" "$out/$prog" > "$out/build.log" 2>&1 < /dev/null; then
      echo "soak.sh: the build of $src failed (see $out/build.log)" >&2
      exit 2
    fi
    case "$kind" in
      http|ws) expect='trap=index [0-9]+ out of bounds \(size 3\) in lambda \(server\.av:' ;;
      spawn) expect='trap=index [0-9]+ out of bounds \(size 3\) in task \(spawn\.av:' ;;
      *) expect='' ;;
    esac
    rm -f "$out/stderr.fifo" "$out/stop"
    mkfifo "$out/stderr.fifo" || exit 2
    if [ -n "$expect" ]; then
      python3 -I "$root/tools/soak/stderr.py" "$out/stderr.json" "$expect" < "$out/stderr.fifo" > "$out/stderr-filter.log" 2>&1 &
    else
      python3 -I "$root/tools/soak/stderr.py" "$out/stderr.json" < "$out/stderr.fifo" > "$out/stderr-filter.log" 2>&1 &
    fi
    filter_pid=$!
    case "$kind" in
      http|ws)
        # shellcheck disable=SC2086,SC2016
        env ${SOAK_ENV:-} unshare --user --map-root-user --net sh -c 'ip link set lo up && exec numactl --cpunodebind="$0" --membind="$0" "$@"' \
          "$node" "$out/$prog" "$port" "$loops" > "$out/stdout.log" 2> "$out/stderr.fifo" < /dev/null &
        pid=$! ;;
      *)
        echo "paused before the first piece" > "$out/pause"
        # shellcheck disable=SC2086
        env ${SOAK_ENV:-} numactl --cpunodebind="$node" --membind="$node" "$out/$prog" "$out/pause" "$pool" > "$out/stdout.log" 2> "$out/stderr.fifo" < /dev/null &
        pid=$! ;;
    esac
    cat > "$out/soak.json" <<EOF
{"kind": "$kind", "hours": $hours, "node": $node, "piece_min": $piece_min, "pid": $pid, "name": "$out/$prog",
 "filter_pid": $filter_pid, "port": $port, "seed": $seed, "stderr_state": "$out/stderr.json", "pause": "$out/pause",
 "client": "$root/tools/soak/client.py", "client_args": ["--scale", "$scale"], "env": $(json_env), "started": "$(date +%Y-%m-%dT%H:%M:%S)"}
EOF
    # The process is ready when it says so (the server: listening; the
    # programs: waiting on the pause file).
    i=0
    while [ $i -lt 120 ]; do
      if [ -s "$out/stderr.json" ] && python3 -I -c 'import json,sys; c=json.load(open(sys.argv[1]))["counters"]; sys.exit(0 if c.get("listening", 0) or c.get("paused", 0) else 1)' "$out/stderr.json" 2>/dev/null; then
        break
      fi
      if ! kill -0 "$pid" 2>/dev/null; then
        echo "soak.sh: the soaked process ended at its start (see $out/stdout.log, $out/unexpected.log)" >&2
        exit 2
      fi
      sleep 0.5
      i=$((i + 1))
    done
    say "process $pid on node $node, ready"
  fi
fi

pid=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1])).get("pid", 0))' "$out/soak.json")
name=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1])).get("name", ""))' "$out/soak.json")
n=$(($(ls "$out/pieces" 2>/dev/null | wc -l) + 1))
mkdir -p "$out/pieces"
gone=0
while :; do
  if [ -f "$out/stop" ]; then say "stopped by $out/stop"; break; fi
  via "piece $n" "$cpus" python3 -I "$root/tools/soak/piece.py" "$out" "$n" > "$out/pieces/$n.log" 2>&1 < /dev/null
  rc=$?
  case $rc in
    0) say "$(tail -1 "$out/pieces/$n.log")"; n=$((n + 1)) ;;
    75) rm -f "$out/pieces/$n.log"; sleep 60; continue ;;
    4) rm -f "$out/pieces/$n.log"; break ;;
    3) say "the process is gone: $(tail -1 "$out/pieces/$n.log")"; gone=1; break ;;
    *) say "piece $n failed with status $rc (see $out/pieces/$n.log)"; echo "$(date +%Y-%m-%dT%H:%M:%S) piece $n: status $rc" >> "$out/events.log"; break ;;
  esac
  python3 -I "$root/tools/soak/verdict.py" "$out" > /dev/null 2>&1
done

if [ "$kind" != selfbuild ] && [ "$gone" = 0 ] && [ ! -f "$out/stop" ] && pid_alive "$pid" "$name"; then
  kill -TERM "$pid" 2>/dev/null
  i=0
  while kill -0 "$pid" 2>/dev/null && [ $i -lt 60 ]; do sleep 0.5; i=$((i + 1)); done
  kill -0 "$pid" 2>/dev/null && kill -KILL "$pid" 2>/dev/null
  i=0
  while [ $i -lt 20 ]; do
    python3 -I -c 'import json,sys; sys.exit(0 if json.load(open(sys.argv[1])).get("eof") else 1)' "$out/stderr.json" 2>/dev/null && break
    sleep 0.5; i=$((i + 1))
  done
  rm -f "$out/stderr.fifo"
fi
python3 -I "$root/tools/soak/verdict.py" "$out"
