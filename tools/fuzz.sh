#!/bin/sh
# fuzz.sh — coverage-guided fuzzing of the standard library's parsers and a
# mutation fuzzer of the compiler's front end.
#
#   sh tools/fuzz.sh TARGET SECONDS OUT     libFuzzer on tests/fuzz/TARGET
#   sh tools/fuzz.sh --minimize TARGET OUT  OUT's corpus merged into the
#                                           checked-in one, minimized
#   sh tools/fuzz.sh frontend SECONDS OUT   the front-end fuzzer
#   sh tools/fuzz.sh --source TARGET DIR    writes the target's program
#                                           into DIR (what is compiled)
#   sh tools/fuzz.sh --list                 the targets
#
# A target is tests/fuzz/TARGET/target.av, TARGET a name or GROUP/NAME (its property and its main, on
# tests/fuzz/kit.av and kit.c) with its checked-in corpus in
# tests/fuzz/TARGET/corpus/. What is compiled is the target's program
# (--source): target.av with kit.av beside it, and after it every
# top-level declaration a line `// extract: FILE fn|struct NAME` of
# target.av names, copied from FILE as it is now (a private function of a
# std module, such as the URL splitters, tested in place of a copy). fuzz.sh builds a copy of the runtime with
# AddressSanitizer and libFuzzer's coverage (-fsanitize=address,fuzzer-no-link:
# the runtime's C, the vendored parsers among it, is instrumented; code the
# Avant compiler generates is not, so a parser written in Avant is fuzzed
# by mutation without its own coverage), compiles the target with it
# (--release, the kit's C with the engine), and runs libFuzzer for
# SECONDS of wall time on one CPU, starting from the checked-in corpus
# (read only) and writing what it finds into OUT:
#
#   OUT/rt-build.log          the instrumented runtime's build, when it
#                             ran (it is reused while runtime/ is unchanged)
#   OUT/TARGET/target         the fuzzing binary
#   OUT/TARGET/corpus/        the inputs libFuzzer kept (new coverage)
#   OUT/TARGET/crashes/       crash-*, timeout-*, oom-*, leak-*: each
#                             input that failed; slow-unit-*: each input
#                             slower than libFuzzer's -report_slow_units
#                             (10 s by default) that did not fail; each
#                             replayable by `target FILE`
#   OUT/TARGET/log-MODE.txt   libFuzzer's output, each line prefixed by the
#                             seconds since the start
#   OUT/summary.tsv           one row per run: target, mode, seconds,
#                             inputs run, inputs a second, edges (cov),
#                             features (ft), corpus files, crashes, slow
#                             units, the second of the last new edge,
#                             plateau seconds (no new edge since), peak RSS
#                             MB, status (ok, slow or crash)
#
# A property that fails, a trap, an AddressSanitizer report, an input
# slower than FUZZ_TIMEOUT seconds or a process over FUZZ_RSS_MB is a
# crash. An input libFuzzer writes as a slow unit ran to its end without
# failing: it is counted apart and does not fail the run. A row counts the
# files this run wrote into OUT/TARGET/crashes/ (a later run into the same
# OUT does not count an earlier one's again); the status is 1 when this
# run wrote a crash, timeout, oom or leak input or libFuzzer reported an
# error.
#
# --minimize runs libFuzzer's merge over OUT/TARGET/corpus and the
# checked-in corpus into a fresh directory that replaces
# tests/fuzz/TARGET/corpus/ (each file named by its sha1, the smallest
# set that keeps every edge, FUZZ_MERGE_ARGS below); the suite's replay
# (tests/cases/test_fuzz_corpus.av) runs every file of it.
#
# frontend: tests/fuzz/frontend/mutate.py (its head says what it does): by
# default the mutants go through tests/fuzz/frontend/harness.av, the front
# end built once into one program that takes batches of them, and only a
# mutant that stops it or holds it is run through the compiler alone.
#
# Environment:
#   FUZZ_MODE      plain (default), young, verify, nursery or stress: the
#                  collector mode the target runs under (AVANT_YOUNG_MB=1,
#                  AVANT_GC_VERIFY=1, AVANT_NURSERY=0, AVANT_GC_STRESS=1)
#   FUZZ_COMPILER  the compiler (default bin/avant-c-llvm)
#   FUZZ_RSS_MB    libFuzzer's -rss_limit_mb (default 2048)
#   FUZZ_MAX_LEN   libFuzzer's -max_len (default 4096)
#   FUZZ_TIMEOUT   seconds one input may take (default 10)
#   FUZZ_ARGS      more libFuzzer flags, space-separated
#   FUZZ_MERGE_ARGS  --minimize's merge flags (default -use_counters=0:
#                  an input is kept for a new edge, not for a new hit
#                  count of one: the JSON target's corpus is 80 KB so, 2.9 MB
#                  with the counts)
# AddressSanitizer runs with a 16 MB quarantine (its default 256 MB made a
# 2.5-million-input run's peak 1 GB; the collector's heap is not the
# sanitizer's) and without the leak check (the collector frees, not free).
# Stdin from /dev/null.
set -u
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)

usage() {
  sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2
  exit 2
}

# A target is a directory of tests/fuzz/ with a target.av, or one a level
# below (tests/fuzz/http/NAME, named http/NAME).
list_targets() {
  (cd "$root/tests/fuzz" && for f in */target.av */*/target.av; do
    [ -f "$f" ] && dirname "$f"
  done)
}

[ $# -ge 1 ] || usage
case "$1" in
  --list) list_targets; exit 0 ;;
  --minimize) [ $# -eq 3 ] || usage; action=minimize; target=$2; out=$3 ;;
  --source) [ $# -eq 3 ] || usage; action=source; target=$2; out=$3 ;;
  frontend) [ $# -eq 3 ] || usage
    exec python3 -I "$root/tests/fuzz/frontend/mutate.py" "$2" "$3" ;;
  -*) usage ;;
  *) [ $# -eq 3 ] || usage; action=fuzz; target=$1; secs=$2; out=$3
    case "$secs" in ''|*[!0-9]*) echo "fuzz.sh: SECONDS is a whole number" >&2; exit 2 ;; esac ;;
esac
src=$root/tests/fuzz/$target
[ -f "$src/target.av" ] || { echo "fuzz.sh: no target $target (tests/fuzz/$target/target.av); --list names them" >&2; exit 2; }
mkdir -p "$out" || exit 2
out=$(CDPATH= cd -- "$out" && pwd -P)

# The target's program in DIR: target.av with the extracted declarations
# after it, and kit.av beside it.
compose() {
  cp "$root/tests/fuzz/kit.av" "$1/kit.av" || return 1
  {
    cat "$src/target.av"
    sed -n 's|^// extract: ||p' "$src/target.av" | while read -r file kind name; do
      [ -f "$root/$file" ] || { echo "fuzz.sh: $target extracts from $file, which is not there" >&2; exit 1; }
      printf '\n// %s %s, copied from %s\n' "$kind" "$name" "$file"
      awk -v k="$kind" -v n="$name" '
        !on && ($0 ~ ("^(pub )?" k " " n "[ ({:]") || $0 == k " " n || $0 == "pub " k " " n) { on = 1 }
        on { print }
        on && /^}/ { found = 1; exit }
        END { if (!found) exit 1 }' "$root/$file" || { echo "fuzz.sh: $target: no top-level $kind $name in $file" >&2; exit 1; }
    done
  } > "$1/target.av.part" && mv "$1/target.av.part" "$1/target.av"
}
if [ "$action" = source ]; then
  compose "$out" || exit 1
  exit 0
fi

mode=${FUZZ_MODE:-plain}
case "$mode" in
  plain) mode_env= ;;
  young) mode_env=AVANT_YOUNG_MB=1 ;;
  verify) mode_env=AVANT_GC_VERIFY=1 ;;
  nursery) mode_env=AVANT_NURSERY=0 ;;
  stress) mode_env=AVANT_GC_STRESS=1 ;;
  *) echo "fuzz.sh: FUZZ_MODE is plain, young, verify, nursery or stress" >&2; exit 2 ;;
esac
compiler=${FUZZ_COMPILER:-$root/bin/avant-c-llvm}
[ -x "$compiler" ] || { echo "fuzz.sh: no compiler $compiler (sh tools/letters.sh builds it)" >&2; exit 2; }
# The instrumented runtime: runtime/build.sh --sanitize=fuzzer writes it
# into runtime/build/san/fuzzer (AddressSanitizer and libFuzzer's edge
# counters on every runtime object, the vendored parsers' included, and
# libFuzzer without its main at the link). It is built again only when a
# file of runtime/ changed since (the key: their sha256).
san_dir=$root/runtime/build/san/fuzzer
key=$( (cd "$root" && git ls-files -co --exclude-standard runtime | grep -v '^runtime/build/' | LC_ALL=C sort | while read -r f; do [ -f "$f" ] && sha256sum "$f"; done) | sha256sum | cut -c1-16)
if [ ! -f "$san_dir/.fuzz-key" ] || [ "$(cat "$san_dir/.fuzz-key")" != "$key" ] || [ ! -f "$san_dir/link.txt" ]; then
  echo "fuzz.sh: building the instrumented runtime (sh runtime/build.sh --sanitize=fuzzer; log $out/rt-build.log)" >&2
  if ! sh "$root/runtime/build.sh" --sanitize=fuzzer > "$out/rt-build.log" 2>&1 < /dev/null; then
    echo "fuzz.sh: the instrumented runtime did not build; the end of $out/rt-build.log:" >&2
    tail -20 "$out/rt-build.log" >&2
    exit 2
  fi
  echo "$key" > "$san_dir/.fuzz-key"
fi

w=$out/$target
mkdir -p "$w/corpus" "$w/crashes" "$w/src" || exit 2
compose "$w/src" || exit 2
if ! env AVANT_RUNTIME_SANITIZE=fuzzer AVANT_CODE_SANITIZE=fuzzer AVANT_RE2C="$root/bin/re2c" "$compiler" compile "$w/src/target.av" "$w/target.part" --release --cc "$root/tests/fuzz/kit_engine.c" > "$w/compile.log" 2>&1 < /dev/null; then
  echo "fuzz.sh: $target did not compile:" >&2
  head -40 "$w/compile.log" >&2
  exit 2
fi
mv "$w/target.part" "$w/target" || exit 2
export ASAN_OPTIONS="quarantine_size_mb=16:detect_leaks=0:handle_abort=1:symbolize=1"

seeds=$src/corpus
[ -d "$seeds" ] || seeds=

if [ "$action" = minimize ]; then
  new=$w/minimized
  rm -rf "$new" && mkdir -p "$new" || exit 2
  # shellcheck disable=SC2086
  (cd "$w" && env $mode_env ./target -merge=1 ${FUZZ_MERGE_ARGS--use_counters=0} -max_len="${FUZZ_MAX_LEN:-4096}" -timeout="${FUZZ_TIMEOUT:-10}" -rss_limit_mb="${FUZZ_RSS_MB:-2048}" "$new" "$w/corpus" $seeds) > "$w/minimize.log" 2>&1 < /dev/null
  rc=$?
  if [ $rc -ne 0 ]; then
    echo "fuzz.sh: the merge failed ($rc); the end of $w/minimize.log:" >&2
    tail -20 "$w/minimize.log" >&2
    exit 1
  fi
  # An input that makes the target hold eight bytes 0xdb in a row (in
  # the input, or in what it decodes to) is left out: the collector's
  # check modes take such a word for an unzeroed payload (the kit's C half
  # says why), and the suite replays the corpus in them. Each kept input
  # runs once under AVANT_GC_VERIFY=1; one that stops with that message
  # is dropped, one that fails otherwise is a finding and stops here.
  python3 -I - "$w/target" "$new" <<'EOF'
import os, subprocess, sys
target, d = sys.argv[1:]
dropped = 0
for n in sorted(os.listdir(d)):
    f = os.path.join(d, n)
    if b"\xdb" * 8 in open(f, "rb").read():
        os.remove(f)
        dropped += 1
        continue
    env = dict(os.environ, AVANT_GC_VERIFY="1")
    p = subprocess.run([target, f], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    if p.returncode != 0:
        if b"payload word it did not zero" in p.stdout:
            os.remove(f)
            dropped += 1
        else:
            sys.stderr.write("fuzz.sh: %s fails under AVANT_GC_VERIFY=1:\n%s\n" % (f, p.stdout[-2000:].decode("utf-8", "replace")))
            sys.exit(1)
if dropped:
    print("fuzz.sh: %d inputs left out (eight bytes 0xdb under the check modes)" % dropped)
EOF
  [ $? -eq 0 ] || exit 1
  rm -rf "$src/corpus.part" && cp -r "$new" "$src/corpus.part" && rm -rf "$src/corpus" && mv "$src/corpus.part" "$src/corpus" || exit 2
  n=$(ls "$src/corpus" | wc -l)
  bytes=$(du -sb "$src/corpus" | cut -f1)
  echo "fuzz.sh: tests/fuzz/$target/corpus: $n files, $bytes bytes"
  exit 0
fi

log=$w/log-$mode.txt
# The files crashes/ held before this run: the row counts only the new ones.
before=$w/crashes-before.txt
ls "$w/crashes" > "$before"
# shellcheck disable=SC2086
(cd "$w" && env $mode_env ./target -max_total_time="$secs" -timeout="${FUZZ_TIMEOUT:-10}" \
  -rss_limit_mb="${FUZZ_RSS_MB:-2048}" -max_len="${FUZZ_MAX_LEN:-4096}" -print_final_stats=1 \
  -artifact_prefix="$w/crashes/" ${FUZZ_ARGS:-} "$w/corpus" $seeds 2>&1 < /dev/null) \
  | python3 -I -u -c '
import sys, time
t0 = time.monotonic()
for line in sys.stdin.buffer:
    sys.stdout.buffer.write(b"%.1f " % (time.monotonic() - t0) + line[:4000])
' > "$log"
rc=$(sed -n 's/^.* ==[0-9]*== ERROR: libFuzzer: .*$/1/p' "$log" | head -1)
python3 -I - "$log" "$target" "$mode" "$secs" "$w/corpus" "$w/crashes" "$out/summary.tsv" "$before" <<'EOF'
import os, re, sys
log, target, mode, secs, corpus, crashes, summary, before = sys.argv[1:]
last_new = 0.0
cov = ft = 0
execs = rate = rss = 0
end = 0.0
for line in open(log, errors="replace"):
    parts = line.split(" ", 1)
    try:
        t = float(parts[0])
    except ValueError:
        continue
    rest = parts[1] if len(parts) > 1 else ""
    end = t
    m = re.search(r"cov: (\d+) ft: (\d+)", rest)
    if m:
        c = int(m.group(1))
        if c > cov:
            last_new = t
        cov = max(cov, c)
        ft = max(ft, int(m.group(2)))
    m = re.search(r"stat::number_of_executed_units: (\d+)", rest)
    if m:
        execs = int(m.group(1))
    m = re.search(r"stat::average_exec_per_sec: +(\d+)", rest)
    if m:
        rate = int(m.group(1))
    m = re.search(r"stat::peak_rss_mb: +(\d+)", rest)
    if m:
        rss = int(m.group(1))
ncorpus = len(os.listdir(corpus))
old = set(open(before).read().split())
fresh = [n for n in os.listdir(crashes) if n not in old]
nslow = len([n for n in fresh if n.startswith("slow-unit-")])
ncrash = len(fresh) - nslow
status = "crash" if ncrash else "slow" if nslow else "ok"
new = not os.path.exists(summary)
with open(summary, "a") as f:
    if new:
        f.write("target\tmode\tseconds\tinputs\tper_s\tedges\tfeatures\tcorpus\tcrashes\tslow\tlast_new_s\tplateau_s\trss_mb\tstatus\n")
    f.write("%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%.0f\t%.0f\t%d\t%s\n" % (target, mode, secs, execs, rate, cov, ft, ncorpus, ncrash, nslow, last_new, end - last_new, rss, status))
print("%s %s: %d inputs (%d/s), %d edges, %d features, corpus %d, crashes %d, slow units %d, last new edge at %.0f s (plateau %.0f s), peak %d MB" % (target, mode, execs, rate, cov, ft, ncorpus, ncrash, nslow, last_new, end - last_new, rss))
sys.exit(3 if ncrash else 0)
EOF
crashed=$?
rm -f "$before"
[ "$crashed" -eq 0 ] || [ "$crashed" -eq 3 ] || exit 2
if [ "$crashed" -eq 3 ]; then
  echo "fuzz.sh: $target: crashes in $w/crashes (replay one: $w/target FILE)" >&2
  exit 1
fi
[ -z "$rc" ] || exit 1
exit 0
