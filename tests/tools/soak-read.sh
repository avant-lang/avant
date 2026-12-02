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
#   soak-read-thread-wobble: a thread count at rest that moves between 7
#     and 9 from row to row (a pool's idle worker retiring or woken near the
#     row) does not rise, though its late rows of 10, 12 and 13 tilt a fit
#     through them and raise the last third's maximum;
#   soak-read-thread-leak: one more thread an hour over four hours rises;
#   soak-read-short: a soak with fewer than three rest rows after its
#     warm-up is INCOMPLETE with its hours done (the memory bar unread),
#     never PASS;
#   soak-read-writes-nothing: `read` writes no file in OUT;
#   soak-read-exact-flat: with the exact rest reading (live_kb, c_kb: the
#     live heap after a full collection and C's in-use bytes) flat, RSS at
#     rest wandering upward under the guard (the C library's arenas): the
#     soak passes;
#   soak-read-exact-leak: the exact memory rising 2 MB an hour fails, RSS
#     flat;
#   soak-read-rss-guard: RSS at rest rising 5 MB an hour fails beside a flat
#     exact reading (memory held outside the heap and C's allocator);
#   soak-read-exact-hour: a confirmation of 1.25 load hours read by the
#     exact rest reading passes after its quarter hour's warm-up, and the same
#     rows with a leak of 2 MB an hour fail;
#   soak-read-uncut: a 4-hour soak stopped at 1.25 load hours is
#     INCOMPLETE;
#   soak-read-cut: the same soak with cut_hours 1.25 in its soak.json (cut
#     at its confirmation's length on purpose) reads as a complete soak of
#     1.25 hours.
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
# mk OUT HOURS REST [LOAD [THREADS]]: a ws soak of HOURS load hours, a row under load
# a minute and a rest row every 8 minutes; REST is the rest rows' shape:
# flat (15 MB), leak (14 MB, +2 MB an hour, plus a sawtooth of 6 MB over 22
# minutes); LOAD the load rows': flat (20 MB, the default) or rise (20 MB,
# +3 MB an hour); THREADS the rest rows' threads: flat (4, the default),
# wobble (6 to 13 row to row, the higher ones late, as a spawn soak's pool
# reads) or leak (4, one more an hour); HELD the exact rest reading's: none
# (no live_kb and c_kb columns, a soak before it), flat (1 MB live, 2 MB of
# C) or leak (+2 MB an hour of C).
mk() {
  mkdir -p "$1"
  echo "{\"kind\": \"ws\", \"hours\": $2, \"pid\": 0, \"name\": \"\"${CUT:+, \"cut_hours\": $CUT}}" > "$1/soak.json"
  echo '{"counters": {"ok": 1000, "fail": 0}}' > "$1/totals.json"
  python3 -I - "$1" "$2" "$3" "${4:-flat}" "${5:-flat}" "${6:-none}" <<'PY'
import sys
out, hours, shape, lshape, tshape, hshape = sys.argv[1], float(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6]
mins = int(hours * 60)
with open(out + "/samples.tsv", "w") as f:
    f.write("minute\trss_kb\tfds\tthreads\tops\tfails\tunexpected\tp50_ms\tp99_ms\n")
    for m in range(1, mins + 1):
        mb = 20.0 if lshape == "flat" else 20.0 + 3.0 * m / 60.0
        f.write("%d\t%d\t23\t4\t100\t0\t0\t0.1\t0.5\n" % (m, mb * 1024))
with open(out + "/quiet.tsv", "w") as f:
    f.write("piece\tminute\ttime\trss_kb\tfds\tthreads\twsopen\ttraps_asked\ttraps_seen\tcheck" + ("" if hshape == "none" else "\tlive_kb\tc_kb") + "\n")
    rest = list(range(8, mins + 1, 8))
    if rest[-1] != mins:
        rest.append(mins)
    for k, m in enumerate(rest):
        mb = 15.0 if shape == "flat" else (15.0 + 5.0 * m / 60.0 if shape == "rise5" else 14.0 + 2.0 * m / 60.0 + 6.0 * (m % 22) / 22.0)
        th = 4 if tshape == "flat" else ([6, 7, 7, 9, 8, 7, 8, 8, 8, 9, 8, 8, 9, 8, 7, 8, 8, 9, 7, 8, 9, 12, 8, 10, 8, 9, 7, 10, 7, 13][k % 30] if tshape == "wobble" else 4 + m // 60)
        held = "" if hshape == "none" else "\t1025.1\t%.1f" % (2048.0 + (2048.0 * m / 60.0 if hshape == "leak" else 0.0))
        f.write("%d\t%d\t-\t%d\t23\t%d\t0\t0\t0\tok%s\n" % (k + 1, m, mb * 1024, th, held))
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
mk "$w/wobble" 4 flat flat wobble
say soak-read-thread-wobble "$(rd "$w/wobble") $(head1 "$w/wobble")" "0 PASS"
mk "$w/tleak" 4 flat flat leak
say soak-read-thread-leak "$(rd "$w/tleak") $(head1 "$w/tleak") $(grep -c 'threads at rest: rises' "$w/tleak.out")" "1 FAIL 1"
mk "$w/short" 0.25 flat
say soak-read-short "$(rd "$w/short") $(head1 "$w/short") $(grep -c 'fewer than 3 rest rows, no slope, the memory bar unread' "$w/short.out")" "2 INCOMPLETE 1"
say soak-read-writes-nothing "$(ls "$w/leak" "$w/flat" "$w/loadrise" "$w/wobble" "$w/tleak" "$w/short" | grep -c 'verdict.txt\|table.md')" 0
mk "$w/xflat" 4 leak flat flat flat
say soak-read-exact-flat "$(rd "$w/xflat") $(head1 "$w/xflat") $(grep -c 'memory held at rest .*: [+-]0\.[0-9]* MB an hour, Theil-Sen through [0-9]* rest readings; bar < 0.5' "$w/xflat.out") $(grep -c 'RSS at rest: +[0-9.]* MB an hour, Theil-Sen through [0-9]* rest rows; guard < 3' "$w/xflat.out")" "0 PASS 1 1"
mk "$w/xleak" 4 flat flat flat leak
say soak-read-exact-leak "$(rd "$w/xleak") $(head1 "$w/xleak")" "1 FAIL"
mk "$w/xrss" 4 rise5 flat flat flat
say soak-read-rss-guard "$(rd "$w/xrss") $(head1 "$w/xrss") $(grep -c 'RSS at rest: +[0-9.]* MB an hour, Theil-Sen through [0-9]* rest rows; guard < 3' "$w/xrss.out")" "1 FAIL 1"
mk "$w/hflat" 1.25 flat flat flat flat
mk "$w/hleak" 1.25 flat flat flat leak
say soak-read-exact-hour "$(rd "$w/hflat") $(head1 "$w/hflat") $(grep -c 'after the first 15 minutes' "$w/hflat.out") $(rd "$w/hleak") $(head1 "$w/hleak")" "0 PASS 1 1 FAIL"
mk "$w/cutfull" 4 flat flat flat flat
python3 -I - "$w/cutfull" <<'PY'
import sys
d = sys.argv[1]
for name in ("samples.tsv", "quiet.tsv"):
    lines = open(d + "/" + name).read().splitlines()
    keep = [lines[0]] + [l for l in lines[1:] if int(l.split("\t")[1 if name == "quiet.tsv" else 0]) <= 75]
    open(d + "/" + name, "w").write("\n".join(keep) + "\n")
PY
say soak-read-uncut "$(rd "$w/cutfull") $(head1 "$w/cutfull")" "2 INCOMPLETE"
sed -i 's/"hours": 4,/"hours": 4, "cut_hours": 1.25,/' "$w/cutfull/soak.json"
say soak-read-cut "$(rd "$w/cutfull") $(sed -n 's/^soak ws: \([0-9.]*\) of \([0-9.]*\) load hours; verdict \([A-Z]*\)$/\1 \2 \3/p' "$w/cutfull.out")" "0 1.25 1.25 PASS"
echo done
