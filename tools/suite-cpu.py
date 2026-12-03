#!/usr/bin/env python3
"""Each test file's CPU against its wall, from a suite's JUnit report.

    python3 -I tools/suite-cpu.py JUNIT.xml [--wall SECONDS] [--top N] [--base BASE.xml]

`avant test --junit` writes, as the first child of each file's first
<testsuite>, the properties of the file's processes (its compile, its
serial run, each parallel test), from wait4: `avant.file`, `avant.wall_s`
(the first process's start to the last one's end), `avant.cpu_user_s`,
`avant.cpu_sys_s`, `avant.compile_cpu_s`, `avant.max_rss_kb` and
`avant.processes`. This prints one row per file, most CPU first:

    file  wall  cpu  cpu/wall  compile  rss_mb  procs  share

`cpu/wall` is how many CPUs the file kept busy on average (1.0: serial);
`share` is the file's wall as a part of the suite's wall (--wall, the
pass's real seconds, as /usr/bin/time gives them): a file whose share is
near 1 and whose cpu/wall is near 1 is a serial part that bounds the suite.
Then the totals, and the files that bound the suite (share >= 0.5).

--base BASE.xml compares with an earlier report of the same suite: each
file's CPU then and now, the change, and the files whose CPU grew most
(new files and files gone are named). Status 0, or 2 on a usage error or a
report without the properties.
"""
import sys
import xml.etree.ElementTree as ET


def files_of(path):
    """{file: {name: value}} from a report's avant.* properties."""
    try:
        root = ET.parse(path).getroot()
    except (OSError, ET.ParseError) as e:
        sys.stderr.write("suite-cpu.py: cannot read %s: %s\n" % (path, e))
        sys.exit(2)
    out = {}
    for props in root.iter("properties"):
        d = {}
        for p in props.findall("property"):
            n = p.get("name", "")
            if n.startswith("avant."):
                d[n[6:]] = p.get("value", "")
        if "file" not in d:
            continue
        row = {"wall": float(d.get("wall_s", 0)), "user": float(d.get("cpu_user_s", 0)),
               "sys": float(d.get("cpu_sys_s", 0)), "compile": float(d.get("compile_cpu_s", 0)),
               "rss": int(d.get("max_rss_kb", 0)), "procs": int(d.get("processes", 0))}
        row["cpu"] = row["user"] + row["sys"]
        out[d["file"]] = row
    if not out:
        sys.stderr.write("suite-cpu.py: %s has no avant.* properties (a report of an older `avant test`?)\n" % path)
        sys.exit(2)
    return out


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        sys.stderr.write(__doc__)
        return 2
    path, wall, top, base = None, 0.0, 0, None
    i = 0
    try:
        while i < len(argv):
            a = argv[i]
            if a == "--wall":
                wall = float(argv[i + 1]); i += 2
            elif a == "--top":
                top = int(argv[i + 1]); i += 2
            elif a == "--base":
                base = argv[i + 1]; i += 2
            elif path is None and not a.startswith("-"):
                path = a; i += 1
            else:
                raise ValueError(a)
    except (IndexError, ValueError):
        sys.stderr.write(__doc__)
        return 2
    if path is None:
        sys.stderr.write(__doc__)
        return 2
    now = files_of(path)
    rows = sorted(now.items(), key=lambda kv: (-kv[1]["cpu"], kv[0]))
    if top:
        rows = rows[:top]
    print("%-48s %8s %9s %8s %8s %7s %5s %6s" % ("file", "wall", "cpu", "cpu/wall", "compile", "rss_mb", "procs", "share"))
    for f, r in rows:
        ratio = r["cpu"] / r["wall"] if r["wall"] > 0 else 0.0
        share = "%.2f" % (r["wall"] / wall) if wall > 0 else "-"
        print("%-48s %8.1f %9.1f %8.2f %8.1f %7.0f %5d %6s" % (f, r["wall"], r["cpu"], ratio, r["compile"], r["rss"] / 1024.0, r["procs"], share))
    cpu = sum(r["cpu"] for r in now.values())
    user = sum(r["user"] for r in now.values())
    print("total: %d files, cpu %.1f s (user %.1f, sys %.1f), the files' walls %.1f s" % (len(now), cpu, user, cpu - user, sum(r["wall"] for r in now.values())))
    if wall > 0:
        print("suite wall %.1f s: %.1f CPUs busy on average" % (wall, cpu / wall))
        bound = [(f, r) for f, r in sorted(now.items(), key=lambda kv: -kv[1]["wall"]) if r["wall"] / wall >= 0.5]
        for f, r in bound:
            print("bounds the suite: %s, wall %.1f s (%.0f%% of the suite's), %.2f CPUs busy" % (f, r["wall"], 100 * r["wall"] / wall, r["cpu"] / r["wall"] if r["wall"] else 0))
    if base:
        then = files_of(base)
        print("against %s: cpu %.1f s then, %.1f s now (%+.1f%%)" % (base, sum(r["cpu"] for r in then.values()), cpu,
                                                                   100 * (cpu / max(1e-9, sum(r["cpu"] for r in then.values())) - 1)))
        grown = sorted(((now[f]["cpu"] - then[f]["cpu"], f) for f in now if f in then), reverse=True)
        for d, f in grown[:top or 10]:
            print("grew: %s %.1f -> %.1f s (%+.1f s, %+.0f%%)" % (f, then[f]["cpu"], now[f]["cpu"], d, 100 * d / max(1e-9, then[f]["cpu"])))
        for f in sorted(set(now) - set(then)):
            print("new: %s %.1f s" % (f, now[f]["cpu"]))
        for f in sorted(set(then) - set(now)):
            print("gone: %s %.1f s" % (f, then[f]["cpu"]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
