#!/usr/bin/env python3
"""The table and the verdict of one soak (tools/soak.sh).

  verdict.py OUT [--read]

Reads OUT/soak.json, OUT/samples.tsv, OUT/quiet.tsv (or OUT/builds.tsv
for `selfbuild`), OUT/totals.json, the stderr state and OUT/events.log;
writes OUT/table.md (an hour a row, then the verdict) and OUT/verdict.txt,
and prints the verdict; with --read it only prints it (a finished soak's
files, or a running one's, read again with nothing written). Exit status 0 when the soak passes the bar, 1 when it fails it, 2 when
it has not run its hours yet.

The bar, after the warm-up (a quarter hour of load for a soak read by the
exact rest reading, WARM_EXACT; else the first hour, or the first quarter of
a soak shorter than four hours): the memory the program holds at rest grows
by less than EXACT_BAR, 0.5 MB an hour (a soak read by its resident memory:
1 MB an hour), and the resident memory at rest by less than its
guard (RSS_GUARD, 3 MB an hour, over three hours of rows or more;
RSS_GUARD_HOUR, 11, over fewer: the arenas' wander stays under it, memory
held outside the heap and C's allocator does not) (the exact rest reading, tools/soak.sh: 65 s after
the load, past the task pool's retire window, the program collects fully,
returns its free pages and says its live heap and the bytes C holds in
use, live_kb and c_kb; a soak whose rows have none, one run before that
reading, is read by its resident memory at rest instead, as below), the descriptors and the threads at rest do not rise (of
their count in the rest rows after the warm-up, the last third's median
is at most one above the first third's: the task pool's idle workers
retire after a minute, and a rest row read inside that minute catches
some of them, so the count at rest spreads over several threads from row
to row and a fit or a maximum reads where its last few rows fell; a leak
moves the median on and on), and no request, message, round or build failed unexpectedly over
the whole soak (the load's own checks, an unexpected line on standard
error, a trap the load asked for that did not come or one it did not ask
for, the process gone). For `selfbuild` the rows are the builds: each
build's peak memory is its row, and every output must be the first one's
byte for byte with nothing left in the build's temporary directory.

The exact reading has no collector's cycle in it: the WebSocket server's
live heap read so was 1,049,744 bytes (its 1 MiB pattern) at every rest
row of an hour, where its resident memory after the same collection still
moved by 1 to 7 MB with the C library's arenas (printed, for information).

At rest the slope is the Theil-Sen estimate through the rest rows after
the first hour (quarter): the median of the slopes between every two of
them. A collecting server's heap swings by several MB between two rest
rows with the phase of its collector's cycle (the WebSocket server's by 4
to 8 MB), and the median of the pairwise slopes is not moved by a few
rows caught high or low in it, where a least-squares fit through a few
rest rows reads the phase as growth; a steady leak moves every pairwise
slope, so the median follows it. With fewer than three rest rows after
the warm-up it reads no slope and the memory bar is unread: the verdict
is INCOMPLETE, never PASS, whatever the hours. Replayed on two stored
eight-hour soaks with no growth cut into four-hour pieces it stays under
the bar in every piece, and it catches a leak of 2 MB an hour added to
their rows (under a 6 MB sawtooth) in 99 pieces in 100 or more.

Printed beside it, for information only: the plain least-squares fit
under load (a row a minute, so it averages the cycle out, but it also
reads the load's own buffers), the least-squares fit through every rest
row, and the fit through each 15-minute window's lowest rest row (the
floor's own slow wander reads as growth there: one or two rest rows a
window).
"""

import json
import os
import sys

MB = 1024.0
# The guard on RSS at rest beside the exact reading's bar: memory outside
# the live heap and C's allocator (mappings of its own, the collector's
# reserved pages, kernel buffers) still fails a soak when RSS at rest rises
# by this much an hour. Set from the stored soaks' rest rows in slices of
# the read's length: in four-hour slices their largest Theil-Sen slope with
# nothing growing was +1.98 MB an hour (the C library's arenas), and with
# +5 MB an hour added every slice read 4.09 or more (RSS_GUARD, for a read
# of three hours or more); in slices of a quarter hour's warm-up and an
# hour, the largest was +9.20 (RSS_GUARD_HOUR, for a shorter read: it
# catches growth outside the heap and C's allocator from about 15 MB an
# hour within the hour, +15 in 444 of 456 slices, +20 in 455).
RSS_GUARD = 3.0
RSS_GUARD_HOUR = 11.0
# The warm-up of a soak read by the exact rest reading, in minutes of load:
# its held memory reaches its steady value within the first piece (the
# exact runs: at their first rest row, minute 8, within 0.5 MB of their
# median and within a few kB of it from then on), so the bar reads the rows after
# the first quarter hour, whatever the soak's length; a soak read by its
# resident memory keeps the first hour (the first quarter of a shorter one).
WARM_EXACT = 15.0
# The exact reading's bar in MB an hour: half the resident memory's. Its
# rows move by a few kB (the residuals of four 80-minute confirmations
# around their own lines: -6 to +4 kB), so an hour after the warm-up a
# bootstrap of them reads at most +0.011 MB an hour with nothing growing
# and every series with +1 MB an hour added at 0.989 or more: at 0.5 a
# leak of 1 MB an hour is caught in 4,000 series of 4,000, at 1.0 only half
# of them (a leak at the bar reads above it half the time).
EXACT_BAR = 0.5


def rows(path):
    if not os.path.exists(path):
        return []
    with open(path) as f:
        lines = f.read().splitlines()
    head = lines[0].split("\t")
    return [dict(zip(head, ln.split("\t"))) for ln in lines[1:]]


def load(path, default):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def slope(points):
    """Least squares: units of y per unit of x."""
    if len(points) < 3:
        return None
    n = len(points)
    mx = sum(x for x, _ in points) / n
    my = sum(y for _, y in points) / n
    sxx = sum((x - mx) ** 2 for x, _ in points)
    if sxx == 0:
        return None
    return sum((x - mx) * (y - my) for x, y in points) / sxx


WINDOW_MIN = 15


def theil_sen(points):
    """The median of the slopes between every two points (units of y per
    unit of x); None with fewer than three points."""
    if len(points) < 3:
        return None
    ss = sorted((y2 - y1) / (x2 - x1)
                for i, (x1, y1) in enumerate(points) for x2, y2 in points[i + 1:] if x2 != x1)
    if not ss:
        return None
    n = len(ss)
    return ss[n // 2] if n % 2 else (ss[n // 2 - 1] + ss[n // 2]) / 2.0


def rest_slope(rows, warm):
    """(slope in MB an hour, rest rows read): the Theil-Sen slope through
    ROWS (dicts with minute and rss_kb) after minute WARM: the bar's."""
    pts = [(int(r["minute"]) / 60.0, int(r["rss_kb"]) / MB) for r in rows if int(r["minute"]) > warm]
    return theil_sen(pts), len(pts)


def held(r):
    """A rest row's exact memory in MB: the live heap after a full
    collection and the bytes C holds in use (live_kb + c_kb), or None for a
    row read before the exact rest reading."""
    try:
        return (float(r["live_kb"]) + float(r["c_kb"])) / MB
    except (KeyError, TypeError, ValueError):
        return None


def live_slope(rows, warm):
    """(slope in MB an hour, rows read) of the memory the program holds at
    rest: the Theil-Sen slope through the rest rows' exact memory (held)
    after minute WARM; (None, 0) for a soak whose rows have none (one run
    before the exact rest reading), whose bar is then RSS's."""
    pts = [(int(r["minute"]) / 60.0, held(r)) for r in rows
           if int(r["minute"]) > warm and held(r) is not None]
    if not pts:
        return None, 0
    return theil_sen(pts), len(pts)


def envelope(rows, warm):
    """(slope in MB an hour, windows): the least-squares slope through
    each 15-minute window's lowest RSS among ROWS (dicts with minute and
    rss_kb) after minute WARM; slope None with fewer than three windows."""
    low = {}
    for r in rows:
        m = int(r["minute"])
        if m <= warm:
            continue
        k = int((m - warm) // WINDOW_MIN)
        v = int(r["rss_kb"]) / MB
        if k not in low or v < low[k][1]:
            low[k] = (m / 60.0, v)
    return slope(sorted(low.values())), len(low)


def flat(rows, key, warm):
    """(verdict word, passes) for the count KEY of the rest rows after
    minute WARM: it rises when the last third's median is above the first
    third's by more than one. The Theil-Sen slope and the thirds' maxima
    are printed beside it, for information."""
    pts = [(int(r["minute"]) / 60.0, int(r[key])) for r in rows if int(r["minute"]) > warm]
    values = [v for _, v in pts]
    if not values:
        return "no rows", False
    if max(values) == min(values):
        return "flat at %d" % values[0], True
    third = max(1, len(values) // 3)
    first, last = sorted(values[:third]), sorted(values[-third:])
    med = lambda xs: xs[len(xs) // 2] if len(xs) % 2 else (xs[len(xs) // 2 - 1] + xs[len(xs) // 2]) / 2.0
    m1, m3 = med(first), med(last)
    s = theil_sen(pts)
    word = "%d to %d, median %g in the first third and %g in the last (information only: Theil-Sen %+.3f an hour over %.2f h; maxima %d and %d)" % (
        min(values), max(values), m1, m3, s or 0.0, pts[-1][0] - pts[0][0], max(first), max(last))
    if m3 - m1 <= 1:
        return word + ", no rise", True
    return "rises: " + word, False


def fnum(x, f="%.2f"):
    return "-" if x is None else f % x


def main():
    out = sys.argv[1]
    write = "--read" not in sys.argv[2:]
    cfg = load(os.path.join(out, "soak.json"), {})
    kind = cfg.get("kind", "?")
    # A soak cut short of its hours on purpose (a confirmation stopped at its
    # length: tools/soak.sh's OUT/stop, then this field written beside the
    # requested hours) is read as a soak of the hours it was cut to.
    hours = cfg.get("cut_hours", cfg.get("hours", 0))
    lines = []
    ok = True
    if kind == "selfbuild":
        bs = rows(os.path.join(out, "builds.tsv"))
        load_min = float(bs[-1]["minute"]) if bs else 0.0
        complete = len(bs) >= cfg.get("builds", 100) or load_min >= hours * 60
        warm = 60.0 if load_min >= 240 else load_min / 4
        after = [b for b in bs if float(b["minute"]) > warm]
        sl = slope([(float(b["minute"]) / 60.0, int(b["peak_kb"]) / MB) for b in after])
        first = cfg.get("reference") or (bs[0]["sha256"] if bs else "")
        bad_status = [b["build"] for b in bs if b["status"] != "0"]
        bad_sha = [b["build"] for b in bs if b["sha256"] != first]
        litter = [b["build"] for b in bs if b["tmp_left"] != "0"]
        peaks = [int(b["peak_kb"]) for b in bs]
        walls = [float(b["wall_s"]) for b in bs]
        tbl = ["| builds | load minutes | wall s (min / median / max) | peak MB (min / max) | outputs equal | status 0 | temporary files left |",
               "| ---: | ---: | --- | --- | --- | --- | --- |"]
        if bs:
            sw = sorted(walls)
            tbl.append("| %d | %.1f | %.1f / %.1f / %.1f | %.1f / %.1f | %s | %s | %s |" % (
                len(bs), load_min, sw[0], sw[len(sw) // 2], sw[-1], min(peaks) / MB, max(peaks) / MB,
                "yes" if not bad_sha else "no: builds " + ",".join(bad_sha),
                "yes" if not bad_status else "no: builds " + ",".join(bad_status),
                "none" if not litter else "builds " + ",".join(litter)))
        mem_ok = sl is None or sl < 1.0
        ok = complete and mem_ok and not bad_status and not bad_sha and not litter
        lines.append("peak memory after the first %.0f minutes: %s MB an hour (%d builds; bar < 1)" % (warm, fnum(sl, "%+.3f"), len(after)))
        lines.append("failures: %d builds with a nonzero status, %d outputs that differ from %s, %d builds that left temporary files" % (
            len(bad_status), len(bad_sha), "the soaked compiler itself (%s…)" % first[:16] if cfg.get("reference") else "the first", len(litter)))
        verdict = ("PASS" if ok else ("INCOMPLETE" if not complete and mem_ok and not bad_status and not bad_sha and not litter else "FAIL"))
        return finish(out, kind, hours, load_min, tbl, lines, verdict, complete, write)

    ss = rows(os.path.join(out, "samples.tsv"))
    qs = rows(os.path.join(out, "quiet.tsv"))
    totals = load(os.path.join(out, "totals.json"), {"counters": {}}).get("counters", {})
    # the stderr state where the soak wrote it, else beside the rows (a
    # soak's directory copied elsewhere and read again)
    st = cfg.get("stderr_state", "")
    if not os.path.exists(st):
        st = os.path.join(out, "stderr.json")
    est = load(st, {"counters": {}}).get("counters", {})
    load_min = len(ss)
    complete = load_min >= hours * 60
    exact = any(held(q) is not None for q in qs)
    warm = (WARM_EXACT if load_min >= 60 else load_min / 4.0) if exact else (60.0 if load_min >= 240 else load_min / 4.0)
    # The table: one row an hour of load.
    tbl = ["| hour | minutes | RSS under load MB (min / max / last) | at rest MB (last) | fds at rest | threads at rest | ops | failed | unexpected stderr | p99 ms (median / max of the minutes) |",
           "| ---: | ---: | --- | --- | --- | --- | ---: | ---: | ---: | --- |"]
    for h in range(0, (load_min + 59) // 60):
        part = [r for r in ss if h * 60 < int(r["minute"]) <= (h + 1) * 60]
        qpart = [q for q in qs if h * 60 < int(q["minute"]) <= (h + 1) * 60]
        if not part:
            continue
        rss = [int(r["rss_kb"]) / MB for r in part]
        p99 = sorted(float(r["p99_ms"]) for r in part if r["p99_ms"])
        tbl.append("| %d | %d | %.1f / %.1f / %.1f | %s | %s | %s | %d | %d | %d | %s |" % (
            h + 1, len(part), min(rss), max(rss), rss[-1],
            "%.1f" % (int(qpart[-1]["rss_kb"]) / MB) if qpart else "-",
            ",".join(sorted({q["fds"] for q in qpart}, key=int)) or "-",
            ",".join(sorted({q["threads"] for q in qpart}, key=int)) or "-",
            sum(int(r["ops"]) for r in part), sum(int(r["fails"]) for r in part),
            sum(int(r["unexpected"]) for r in part),
            "%.2f / %.2f" % (p99[len(p99) // 2], p99[-1]) if p99 else "-"))
    after = [r for r in ss if int(r["minute"]) > warm]
    qafter = [q for q in qs if int(q["minute"]) > warm]
    s_load = slope([(int(r["minute"]) / 60.0, int(r["rss_kb"]) / MB) for r in after])
    s_plain = slope([(int(q["minute"]) / 60.0, int(q["rss_kb"]) / MB) for q in qafter])
    s_rest, n_rest = rest_slope(qs, warm)
    s_env, wins = envelope(qs, warm)
    s_live, n_live = live_slope(qs, warm)
    fd_word, fd_ok = flat(qs, "fds", warm)
    th_word, th_ok = flat(qs, "threads", warm)
    if kind in ("http", "ws"):
        failed = totals.get("fail", 0)
        done_ops = totals.get("ok", 0)
    else:
        failed = est.get("err", 0)
        done_ops = est.get("ops", 0)
    unexpected = est.get("unexpected", 0)
    bad_rest = [q["piece"] + ": " + q["check"] for q in qs if q["check"] != "ok"]
    events = []
    if os.path.exists(os.path.join(out, "events.log")):
        with open(os.path.join(out, "events.log")) as f:
            events = [ln.strip() for ln in f if ln.strip()]
    fail_total = failed + unexpected + len(bad_rest) + len(events)
    if n_live:
        # The exact reading's bar: the memory the program holds at rest
        # (the live heap and C's in-use bytes, after a full collection
        # past the pool's retire window); RSS at rest is information (the
        # C library's arenas keep freed pages resident as they fall).
        guard = RSS_GUARD if load_min - warm >= 180 else RSS_GUARD_HOUR
        mem_ok = (s_live is None or s_live < EXACT_BAR) and (s_rest is None or s_rest < guard)
        mem_read = s_live is not None
    else:
        mem_ok = s_rest is None or s_rest < 1.0
        mem_read = s_rest is not None
    if n_live:
        lines.append("memory held at rest (the live heap after a full collection and C's in-use bytes) after the first %.0f minutes: %s MB an hour, Theil-Sen through %d rest readings%s; bar < 1" % (
            warm, fnum(s_live, "%+.3f"), n_live,
            "" if mem_read else ": fewer than 3 readings, no slope, the memory bar unread"))
        lines[-1] = lines[-1].replace("; bar < 1", "; bar < %.1f" % EXACT_BAR)
        lines.append("RSS at rest: %s MB an hour, Theil-Sen through %d rest rows; guard < %.0f (memory outside the heap and C's allocator)" % (
            fnum(s_rest, "%+.3f"), n_rest, guard))
    else:
        lines.append("RSS at rest after the first %.0f minutes: %s MB an hour, Theil-Sen through %d rest rows%s; bar < 1" % (
            warm, fnum(s_rest, "%+.3f"), n_rest,
            "" if mem_read else ": fewer than 3 rest rows, no slope, the memory bar unread"))
    lines.append("RSS, information only: %s MB an hour under load (plain fit, %d rows); at rest %s on the plain fit, %s on the lower envelope (%d windows of %d minutes)" % (
        fnum(s_load, "%+.3f"), len(after), fnum(s_plain, "%+.3f"), fnum(s_env, "%+.3f"), wins, WINDOW_MIN))
    lines.append("descriptors at rest: %s" % fd_word)
    lines.append("threads at rest: %s" % th_word)
    lines.append("operations checked: %d; failed: %d; unexpected stderr lines: %d; rest rows not ok: %d%s; events: %d%s" % (
        done_ops, failed, unexpected, len(bad_rest), (" (" + "; ".join(bad_rest[:5]) + ")") if bad_rest else "",
        len(events), (" (" + "; ".join(events[:3]) + ")") if events else ""))
    if kind in ("http", "ws"):
        per = sorted((k[5:], v) for k, v in totals.items() if k.startswith("fail."))
        if per:
            lines.append("failed by scenario: " + ", ".join("%s %d" % kv for kv in per))
        lines.append("checked by scenario: " + ", ".join("%s %d" % (k[3:], v) for k, v in sorted(totals.items()) if k.startswith("ok.")))
    ok = mem_ok and fd_ok and th_ok and fail_total == 0
    verdict = "PASS" if ok and complete and mem_read else ("INCOMPLETE" if ok else "FAIL")
    return finish(out, kind, hours, load_min / 1.0, tbl, lines, verdict, complete, write)


def finish(out, kind, hours, load_min, tbl, lines, verdict, complete, write=True):
    head = "soak %s: %.2f of %.2f load hours; verdict %s" % (kind, load_min / 60.0, hours, verdict)
    if write:
        with open(os.path.join(out, "table.md"), "w") as f:
            f.write("# Soak `%s`\n\n" % kind)
            f.write("\n".join(tbl) + "\n\n")
            f.write("\n".join("- " + ln for ln in lines) + "\n\n**" + head + "**\n")
        with open(os.path.join(out, "verdict.txt"), "w") as f:
            f.write(head + "\n" + "\n".join(lines) + "\n")
    print(head)
    for ln in lines:
        print("  " + ln)
    return 0 if verdict == "PASS" else (2 if verdict == "INCOMPLETE" else 1)


if __name__ == "__main__":
    sys.exit(main())
