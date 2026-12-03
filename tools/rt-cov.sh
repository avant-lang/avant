#!/bin/sh
# rt-cov.sh — how much of the runtime the suite reaches: the runtime
# built with clang's source coverage, the suite run once plain and once
# under each collector mode, one merged report per file, with the
# compiler's own coverage beside it.
#
#   sh tools/rt-cov.sh OUT            (from the checkout root)
#
# The runtime is built instrumented (runtime/build.sh --sanitize=coverage)
# and every program the suite compiles links that copy
# (AVANT_RUNTIME_SANITIZE=coverage), each process writing its counts into
# a file of its own (LLVM_PROFILE_FILE), merged at the step's end into
# OUT/prof/STEP.profdata (a process a test starts with a cleared
# environment writes default.profraw in its working directory instead: one
# the step leaves in the checkout is moved in with the others). The steps (RT_COV_STEPS to choose), each one
# run of RT_COV_RUNNER:
#
#   build      the instrumented runtime, and the instrumented compiler:
#              B (bin/avant-b) builds compiler/main.av as C' is built, with
#              the compiler's own coverage on (AVANT_COVERAGE=1, its slot
#              map OUT/compiler/coverage.map) and linked against the
#              instrumented runtime, into OUT/compiler/avant-cov: the
#              compiler that ships, measured (not a compiler the seed built)
#   plain      the suite run by that compiler: the runtime's counts of
#              every test program and of the compiler itself, and the
#              compiler's own hits
#   young verify nursery stress1 stress2 stress3 stressx
#              the suite under AVANT_YOUNG_MB=1, AVANT_GC_VERIFY=1,
#              AVANT_NURSERY=0 and AVANT_GC_STRESS=1 (the stress mode in
#              three slices and its exclusive files, as tools/suite-modes.sh
#              splits it), run by C' (bin/avant-c-llvm)
#   report     the counts merged (llvm-profdata), the report per file of
#              the runtime's objects (llvm-cov: regions, functions, lines,
#              branches) in OUT/runtime.txt and as LCOV in
#              OUT/runtime.lcov; the compiler's hits as LCOV in
#              OUT/compiler.lcov (written by OUT/compiler/avant-cov); and
#              OUT/summary.txt: the runtime's own files, the collector's
#              production files (avant_gc_*.c but the verifier and the
#              statistics), each own file under 60% of its lines named,
#              and the floors' line (below)
#
# The floors (hard: a report under one is red, status 1): the runtime's own
# files together at 85% of their lines and 74% of their branches, the
# collector's production files at 91% of their lines, and every own
# runtime file at 60% of its lines and 50% of its branches, the levels the
# suite reached when they were set; OUT/summary.txt's `floors:` line names
# each one missed with its number. RT_COV_FLOORS=0 reports them without
# making the run red (a measurement of a tree that is not a candidate).
#
# A step's suite verdict is kept (OUT/STEP.log) but does not stop the
# others: the counts are what is measured. LLVM_PROFDATA and LLVM_COV name
# the tools (default: LLVM 22's beside the runtime's clang, which
# tools/install-llvm.sh installs, else llvm-profdata and llvm-cov on the
# PATH; an older LLVM's tools cannot read every count file of LLVM 22's
# runtime: their compressed names).
#
# Environment:
#   RT_COV_RUNNER   the runner's command words for each step; its word
#                   `@CPUS@` becomes the CPUs the step uses (`--cpus
#                   @CPUS@`): RT_COV_JOBS times the factor tools/suite-modes.sh
#                   gives the same mode (plain 100%, young 35%, verify 55%,
#                   nursery 80%, stress1 150%, stress2 and stress3 90%), 1 for
#                   the files that run alone and the report, 3 for the build
#   RT_COV_JOBS     test processes at once (default: half the CPUs)
#   RT_COV_STEPS    the steps (default: all, in the order above)
# Status 0 when every step ran and the report was written, 1 otherwise, 2
# on a usage error. B (bin/avant-b) and C' (bin/avant-c-llvm) must be
# built (tools/letters.sh). Stdin from /dev/null.
set -u
step=""
if [ "${1:-}" = --step ]; then step=${2:-}; shift 2; fi
[ $# -eq 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1")
steps=${RT_COV_STEPS:-build plain young verify nursery stress1 stress2 stress3 stressx report}
jobs=${RT_COV_JOBS:-$(( $(nproc 2> /dev/null || echo 2) / 2 ))}
[ "$jobs" -ge 1 ] || jobs=1
runner=${RT_COV_RUNNER:-}
cov=$root/runtime/build/san/coverage
bindir=$(dirname "$(sh runtime/build.sh --cc)")
profdata=${LLVM_PROFDATA:-}
llvmcov=${LLVM_COV:-}
for t in llvm-profdata llvm-cov; do
  v=""
  if [ -x "$bindir/$t" ]; then v=$bindir/$t; elif command -v "$t" > /dev/null 2>&1; then v=$(command -v "$t"); fi
  case "$t" in
    llvm-profdata) [ -n "$profdata" ] || profdata=$v ;;
    llvm-cov) [ -n "$llvmcov" ] || llvmcov=$v ;;
  esac
done

do_step() {
  n=$1
  log=$out/$n.log
  t=$out/tmp-$n
  rm -rf "$t"; mkdir -p "$t" "$out/prof"
  # One count file per process, merged at the step's end: a file shared by
  # several processes (LLVM's %Nm pool) is lost whole when one of them is
  # stopped while it writes (a test's ulimit -f, a killed child).
  rm -rf "$out/raw-$n"; mkdir -p "$out/raw-$n"; : > "$out/raw-$n/.start"
  prof="LLVM_PROFILE_FILE=$out/raw-$n/%p.profraw"
  start=$(date +%s)
  case "$n" in
    build)
      mkdir -p "$out/compiler"
      sh runtime/build.sh --sanitize=coverage > "$log" 2>&1 &&
        env -u AVANT_BACKEND -u AVANT_COMPILER TMPDIR="$t" AVANT_RUNTIME_SANITIZE=coverage AVANT_COVERAGE=1 AVANT_COVERAGE_MAP="$out/compiler/coverage.map" \
          ./bin/avant-b compile compiler/main.av "$out/compiler/avant-cov" --debug --cpu=baseline runtime/build/avant_llvm.o >> "$log" 2>&1 &&
        # C′'s record of the library and the runtime it reads, as the
        # letters write one beside each compiler: a test that runs the
        # compiler outside the checkout, AVANT_ROOT unset, finds them.
        cp bin/avant-c-llvm.versions.txt "$out/compiler/avant-cov.versions.txt" &&
        # and the re2c a compiler finds beside itself, as bin/ holds one.
        { [ ! -x bin/re2c ] || cp bin/re2c "$out/compiler/re2c"; } ;;
    plain)
      env -u AVANT_BACKEND -u AVANT_COVERAGE TMPDIR="$t" "$prof" AVANT_RUNTIME_SANITIZE=coverage AVANT_COMPILER="$out/compiler/avant-cov" \
        AVANT_COVERAGE_LCOV=0 AVANT_COVERAGE_REPORT=0 \
        "$out/compiler/avant-cov" test --jobs "$jobs" --file-limit "$(sh tools/suite-limit.sh)" --junit "$out/junit-$n.xml" > "$log" 2>&1 ;;
    young|verify|nursery|stress1|stress2|stress3|stressx)
      case "$n" in
        young) e=AVANT_YOUNG_MB=1; a="" ;;
        verify) e=AVANT_GC_VERIFY=1; a="" ;;
        nursery) e=AVANT_NURSERY=0; a="" ;;
        stressx) e=AVANT_GC_STRESS=1; a="--only-exclusive" ;;
        *) e=AVANT_GC_STRESS=1; a="--shard ${n#stress}/3 --skip-exclusive" ;;
      esac
      # Each mode's file limit is the suite's for that mode (tools/suite-limit.sh, tests/limits.txt), as the gate and
      # tools/suite-modes.sh give it: the test runner's default alone stopped the stress mode's largest file, which
      # the suite gives a limit of its own, at its edge under the coverage runtime.
      lim=$(sh tools/suite-limit.sh $e) || exit 2
      # shellcheck disable=SC2086
      env -u AVANT_BACKEND -u AVANT_COMPILER -u AVANT_COVERAGE TMPDIR="$t" "$prof" AVANT_RUNTIME_SANITIZE=coverage $e \
        ./bin/avant-c-llvm test --jobs "$jobs" $a --file-limit "$lim" --junit "$out/junit-$n.xml" > "$log" 2>&1 ;;
    report)
      report > "$log" 2>&1 ;;
    *) echo "rt-cov.sh: no step $n" >&2; exit 2 ;;
  esac
  rc=$?
  echo "rc=$rc" >> "$log"
  # A process a test starts with a cleared environment writes
  # default.profraw in its working directory: those the step left in the
  # checkout are its counts too, moved in with the others.
  if [ -d "$out/raw-$n" ]; then
    k=0
    for f in $(find "$root" -maxdepth 4 -path "$root/results" -prune -o -name default.profraw -newer "$out/raw-$n/.start" -print 2> /dev/null); do
      k=$((k + 1)); mv "$f" "$out/raw-$n/default-$k.profraw"
    done
  fi
  if [ -d "$out/raw-$n" ]; then
    # The step's counts merged into one file (an unreadable one, a process
    # stopped while it wrote, is counted and left out).
    nraw=$(find "$out/raw-$n" -name '*.profraw' | wc -l)
    if [ "$nraw" -gt 0 ] && [ -n "$profdata" ]; then
      find "$out/raw-$n" -name '*.profraw' > "$out/raw-$n.list"
      "$profdata" merge -sparse --failure-mode=all -f "$out/raw-$n.list" -o "$out/prof/$n.profdata" > "$out/merge-$n.log" 2>&1 &&
        rm -rf "$out/raw-$n" "$out/raw-$n.list"
      echo "counts: $nraw processes, $(grep -c 'warning:' "$out/merge-$n.log" 2> /dev/null) unreadable" >> "$log"
    else
      rmdir "$out/raw-$n" 2> /dev/null
    fi
  fi
  end=$(date +%s)
  left=$(find "$t" -mindepth 1 2> /dev/null | wc -l)
  [ "$left" -eq 0 ] && rmdir "$t"
  echo "$n $rc $((end - start)) $left" > "$out/step-$n.txt"
  [ $rc -eq 0 ]
}

# The merged report: the runtime's per-file table and LCOV, the compiler's
# LCOV, and the summary's groups.
report() {
  [ -n "$profdata" ] && [ -n "$llvmcov" ] || { echo "rt-cov.sh: no llvm-profdata or llvm-cov (LLVM_PROFDATA, LLVM_COV)"; return 1; }
  ls "$out"/prof/*.profdata > /dev/null 2>&1 || { echo "rt-cov.sh: no counts in $out/prof"; return 1; }
  grep -h '^counts:' "$out"/*.log
  "$profdata" merge -sparse -o "$out/runtime.profdata" "$out"/prof/*.profdata || return 1
  set --
  for o in "$cov"/*.o; do set -- "$@" -object "$o"; done
  # The first -object is the binary argument llvm-cov wants.
  first=$2; shift 2
  "$llvmcov" report -instr-profile="$out/runtime.profdata" "$first" "$@" > "$out/runtime.txt" || return 1
  "$llvmcov" export -format=lcov -instr-profile="$out/runtime.profdata" "$first" "$@" > "$out/runtime.lcov" || return 1
  if [ -x "$out/compiler/avant-cov" ]; then
    env AVANT_COVERAGE_LCOV="$out/compiler.lcov" AVANT_COVERAGE_REPORT=0 "$out/compiler/avant-cov" help > /dev/null 2>&1
  fi
  python3 -I - "$out/runtime.lcov" "$out/compiler.lcov" > "$out/groups.txt" <<'PY'
import sys
def read(path):
    files = {}
    cur = None
    try:
        f = open(path, errors="replace")
    except OSError:
        return files
    for line in f:
        line = line.rstrip("\n")
        if line.startswith("SF:"):
            cur = files.setdefault(line[3:], {"lf": 0, "lh": 0, "brf": 0, "brh": 0, "fnf": 0, "fnh": 0})
        elif cur is not None and ":" in line:
            k, v = line.split(":", 1)
            k = k.lower()
            if k in cur:
                cur[k] += int(v)
    return files
def pct(h, f):
    return "%.1f%%" % (100.0 * h / f) if f else "-"
def row(name, rows):
    t = {k: sum(r[k] for r in rows) for k in ("lf", "lh", "brf", "brh", "fnf", "fnh")}
    return "%-44s lines %6d/%-6d %7s  branches %6d/%-6d %7s  functions %5d/%-5d %7s" % (
        name, t["lh"], t["lf"], pct(t["lh"], t["lf"]), t["brh"], t["brf"], pct(t["brh"], t["brf"]), t["fnh"], t["fnf"], pct(t["fnh"], t["fnf"]))
rt = read(sys.argv[1])
own = {p: r for p, r in rt.items() if "third_party/" not in p and p.endswith(".c")}
gc = {p: r for p, r in own.items() if p.rsplit("/", 1)[-1].startswith("avant_gc_") and not p.endswith(("avant_gc_verify.c", "avant_gc_stats.c"))}
third = {p: r for p, r in rt.items() if "third_party/" in p}
print(row("runtime, own files (runtime/*.c)", list(own.values())))
print(row("collector, production files", list(gc.values())))
print(row("vendored libraries (runtime/third_party/)", list(third.values())))
cc = read(sys.argv[2])
comp = {p: r for p, r in cc.items() if "/compiler/" in "/" + p}
# The compiler's map names its library files by their names alone (fs.av).
lib = {p: r for p, r in cc.items() if "/compiler/" not in "/" + p}
if cc:
    print(row("compiler (compiler/*.av)", list(comp.values())))
    print(row("library the compiler runs (lib/)", list(lib.values())))
# The floors: a report under one is red (the tool's header).
def ratio(rows, h, f):
    t_h = sum(r[h] for r in rows); t_f = sum(r[f] for r in rows)
    return (100.0 * t_h / t_f) if t_f else 100.0
missed = []
for what, rows, h, f, bar in (("runtime own lines", list(own.values()), "lh", "lf", 85.0),
                              ("runtime own branches", list(own.values()), "brh", "brf", 74.0),
                              ("collector lines", list(gc.values()), "lh", "lf", 91.0)):
    v = ratio(rows, h, f)
    if v < bar:
        missed.append("%s %.1f%% < %.0f%%" % (what, v, bar))
for p, r in sorted(own.items()):
    name = p.rsplit("runtime/", 1)[-1]
    for h, f, bar, what in (("lh", "lf", 60.0, "lines"), ("brh", "brf", 50.0, "branches")):
        if r[f] and 100.0 * r[h] / r[f] < bar:
            missed.append("%s %s %.1f%% < %.0f%%" % (name, what, 100.0 * r[h] / r[f], bar))
if not own:
    missed.append("no runtime file in the report")
if missed:
    print("floors: red: " + "; ".join(missed))
else:
    print("floors: met (runtime own files 85% of lines, 74% of branches; collector 91% of lines; every own file 60% of lines, 50% of branches)")
print("")
print("own runtime files, by lines:")
for p, r in sorted(own.items(), key=lambda kv: (kv[1]["lh"] / kv[1]["lf"]) if kv[1]["lf"] else 1):
    mark = "  under 60%" if r["lf"] and r["lh"] < 0.6 * r["lf"] else ""
    print("  " + row(p.rsplit("runtime/", 1)[-1], [r]) + mark)
PY
}

case "$step" in
  "") ;;
  *) do_step "$step"; exit $? ;;
esac
[ -x bin/avant-b ] && [ -x bin/avant-c-llvm ] || { echo "rt-cov.sh: B and C' (bin/avant-b, bin/avant-c-llvm) must be built" >&2; exit 2; }
[ -e "$out" ] && { echo "rt-cov.sh: $out exists" >&2; exit 2; }
mkdir -p "$out" || exit 2
bad=0
for n in $steps; do
  if [ -n "$runner" ]; then
    case "$n" in
      build) c=3 ;;
      plain) c=$jobs ;;
      young) c=$(( (jobs * 35 + 99) / 100 )) ;;
      verify) c=$(( (jobs * 55 + 99) / 100 )) ;;
      nursery) c=$(( (jobs * 80 + 99) / 100 )) ;;
      stress1) c=$(( (jobs * 150 + 99) / 100 )) ;;
      stress2|stress3) c=$(( (jobs * 90 + 99) / 100 )) ;;
      *) c=1 ;;
    esac
    # shellcheck disable=SC2086
    $(printf '%s' "$runner" | sed "s/@CPUS@/$c/g") sh "$0" --step "$n" "$out" < /dev/null
  else sh "$0" --step "$n" "$out" < /dev/null; fi || case "$n" in build|report) bad=$((bad + 1)) ;; esac
done
{
  echo "rt-cov: at $(git rev-parse --short=8 HEAD 2> /dev/null), jobs $jobs"
  for n in $steps; do
    [ -f "$out/step-$n.txt" ] || { echo "$n: did not run"; continue; }
    read -r _ rc secs left < "$out/step-$n.txt"
    printf '%s: rc=%s %ss left-in-tmp=%s %s\n' "$n" "$rc" "$secs" "$left" "$(grep -E 'failed, .* passed' "$out/$n.log" 2> /dev/null | tail -n 1)"
  done
  cat "$out/groups.txt" 2> /dev/null
} > "$out/summary.txt"
cat "$out/summary.txt"
# The suites' own verdicts are kept in the steps' logs; the instrument is
# red only when a step could not run or the report is missing.
[ -s "$out/runtime.txt" ] || bad=$((bad + 1))
if grep -q '^floors: red' "$out/groups.txt" 2> /dev/null; then
  if [ "${RT_COV_FLOORS:-1}" = 0 ]; then echo "rt-cov: a floor is missed (RT_COV_FLOORS=0: reported, not red)"
  else bad=$((bad + 1)); echo "rt-cov: a floor is missed"; fi
fi
[ "$bad" -eq 0 ] && { echo "rt-cov: report written"; exit 0; }
echo "rt-cov: red"; exit 1
