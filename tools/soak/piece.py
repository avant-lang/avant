#!/usr/bin/env python3
"""One piece of a soak (tools/soak.sh): about MINUTES minutes of load on
the soaked process, sampled every minute, then a sample at rest.

  piece.py OUT N

OUT/soak.json (written by tools/soak.sh) names the kind, the process, its
NUMA node and the files. The piece gives the process its load (the
client for `http` and `ws`; for `spawn` and `pipeline` it removes the
pause file, so the program's rounds go on; for `selfbuild` it runs the
builds itself), appends a row a minute to OUT/samples.tsv, takes the load
away again and appends a row at rest to OUT/quiet.tsv. Exit status: 0
done; 75 the node is held by a timed slot now (nothing was run: try
later); 3 the soaked process is gone; 4 the soak is complete already.
"""

import hashlib
import json
import os
import subprocess
import sys
import time

SAMPLE_COLS = ["piece", "minute", "time", "rss_kb", "fds", "threads", "cpus", "ops", "fails", "unexpected", "p50_ms", "p99_ms"]
QUIET_COLS = ["piece", "minute", "time", "rss_kb", "fds", "threads", "wsopen", "traps_asked", "traps_seen", "check", "live_kb", "c_kb"]
BUILD_COLS = ["build", "minute", "time", "wall_s", "peak_kb", "status", "sha256", "tmp_left"]


def now_iso():
    return time.strftime("%Y-%m-%dT%H:%M:%S")


def append(path, cols, row):
    new = not os.path.exists(path)
    with open(path, "a") as f:
        if new:
            f.write("\t".join(cols) + "\n")
        f.write("\t".join(str(row.get(c, "")) for c in cols) + "\n")


def rows(path):
    if not os.path.exists(path):
        return []
    with open(path) as f:
        lines = f.read().splitlines()
    head = lines[0].split("\t")
    return [dict(zip(head, ln.split("\t"))) for ln in lines[1:]]


def proc(pid):
    d = {"rss_kb": -1, "threads": -1, "fds": -1, "cpu_s": 0.0, "at": time.monotonic()}
    try:
        with open("/proc/%d/stat" % pid) as f:
            fields = f.read().rsplit(")", 1)[1].split()
        d["cpu_s"] = (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
        with open("/proc/%d/status" % pid) as f:
            for ln in f:
                if ln.startswith("VmRSS:"):
                    d["rss_kb"] = int(ln.split()[1])
                elif ln.startswith("Threads:"):
                    d["threads"] = int(ln.split()[1])
        d["fds"] = len(os.listdir("/proc/%d/fd" % pid))
    except OSError:
        pass
    return d


def alive(pid, name):
    try:
        with open("/proc/%d/cmdline" % pid, "rb") as f:
            return name.encode() in f.read()
    except OSError:
        return False


def state(path):
    for _ in range(5):
        try:
            with open(path) as f:
                return json.load(f)
        except (OSError, ValueError):
            time.sleep(0.2)
    return {"counters": {}, "hists": {}}


def counter(st, name):
    return st.get("counters", {}).get(name, 0)


def quantiles(h0, h1, qs):
    d = {}
    for b, c in h1.items():
        n = c - h0.get(b, 0)
        if n > 0:
            d[int(b)] = n
    total = sum(d.values())
    out = []
    for q in qs:
        if not total:
            out.append("")
            continue
        acc, want = 0, q * total
        for b in sorted(d):
            acc += d[b]
            if acc >= want:
                out.append("%.3f" % (b / 1000.0))
                break
    return out


def main():
    out, piece = sys.argv[1], int(sys.argv[2])
    with open(os.path.join(out, "soak.json")) as f:
        cfg = json.load(f)
    kind = cfg["kind"]
    nodes = os.environ.get("LEDGER_NODES")
    if nodes and str(cfg["node"]) not in nodes.replace(" ", ",").split(","):
        print("piece %d: node %s is held by a timed slot (free: %s); nothing run" % (piece, cfg["node"], nodes))
        return 75
    samples = os.path.join(out, "samples.tsv")
    quiet = os.path.join(out, "quiet.tsv")
    builds = os.path.join(out, "builds.tsv")
    target = cfg["hours"] * 60
    if kind == "selfbuild":
        return selfbuild(cfg, out, piece, builds, target)
    minute0 = len(rows(samples))
    if minute0 >= target - 0.5:
        return 4
    minutes = max(1, int(round(min(cfg["piece_min"], target - minute0))))
    pid = cfg["pid"]
    if not alive(pid, cfg["name"]):
        with open(os.path.join(out, "events.log"), "a") as f:
            f.write("%s piece %d: the soaked process %d is gone\n" % (now_iso(), piece, pid))
        return 3
    errst = cfg["stderr_state"]
    cstate = os.path.join(out, "client", "piece-%03d.json" % piece)
    client = None
    st0 = state(errst)
    if kind in ("http", "ws"):
        os.makedirs(os.path.dirname(cstate), exist_ok=True)
        log = open(os.path.join(out, "client", "piece-%03d.log" % piece), "w")
        client = subprocess.Popen(
            ["nsenter", "-t", str(pid), "-U", "-n", "--preserve-credentials",
             "python3", "-I", cfg["client"], kind, str(cfg["port"]), str(minutes), cstate,
             "--seed", str(cfg["seed"] + piece)] + cfg.get("client_args", []),
            stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    else:
        try:
            os.remove(cfg["pause"])
        except FileNotFoundError:
            pass
    t0 = time.monotonic()
    prev_p, prev_c, prev_e = proc(pid), {"counters": {}, "hists": {}}, st0
    gone = False
    for m in range(minutes):
        while time.monotonic() < t0 + 60 * (m + 1):
            time.sleep(min(5.0, t0 + 60 * (m + 1) - time.monotonic() + 0.01))
            if not alive(pid, cfg["name"]):
                gone = True
                break
        if gone:
            break
        p = proc(pid)
        c = state(cstate) if client else {"counters": {}, "hists": {}}
        e = state(errst)
        if client:
            ops = counter(c, "ok") - counter(prev_c, "ok")
            fails = counter(c, "fail") - counter(prev_c, "fail")
            h0, h1 = prev_c.get("hists", {}).get("small", {}), c.get("hists", {}).get("small", {})
        else:
            ops = counter(e, "ops") - counter(prev_e, "ops")
            fails = counter(e, "err") - counter(prev_e, "err")
            h0, h1 = prev_e.get("hists", {}).get("round", {}), e.get("hists", {}).get("round", {})
        p50, p99 = quantiles(h0, h1, [0.5, 0.99])
        append(samples, SAMPLE_COLS, {
            "piece": piece, "minute": minute0 + m + 1, "time": now_iso(),
            "rss_kb": p["rss_kb"], "fds": p["fds"], "threads": p["threads"],
            "cpus": "%.2f" % ((p["cpu_s"] - prev_p["cpu_s"]) / max(1e-6, p["at"] - prev_p["at"])),
            "ops": ops, "fails": fails,
            "unexpected": counter(e, "unexpected") - counter(prev_e, "unexpected"),
            "p50_ms": p50, "p99_ms": p99})
        prev_p, prev_c, prev_e = p, c, e
    # The load goes away.
    check = []
    live_kb = ""
    c_kb = ""
    if client:
        try:
            client.wait(timeout=180)
        except subprocess.TimeoutExpired:
            client.kill()
            client.wait()
            check.append("client stuck")
        if client.returncode != 0:
            check.append("client status %d" % client.returncode)
    else:
        with open(cfg["pause"], "w") as f:
            f.write("paused by piece %d\n" % piece)
        p0 = counter(st0, "paused")
        deadline = time.monotonic() + 180
        while counter(state(errst), "paused") <= p0 and time.monotonic() < deadline and alive(pid, cfg["name"]):
            time.sleep(0.5)
        if counter(state(errst), "paused") <= p0:
            check.append("no pause within 180 s")
        else:
            # The rest reading: 65 s into the pause (past the task pool's
            # retire window) the program collects fully, returns the free
            # pages and says its live heap and the bytes C holds in use
            # (`soak: rest 0 rests=1 live_b=BYTES c_b=BYTES`).
            r0, l0, c0 = counter(st0, "rests"), counter(st0, "live_b"), counter(st0, "c_b")
            deadline = time.monotonic() + 240
            while counter(state(errst), "rests") <= r0 and time.monotonic() < deadline and alive(pid, cfg["name"]):
                time.sleep(0.5)
            e1 = state(errst)
            if counter(e1, "rests") <= r0:
                check.append("no rest reading within 240 s")
            else:
                live_kb = "%.1f" % ((counter(e1, "live_b") - l0) / 1024.0)
                c_kb = "%.1f" % ((counter(e1, "c_b") - c0) / 1024.0)
    if gone or not alive(pid, cfg["name"]):
        check.append("process gone")
    # At rest: the descriptors settle (closing connections), then one row.
    time.sleep(5)
    last = proc(pid)
    for _ in range(15):
        time.sleep(2)
        cur = proc(pid)
        if cur["fds"] == last["fds"] and cur["threads"] == last["threads"]:
            break
        last = cur
    q = proc(pid)
    e = state(errst)
    totals_path = os.path.join(out, "totals.json")
    totals = state(totals_path) if os.path.exists(totals_path) else {"counters": {}}
    tc = totals.setdefault("counters", {})
    wsopen = ""
    if client:
        c = state(cstate)
        for k, v in c.get("counters", {}).items():
            tc[k] = tc.get(k, 0) + v
        wsopen = c.get("wsopen_quiet", "")
        lq = c.get("live_quiet", -1)
        live_kb = "%.1f" % (lq / 1024.0) if isinstance(lq, int) and lq >= 0 else ""
        cq = c.get("c_quiet", -1)
        c_kb = "%.1f" % (cq / 1024.0) if isinstance(cq, int) and cq >= 0 else ""
        if live_kb == "":
            check.append("no rest reading")
        if not c.get("done"):
            check.append("client did not finish")
        asked = tc.get("expected.trap", 0)
    else:
        asked = counter(e, "traps")
    seen = sum(v for k, v in e.get("counters", {}).items() if k.startswith("expected."))
    if asked != seen:
        check.append("traps asked %d, seen %d" % (asked, seen))
    tc["pieces"] = tc.get("pieces", 0) + 1
    with open(totals_path + ".tmp", "w") as f:
        json.dump(totals, f)
    os.replace(totals_path + ".tmp", totals_path)
    append(quiet, QUIET_COLS, {
        "piece": piece, "minute": len(rows(samples)), "time": now_iso(),
        "rss_kb": q["rss_kb"], "fds": q["fds"], "threads": q["threads"], "wsopen": wsopen,
        "traps_asked": asked, "traps_seen": seen, "check": "; ".join(check) or "ok", "live_kb": live_kb, "c_kb": c_kb})
    print("piece %d: %d minutes of load, at rest rss %d kB, %d fds, %d threads, %s" % (
        piece, minutes, q["rss_kb"], q["fds"], q["threads"], "; ".join(check) or "ok"))
    return 3 if "process gone" in check else 0


def selfbuild(cfg, out, piece, builds, target):
    done = rows(builds)
    minute = sum(float(r["wall_s"]) for r in done) / 60.0
    if len(done) >= cfg["builds"] or minute >= target:
        return 4
    tmp = os.path.join(out, "tmp-self")
    os.makedirs(tmp, exist_ok=True)
    env = dict(os.environ, TMPDIR=tmp)
    for k in ("AVANT_BACKEND", "AVANT_ROOT"):
        env.pop(k, None)
    for k, v in cfg.get("build_env", {}).items():
        env[k] = v
    for k, v in cfg.get("env", {}).items():
        env[k] = v
    t0 = time.monotonic()
    first = cfg.get("reference") or (done[0]["sha256"] if done else None)
    last_wall = float(done[-1]["wall_s"]) if done else 0.0
    n = len(done)
    while n < cfg["builds"] and minute < target:
        if n > len(done) and time.monotonic() - t0 + last_wall > cfg["piece_min"] * 60:
            break
        n += 1
        dest = os.path.join(out, "self-%03d" % n)
        tfile = os.path.join(out, "time.txt")
        with open(os.path.join(out, "selfbuild.log"), "ab") as log:
            r = subprocess.run(
                ["numactl", "--cpunodebind=%d" % cfg["node"], "--membind=%d" % cfg["node"],
                 "/usr/bin/time", "-f", "%e %M", "-o", tfile,
                 cfg["compiler"], "compile", cfg["source"], dest] + cfg.get("build_args", []),
                cwd=cfg["root"], env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
        with open(tfile) as f:
            wall, peak = f.read().split()[-2:]
        sha = ""
        if r.returncode == 0 and os.path.exists(dest):
            with open(dest, "rb") as f:
                sha = hashlib.sha256(f.read()).hexdigest()
        left = len(os.listdir(tmp))
        if first is None:
            first = sha
        if sha == first and os.path.exists(dest) and (n > 1 or cfg.get("reference")):
            os.remove(dest)
        last_wall = float(wall)
        minute += last_wall / 60.0
        append(builds, BUILD_COLS, {"build": n, "minute": "%.2f" % minute, "time": now_iso(),
                                    "wall_s": wall, "peak_kb": peak, "status": r.returncode,
                                    "sha256": sha, "tmp_left": left})
        print("build %d: %s s, peak %s kB, status %d, %s%s" % (
            n, wall, peak, r.returncode, sha[:16], "" if sha == first else " (differs from the reference)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
