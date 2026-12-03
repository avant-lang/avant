#!/bin/sh
# tools/ci-steps.py on two made-up runs of one job, the second on a runner
# half as fast: every step takes twice as long, so the units columns agree.
#   ci-units-equal: the same step reads the same units in both runs;
#   ci-ref-given: a reference given on the command line is used and named;
#   ci-ref-step: without one, the whole re2c step is the reference, named;
#   trend-rising: --trend flags a step whose units grew in each of the last
#     three runs, and not a step that only wobbles;
#   trend-doubled: a step at twice the previous run's units on the same CPU
#     model is flagged, against that model's run, not the run before it;
#   trend-log: each run's CPU model and re2c make reference are read from
#     its log beside its listing; trend-names: a step whose name carries a
#     version (`Download v0.1.0 compiler`) lines up across releases.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/ci-steps.sh WORK
#
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/ci-steps.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1"); mkdir -p "$w"
job() { # FILE SCALE
  python3 -I - "$1" "$2" <<'PY'
import json, sys
k = int(sys.argv[2])
t = lambda s: "2026-01-01T00:%02d:%02dZ" % divmod(s, 60)
steps, at = [], 0
for name, s in (("Build the bundled re2c", 20), ("Native suite on C'", 150)):
    steps.append({"name": name, "started_at": t(at), "completed_at": t(at + s * k)})
    at += s * k
json.dump({"jobs": [{"name": "seed", "steps": steps}]}, open(sys.argv[1], "w"))
PY
}
job "$w/fast.json" 1; job "$w/slow.json" 2
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
o=$(python3 -I "$root/tools/ci-steps.py" "$w/fast.json=15" "$w/slow.json=30" < /dev/null 2>&1)
echo "$o" | grep -qF "| Native suite on C' | 150 | 10.00 | 300 | 10.00 |"; say ci-units-equal $? "$o"
echo "$o" | grep -qF "fast.json: reference 15.00 s (re2c make)"; say ci-ref-given $? "$o"
o=$(python3 -I "$root/tools/ci-steps.py" "$w/fast.json" < /dev/null 2>&1)
echo "$o" | grep -qF "reference 20.00 s (the whole re2c step)" && echo "$o" | grep -qF "| Native suite on C' | 150 | 7.50 |"; say ci-ref-step $? "$o"
# Five runs of one job, oldest first: `Grows` rises every run, `Wobbles`
# goes up and down, `Doubles` doubles in the last run against the second
# (the same CPU model) though not against the fourth (another model).
trend() { # FILE INDEX
  python3 -I - "$1" "$2" <<'PY'
import json, sys
i = int(sys.argv[2])
t = lambda s: "2026-01-01T%02d:%02d:%02dZ" % (s // 3600, (s // 60) % 60, s % 60)
plan = [("Build the bundled re2c", [20, 20, 20, 20, 20]), ("Download v0.%d.0 compiler" % i, [3, 3, 3, 3, 3]),
        ("Grows", [10, 13, 16, 20, 25]), ("Wobbles", [10, 14, 11, 15, 12]), ("Doubles", [10, 10, 30, 30, 20])]
steps, at = [], 0
for name, xs in plan:
    steps.append({"name": name, "started_at": t(at), "completed_at": t(at + xs[i])})
    at += xs[i]
json.dump({"jobs": [{"name": "seed", "steps": steps}]}, open(sys.argv[1], "w"))
PY
}
models="A B C D B"
k=0
for m in $models; do
  trend "$w/t$k.json" $k
  printf 'seed\tBuild the bundled re2c\t2026-01-01T00:00:00.0Z runner: CPU %s, 4 CPUs\nseed\tBuild the bundled re2c\t2026-01-01T00:00:01.0Z runner speed reference: re2c make 10.00 s at -j4 (download 0.1 s, configure 1 s)\n' "$m" > "$w/t$k.log"
  k=$((k + 1))
done
o=$(python3 -I "$root/tools/ci-steps.py" --trend "$w/t0.json" "$w/t1.json" "$w/t2.json" "$w/t3.json" "$w/t4.json" < /dev/null 2>&1)
echo "$o" | grep -qF "flag: rising: Grows, its units 1.30 → 1.60 → 2.00 → 2.50 over the last four runs" && ! echo "$o" | grep -q "rising: Wobbles"
say trend-rising $? "$o"
echo "$o" | grep -qF "flag: doubled: Doubles, its units 1.00 → 2.00 (the same CPU model)"; say trend-doubled $? "$o"
echo "$o" | grep -qF -- "- t4: CPU B, reference 10.00 s (re2c make)"; say trend-log $? "$o"
echo "$o" | grep -qF "| Download vX compiler | 0.30 | 0.30 | 0.30 | 0.30 | 0.30 |"; say trend-names $? "$o"
echo done
