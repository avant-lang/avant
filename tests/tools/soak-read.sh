#!/bin/sh
# tools/soak.sh's verdict (tools/soak/verdict.py) on made-up soak files,
# read by `soak.sh read`:
#   soak-read-leak: a rise of 2 MB an hour at rest under a collector's
#     cycle of 6 MB fails the bar, the Theil-Sen slope through the rest
#     rows, over a four-hour soak;
#   soak-read-info-beside: the fit under load, the plain fit through every
#     rest row and the fit through each 15-minute window's lowest rest row
#     are printed beside it, for information;
#   soak-read-flat: rest rows that do not rise pass;
#   soak-read-load-info: a rise under load alone (rest rows flat) passes:
#     the fit under load is information, not the bar;
#   soak-read-short: a soak with fewer than three rest rows after its
#     warm-up is INCOMPLETE with its hours done (the memory bar unread),
#     never PASS;
#   soak-read-writes-nothing: `read` writes no file in OUT.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/soak-read.sh WORK
#
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/soak-read.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"
mkdir -p "$w"
# mk OUT HOURS REST [LOAD]: a ws soak of HOURS load hours, a row under load
# a minute and a rest row every 8 minutes; REST is the rest rows' shape:
# flat (15 MB), leak (14 MB, +2 MB an hour, plus a sawtooth of 6 MB over 22
# minutes); LOAD the load rows': flat (20 MB, the default) or rise (20 MB,
# +3 MB an hour).
mk() {
  mkdir -p "$1"
  echo "{\"kind\": \"ws\", \"hours\": $2, \"pid\": 0, \"name\": \"\"}" > "$1/soak.json"
  echo '{"counters": {"ok": 1000, "fail": 0}}' > "$1/totals.json"
  python3 -I - "$1" "$2" "$3" "${4:-flat}" <<'PY'
import sys
out, hours, shape, lshape = sys.argv[1], float(sys.argv[2]), sys.argv[3], sys.argv[4]
mins = int(hours * 60)
with open(out + "/samples.tsv", "w") as f:
    f.write("minute\trss_kb\tfds\tthreads\tops\tfails\tunexpected\tp50_ms\tp99_ms\n")
    for m in range(1, mins + 1):
        mb = 20.0 if lshape == "flat" else 20.0 + 3.0 * m / 60.0
        f.write("%d\t%d\t23\t4\t100\t0\t0\t0.1\t0.5\n" % (m, mb * 1024))
with open(out + "/quiet.tsv", "w") as f:
    f.write("piece\tminute\ttime\trss_kb\tfds\tthreads\twsopen\ttraps_asked\ttraps_seen\tcheck\n")
    rest = list(range(8, mins + 1, 8))
    if rest[-1] != mins:
        rest.append(mins)
    for k, m in enumerate(rest):
        mb = 15.0 if shape == "flat" else 14.0 + 2.0 * m / 60.0 + 6.0 * (m % 22) / 22.0
        f.write("%d\t%d\t-\t%d\t23\t4\t0\t0\t0\tok\n" % (k + 1, m, mb * 1024))
PY
}
say() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1: got $2, want $3"; fi; }
rd() { sh "$root/tools/soak.sh" read "$1" > "$1.out" 2>&1 < /dev/null; echo $?; }
head1() { sed -n 's/.*verdict \([A-Z]*\).*/\1/p' "$1.out" | head -1; }
mk "$w/leak" 4 leak
say soak-read-leak "$(rd "$w/leak") $(head1 "$w/leak") $(sed -n 's/.*RSS at rest after the first 60 minutes: \([+-][0-9.]*\) MB an hour, Theil-Sen through [0-9]* rest rows.*/\1/p' "$w/leak.out" | awk '{ print ($1 >= 1.0) ? "rises" : "flat" }')" "1 FAIL rises"
say soak-read-info-beside "$(grep -c 'RSS, information only: [+-][0-9.]* MB an hour under load (plain fit, [0-9]* rows); at rest [+-][0-9.]* on the plain fit, [+-][0-9.]* on the lower envelope' "$w/leak.out")" 1
mk "$w/flat" 4 flat
say soak-read-flat "$(rd "$w/flat") $(head1 "$w/flat")" "0 PASS"
mk "$w/loadrise" 4 flat rise
say soak-read-load-info "$(rd "$w/loadrise") $(head1 "$w/loadrise")" "0 PASS"
mk "$w/short" 0.25 flat
say soak-read-short "$(rd "$w/short") $(head1 "$w/short") $(grep -c 'fewer than 3 rest rows, no slope, the memory bar unread' "$w/short.out")" "2 INCOMPLETE 1"
say soak-read-writes-nothing "$(ls "$w/leak" "$w/flat" "$w/loadrise" "$w/short" | grep -c 'verdict.txt\|table.md')" 0
echo done
