#!/bin/sh
# scheduled.sh — the long campaigns of the scheduled CI tier, one part a
# run, each finding written as a file the workflow turns into an issue.
#
#   sh tools/scheduled.sh PART OUT [SCALE]       (from the checkout root)
#
# PART, and what SCALE is for it (default in brackets):
#   fuzz-std       every std target (tools/fuzz.sh --list) for SCALE seconds
#                  [1200], as many at once as the CPUs; each input that failed
#                  replayed by the target's own binary, a failure again a finding
#   fuzz-http      the HTTP and WebSocket targets (tools/http-seam.sh fuzz:
#                  request, response, stream, ws) for SCALE seconds [1200], at once
#   fuzz-frontend  the front-end fuzzer (tools/fuzz.sh frontend) for SCALE
#                  seconds [1800]; each kind it keeps a finding
#   mutants        the checker's mutation campaign (tools/checker-mutants.py):
#                  the test map of HEAD (tools/test-map.sh, in OUT's own base
#                  cache), the mutant compiler, every site run against the
#                  test files that reach it, its backups' pairs, the report;
#                  SCALE is `full` [full], or `quick`: every site against the
#                  refusal tests alone and the first 40 sites, the form a
#                  rehearsal runs, whose survivors are counted, not filed;
#                  each survivor of the full form a finding
#   plants         the planted-defect campaign (tools/plant.sh campaign) of
#                  every kind; then the atomic kind under ThreadSanitizer
#                  (PLANT_DETECTORS=tsan); SCALE a kind list [all]; each
#                  survivor a finding
#   gen            SCALE generated programs [4000] through the differential
#                  (tools/gen-diff.sh), from a seed of the day; each program
#                  that does not agree, or is refused, a finding with its seed
#   chaos          the chaos build's run (tools/chaos.sh) of SCALE rounds [10];
#                  each program, mode and build with a failure or a run past
#                  its bound a finding with its seeds
#   soak           each soak (tools/soak.sh http, ws, spawn, pipeline) for
#                  SCALE hours [0.25]; each soak whose verdict is FAIL (or
#                  that gave none) a finding
#
# OUT/upload/ holds what the job uploads: the summary, the findings, every
# step's log and each campaign's small result files (not the work trees),
# gathered at every exit. The mutants' copy of the checkout is made outside
# it (RUNNER_TEMP, else TMPDIR) and removed at the end.
# OUT/findings/NAME.md is one finding each: its first line the issue's
# title, the rest its body (the seed, the replay's output, the command that
# reproduces it); an input it names is beside it (NAME.input), small enough
# to attach. OUT/summary.txt has one line per step and the last line
# `scheduled PART: N findings`. Status 0 when the part ran (findings or
# not: they are the workflow's to file), 1 when it could not run, 2 on a
# usage error. C' and B must be built. Stdin from /dev/null.
set -u
[ $# -ge 2 ] && [ $# -le 3 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
part=$1; out=$(realpath -m "$2"); scale=${3:-}
[ -e "$out" ] && { echo "scheduled.sh: $out exists" >&2; exit 2; }
[ -x bin/avant-c-llvm ] || { echo "scheduled.sh: no C' (bin/avant-c-llvm)" >&2; exit 2; }
mkdir -p "$out/findings" || exit 2
cpus=$(nproc 2> /dev/null || echo 2)
sha=$(git rev-parse --short=12 HEAD 2> /dev/null)
say() { echo "$1" >> "$out/summary.txt"; echo "scheduled: $1"; }
# gather: what the job uploads, into OUT/upload, at every exit (a part that
# could not run keeps its logs too).
gather() {
  mkdir -p "$out/upload"
  cp -r "$out/summary.txt" "$out/findings" "$out/upload/" 2> /dev/null
  mw=$(cat "$out/mutants-work.txt" 2> /dev/null)
  for f in "$out"/*.log "$out"/gen/summary.txt "$out"/gen/results.tsv "$out"/chaos/summary.txt "$out"/chaos/runs.tsv "$out"/report.txt \
    "$out"/campaign/results.tsv "$out"/campaign-tier2/results.tsv "$out"/atomic/results.tsv "$out"/fuzz/*/summary.tsv "$out"/soak-*/*.txt "$out"/soak-*/*.tsv; do
    [ -f "$f" ] || continue
    d=$out/upload/$(dirname "${f#"$out"/}"); mkdir -p "$d"; cp "$f" "$d/"
  done
  [ -n "$mw" ] && [ -f "$mw/results.tsv" ] && { mkdir -p "$out/upload/m"; cp "$mw/results.tsv" "$out/upload/m/"; }
  [ -d "$out/gen/reduced" ] && cp -r "$out/gen/reduced" "$out/upload/gen/"
  [ -d "$out/chaos/fail" ] && cp -r "$out/chaos/fail" "$out/upload/chaos/"
  # the mutant compiler's copy is large and outside OUT: removed
  [ -n "$mw" ] && rm -rf "$mw"
  return 0
}
trap gather EXIT
# finding NAME TITLE: the body from stdin.
finding() { { echo "$2"; echo; echo "At commit \`$sha\` (scheduled campaign \`$part\`)."; echo; cat; } > "$out/findings/$1.md"; }
# at_once N FUNC: FUNC runs for each word of $items, N at a time.
at_once() {
  running=0
  for it in $items; do
    "$2" "$it" &
    running=$((running + 1))
    if [ $running -ge "$1" ]; then wait; running=0; fi
  done
  wait
}
fz_std() { timeout -k 10 $(( s + 900 )) sh tools/fuzz.sh "$1" "$s" "$out/fuzz/$1" < /dev/null > "$out/fuzz-$1.log" 2>&1; }
fz_http() { timeout -k 10 $(( s + 600 )) sh tools/http-seam.sh fuzz "$out/http-$1" "$1" "$s" < /dev/null > "$out/http-$1.log" 2>&1; }
# replay ID BIN FILE...: each input replayed once; one that fails again is a finding.
replay() {
  rid=$1 rbin=$2; shift 2; k=0
  for c in "$@"; do
    [ -f "$c" ] || continue
    k=$((k + 1))
    if ! timeout -k 5 120 "$rbin" "$c" < /dev/null > "$c.replay.log" 2>&1; then
      nm=$(printf '%s' "fuzz-$rid-$k" | tr '/' '-')
      cp "$c" "$out/findings/$nm.input"
      { echo "The fuzz target \`$rid\` failed on an input, and fails again when the input is replayed."
        echo; echo "Replay: the target's binary on \`$nm.input\` (the job's artifact)."; echo; echo '```'; head -c 3000 "$c.replay.log"; echo; echo '```'; } |
        finding "$nm" "fuzz: $rid fails on an input, again on replay"
    fi
  done
}

case "$part" in
  fuzz-std)
    s=${scale:-1200}
    items=$(sh tools/fuzz.sh --list)
    # The fuzzer's runtime copy built once, by one second of the first target
    # (tools/fuzz.sh keys the copy by runtime/'s sources), before the targets
    # start together: each would build it again at once otherwise.
    first=$(echo "$items" | head -n 1)
    sh tools/fuzz.sh "$first" 1 "$out/fuzz-warm" < /dev/null > "$out/fuzz-warm.log" 2>&1
    [ -f runtime/build/san/fuzzer/.fuzz-key ] || { say "the fuzzer runtime did not build (fuzz-warm.log)"; exit 1; }
    mkdir -p "$out/fuzz"
    at_once "$cpus" fz_std
    for t in $items; do
      row=$(tail -n 1 "$out/fuzz/$t/summary.tsv" 2> /dev/null | cut -f 3-13 | tr '\t' ' ')
      say "$t: $s s; ${row:-no summary row (fuzz-$t.log)}"
      # shellcheck disable=SC2046
      replay "$t" "$out/fuzz/$t/$t/target" $(ls "$out/fuzz/$t/$t/crashes/"* 2> /dev/null)
    done ;;
  fuzz-http)
    s=${scale:-1200}
    items="request response stream ws"
    at_once 4 fz_http
    for t in $items; do
      say "http/$t: $s s; $(grep -E '^(stat::number_of_executed_units|stat::new_units_added)' "$out/http-$t.log" | tr '\n' ' ')"
      # shellcheck disable=SC2046
      replay "http/$t" "$out/http-$t/fuzz_$t" $(ls "$out/http-$t/artifacts-$t/"* 2> /dev/null)
    done ;;
  fuzz-frontend)
    s=${scale:-1800}
    timeout -k 10 $(( s + 1200 )) sh tools/fuzz.sh frontend "$s" "$out/frontend" < /dev/null > "$out/frontend.log" 2>&1
    frc=$?
    say "frontend: $s s, status $frc; $(grep -i 'mutants' "$out/frontend.log" | tail -n 1 | cut -c1-200)"
    [ $frc -ne 2 ] || { say "frontend: the fuzzer could not run (frontend.log)"; exit 1; }
    for f in "$out"/frontend/findings/*; do
      [ -e "$f" ] || continue
      nm=frontend-$(basename "$f" | tr -c 'A-Za-z0-9._\n-' '_' | cut -c1-60)
      { echo "The front-end fuzzer kept this finding, confirmed by the compiler alone (\`tools/fuzz.sh frontend\`)."; echo; echo '```'
        if [ -d "$f" ]; then for g in "$f"/*; do echo "== $(basename "$g")"; head -c 1500 "$g"; echo; done; else head -c 3000 "$f"; fi; echo '```'; } |
        finding "$nm" "fuzz: the front end, $(basename "$f")"
    done ;;
  mutants)
    # The mutant compiler's copy of the checkout lies outside it (OUT may be
    # inside, and the copy would hold itself): RUNNER_TEMP on CI, else TMPDIR.
    m=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/avant-mutants-XXXXXX") || exit 1
    echo "$m" > "$out/mutants-work.txt"
    form=${scale:-full}
    if [ "$form" = quick ]; then
      map=$out/map; mkdir -p "$map/hits"; echo "tree: $(git rev-parse HEAD^{tree})" > "$map/MANIFEST"
      for tf in tests/cases/test_refusals.av tests/cases/test_errors.av tests/cases/test_type_messages.av tests/cases/test_diagnostics.av; do
        { for cf in compiler/checker.av compiler/checker/*.av; do printf '%s\t1-%s\n' "$cf" "$(wc -l < "$cf")"; done; } > "$map/hits/$(basename "$tf" .av).tsv"
      done
      sites="--sites 1-40"
    else
      seed_env=""
      if [ -n "${AVANT_SEED_VERSION:-}" ] && [ -x "bin/${AVANT_SEED_VERSION}/avant" ]; then
        seed_env="LETTERS_SEED=bin/${AVANT_SEED_VERSION}"
      fi
      # shellcheck disable=SC2086
      env $seed_env BASE_CACHE="$out/base-cache" TESTMAP_JOBS="$cpus" timeout -k 10 10800 sh tools/test-map.sh HEAD < /dev/null > "$out/test-map.log" 2>&1 || { say "the test map did not build (test-map.log)"; exit 1; }
      map=$(ls -d "$out"/base-cache/*/testmap 2> /dev/null | head -n 1)
      [ -n "$map" ] || { say "no test map in $out/base-cache"; exit 1; }
      sites=""
    fi
    timeout -k 10 1800 python3 -I tools/checker-mutants.py build "$m" < /dev/null > "$out/build.log" 2>&1 || { say "the mutant compiler did not build (build.log)"; exit 1; }
    # shellcheck disable=SC2086
    timeout -k 10 14400 python3 -I tools/checker-mutants.py run "$m" "$map" --jobs "$cpus" $sites < /dev/null > "$out/run.log" 2>&1
    python3 -I tools/checker-mutants.py pairs "$m" < /dev/null > "$out/pairs.log" 2>&1
    python3 -I tools/checker-mutants.py report "$m" < /dev/null > "$out/report.txt" 2>&1
    say "mutants ($form): $(head -n 3 "$out/report.txt" | tr '\n' ' ' | cut -c1-300)"
    # (the quick form's survivors are of the refusal tests alone, which reach
    # few sites: counted, never filed; backup sites killed by pairs.tsv are excluded)
    [ -f "$m/pairs.tsv" ] || : > "$m/pairs.tsv"
    [ "$form" = quick ] || awk -F'\t' -v pf="$m/pairs.tsv" 'FILENAME == pf { if ($4 == "yes" && $5 == "yes") pk[$2] = 1; next } $4 == "survived" && !($1 in pk) { print $1 "\t" $2 "\t" $3 }' "$m/pairs.tsv" "$m/results.tsv" 2> /dev/null | while IFS='	' read -r n f l; do
      txt=$(awk -F'\t' -v n="$n" '$1 == n { print $5 }' "$m/sites.tsv" 2> /dev/null | cut -c1-80)
      { echo "Skipping this refusal site (\`AVANT_CHECKER_SKIP=$n\`, the campaign's numbering at this commit) fails no test that reaches its line: \`$f:$l\`."
        echo; echo '```'; echo "$txt"; echo '```'; echo; echo "A test that needs the refusal, or a reason written beside the site (an internal or defensive stop)."; } |
        finding "mutant-$(printf '%s' "$f-$l" | tr '/.' '--')" "checker: a refusal survives its tests: $f: $txt"
    done ;;
  plants)
    kinds=${scale:-all}
    [ "$kinds" = all ] && kinds=""
    export PLANT_DIR="$out/plant"
    eq_file="$root/tools/plant-equivalent.tsv"
    [ -f "$eq_file" ] || eq_file=/dev/null
    timeout -k 10 3600 sh tools/plant.sh prepare < /dev/null > "$out/prepare.log" 2>&1 || { say "tools/plant.sh prepare failed (prepare.log)"; exit 1; }
    one=$(for k in $(echo "${kinds:-barrier overwrite moved card root scope emitter}" | tr ',' ' '); do [ "$k" = atomic ] || echo "$k"; done | tr '\n' ' ')
    if [ -n "$one" ]; then
      # shellcheck disable=SC2086
      timeout -k 10 14400 sh tools/plant.sh campaign "$out/campaign" $one < /dev/null > "$out/campaign.log" 2>&1
      # Escalate non-equivalent tier-1 survivors to full matrix + verify/stress GC
      # passes in a separate output dir (plant.py skips duplicate IDs in one
      # results.tsv), bounded by a 7200 s aggregate deadline so atomic & filing
      # always run.
      if [ -f "$out/campaign/results.tsv" ]; then
        mkdir -p "$out/campaign-tier2"
        [ -d "$out/campaign/base" ] && ln -s "$out/campaign/base" "$out/campaign-tier2/base"
        t2_deadline=$(( $(date +%s) + 7200 ))
        awk -F'\t' -v ef="$eq_file" 'FILENAME == ef { if (!/^#/ && NF>=1) eq[$1]=1; next } !/^#/ && NF>=4 && $4=="survived" && !($1 in eq) { print $1 }' "$eq_file" "$out/campaign/results.tsv" | while IFS= read -r sid; do
          [ -n "$sid" ] || continue
          rem=$(( t2_deadline - $(date +%s) ))
          [ "$rem" -gt 0 ] || { say "plants tier-2 budget reached (7200 s)"; break; }
          per=$rem
          [ "$per" -gt 1800 ] && per=1800
          timeout -k 10 "$per" sh tools/plant.sh run "$sid" "$out/campaign-tier2" matrix,gc-verify,gc-stress < /dev/null >> "$out/campaign-tier2.log" 2>&1 || true
        done
      fi
      say "plants ($one): $(tail -n 3 "$out/campaign.log" | tr '\n' ' ' | cut -c1-300)"
    fi
    case " ${kinds:-atomic} " in *atomic*)
      env PLANT_DETECTORS=tsan timeout -k 10 7200 sh tools/plant.sh campaign "$out/atomic" atomic < /dev/null > "$out/atomic.log" 2>&1
      say "plants (atomic, ThreadSanitizer): $(tail -n 3 "$out/atomic.log" | tr '\n' ' ' | cut -c1-300)" ;;
    esac
    # Keep the latest verdict per plant ID (tier-2 results override tier-1).
    cat "$out"/campaign/results.tsv "$out"/campaign-tier2/results.tsv "$out"/atomic/results.tsv 2> /dev/null | awk -F'\t' -v ef="$eq_file" '
      FILENAME == ef { if (!/^#/ && NF>=1) eq[$1]=1; next }
      !/^#/ && NF>=4 { verdict[$1]=$4; place[$1]=$3 }
      END {
        for (id in verdict) {
          if (verdict[id] == "survived" && !(id in eq)) {
            print "survived\t" id "\t" place[id]
          } else if (verdict[id] ~ /^killed/ && (id in eq)) {
            print "stale-eq\t" id "\t" place[id]
          }
        }
      }
    ' "$eq_file" - | sort | while IFS='	' read -r kind id at; do
      if [ "$kind" = "stale-eq" ]; then
        { echo "The plant \`$id\` (\`$at\`) is listed in \`tools/plant-equivalent.tsv\` as equivalent, but a detector killed it."
          echo; echo "Remove \`$id\` from \`tools/plant-equivalent.tsv\`."; } |
          finding "plant-stale-$(printf '%s' "$id" | tr '/.' '--')" "plant: $id listed as equivalent was killed"
      else
        { echo "The planted defect \`$id\` (\`$at\`) survives every detector (\`tools/plant.sh run $id\`): no check catches that line lost."
          echo; echo "A test that catches it, or its reason (an equivalent plant) written in \`tools/plant-equivalent.tsv\`."; } |
          finding "plant-$(printf '%s' "$id" | tr '/.' '--')" "plant: $id survives every detector"
      fi
    done ;;
  gen)
    n=${scale:-4000}
    seed=$(( $(date -u +%s) / 86400 * 100000 ))
    timeout -k 10 18000 sh tools/gen-diff.sh "$n" "$seed" "$out/gen" < /dev/null > "$out/gen.log" 2>&1
    say "gen: $n programs from seed $seed, status $?; $(grep -E '^(agree|refused|compile-failed|disagree) ' "$out/gen/summary.txt" 2> /dev/null | tr '\n' ' ')"
    [ -s "$out/gen/results.tsv" ] || { say "gen: no results: the run could not be made (gen.log)"; exit 1; }
    awk -F'\t' '!/^#/ && $3 != "agree" { print $2 "\t" $3 "\t" $7 }' "$out/gen/results.tsv" 2> /dev/null | while IFS='	' read -r sd v det; do
      { echo "The generated program of seed $sd does not agree across its sides: \`$v\`."; echo; echo "$det" | head -c 2000; echo
        echo; echo "Reproduce: \`avant run tests/gen/gendiff.av -- gen $sd FILE\`, then \`avant run tests/gen/gendiff.av -- sides FILE OUT\`; its reduced form is in the job's artifact (gen/reduced/$sd/)."; } |
        finding "gen-$sd" "gen: seed $sd: $v"
    done ;;
  chaos)
    r=${scale:-10}
    # tools/chaos.sh keeps its OUT outside the checkout: RUNNER_TEMP on CI,
    # else TMPDIR; its summary, runs and failed runs' output copied back.
    cw=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/avant-chaos-XXXXXX") || exit 1
    timeout -k 10 18000 sh tools/chaos.sh "$cw/chaos" "$r" < /dev/null > "$out/chaos.log" 2>&1
    crc=$?
    mkdir -p "$out/chaos"; cp "$cw"/chaos/summary.txt "$cw"/chaos/runs.tsv "$out/chaos/" 2> /dev/null
    [ -d "$cw/chaos/fail" ] && cp -r "$cw/chaos/fail" "$out/chaos/"
    rm -rf "$cw"
    say "chaos: $r rounds, status $crc; $(tail -n 2 "$out/chaos/summary.txt" 2> /dev/null | tr '\n' ' ' | cut -c1-200)"
    [ -s "$out/chaos/summary.txt" ] || { say "chaos: no summary: the run could not be made (chaos.log)"; exit 1; }
    awk '$1 ~ /^tests\// && NF >= 7 && ($5 + 0 > 0 || $6 + 0 > 0) { print }' "$out/chaos/summary.txt" 2> /dev/null | while read -r prog mode build runs fails hangs rest; do
      { echo "Under the chaos build, \`$prog\` ($mode, $build): $fails of $runs runs failed, $hangs ran past the bound."; echo; echo "Seeds and settings: \`$rest\` (\`tools/chaos.sh\`'s header shows how to replay a seed; the failed runs' output is in the job's artifact, chaos/fail/)."; } |
        finding "chaos-$(printf '%s' "$prog-$mode-$build" | tr '/.' '--')" "chaos: $prog $mode $build: $fails failures, $hangs past the bound"
    done ;;
  soak)
    h=${scale:-0.25}
    [ -f tools/soak.sh ] || { say "no tools/soak.sh at this commit"; exit 1; }
    for k in http ws spawn pipeline; do
      timeout -k 30 $(awk -v h="$h" 'BEGIN { printf "%d", h * 3600 + 1800 }') sh tools/soak.sh "$k" "$h" "$out/soak-$k" < /dev/null > "$out/soak-$k.log" 2>&1
      v=$(head -n 1 "$out/soak-$k/verdict.txt" 2> /dev/null)
      say "soak $k: $h h, ${v:-no verdict line (soak-$k.log)}"
      # (its first line: `soak KIND: H of H load hours; verdict PASS|FAIL|INCOMPLETE`;
      # INCOMPLETE, a soak too short for the bar's rows, is reported, not filed)
      case "$v" in *"verdict PASS"*|*"verdict INCOMPLETE"*) ;; *)
        { echo "The $k soak of $h hours did not end in PASS: \`${v:-no verdict}\`."; echo; echo "Its samples and table are in the job's artifact (soak-$k/); \`tools/soak.sh $k $h OUT\` runs it again."; } |
          finding "soak-$k" "soak: $k did not pass" ;;
      esac
    done ;;
  *) echo "scheduled.sh: no part $part" >&2; exit 2 ;;
esac
say "scheduled $part: $(ls "$out"/findings/*.md 2> /dev/null | wc -l) findings"
exit 0
