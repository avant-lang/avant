#!/bin/sh
# instruments.sh — the standing instruments a change calls for, chosen by
# the paths it touches, and run: the per-final form of each.
#
#   sh tools/instruments.sh --select BASE [HEAD]   which instruments the
#                                                  change BASE..HEAD calls for
#   sh tools/instruments.sh OUT NAME...            run those instruments
#   sh tools/instruments.sh OUT --base BASE        run the ones --select names
#
# (from the checkout root). BASE is read as its merge base with HEAD, as a
# final reads WAVE_BASE: the files of `git diff --name-only` between that
# commit and HEAD are the change. The instruments, each with the paths that
# call for it (a change to the instrument's own tool calls for it too):
#
#   address    runtime/, compiler/mir/, compiler/llvm/, tests/san/:
#              tools/san-suite.sh address (AddressSanitizer and LeakSanitizer)
#              in its per-final steps, build suite goldens la (la left
#              out, and said so, in a checkout without the langarena/
#              harness, as on CI's runners)
#   undefined  the same paths: tools/san-suite.sh undefined, the same steps
#   thread     the task runtime and the collector (runtime/avant_task.c,
#              runtime/avant_tls.c, runtime/avant_chaos.h, runtime/avant_gc*,
#              lib/std/sync.av), tests/san/: tools/san-suite.sh thread in its
#              per-final steps, build suite goldens goldens-verify
#   checked    compiler/mir/, compiler/checker/facts.av,
#              compiler/checker/places.av: the checked verdicts
#              (AVANT_CHECK_VERDICTS=1), the whole suite on C' and
#              tools/la-modes.sh (the LangArena programs in every collector
#              mode; left out, and said so, in a checkout without the
#              langarena/ harness, as on CI's runners): no test may fail and
#              no program may stop with a verdict trap
#   v4         code generation (compiler/mir/, compiler/llvm/) and the
#              runtime: tools/v4-pass.sh, the run goldens and the std tests
#              compiled for x86-64-v4 and run under Intel SDE
#   coverage   runtime/, compiler/, lib/, tests/ (anything that moves what
#              the suite reaches of the runtime): tools/rt-cov.sh, the
#              suite in every collector mode on the coverage runtime, with
#              its floors hard: the runtime's own files at 85% of their
#              lines and 74% of their branches, the collector's production
#              files at 91% of their lines, every own runtime file at 60% of
#              its lines and 50% of its branches; a drop below one is red
#   mutate     lib/std/{hex,path,msgpack,http_parse,json}.av,
#              compiler/mir/mutate.av, compiler/test_cmd.av: parallel mutation
#              testing (`avant test --mutate --mutate-min 55`) over the core
#              pure-Avant stdlib codecs and parsers
#
# The sixth collector pass (the stress mode that keeps objects young) is not
# here: the gate runs it (tools/wave-final.sh's step 2, for the same paths
# as the runtime and the compiler). The whole sanitizer passes (the verify
# and stress goldens, the self-build), the long fuzz, mutation and
# planted-defect campaigns are per release, not per final.
#
# The instruments named run at once, each its steps in turn, each step one
# run of INSTRUMENTS_RUNNER (the lock runner's command words; its word
# `@CPUS@` becomes the CPUs the step uses, as the tools below take it), so
# the runner's queue decides how many run together. OUT/NAME/ holds each
# instrument's own output, OUT/summary.txt one line per instrument (its
# verdict, its steps' walls, the wall from its start to its end) and the
# last line `instruments: green` or `instruments: red (NAMES)`.
#
# Environment:
#   INSTRUMENTS_RUNNER  the runner's command words for each step
#   INSTRUMENTS_JOBS    test processes at once in each step (default: half
#                       the CPUs, the sanitizer and coverage tools' default)
# C' (bin/avant-c-llvm) and B (bin/avant-b, for the coverage) must be built.
# Status 0 when every instrument run is green, 1 otherwise, 2 on a usage
# error. Stdin from /dev/null.
set -u
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
usage() { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
all="address undefined thread checked v4 coverage mutate"

# calls NAME FILE: whether a changed FILE calls for the instrument NAME.
calls() {
  case "$1:$2" in
    address:runtime/*|address:compiler/mir/*|address:compiler/llvm/*|address:tests/san/*|address:tools/san-suite.sh|address:tools/san-report.py) return 0 ;;
    undefined:runtime/*|undefined:compiler/mir/*|undefined:compiler/llvm/*|undefined:tests/san/*|undefined:tools/san-suite.sh|undefined:tools/san-report.py) return 0 ;;
    thread:runtime/avant_task.c|thread:runtime/avant_tls.c|thread:runtime/avant_chaos.h|thread:runtime/avant_gc*|thread:runtime/avant_net.c|thread:runtime/avant_ffi.c|thread:lib/std/sync.av|thread:lib/std/ffi.av|thread:lib/std/gc.av|thread:lib/std/net.av|thread:tests/san/*|thread:tools/san-suite.sh|thread:tools/san-report.py) return 0 ;;
    checked:compiler/mir/*|checked:compiler/checker/facts.av|checked:compiler/checker/places.av|checked:tests/cases/test_verdicts.av|checked:tools/la-modes.sh) return 0 ;;
    v4:compiler/mir/*|v4:compiler/llvm/*|v4:runtime/*|v4:tools/v4-pass.sh) return 0 ;;
    coverage:runtime/*|coverage:compiler/*|coverage:lib/*|coverage:tests/*|coverage:tools/rt-cov.sh) return 0 ;;
    mutate:lib/std/hex.av|mutate:lib/std/path.av|mutate:lib/std/msgpack.av|mutate:lib/std/http_parse.av|mutate:lib/std/json.av|mutate:compiler/mir/mutate.av|mutate:compiler/test_cmd.av|mutate:tests/cases/test_std_hex_io_crypto_path_log.av|mutate:tests/cases/test_std_msgpack.av|mutate:tests/cases/test_std_msgpack_coverage.av|mutate:tests/cases/test_std_http_parse.av|mutate:tests/cases/test_std_json_coverage.av|mutate:tools/instruments.sh) return 0 ;;
  esac
  return 1
}
# The paths each instrument's line names when nothing calls for it.
paths_of() {
  case "$1" in
    address|undefined) echo "runtime/, compiler/mir/, compiler/llvm/, tests/san/" ;;
    thread) echo "the task runtime, the collector, lib/std/sync.av, tests/san/" ;;
    checked) echo "compiler/mir/, compiler/checker/facts.av, compiler/checker/places.av" ;;
    v4) echo "compiler/mir/, compiler/llvm/, runtime/" ;;
    coverage) echo "runtime/, compiler/, lib/, tests/" ;;
    mutate) echo "lib/std/{hex,path,msgpack,http_parse,json}.av, compiler/mir/mutate.av, compiler/test_cmd.av" ;;
  esac
}

# select BASE HEAD: one line per instrument, `NAME: run (...)` or
# `NAME: not run (...)`, from the files the change touches.
select_lines() {
  sb=$(git merge-base "$1" "$2" 2> /dev/null) || { echo "instruments.sh: no merge base of $1 and $2" >&2; return 2; }
  changed=$(git diff --name-only "$sb" "$2") || return 2
  short=$(git rev-parse --short=8 "$sb")
  for n in $all; do
    hit=""; k=0
    for f in $changed; do
      if calls "$n" "$f"; then k=$((k + 1)); [ -z "$hit" ] && hit=$f; fi
    done
    if [ $k -gt 0 ]; then echo "$n: run ($k changed files since $short call for it, the first $hit)"
    else echo "$n: not run (no file under $(paths_of "$n") changed since $short)"; fi
  done
}

if [ "${1:-}" = --select ]; then
  [ $# -ge 2 ] && [ $# -le 3 ] || usage
  select_lines "$2" "${3:-HEAD}"
  exit $?
fi
[ $# -ge 2 ] || usage
out=$(realpath -m "$1"); shift
if [ "$1" = --base ]; then
  [ $# -eq 2 ] || usage
  sel=$(select_lines "$2" HEAD) || exit 2
  set -- $(printf '%s\n' "$sel" | sed -n 's/^\([a-z0-9]*\): run .*/\1/p')
  [ $# -gt 0 ] || { mkdir -p "$out" && printf '%s\n' "$sel" > "$out/summary.txt" && echo "instruments: none called for" >> "$out/summary.txt"; cat "$out/summary.txt"; exit 0; }
fi
for n in "$@"; do
  case " $all " in *" $n "*) ;; *) echo "instruments.sh: no instrument $n (one of: $all)" >&2; exit 2 ;; esac
done
[ -x bin/avant-c-llvm ] || { echo "instruments.sh: no C' (bin/avant-c-llvm) in $root" >&2; exit 2; }
[ -e "$out" ] && { echo "instruments.sh: $out exists" >&2; exit 2; }
mkdir -p "$out" || exit 2
jobs=${INSTRUMENTS_JOBS:-$(( $(nproc 2> /dev/null || echo 2) / 2 ))}
[ "$jobs" -ge 1 ] 2> /dev/null || jobs=1
runner=${INSTRUMENTS_RUNNER:-}
# step CPUS NAME CMD...: one step through the runner (its word @CPUS@ the
# step's CPUs, `--step` given the name), or as it is.
step() {
  s_cpus=$1 s_name=$2; shift 2
  if [ -n "$runner" ]; then
    # shellcheck disable=SC2086 # the runner's words
    $(printf '%s' "$runner" | sed "s/@CPUS@/$s_cpus/g") --step "instruments: $s_name" -- "$@"
  else "$@"; fi
}
now() { date +%s; }
# The verdict line of each instrument goes to OUT/NAME.line.
run_one() {
  n=$1; d=$out/$n; t0=$(now)
  case "$n" in
    address|undefined|thread)
      # (the la step needs the langarena/ harness, which only a developer's
      # checkout holds: left out, and said so, without it, as on CI's runners)
      nola=""
      if [ "$n" = thread ]; then st="build suite goldens goldens-verify"
      elif [ -f langarena/harness/measure.cr ]; then st="build suite goldens la"
      else st="build suite goldens"; nola="; la not run (no langarena/ harness in this checkout)"; fi
      env SAN_SUITE_RUNNER="$runner" SAN_SUITE_JOBS="$jobs" SAN_SUITE_STEPS="$st" \
        sh tools/san-suite.sh "$d" "$n" < /dev/null > "$out/$n.log" 2>&1
      rc=$?
      walls=$(sed -n 's/^\([a-z-]*\): rc=\([0-9]*\) \([0-9]*\)s .*/\1 \3 s/p' "$d/summary.txt" 2> /dev/null | tr '\n' ',' | sed 's/,$//; s/,/, /g')
      reps=$(grep '^reports:' "$d/summary.txt" 2> /dev/null | head -n 1)
      if [ $rc -eq 0 ]; then v="green"; else v="red (status $rc: $n/report.txt, $n/summary.txt)"; fi
      line="$n: $v; steps $st$nola; ${reps:-no report line}; $walls" ;;
    checked)
      mkdir -p "$d/tmp"
      # The suite with every proven check made anyway: no test may fail.
      step "$jobs" "checked suite" env -u AVANT_BACKEND -u AVANT_COMPILER AVANT_CHECK_VERDICTS=1 TMPDIR="$d/tmp" \
        sh -c 's=$(date +%s); ./bin/avant-c-llvm test --jobs "$1" --junit "$2/junit.xml" > "$2/suite.log" 2>&1; r=$?; echo "$(( $(date +%s) - s ))" > "$2/suite-wall.txt"; exit $r' checked "$jobs" "$d" < /dev/null
      src=$?
      left=$(find "$d/tmp" -mindepth 1 2> /dev/null | wc -l); [ "$left" -eq 0 ] && rmdir "$d/tmp"
      traps=$(grep -c 'a proven check failed' "$d/suite.log" 2> /dev/null)
      sl="suite $(grep -E 'failed, .* passed' "$d/suite.log" | tail -n 1 | sed 's/^[^0-9]*//') ($(cat "$d/suite-wall.txt" 2> /dev/null) s, ${traps:-0} verdict traps, $left left in its TMPDIR)"
      bad=""; [ $src -eq 0 ] && [ "${traps:-0}" -eq 0 ] && [ "$left" -eq 0 ] || bad=suite
      # The LangArena programs in every collector mode, checked; they need
      # the langarena/ harness, which only a developer's checkout holds.
      if [ -f langarena/harness/measure.cr ]; then
        t1=$(now)
        env -u AVANT_BACKEND AVANT_CHECK_VERDICTS=1 LA_MODES_RUNNER="$runner" LA_MODES_JOBS="$jobs" \
          sh tools/la-modes.sh "$d/la" < /dev/null > "$d/la.log" 2>&1
        lrc=$?
        ltraps=$(grep -rl 'a proven check failed' "$d/la/run" 2> /dev/null | wc -l)
        sl="$sl; $(tail -n 1 "$d/la.log" | cut -c1-120) ($(( $(now) - t1 )) s, $ltraps verdict traps)"
        [ $lrc -eq 0 ] && [ "$ltraps" -eq 0 ] || bad="$bad${bad:+, }la-modes"
      else sl="$sl; la-modes not run (no langarena/ harness in this checkout)"; fi
      if [ -z "$bad" ]; then v=green; else v="red ($bad: checked/)"; fi
      line="checked: $v; $sl" ;;
    v4)
      vl=""; bad=""
      for part in goldens std; do
        if [ "$part" = goldens ]; then c=8; else c=4; fi
        step "$c" "v4 $part" sh tools/v4-pass.sh "$d/$part" "$part" < /dev/null > "$out/v4-$part.log" 2>&1 || bad="$bad${bad:+, }$part"
        vl="$vl${vl:+; }$(sed -n '1p' "$d/$part/summary.txt" 2> /dev/null | cut -c1-240)"
      done
      if [ -z "$bad" ]; then v=green; else v="red ($bad: v4/)"; fi
      line="v4: $v; $vl" ;;
    coverage)
      env RT_COV_RUNNER="$runner" RT_COV_JOBS="$jobs" sh tools/rt-cov.sh "$d" < /dev/null > "$out/coverage.log" 2>&1
      rc=$?
      fl=$(grep '^floors:' "$d/summary.txt" 2> /dev/null | head -n 1)
      own=$(grep '^runtime, own files' "$d/summary.txt" 2> /dev/null | sed 's/  */ /g' | cut -c1-160)
      if [ $rc -eq 0 ]; then v=green; else v="red (status $rc: coverage/summary.txt)"; fi
      line="coverage: $v; ${fl:-no floors line}; $own" ;;
    mutate)
      mkdir -p "$d/tmp"
      step "$jobs" "mutate stdlib" env -u AVANT_BACKEND -u AVANT_COMPILER TMPDIR="$d/tmp" \
        ./bin/avant-c-llvm test \
          tests/cases/test_std_hex_io_crypto_path_log.av \
          tests/cases/test_std_msgpack.av \
          tests/cases/test_std_msgpack_coverage.av \
          tests/cases/test_std_http_parse.av \
          tests/cases/test_std_json_coverage.av \
          --jobs "$jobs" --mutate \
          --mutate-filter lib/std/hex.av:lib/std/path.av:lib/std/msgpack.av:lib/std/http_parse.av:lib/std/json.av \
          --mutate-min 55 < /dev/null > "$out/mutate.log" 2>&1
      rc=$?
      left=$(find "$d/tmp" -mindepth 1 2> /dev/null | wc -l); [ "$left" -eq 0 ] && rmdir "$d/tmp"
      sc=$(grep '^Mutation score:' "$out/mutate.log" 2> /dev/null | tail -n 1)
      if [ $rc -eq 0 ] && [ "$left" -eq 0 ]; then v=green; else v="red (status $rc, $left left in TMPDIR: mutate.log)"; fi
      line="mutate: $v; ${sc:-no score line}" ;;
  esac
  echo "$line; $(( $(now) - t0 )) s from its start" > "$out/$n.line"
  case "$line" in "$n: green"*) return 0 ;; esac
  return 1
}

pids=""
stop() { for p in $pids; do kill -TERM "$p" 2> /dev/null; done; wait; exit 143; }
trap stop TERM INT HUP
for n in "$@"; do
  run_one "$n" < /dev/null &
  pids="$pids $!"
done
wait
pids=""
red=""
: > "$out/summary.txt"
echo "instruments: at $(git rev-parse --short=8 HEAD 2> /dev/null), jobs $jobs: $*" >> "$out/summary.txt"
for n in $all; do
  case " $* " in *" $n "*) ;; *) continue ;; esac
  if [ -s "$out/$n.line" ]; then cat "$out/$n.line" >> "$out/summary.txt"; else echo "$n: red (no verdict: $n.log)" >> "$out/summary.txt"; fi
  grep -q "^$n: green" "$out/$n.line" 2> /dev/null || red="$red${red:+ }$n"
done
if [ -z "$red" ]; then echo "instruments: green" >> "$out/summary.txt"; else echo "instruments: red ($red)" >> "$out/summary.txt"; fi
cat "$out/summary.txt"
[ -z "$red" ]
