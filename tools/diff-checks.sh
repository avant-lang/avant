#!/bin/sh
# diff-checks.sh — the instruments a pull request's change reaches, each
# time-boxed: a short fuzz of every target whose code changed, the
# checker's mutants on the refusal sites in the changed lines, and the
# planted defects in the changed runtime and code generator files.
#
#   sh tools/diff-checks.sh OUT BASE [HEAD]      (from the checkout root)
#
# The change is `git diff` from BASE (its merge base with HEAD when the
# history has one, BASE itself in a shallow clone) to HEAD (default HEAD).
# The parts, in order, each within its share of DIFF_CHECKS_BUDGET seconds
# (default 2700): the fuzzing at most half of it, the mutants at most half of
# what is left then, the plants the rest; a step starts only while at least
# a minute of its part is left. So a change that reaches many targets still
# leaves the mutants and the plants their time:
#
#   fuzz     each fuzz target whose code changed (the paths below) for
#            DIFF_FUZZ_SECONDS (default 300; less, at least 60, when the
#            targets would pass the fuzzing's half) on one CPU, from its checked-in
#            corpus: the std targets by tools/fuzz.sh, the HTTP and
#            WebSocket ones by tools/http-seam.sh fuzz, the front end by
#            tools/fuzz.sh frontend. Every input that failed is replayed
#            once by the target's own binary: an input that fails again is
#            a reproducible failure (red); one that does not is reported.
#            A front-end finding is the fuzzer's own confirmed kind (it runs
#            each again through the compiler alone): red.
#   mutants  the refusal sites of compiler/checker.av and compiler/checker/
#            (tools/checker-mutants.py sites) on the lines the change adds
#            or rewrites: the mutant compiler built once, each site skipped
#            in turn against the refusal tests (tests/cases/test_refusals.av,
#            test_errors.av, test_type_messages.av, test_diagnostics.av,
#            and every test file the change touches). A survivor is
#            reported, never red here: the full
#            campaign, with the test map that names every file reaching a
#            line, decides it (the scheduled tier).
#   plants   the planted defects (tools/plant.sh list) of the kinds one
#            thread can show (all but atomic, whose detector is
#            ThreadSanitizer) in the changed files, each built and run
#            against the default detectors (tools/plant.sh run); a plant
#            that survives every detector is reported, never red here (the
#            scheduled tier's whole campaign holds each kind to its bar).
#
# The fuzz targets' paths (a change to tests/fuzz/kit*, tools/fuzz.sh
# reaches every std target; tests/fuzz/http/, tools/http-seam.sh and
# runtime/avant_http.c the HTTP ones):
#   base64       lib/std/base64.av, runtime/avant_base64.c, runtime/third_party/base64/
#   decode_component, params   lib/std/http.av
#   url          lib/std/http.av, lib/std/ws.av
#   json, json_decode          lib/std/json.av, runtime/avant_json.c
#   regex, regex_diff          lib/std/regex.av, runtime/avant_re.c,
#                runtime/third_party/pcre2/, compiler/re2c_pat.av
#   time_iso     lib/std/time.av
#   utf8         runtime/avant_str.c
#   zlib         lib/std/zlib.av, runtime/avant_zlib.c, runtime/third_party/zlib/
#   http/request, http/response, http/stream, http/ws
#                runtime/avant_http.c, runtime/third_party/picohttpparser/
#   frontend     compiler/ outside compiler/llvm/, tests/fuzz/frontend/
# and each target's own directory under tests/fuzz/.
#
#   OUT/changed.txt      the change's files; OUT/lines.txt its new lines
#   OUT/fuzz/, OUT/mutants.tsv, OUT/plants/   each part's own output
#   OUT/failures/        each reproducible failure's input, for upload
#   OUT/summary.txt      one line per part and per finding, the last line
#                        `diff-checks: green` or `diff-checks: red (...)`
#
# Environment: DIFF_CHECKS_BUDGET, DIFF_FUZZ_SECONDS, DIFF_CHECKS_PARTS
# (default `fuzz mutants plants`), DIFF_CHECKS_JOBS (the mutants' and the
# plants' processes at once, default the CPUs). Annotations (`::warning::`,
# `::error::`) go to stdout for GitHub. C' (bin/avant-c-llvm) and B must be
# built. Status 0 unless a failure reproduced (1); 2 on a usage error.
# Stdin from /dev/null.
set -u
[ $# -ge 2 ] && [ $# -le 3 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1"); base=$2; head=${3:-HEAD}
[ -e "$out" ] && { echo "diff-checks.sh: $out exists" >&2; exit 2; }
git cat-file -e "$base^{commit}" 2> /dev/null || { echo "diff-checks.sh: no commit $base here (fetch it first)" >&2; exit 2; }
[ -x bin/avant-c-llvm ] || { echo "diff-checks.sh: no C' (bin/avant-c-llvm)" >&2; exit 2; }
mkdir -p "$out/failures" || exit 2
budget=${DIFF_CHECKS_BUDGET:-2700}
fsecs=${DIFF_FUZZ_SECONDS:-300}
parts=${DIFF_CHECKS_PARTS:-fuzz mutants plants}
jobs=${DIFF_CHECKS_JOBS:-$(nproc 2> /dev/null || echo 2)}
t_start=$(date +%s)
# The part's deadline (part_end, set as each part starts): what is left of it.
part_end=$(( t_start + budget ))
left() { echo $(( part_end - $(date +%s) )); }
# share PCT: a part's deadline, PCT% of what the whole budget has left.
share() { n=$(( t_start + budget - $(date +%s) )); part_end=$(( $(date +%s) + n * $1 / 100 )); }
red=""
say() { echo "$1" >> "$out/summary.txt"; echo "diff-checks: $1"; }
from=$(git merge-base "$base" "$head" 2> /dev/null) || from=$base
git diff --name-only "$from" "$head" > "$out/changed.txt" || exit 2
# The new side's lines of each changed file: FILE START COUNT, one a hunk.
git diff -U0 "$from" "$head" | awk '
  /^\+\+\+ / { f = substr($0, 7); next }
  /^@@ / { split($3, a, ","); s = substr(a[1], 2); n = (a[2] == "" ? 1 : a[2]); if (n > 0 && f != "") print f, s, n }' > "$out/lines.txt"
: > "$out/summary.txt"
say "change: $(wc -l < "$out/changed.txt") files from $(git rev-parse --short=8 "$from") to $(git rev-parse --short=8 "$head")"

changed() { grep -q -E "$1" "$out/changed.txt"; }
# targets: the fuzz targets the change reaches.
targets() {
  kit='^(tests/fuzz/kit|tools/fuzz\.sh$)'
  for t in base64 decode_component params url json json_decode regex regex_diff time_iso utf8 zlib; do
    case "$t" in
      base64) p='^(lib/std/base64\.av|runtime/avant_base64\.c|runtime/third_party/base64/)' ;;
      decode_component|params) p='^lib/std/http\.av$' ;;
      url) p='^lib/std/(http|ws)\.av$' ;;
      json|json_decode) p='^(lib/std/json\.av|runtime/avant_json\.c)$' ;;
      regex|regex_diff) p='^(lib/std/regex\.av|runtime/avant_re\.c|runtime/third_party/pcre2/|compiler/re2c_pat\.av)' ;;
      time_iso) p='^lib/std/time\.av$' ;;
      utf8) p='^runtime/avant_str\.c$' ;;
      zlib) p='^(lib/std/zlib\.av|runtime/avant_zlib\.c|runtime/third_party/zlib/)' ;;
    esac
    if changed "$p" || changed "$kit" || changed "^tests/fuzz/$t/"; then echo "$t"; fi
  done
  for t in request response stream ws; do
    if changed '^(runtime/avant_http\.c|runtime/http/|runtime/third_party/picohttpparser/|tests/fuzz/http/|tools/http-seam\.sh$)'; then echo "http/$t"; fi
  done
  if changed '^(compiler/[^/]*\.av$|compiler/(checker|mir)/|tests/fuzz/frontend/)'; then echo frontend; fi
}

for part in $parts; do
  case "$part" in
    fuzz)
      mkdir -p "$out/fuzz"
      ts=$(targets | tr '\n' ' ')
      if [ -z "$ts" ]; then say "fuzz: no target's code changed"; continue; fi
      case " $parts " in *" mutants "*|*" plants "*) share 50 ;; *) share 100 ;; esac
      nt=$(echo "$ts" | wc -w)
      fjobs=$jobs; [ "$fjobs" -lt 1 ] && fjobs=1; [ "$fjobs" -gt "$nt" ] && fjobs=$nt
      # each target's seconds: DIFF_FUZZ_SECONDS, or the part's parallel share
      # over the targets (with each one's build) when that is less, at least 60
      per=$(( $(left) * fjobs / nt - 60 )); [ "$per" -lt "$fsecs" ] && fsecs=$per; [ "$fsecs" -lt 60 ] && fsecs=60
      say "fuzz: $nt targets reached ($fjobs at once), $fsecs s each: $ts"
      run_fuzz_one() {
        idx=$1; t=$2; s=$3
        rf="$out/fuzz/res-$idx.sum"; ef="$out/fuzz/res-$idx.red"; af="$out/fuzz/res-$idx.ann"
        : > "$rf"; : > "$ef"; : > "$af"
        case "$t" in
          http/*)
            n=${t#http/}; d=$out/fuzz/http-$n
            timeout -k 10 $(( s + 600 )) sh tools/http-seam.sh fuzz "$d" "$n" "$s" < /dev/null > "$d.log" 2>&1
            frc=$?
            crashes=$(ls "$d/artifacts-$n" 2> /dev/null | sed "s#^#$d/artifacts-$n/#"); bin=$d/fuzz_$n ;;
          frontend)
            d=$out/fuzz/frontend
            timeout -k 10 $(( s + 900 )) sh tools/fuzz.sh frontend "$s" "$d" < /dev/null > "$d.log" 2>&1
            frc=$?
            k=$(ls "$d/findings" 2> /dev/null | wc -l)
            if [ "$k" -gt 0 ]; then
              cp -r "$d/findings" "$out/failures/frontend"
              echo "fuzz: frontend: red: $k findings, each confirmed by the compiler alone (failures/frontend)" >> "$rf"
              echo "frontend" >> "$ef"
              echo "::error::the front-end fuzzer found $k kinds of failure (the job's artifact, failures/frontend)" >> "$af"
            else echo "fuzz: frontend: green, $(grep -E 'mutants' "$d.log" | tail -n 1 | cut -c1-160) (rc=$frc)" >> "$rf"; fi
            return 0 ;;
          *)
            d=$out/fuzz/run-$t; mkdir -p "$d"
            timeout -k 10 $(( s + 900 )) sh tools/fuzz.sh "$t" "$s" "$d" < /dev/null > "$out/fuzz/$t.log" 2> "$out/fuzz/$t.err" || true
            crashes=$(ls "$d/$t/crashes" 2> /dev/null | sed "s#^#$d/$t/crashes/#"); bin=$d/$t/target ;;
        esac
        row=$(grep "^$t	" "$out/fuzz/run-$t/summary.tsv" 2> /dev/null | tail -n 1 | cut -f 3-8 | tr '\t' ' ')
        if [ -z "$crashes" ]; then echo "fuzz: $t: green, $s s, no failure${row:+ (seconds inputs rate edges features corpus: $row)}" >> "$rf"; return 0; fi
        rep=0; once=0
        for c in $crashes; do
          [ -f "$c" ] || continue
          if timeout -k 5 120 "$bin" "$c" < /dev/null > "$c.replay.log" 2>&1; then once=$((once + 1))
          else rep=$((rep + 1)); mkdir -p "$out/failures/$t"; cp "$c" "$c.replay.log" "$out/failures/$t/"; fi
        done
        if [ $rep -gt 0 ]; then
          echo "fuzz: $t: red: $rep inputs fail again on replay (failures/$t), $once did not" >> "$rf"
          echo "$t" >> "$ef"
          echo "::error::fuzz target $t: $rep inputs fail again on replay (the job's artifact, failures/$t)" >> "$af"
        else echo "fuzz: $t: green: $once inputs failed once and not on replay (reported: $(echo "$crashes" | tr '\n' ' ' | cut -c1-200))" >> "$rf"
          echo "::warning::fuzz target $t: $once inputs failed once and passed on replay" >> "$af"; fi
      }
      idx=0; active=""
      for t in $ts; do
        while [ "$(echo "$active" | wc -w)" -ge "$fjobs" ]; do
          next=""
          for p in $active; do
            if kill -0 "$p" 2> /dev/null; then next="$next $p"; else wait "$p" 2> /dev/null || true; fi
          done
          active=$next
          [ "$(echo "$active" | wc -w)" -ge "$fjobs" ] && sleep 1
        done
        idx=$((idx + 1))
        if [ "$(left)" -lt 60 ]; then
          echo "fuzz: $t not run (the budget is spent)" > "$out/fuzz/res-$idx.sum"
          continue
        fi
        s=$fsecs; [ "$s" -gt "$(left)" ] && s=$(( $(left) - 30 ))
        run_fuzz_one "$idx" "$t" "$s" &
        active="$active $!"
      done
      for p in $active; do wait "$p" 2> /dev/null || true; done
      i=1
      while [ "$i" -le "$idx" ]; do
        [ -f "$out/fuzz/res-$i.sum" ] && while IFS= read -r ln; do say "$ln"; done < "$out/fuzz/res-$i.sum"
        [ -s "$out/fuzz/res-$i.red" ] && red="$red${red:+ }$(tr '\n' ' ' < "$out/fuzz/res-$i.red" | sed 's/ $//')"
        [ -s "$out/fuzz/res-$i.ann" ] && cat "$out/fuzz/res-$i.ann"
        i=$((i + 1))
      done ;;
    mutants)
      python3 -I tools/checker-mutants.py sites . > "$out/sites.tsv" 2> "$out/sites.err" || { say "mutants: red (the sites could not be listed: sites.err)"; red="$red${red:+ }mutants"; continue; }
      # The sites on the change's new lines.
      awk -F'\t' 'FILENAME == ARGV[1] { split($0, h, " "); f[++k] = h[1]; s[k] = h[2]; n[k] = h[3]; next }
        { for (i = 1; i <= k; i++) if ($2 == f[i] && $3 >= s[i] && $3 < s[i] + n[i]) { print $1; break } }' "$out/lines.txt" "$out/sites.tsv" > "$out/mutant-sites.txt"
      ns=$(wc -l < "$out/mutant-sites.txt")
      if [ "$ns" -eq 0 ]; then say "mutants: no refusal site on the change's lines"; continue; fi
      case " $parts " in *" plants "*) share 50 ;; *) share 100 ;; esac
      [ "$(left)" -ge 300 ] || { say "mutants: $ns sites on the change's lines not run (the budget is spent)"; continue; }
      # The mutant compiler's copy of the checkout lies outside it (OUT may be
      # inside, and the copy would hold itself): RUNNER_TEMP on CI, else
      # TMPDIR; removed at the end, its results kept in OUT/mutants.tsv.
      m=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/avant-mutants-XXXXXX") || { say "mutants: red (no temporary directory)"; red="$red${red:+ }mutants"; continue; }
      trap 'rm -rf "$m"' EXIT
      if ! timeout -k 10 1800 python3 -I tools/checker-mutants.py build "$m" < /dev/null > "$out/mutants-build.log" 2>&1; then
        say "mutants: red (the mutant compiler did not build: mutants-build.log)"; red="$red${red:+ }mutants"; continue
      fi
      # The test files each site runs: the refusal tests and the change's
      # own test files, as a map that names them for every checker line.
      map=$out/mutant-map; mkdir -p "$map/hits"
      echo "tree: $(git rev-parse HEAD^{tree})" > "$map/MANIFEST"
      tl=""
      for tf in tests/cases/test_refusals.av tests/cases/test_errors.av tests/cases/test_type_messages.av tests/cases/test_diagnostics.av $(grep '^tests/cases/test_.*\.av$' "$out/changed.txt"); do
        [ -f "$tf" ] || continue
        case " $tl " in *" $tf "*) continue ;; esac
        tl="$tl $tf"
        { for cf in compiler/checker.av compiler/checker/*.av; do printf '%s\t1-%s\n' "$cf" "$(wc -l < "$cf")"; done; } > "$map/hits/$(basename "$tf" .av).tsv"
      done
      mjobs=2; [ "$jobs" -lt 2 ] && mjobs=1
      slist=$(tr '\n' ',' < "$out/mutant-sites.txt" | sed 's/,$//')
      if [ "$(left)" -ge 60 ]; then
        timeout -k 10 "$(left)" python3 -I tools/checker-mutants.py run "$m" "$map" --jobs "$mjobs" --until "$(left)" --sites "$slist" < /dev/null >> "$out/mutants-run.log" 2>&1 || true
      fi
      cp "$m/results.tsv" "$out/mutants.tsv" 2> /dev/null
      killed=$(awk -F'\t' '$0 ~ /killed/' "$m/results.tsv" 2> /dev/null | wc -l)
      surv=$(awk -F'\t' '$0 ~ /survived/ { print $1 }' "$m/results.tsv" 2> /dev/null | tr '\n' ' ')
      say "mutants: $ns sites on the change's lines, $killed killed by the refusal tests and the change's own$([ -n "$surv" ] && echo "; survived: $surv(reported: the scheduled campaign, with the test map, decides them)")"
      for sid in $surv; do echo "::warning::checker refusal site $sid ($(awk -F'\t' -v n="$sid" '$1 == n { print $2 ":" $3 }' "$out/sites.tsv")) survives the refusal tests and this change's tests"; done ;;
    plants)
      sh tools/plant.sh list > "$out/plant-list.txt" 2> "$out/plant-list.err" || { say "plants: red (tools/plant.sh list failed: plant-list.err)"; red="$red${red:+ }plants"; continue; }
      awk 'FILENAME == ARGV[1] { c[$0] = 1; next } $2 != "atomic" { split($3, a, ":"); if (a[1] in c) print $1 }' "$out/changed.txt" "$out/plant-list.txt" > "$out/plant-ids.txt"
      np=$(wc -l < "$out/plant-ids.txt")
      if [ "$np" -eq 0 ]; then say "plants: no plant site in the changed files"; continue; fi
      share 100
      [ "$(left)" -ge 300 ] || { say "plants: $np plants in the changed files not run (the budget is spent)"; continue; }
      p=$out/plants; mkdir -p "$p"
      if ! env PLANT_DIR="$p/dir" timeout -k 10 1800 sh tools/plant.sh prepare < /dev/null > "$out/plants-prepare.log" 2>&1; then
        say "plants: red (tools/plant.sh prepare failed: plants-prepare.log)"; red="$red${red:+ }plants"; continue
      fi
      for id in $(cat "$out/plant-ids.txt"); do
        [ "$(left)" -ge 60 ] || { say "plants: $id not run (the budget is spent)"; continue; }
        env PLANT_DIR="$p/dir" HEAP_MATRIX_JOBS="$jobs" timeout -k 10 "$(left)" sh tools/plant.sh run "$id" "$p/out" < /dev/null >> "$out/plants-run.log" 2>&1
      done
      killed=$(grep -c 'killed-by=' "$p/out/results.tsv" 2> /dev/null)
      surv=$(awk '$0 ~ / survived/ { print $1 }' "$p/out/results.tsv" 2> /dev/null | tr '\n' ' ')
      say "plants: $np in the changed files, ${killed:-0} killed$([ -n "$surv" ] && echo "; survived: $surv(reported: the scheduled campaign decides them)")"
      for id in $surv; do echo "::warning::planted defect $id survives every default detector"; done ;;
    *) echo "diff-checks.sh: no part $part (fuzz, mutants, plants)" >&2; exit 2 ;;
  esac
done
say "budget: $(( $(date +%s) - t_start )) s of $budget"
if [ -z "$red" ]; then say "diff-checks: green"; exit 0; fi
say "diff-checks: red ($red)"; exit 1
