#!/usr/bin/env python3
"""Reads a soaked program's standard error for tools/soak.sh, keeping its
counts and only a bounded copy of the text.

  stderr.py STATE [NAME=REGEX ...] < the program's stderr

A line `soak: NAME US [KEY=N ...]` (the soak programs' own report, one a
round) adds US microseconds to NAME's latency histogram and each N to the
counter KEY. A line that matches an expected REGEX (a trap the load asked
for) is counted under `expected.NAME`. Every other line is unexpected: it
is counted and the first 1 MiB of such lines is kept in STATE's
directory's unexpected.log. STATE (JSON: the counters, the histograms,
`eof` once the program's stderr closed) is rewritten every second and at
the end.
"""

import json
import os
import re
import sys
import threading
import time

# Latency buckets in microseconds: ten a decade, 10 us to 100 s (each
# bucket's upper bound; a quantile read from them is at most 26% high).
BUCKETS = sorted({int(round(10 ** (k / 10))) for k in range(10, 81)})


def main():
    state = sys.argv[1]
    expect = []
    for a in sys.argv[2:]:
        name, _, rx = a.partition("=")
        expect.append((name, re.compile(rx.encode())))
    counters, hists = {}, {}
    unexpected = os.path.join(os.path.dirname(state) or ".", "unexpected.log")
    kept = 0

    lock = threading.Lock()
    done = threading.Event()

    def write(eof=False):
        with lock:
            d = {"counters": counters,
                 "hists": {k: {str(b): c for b, c in v.items()} for k, v in hists.items()},
                 "eof": eof, "time": time.time()}
            tmp = state + ".tmp"
            with open(tmp, "w") as f:
                json.dump(d, f)
            os.replace(tmp, state)

    def ticker():
        while not done.wait(1.0):
            write()

    write()
    threading.Thread(target=ticker, daemon=True).start()
    for line in sys.stdin.buffer:
        lock.acquire()
        if line.startswith(b"soak: "):
            parts = line[6:].split()
            try:
                name, us = parts[0].decode(), int(parts[1])
                h = hists.setdefault(name, {})
                for b in BUCKETS:
                    if us <= b:
                        break
                h[b] = h.get(b, 0) + 1
                counters["rounds." + name] = counters.get("rounds." + name, 0) + 1
                for kv in parts[2:]:
                    k, _, v = kv.decode().partition("=")
                    counters[k] = counters.get(k, 0) + int(v)
            except (IndexError, ValueError):
                counters["unexpected"] = counters.get("unexpected", 0) + 1
                if kept < 1 << 20:
                    with open(unexpected, "ab") as f:
                        f.write(time.strftime("%Y-%m-%dT%H:%M:%S ").encode() + line[:2000])
                    kept += len(line)
        else:
            for name, rx in expect:
                if rx.search(line):
                    counters["expected." + name] = counters.get("expected." + name, 0) + 1
                    break
            else:
                counters["unexpected"] = counters.get("unexpected", 0) + 1
                if kept < 1 << 20:
                    with open(unexpected, "ab") as f:
                        f.write(time.strftime("%Y-%m-%dT%H:%M:%S ").encode() + line[:2000])
                    kept += len(line)
        lock.release()
    done.set()
    write(eof=True)


if __name__ == "__main__":
    main()
