#!/bin/sh
# The release check: for a release's tree, each reliability instrument's
# last green run, read from the instruments' own output directories, and
# the exit criteria against their bars.
#
#   sh tools/release-check.sh TREE OUT [EVIDENCE]
#
# TREE is the release's commit (or any commit or tree id); OUT a directory
# for the report (created); EVIDENCE a list of the runs (default
# OUT/evidence.txt), one run a line:
#
#   INSTRUMENT  COMMIT  PATH  [NOTE...]
#
# COMMIT is the commit the run was made on and PATH its output (a
# directory or a file; relative paths are read from EVIDENCE's directory);
# `#` starts a comment. A run counts for TREE when COMMIT's code is TREE's:
# the two trees are the same, or they differ only in CHANGELOG.md and in
# avant.toml's `version` and `[test] first` lines (the release's version
# and the suite's start order, which no build or test result reads).
# Where an instrument's output names the commit it ran on, that name must
# be COMMIT. An instrument listed more than once is read from its last
# line (the last run); `plant`, `fuzz` and `soak` add their runs up by kind,
# target and soak, the last of each.
#
# The instruments, each read from what its own tool writes:
#   final           tools/wave-final.sh's OUT: SUMMARY.txt says WAVE FINAL
#                   GREEN, head.txt names the commit; its plain pass's
#                   JUnit gives the fuzz corpus replay, the fault table and
#                   the released defects' files (green, with their times)
#   san-address, san-undefined, san-thread
#                   tools/san-suite.sh's OUT (the whole pass: every step of
#                   its mode, each rc=0, "reports: 0 at 0 sites")
#   rt-cov          tools/rt-cov.sh's OUT: every step green and the floors
#   mutants         tools/checker-mutants.py's report: the score with pairs
#   plant           a tools/plant.sh campaign's OUT (results.tsv), one line
#                   a campaign; NOTE `equivalent=P,Q` names plants whose
#                   survival is written up as equivalent (left out of the
#                   score)
#   heap-matrix, heap-matrix-release
#                   tools/heap-matrix.sh's OUT (summary.txt), bare and
#                   --release
#   checked         tools/la-modes.sh's OUT under AVANT_CHECK_VERDICTS=1
#   checked-suite   the suite's log under AVANT_CHECK_VERDICTS=1 (its last
#                   line "0 failed, N passed")
#   gen             a directory of tools/gen-diff.sh runs (every
#                   summary.txt below it, added up)
#   gen-seed        a tools/gen-diff.sh run of one seed the corpus left
#                   open, NOTE `seed=N`: it closes that seed when it agrees
#   fuzz            a tools/fuzz.sh OUT (summary.tsv), or a directory of the
#                   libFuzzer logs tools/http-seam.sh fuzz runs leave
#                   (TARGET-rN.log); added up by target: its CPU-hours,
#                   crashes and plateau (the last run's time since new
#                   coverage, and each earlier run's while the run after
#                   it found no new edge or feature)
#   fuzz-frontend   a tools/fuzz.sh frontend OUT (summary.txt), one line a
#                   step
#   http-diff       tools/http-seam.sh diff's output
#   chaos           tools/chaos.sh's OUT (summary.txt)
#   soak            a tools/soak.sh OUT (verdict.txt), NOTE `kind=K` for
#                   http, ws, spawn, pipeline or selfbuild
#   ci              tools/ci-local.sh's OUT: every job green, its archive
#                   checks N of N
#   canon           tools/canon-check.sh's output (its last line): the
#                   release's archive against the published tables
#   archive-same    tools/archive-same.sh's output (its last line)
#   v4              tools/v4-pass.sh's OUT
#   ci-trend        tools/ci-steps.py --trend's output: the step trends,
#                   read by a person (listed, not judged)
#   e13             a directory of tools/suite-modes.sh rounds (each
#                   */summary.txt a round)
#   released        a directory of tests/released/run.sh outputs: head.txt
#                   (this tree's compiler) and vX.Y.Z.txt (each release's)
#
# OUT gets instruments.md (one row an instrument: its run, its commit,
# whether the code is TREE's, its verdict and the line it was read from)
# and criteria.md (each exit criterion's number against its bar); both are
# printed. The status is 0 when every instrument is present and green and
# every criterion met, 1 otherwise, 2 on a usage error.
set -eu
[ $# -ge 2 ] || { sed -n '2,/^set -eu/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 2; }
tree=$1
out=$2
mkdir -p "$out"
evidence=${3:-$out/evidence.txt}
[ -f "$evidence" ] || { echo "release-check: no evidence list $evidence" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
git -C "$root" rev-parse -q --verify "$tree^{tree}" > /dev/null || { echo "release-check: $tree is not a commit or tree here" >&2; exit 2; }
exec python3 -I - "$root" "$tree" "$out" "$evidence" <<'PY'
import glob, os, re, subprocess, sys
import xml.etree.ElementTree as ET

root, tree, out, evidence = sys.argv[1:5]
edir = os.path.dirname(os.path.abspath(evidence))

def git(*a):
    return subprocess.run(["git", "-C", root] + list(a), capture_output=True, text=True)

tree_id = git("rev-parse", tree + "^{tree}").stdout.strip()

def code_equal(commit):
    """(True|False|None, why): None when the commit is unknown here."""
    r = git("rev-parse", "-q", "--verify", commit + "^{tree}")
    if r.returncode != 0:
        return None, "unknown commit"
    t = r.stdout.strip()
    if t == tree_id:
        return True, "same tree"
    names = git("diff", "--name-only", t, tree_id).stdout.split()
    other = [n for n in names if n not in ("CHANGELOG.md", "avant.toml")]
    if other:
        shown = ", ".join(other[:3]) + (" ..." if len(other) > 3 else "")
        return False, "%d files differ (%s)" % (len(names), shown)
    if "avant.toml" in names:
        d = git("diff", "-U0", t, tree_id, "--", "avant.toml").stdout
        for line in d.splitlines():
            if line[:1] in "+-" and not line.startswith(("+++", "---")):
                body = line[1:].strip()
                if not (body.startswith("version =") or body.startswith("first =")):
                    return False, "avant.toml differs beyond version and the start order"
    return True, "differs only in " + ", ".join(names)

def read(path, limit=50_000_000):
    try:
        with open(path, errors="replace") as f:
            return f.read(limit)
    except OSError:
        return None

def lines_of(path):
    t = read(path)
    return [] if t is None else t.splitlines()

# --- the evidence list -----------------------------------------------------
runs = []
for n, line in enumerate(lines_of(evidence), 1):
    line = line.split("#", 1)[0].strip()
    if not line:
        continue
    w = line.split()
    if len(w) < 3:
        print("release-check: %s:%d: INSTRUMENT COMMIT PATH expected" % (evidence, n), file=sys.stderr)
        sys.exit(2)
    p = w[2] if os.path.isabs(w[2]) else os.path.join(edir, w[2])
    notes = dict(x.split("=", 1) for x in w[3:] if "=" in x)
    runs.append({"inst": w[0], "commit": w[1], "path": p, "notes": notes, "line": n})

# --- readers: each returns (green, the line it read, facts) -----------------
def named_commit(text, pat):
    m = re.search(pat, text or "")
    return m.group(1) if m else None

def junit_files(path):
    """JUnit testsuite name -> (failures, time) from a final's plain pass."""
    res = {}
    for x in [os.path.join(path, "gate", "junit-c-llvm.xml")]:
        try:
            for ts in ET.parse(x).getroot().iter("testsuite"):
                res[ts.get("name")] = (int(ts.get("failures") or 0) + int(ts.get("errors") or 0), float(ts.get("time") or 0))
        except (OSError, ET.ParseError):
            pass
    return res

def r_final(run):
    p = run["path"]
    s = read(os.path.join(p, "SUMMARY.txt"))
    if s is None:
        return False, "no SUMMARY.txt", {}
    head = (lines_of(os.path.join(p, "head.txt")) or [""])[0]
    facts = {"named": head or None, "junit": junit_files(p)}
    green = "WAVE FINAL GREEN" in s
    return green, "WAVE FINAL GREEN" if green else "the final is not green", facts

SAN_STEPS = {
    "address": ["build", "suite", "goldens", "goldens-verify", "goldens-stress", "la", "self"],
    "undefined": ["build", "suite", "goldens", "goldens-verify", "goldens-stress", "la", "self"],
    "thread": ["build", "suite", "goldens", "goldens-verify", "goldens-stress"],
}

def r_san(run, mode):
    s = read(os.path.join(run["path"], "summary.txt"))
    if s is None:
        return False, "no summary.txt", {}
    facts = {"named": named_commit(s, r"san-suite: \w+ at ([0-9a-f]+)")}
    if not re.search(r"san-suite: %s at" % mode, s):
        return False, "not a %s pass" % mode, facts
    steps = {}
    for line in s.splitlines():
        m = re.match(r"([\w-]+): rc=(\d+)", line)
        if m:
            steps[m.group(1)] = int(m.group(2))
    missing = [x for x in SAN_STEPS[mode] if x not in steps]
    red = [x for x, rc in steps.items() if rc != 0]
    m = re.search(r"reports: (\d+) at (\d+) sites", s)
    if missing:
        return False, "steps missing: " + ", ".join(missing), facts
    if red:
        return False, "steps red: " + ", ".join(red), facts
    if not m or m.group(1) != "0":
        return False, m.group(0) if m else "no report count", facts
    return True, "%d steps green; %s" % (len(steps), m.group(0)), facts

def r_rtcov(run):
    s = read(os.path.join(run["path"], "summary.txt"))
    if s is None:
        return False, "no summary.txt", {}
    facts = {"named": named_commit(s, r"rt-cov: at ([0-9a-f]+)")}
    red = [l.split(":")[0] for l in s.splitlines() if re.match(r"[\w-]+: rc=", l) and not re.match(r"[\w-]+: rc=0\b", l)]
    red += [l.split(":")[0] for l in s.splitlines() if re.search(r"\b[1-9]\d* failed", l)]
    def pct(label, what):
        m = re.search(re.escape(label) + r".*?" + what + r"\s+\d+/\d+\s+([\d.]+)%", s)
        return float(m.group(1)) if m else None
    own_l, own_b = pct("runtime, own files", "lines"), pct("runtime, own files", "branches")
    col_l = pct("collector, production files", "lines")
    files = []
    sec = s.split("own runtime files, by lines:", 1)
    if len(sec) == 2:
        for l in sec[1].splitlines():
            m = re.match(r"\s+(\S+\.c)\s+lines\s+\d+/\d+\s+([\d.]+)%\s+branches\s+\d+/\d+\s+([\d.]+)%", l)
            if m:
                files.append((m.group(1), float(m.group(2)), float(m.group(3))))
    low = [f for f in files if f[1] < 60 or f[2] < 50]
    facts.update(own_lines=own_l, own_branches=own_b, collector_lines=col_l, files=len(files), low=low,
                 least=min(files, key=lambda f: f[1]) if files else None)
    if red:
        return False, "steps red: " + ", ".join(red), facts
    if None in (own_l, own_b, col_l) or not files:
        return False, "the coverage table is not there", facts
    return True, "runtime own %.1f%% / %.1f%%, collector %.1f%%, %d files" % (own_l, own_b, col_l, len(files)), facts

def r_mutants(run):
    p = run["path"]
    s = read(os.path.join(p, "report.txt") if os.path.isdir(p) else p)
    if s is None:
        return False, "no report", {}
    m = re.search(r"score with the pairs: ([\d.]+)% of all sites", s)
    sites = re.search(r"sites (\d+), run (\d+): killed (\d+), survived (\d+)", s)
    facts = {"score": float(m.group(1)) if m else None, "sites": int(sites.group(1)) if sites else None}
    if not m:
        return False, "no score line", facts
    return True, m.group(0), facts

def r_plant(run):
    p = run["path"]
    rows = lines_of(os.path.join(p, "results.tsv") if os.path.isdir(p) else p)
    eq = set(x for x in run["notes"].get("equivalent", "").split(",") if x)
    kinds = {}
    for r in rows:
        w = r.split("\t")
        if len(w) < 4:
            continue
        k = kinds.setdefault(w[1], {"killed": 0, "survived": [], "equivalent": 0})
        if w[0] in eq:
            k["equivalent"] += 1
        elif w[3].startswith("killed-by"):
            k["killed"] += 1
        else:
            k["survived"].append(w[0])
    if not kinds:
        return False, "no results.tsv rows", {}
    shown = ", ".join("%s %d/%d" % (k, v["killed"], v["killed"] + len(v["survived"])) for k, v in sorted(kinds.items()))
    return True, shown, {"kinds": kinds}

def r_matrix(run):
    s = read(os.path.join(run["path"], "summary.txt"))
    if s is None:
        return False, "no summary.txt", {}
    m = re.search(r"(\d+) green, (\d+) red", s)
    if not m:
        return False, "no counts", {}
    return m.group(2) == "0", s.strip().splitlines()[0], {"green": int(m.group(1))}

def r_checked(run):
    s = read(os.path.join(run["path"], "summary.txt"))
    if s is None:
        return False, "no summary.txt", {}
    m = re.search(r"^bad (\d+)", s, re.M)
    n = re.search(r"^runs (\d+)", s, re.M)
    if not m:
        return False, "no bad count", {}
    return m.group(1) == "0", "%s runs, bad %s" % (n.group(1) if n else "?", m.group(1)), {}

def r_suite_log(run):
    ls = [l for l in lines_of(run["path"]) if re.search(r"\d+ failed, \d+ passed", l)]
    if not ls:
        return False, "no suite line", {}
    m = re.search(r"(\d+) failed, (\d+) passed", ls[-1])
    return m.group(1) == "0", m.group(0), {}

def r_gen(run):
    p = run["path"]
    files = sorted(set(glob.glob(os.path.join(p, "summary.txt")) + glob.glob(os.path.join(p, "*", "summary.txt"))
                       + glob.glob(os.path.join(p, "*", "*", "summary.txt"))))
    tot = {"programs": 0, "agree": 0, "refused": 0, "compile-failed": 0, "disagree": 0, "tasks": 0}
    open_seeds = []
    for f in files:
        s = read(f) or ""
        m = re.search(r"^programs (\d+)", s, re.M)
        if not m:
            continue
        tot["programs"] += int(m.group(1))
        for k in ("agree", "refused", "compile-failed", "disagree"):
            mm = re.search(r"^%s (\d+)" % k, s, re.M)
            tot[k] += int(mm.group(1)) if mm else 0
        mm = re.search(r"^(\d+)\ttasks$", s, re.M)
        tot["tasks"] += int(mm.group(1)) if mm else 0
        open_seeds += re.findall(r"NOT AGREE (\d+)", s)
    if not tot["programs"]:
        return False, "no gen-diff summary below it", {}
    tot["open_seeds"] = open_seeds
    line = "%(programs)d programs: %(agree)d agree, %(disagree)d disagree, %(refused)d refused, %(compile-failed)d not compiled; %(tasks)d with tasks" % tot
    return True, line, tot

def r_gen_seed(run):
    s = read(os.path.join(run["path"], "summary.txt")) or ""
    m = re.search(r"^agree (\d+)", s, re.M)
    ok = bool(m) and m.group(1) == "1" and re.search(r"^programs 1\b", s, re.M) is not None
    return ok, "seed %s %s" % (run["notes"].get("seed", "?"), "agrees" if ok else "does not agree"), {}

def libfuzzer_logs(p):
    """Rows like summary.tsv's from a directory of TARGET-rN.log files
    (libFuzzer's own output, one run a file, as tools/http-seam.sh fuzz
    leaves it): the seconds from the last line's runs and rate."""
    recs = []
    def rnum(f):
        m = re.search(r"-r(\d+)\.log$", f)
        return int(m.group(1)) if m else 0
    for f in sorted(glob.glob(os.path.join(p, "*-r*.log")), key=lambda f: (os.path.basename(f).rsplit("-r", 1)[0], rnum(f))):
        s = read(f) or ""
        done = re.findall(r"#(\d+)\s+DONE\s+cov: (\d+) ft: (\d+).*?exec/s: (\d+)", s)
        crashes = len(re.findall(r"==\d+==ERROR|deadly signal|SUMMARY: \w+Sanitizer", s))
        if not done:
            continue
        execs, cov, ft, rate = (int(x) for x in done[-1])
        recs.append({"target": os.path.basename(f).rsplit("-r", 1)[0], "seconds": str(execs / rate if rate else 0),
                     "edges": str(cov), "features": str(ft), "crashes": str(crashes), "plateau_s": "0"})
    return recs

def r_fuzz(run):
    p = run["path"]
    if os.path.isdir(p) and not os.path.exists(os.path.join(p, "summary.tsv")):
        recs = libfuzzer_logs(p)
        return bool(recs), "%d libFuzzer runs" % len(recs) if recs else "no summary.tsv or libFuzzer logs", {"rows": recs}
    rows = lines_of(os.path.join(p, "summary.tsv") if os.path.isdir(p) else p)
    if len(rows) < 2:
        return False, "no summary.tsv rows", {}
    head = rows[0].split("\t")
    recs = [dict(zip(head, r.split("\t"))) for r in rows[1:] if r.strip()]
    return True, "%d runs" % len(recs), {"rows": recs}

def r_frontend(run):
    s = read(os.path.join(run["path"], "summary.txt")) or ""
    m = re.search(r"jobs (\d+) seconds (\d+): (\d+) mutants.*findings (\S+?);", s)
    if not m:
        return False, "no front-end summary", {}
    return m.group(4) == "none", m.group(0), {"cpu_s": int(m.group(1)) * int(m.group(2)), "mutants": int(m.group(3))}

def r_http_diff(run):
    ls = lines_of(run["path"])
    gen = [l for l in ls if l.startswith("generated:")]
    if not gen:
        return False, "no generated line", {}
    n = int(re.search(r"generated: (\d+)", gen[-1]).group(1))
    after = ls[ls.index(gen[-1]) + 1:]
    bad = 0
    for l in after:
        w = l.split("\t")
        if len(w) >= 2 and w[0].isdigit():
            d = w[1].split(" | ")[0]
            both_ok = d.startswith("A:ok L:ok") and d != "A:ok L:ok keep"
            body = ("partial-body" in d and "ok" in d)
            if both_ok or body:
                bad += int(w[0])
    return bad == 0, "%d generated requests, %d read to a different end" % (n, bad), {"requests": n, "end_bad": bad}

def r_chaos(run):
    s = read(os.path.join(run["path"], "summary.txt")) or ""
    m = re.search(r"total: (\d+) runs, (\d+) failures, (\d+) hangs", s)
    if not m:
        return False, "no total line", {}
    return m.group(2) == "0" and m.group(3) == "0", m.group(0), {}

def r_soak(run):
    p = run["path"]
    s = read(os.path.join(p, "verdict.txt") if os.path.isdir(p) else p) or ""
    m = re.search(r"soak (\w+): ([\d.]+) of ([\d.]+) load hours; verdict (\w+)", s)
    if not m:
        return False, "no verdict line", {}
    return m.group(4) == "PASS", m.group(0), {"kind": m.group(1), "hours": float(m.group(2))}

def r_ci(run):
    s = read(os.path.join(run["path"], "summary.txt")) or ""
    named = named_commit(s, r"ci-local: commit ([0-9a-f]+)")
    jobs = re.findall(r"^([\w-]+:[\w-]+): (\w+)", s, re.M)
    jobs = [(j, v) for j, v in jobs if j not in ("ci-local",) and not j.startswith("canon")]
    canon = re.findall(r"^(canon:[\w-]+): (\d+) of (\d+) (\w+)", s, re.M)
    facts = {"named": named, "canon": canon}
    if not jobs:
        return False, "no job lines", facts
    red = [j for j, v in jobs if v != "green"]
    cbad = [c[0] for c in canon if c[1] != c[2]]
    line = "%d jobs green; %s" % (len(jobs) - len(red), "; ".join("%s %s of %s %s" % c for c in canon) or "no archive check")
    return not red and not cbad and bool(canon), line, facts

def last_line(run):
    ls = [l for l in lines_of(run["path"]) if l.strip()]
    return ls[-1] if ls else ""

def r_canon(run):
    l = last_line(run)
    m = re.search(r"(\d+) of (\d+) equal", l)
    return bool(m) and m.group(1) == m.group(2), l or "empty", {}

def r_archive_same(run):
    l = last_line(run)
    return l.startswith("the same files"), l or "empty", {}

def r_v4(run):
    s = read(os.path.join(run["path"], "summary.txt")) or ""
    return "V4 PASS" in s, "V4 PASS" if "V4 PASS" in s else "no V4 PASS line", {}

def r_trend(run):
    s = read(run["path"]) or ""
    return bool(s.strip()), "%d lines to read" % len(s.splitlines()), {}

def r_e13(run):
    p = run["path"]
    rounds = sorted(glob.glob(os.path.join(p, "*", "summary.txt")))
    green, red = 0, []
    for f in rounds:
        steps = [l for l in lines_of(f) if re.match(r"[\w-]+: rc=", l)]
        if steps and all(re.match(r"[\w-]+: rc=0\b", l) for l in steps):
            green += 1
        else:
            red.append(os.path.basename(os.path.dirname(f)))
    return bool(rounds) and not red, "%d rounds, %d green%s" % (len(rounds), green, (", red: " + " ".join(red)) if red else ""), {"rounds": len(rounds), "green": green}

def r_released(run):
    p = run["path"]
    head = lines_of(os.path.join(p, "head.txt"))
    verdicts = dict(l.split(": ", 1) for l in head if ": " in l)
    rel = {}
    for f in sorted(glob.glob(os.path.join(p, "v*.txt"))):
        v = os.path.basename(f)[:-4]
        rel[v] = dict(l.split(": ", 1) for l in lines_of(f) if ": " in l)
    if not verdicts:
        return False, "no head.txt", {}
    notfixed = [n for n, v in verdicts.items() if v != "fixed"]
    never = [n for n in verdicts if not any(r.get(n) == "affected" for r in rel.values())]
    line = "%d programs, %d fixed here; %d releases run" % (len(verdicts), len(verdicts) - len(notfixed), len(rel))
    if never:
        line += "; affecting no release run: " + ", ".join(never)
    return not notfixed and not never and bool(rel), line, {"programs": len(verdicts), "releases": rel}

READERS = {
    "final": r_final, "san-address": lambda r: r_san(r, "address"), "san-undefined": lambda r: r_san(r, "undefined"),
    "san-thread": lambda r: r_san(r, "thread"), "rt-cov": r_rtcov, "mutants": r_mutants, "plant": r_plant,
    "heap-matrix": r_matrix, "heap-matrix-release": r_matrix, "checked": r_checked, "checked-suite": r_suite_log,
    "gen": r_gen, "gen-seed": r_gen_seed, "fuzz": r_fuzz, "fuzz-frontend": r_frontend, "http-diff": r_http_diff,
    "chaos": r_chaos, "soak": r_soak, "ci": r_ci, "canon": r_canon, "archive-same": r_archive_same, "v4": r_v4,
    "ci-trend": r_trend, "e13": r_e13, "released": r_released,
}
# Every instrument the release needs; plant, fuzz, soak and gen-seed are
# checked through the criteria (by kind, target and soak).
REQUIRED = ["final", "san-address", "san-undefined", "san-thread", "rt-cov", "mutants", "plant", "heap-matrix",
            "heap-matrix-release", "checked", "checked-suite", "gen", "fuzz", "fuzz-frontend", "http-diff", "chaos",
            "soak", "ci", "canon", "archive-same", "v4", "ci-trend", "e13", "released"]

for r in runs:
    if r["inst"] not in READERS:
        print("release-check: %s:%d: unknown instrument %s" % (evidence, r["line"], r["inst"]), file=sys.stderr)
        sys.exit(2)
    eq, why = code_equal(r["commit"])
    r["eq"], r["eq_why"] = eq, why
    if not os.path.exists(r["path"]):
        r["green"], r["read"], r["facts"] = False, "missing: " + r["path"], {}
    else:
        r["green"], r["read"], r["facts"] = READERS[r["inst"]](r)
    named = r["facts"].get("named")
    r["named_ok"] = named is None or r["commit"].startswith(named) or named.startswith(r["commit"])
    r["ok"] = bool(r["green"] and r["eq"] and r["named_ok"])

def last(inst):
    rs = [r for r in runs if r["inst"] == inst]
    return rs[-1] if rs else None

def last_by(inst, key):
    res = {}
    for r in runs:
        if r["inst"] == inst:
            res[key(r)] = r
    return res

def label(r):
    """A run's name in the table: its path's last two parts."""
    p = r["path"].rstrip("/")
    return os.path.basename(os.path.dirname(p)) + "/" + os.path.basename(p)

# --- instruments.md --------------------------------------------------------
rows = ["| Instrument | Commit | Code is the tree's | Verdict | Read |", "| --- | --- | --- | --- | --- |"]
all_ok = True
def row(name, r):
    global all_ok
    if r is None:
        rows.append("| %s | — | — | **missing** | no run listed |" % name)
        all_ok = False
        return
    v = "green" if r["ok"] else ("**red**" if r["eq"] else "**not this tree**")
    if r["green"] and r["eq"] and not r["named_ok"]:
        v = "**ran on %s**" % r["facts"].get("named")
    rows.append("| %s | %s | %s | %s | %s |" % (name, r["commit"][:12], {True: "yes", False: "no", None: "unknown"}[r["eq"]] + " (" + r["eq_why"] + ")", v, r["read"].replace("|", "/")))
    if not r["ok"]:
        all_ok = False
for name in REQUIRED:
    if name in ("plant", "fuzz", "soak"):
        key = {"plant": label, "fuzz": label,
               "soak": lambda r: r["notes"].get("kind") or r["facts"].get("kind") or r["path"]}[name]
        group = last_by(name, key)
        if not group:
            row(name, None)
        for k, r in sorted(group.items()):
            row("%s (%s)" % (name, k), r)
    else:
        row(name, last(name))
for r in runs:
    if r["inst"] == "gen-seed":
        row("gen-seed (%s)" % r["notes"].get("seed", "?"), r)

# --- the criteria ----------------------------------------------------------
crit = ["| # | Bar | Number | Met |", "| --- | --- | --- | --- |"]
all_met = True
def criterion(n, bar, number, met):
    global all_met
    crit.append("| %s | %s | %s | %s |" % (n, bar, number, "met" if met else "**not met**"))
    all_met = all_met and met

def okrun(inst):
    r = last(inst)
    return r is not None and r["ok"], r

a, ra = okrun("san-address"); u, ru = okrun("san-undefined")
criterion("E1", "0 unsuppressed ASan/LSan and UBSan reports, every step", "address: %s; undefined: %s" % (ra["read"] if ra else "missing", ru["read"] if ru else "missing"), a and u)
t, rt = okrun("san-thread")
criterion("E2", "0 unannotated ThreadSanitizer reports", rt["read"] if rt else "missing", t)

# E3: fuzzing by target, the front end, the replay, the HTTP differential.
targets = {}
for r in runs:
    if r["inst"] == "fuzz" and r["ok"]:
        for rec in r["facts"]["rows"]:
            targets.setdefault(rec.get("target", "?"), []).append(rec)
e3, parts = True, []
def num(rec, k):
    try:
        return float(rec.get(k, "0"))
    except ValueError:
        return 0.0
for tg, recs in sorted(targets.items()):
    cpu_h = sum(num(x, "seconds") for x in recs) / 3600
    crashes = sum(num(x, "crashes") for x in recs)
    # The plateau: the last run's time since its last new coverage, and
    # every earlier run's while the run after it found no new edge or
    # feature.
    plateau = num(recs[-1], "plateau_s")
    j = len(recs) - 1
    while j > 0 and num(recs[j], "edges") <= num(recs[j - 1], "edges") and num(recs[j], "features") <= num(recs[j - 1], "features"):
        plateau += num(recs[j - 1], "plateau_s")
        j -= 1
    http = tg in ("request", "stream", "ws", "response")
    need = 4.0 if http else 2.0
    ok = cpu_h >= need and crashes == 0 and (http or plateau >= 1800)
    e3 = e3 and ok
    parts.append("%s %.2f h%s%s" % (tg, cpu_h, "" if http else ", plateau %d s" % plateau, ", %d crashes" % crashes if crashes else ""))
if not targets:
    e3 = False
    parts.append("no fuzz campaign")
fe = [r for r in runs if r["inst"] == "fuzz-frontend" and r["ok"]]
fe_h = sum(r["facts"]["cpu_s"] for r in fe) / 3600
fe_m = sum(r["facts"]["mutants"] for r in fe)
e3 = e3 and fe_h >= 10
parts.append("front end %.1f CPU-hours, %d mutants" % (fe_h, fe_m))
fin = last("final")
junit = fin["facts"].get("junit", {}) if fin and fin["ok"] else {}
rep = junit.get("tests/cases/test_fuzz_corpus.av")
e3 = e3 and rep is not None and rep[0] == 0 and rep[1] <= 30
parts.append("replay %s" % ("%.1f s" % rep[1] if rep else "not in the final"))
hd = last("http-diff")
e3 = e3 and hd is not None and hd["ok"] and hd["facts"].get("requests", 0) >= 1_000_000
parts.append(hd["read"] if hd else "no HTTP differential")
criterion("E3", "each std target ≥ 2 CPU-hours with a 30-minute plateau; HTTP ≥ 4; front end ≥ 10 CPU-hours; replay ≤ 30 s; 0 end-of-request disagreements on 1 M", "; ".join(parts), e3)

g = last("gen")
closed = set(r["notes"].get("seed") for r in runs if r["inst"] == "gen-seed" and r["ok"])
if g and g["green"] and g["eq"]:
    f = g["facts"]
    open_n = f["disagree"] + f["refused"] + f["compile-failed"] - len([s for s in f["open_seeds"] if s in closed])
    e4 = f["programs"] >= 50000 and open_n <= 0 and f["tasks"] >= 10000
    criterion("E4", "50,000 programs, 0 open disagreements and refusals, ≥ 10,000 with tasks", g["read"] + "; open %d (closed by a later run: %s)" % (max(open_n, 0), ", ".join(sorted(closed)) or "none"), e4)
else:
    criterion("E4", "50,000 programs, 0 open disagreements and refusals, ≥ 10,000 with tasks", g["read"] if g else "missing", False)

m1, r1 = okrun("heap-matrix"); m2, r2 = okrun("heap-matrix-release")
criterion("E5", "every cell green in every mode, bare and --release", "bare: %s; --release: %s" % (r1["read"] if r1 else "missing", r2["read"] if r2 else "missing"), m1 and m2)

kinds = {}
for k, r in last_by("plant", label).items():
    if r["ok"]:
        for kind, v in r["facts"]["kinds"].items():
            kinds[kind] = v
# Every kind tools/plant.sh plants; a kind without a run on this tree's
# code is not met.
PLANT_KINDS = ["atomic", "barrier", "card", "emitter", "moved", "overwrite", "root", "scope"]
e6 = bool(kinds)
ps = ["%s: no run on this code" % k for k in PLANT_KINDS if k not in kinds]
e6 = e6 and not ps
for kind, v in sorted(kinds.items()):
    n = v["killed"] + len(v["survived"])
    score = 100.0 * v["killed"] / n if n else 100.0
    e6 = e6 and score >= 95
    ps.append("%s %d/%d (%.1f%%)" % (kind, v["killed"], n, score))
criterion("E6", "≥ 95% of every kind of planted defect killed, equivalents out", "; ".join(ps) or "missing", e6)

mu, rm = okrun("mutants")
sc = rm["facts"].get("score") if rm else None
criterion("E7", "≥ 90% of the checker's refusal sites killed", rm["read"] if rm else "missing", mu and sc is not None and sc >= 90)
c1, rc1 = okrun("checked"); c2, rc2 = okrun("checked-suite")
criterion("E8", "the suite and la-modes green in the checked mode", "suite: %s; la-modes: %s" % (rc2["read"] if rc2 else "missing", rc1["read"] if rc1 else "missing"), c1 and c2)
cv, rc = okrun("rt-cov")
if rc and cv:
    f = rc["facts"]
    e9 = f["own_lines"] >= 85 and f["own_branches"] >= 74 and f["collector_lines"] >= 91 and not f["low"]
    least = f["least"]
    criterion("E9", "runtime own files ≥ 85% lines, ≥ 74% branches; collector ≥ 91% lines; every own file ≥ 60% / 50%", rc["read"] + "; least %s %.1f%% / %.1f%%" % least if least else rc["read"], e9)
else:
    criterion("E9", "runtime own files ≥ 85% lines, ≥ 74% branches; collector ≥ 91% lines; every own file ≥ 60% / 50%", rc["read"] if rc else "missing", False)
ft = junit.get("tests/cases/test_os_faults.av")
ch, rch = okrun("chaos")
criterion("E10", "the fault table green (every row an error value or a documented trap); the chaos build without failure or hang", "fault table %s; chaos %s" % ("green" if ft and ft[0] == 0 else "not green in the final", rch["read"] if rch else "missing"), bool(ft and ft[0] == 0) and ch)
soaks = last_by("soak", lambda r: r["notes"].get("kind") or r["facts"].get("kind") or r["path"])
e11, ss = True, []
for kind in ("http", "ws", "spawn", "pipeline", "selfbuild"):
    r = soaks.get(kind)
    ok = r is not None and r["ok"] and (kind == "selfbuild" or r["facts"].get("hours", 0) >= 8)
    e11 = e11 and ok
    ss.append("%s %s" % (kind, r["read"].split("; ")[-1] + " (%.2f h)" % r["facts"].get("hours", 0) if r and r["facts"] else "missing"))
criterion("E11", "each soak (HTTP, WebSocket, spawn, channel pipeline 8 hours; the compiler's self-build) PASS", "; ".join(ss), e11)
e12, cs = True, []
for inst in ("ci", "canon", "archive-same", "v4", "ci-trend"):
    ok, r = okrun(inst)
    e12 = e12 and ok
    cs.append("%s: %s" % (inst, r["read"] if r else "missing"))
criterion("E12", "the canonical check 64 of 64; the rehearsal's archive equal to the pull request's but the commit line; v4 green; the step trends read", "; ".join(cs), e12)
e, re13 = okrun("e13")
rounds = re13["facts"].get("rounds", 0) if re13 else 0
criterion("E13", "10 whole-suite rounds of every mode, no red a rerun clears", re13["read"] if re13 else "missing", e and rounds >= 10)
rl, rr = okrun("released")
criterion("released", "every released defect's program fixed on this tree and run on the releases", rr["read"] if rr else "missing", rl)

head = "release check of %s (tree %s), %d runs listed in %s" % (tree, tree_id[:12], len(runs), evidence)
with open(os.path.join(out, "instruments.md"), "w") as f:
    f.write("\n".join([head, ""] + rows) + "\n")
with open(os.path.join(out, "criteria.md"), "w") as f:
    f.write("\n".join(crit) + "\n")
print(head)
print()
print("\n".join(rows))
print()
print("\n".join(crit))
print()
verdict = all_ok and all_met
print("release check: %s" % ("GREEN" if verdict else "RED (an instrument missing or red, or a criterion not met)"))
sys.exit(0 if verdict else 1)
PY
