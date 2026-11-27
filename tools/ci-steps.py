#!/usr/bin/env python3
"""A CI run's step times per unit of runner speed.

    python3 tools/ci-steps.py RUN.json[=REF_SECONDS] ...

RUN.json is GitHub's jobs listing of one workflow run (`gh api
repos/OWNER/REPO/actions/runs/RUN_ID/jobs > RUN.json`) or one job of it.
REF_SECONDS is the runner's speed reference that the job printed
(`.github/runner-speed.sh`: `runner speed reference: re2c make S s`); without
it the reference is the whole step `Build the bundled re2c` (its download
included, so noisier), and the table says so.

Prints one Markdown table per job name: each step's seconds in every run and
its time in units of that run's reference (seconds / reference), so runs on
runners of different speed compare by the units column. Several runs side by
side: one column pair per run, in the order given.

    python3 tools/ci-steps.py --trend RUN.json ...            (oldest first)
    python3 tools/ci-steps.py --trend --fetch OWNER/REPO [--branch B] [--last N] [--save DIR]

The trend of the steps over several runs (the release pull requests', oldest
first): each run's CPU model and reference are read from its job log
(RUN.log beside RUN.json, `gh run view --log` lines: the job's `runner: MODEL,
N CPUs` and `runner speed reference: re2c make S s`), else the whole re2c step
is the reference and the model is unknown. Step names are compared with their
versions taken out (`Download vX compiler`, `actions/checkout@X`). One table
per job name: each step's units in every run, its CPU model above; then the
flags, the alarms a release record cites: `rising` for a step whose units grew
in each of the last three runs (by more than a tenth each time, its last time
at least 2 s), `doubled` for one whose units are at least twice the previous
run's on the same CPU model (or the previous run's when no earlier run had
that model; its last time at least 5 s). A flag is an alarm to read, never
evidence of a speed change: runners differ in more than their speed (the
server is the measure). --fetch reads the runs itself: the last N (default
8) pull-request runs of the branch (default refactor/language) of each
workflow, their job listings and logs through `gh`, saved in DIR when given
(RUN.json and RUN.log, the form the first usage reads). Status 0, or 2 on a
usage error.
"""
import os
import re
import subprocess
import datetime
import json
import sys

REF_STEP = "Build the bundled re2c"


def seconds(step):
    a, b = step.get("started_at"), step.get("completed_at")
    if not a or not b:
        return None
    f = lambda t: datetime.datetime.fromisoformat(t.replace("Z", "+00:00"))
    return (f(b) - f(a)).total_seconds()


def jobs_of(path):
    with open(path, encoding="utf-8") as fh:
        data = json.load(fh)
    return data.get("jobs", [data]) if isinstance(data, dict) else data


def norm(name):
    """A step's name with its versions taken out, so runs of several releases line up."""
    name = re.sub(r"@\S+", "@X", name)
    return re.sub(r"\bv\d+\.\d+\.\d+\b", "vX", name)


def log_facts(log, job):
    """(cpu model, re2c make seconds) of a job from a `gh run view --log` file, each None when absent."""
    cpu = ref = None
    try:
        with open(log, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                parts = line.rstrip("\n").split("\t")
                if len(parts) < 3 or parts[0] != job:
                    continue
                text = parts[-1].split(" ", 1)[-1] if re.match(r"\d{4}-\d\d-\d\dT", parts[-1]) else parts[-1]
                m = re.match(r"runner: (.*), \d+ CPUs$", text)
                if m and cpu is None:
                    cpu = m.group(1).strip()
                m = re.match(r"runner speed reference: re2c make ([\d.]+) s", text)
                if m and ref is None:
                    ref = float(m.group(1))
    except OSError:
        pass
    return cpu, ref


def fetch(repo, branch, last, save):
    """The last runs of each workflow on the branch's pull requests, saved as RUN.json and RUN.log."""
    out = save or os.path.join(os.environ.get("TMPDIR", "/tmp"), "ci-steps-fetch")
    os.makedirs(out, exist_ok=True)
    q = "repos/%s/actions/runs?branch=%s&event=pull_request&per_page=100" % (repo, branch)
    runs = json.loads(subprocess.run(["gh", "api", q], check=True, capture_output=True, text=True).stdout)["workflow_runs"]
    paths = []
    by_wf = {}
    for r in runs:
        if r.get("conclusion") == "success":
            by_wf.setdefault(r["name"], []).append(r)
    for wf, rs in sorted(by_wf.items()):
        for r in sorted(rs, key=lambda r: r["created_at"])[-last:]:
            stem = os.path.join(out, "%s-%s" % (r["created_at"][:10], r["id"]))
            jobs = subprocess.run(["gh", "api", "repos/%s/actions/runs/%d/jobs" % (repo, r["id"])], check=True, capture_output=True, text=True).stdout
            with open(stem + ".json", "w", encoding="utf-8") as fh:
                fh.write(jobs)
            log = subprocess.run(["gh", "run", "view", str(r["id"]), "--repo", repo, "--log"], capture_output=True, text=True).stdout
            with open(stem + ".log", "w", encoding="utf-8") as fh:
                fh.write(log)
            paths.append((r["created_at"], stem + ".json"))
    return [p for _, p in sorted(paths)]


def trend(paths):
    runs = []
    for path in paths:
        log = os.path.splitext(path)[0] + ".log"
        runs.append((os.path.splitext(os.path.basename(path))[0], log, jobs_of(path)))
    names = []
    for _, _, jobs in runs:
        for j in jobs:
            if j.get("name") not in names:
                names.append(j.get("name"))
    flagged = 0
    for name in names:
        cols, order = [], []
        for label, log, jobs in runs:
            job = next((j for j in jobs if j.get("name") == name), None)
            if job is None:
                continue
            steps = {}
            for st in job.get("steps", []):
                n = norm(st["name"])
                steps[n] = seconds(st)
                if n not in order:
                    order.append(n)
            cpu, ref = log_facts(log, name)
            how = "re2c make"
            if ref is None:
                ref = steps.get(REF_STEP)
                how = "the whole re2c step"
            cols.append((label, cpu or "unknown CPU", ref, how, steps))
        print("### %s (trend)\n" % name)
        for label, cpu, ref, how, _ in cols:
            print("- %s: %s, reference %s s (%s)" % (label, cpu, "%.2f" % ref if ref else "none", how))
        print()
        print("| Step | " + " | ".join(c[0] for c in cols) + " |")
        print("| --- | " + " | ".join("---:" for _ in cols) + " |")
        flags = []
        for step in order:
            us, secs = [], []
            for _, cpu, ref, _, steps in cols:
                v = steps.get(step)
                us.append(None if v is None or not ref else v / ref)
                secs.append(v)
            print("| %s | %s |" % (step, " | ".join("-" if u is None else "%.2f" % u for u in us)))
            pts = [(u, v, c[1]) for u, v, c in zip(us, secs, cols) if u is not None]
            if len(pts) >= 4 and pts[-1][1] >= 2 and all(pts[i + 1][0] > 1.1 * pts[i][0] for i in range(len(pts) - 4, len(pts) - 1)):
                flags.append("rising: %s, its units %s over the last four runs" % (step, " → ".join("%.2f" % p[0] for p in pts[-4:])))
            if len(pts) >= 2 and pts[-1][1] >= 5:
                same = [p for p in pts[:-1] if p[2] == pts[-1][2] and p[2] != "unknown CPU"]
                prev = same[-1] if same else pts[-2]
                if prev[0] > 0 and pts[-1][0] >= 2 * prev[0]:
                    flags.append("doubled: %s, its units %.2f → %.2f (%s)" % (step, prev[0], pts[-1][0], "the same CPU model" if same else "the previous run"))
        print()
        for f in flags:
            print("flag: %s" % f)
        if not flags:
            print("flags: none")
        print()
        flagged += len(flags)
    print("flags: %d in all" % flagged)
    return 0


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__.strip())
        return 0 if argv else 2
    if argv[0] == "--trend":
        rest = argv[1:]
        if rest[:1] == ["--fetch"]:
            if len(rest) < 2:
                print(__doc__.strip())
                return 2
            repo, branch, last, save = rest[1], "refactor/language", 8, None
            i = 2
            while i < len(rest):
                if rest[i] == "--branch" and i + 1 < len(rest):
                    branch = rest[i + 1]
                elif rest[i] == "--last" and i + 1 < len(rest):
                    last = int(rest[i + 1])
                elif rest[i] == "--save" and i + 1 < len(rest):
                    save = rest[i + 1]
                else:
                    print(__doc__.strip())
                    return 2
                i += 2
            return trend(fetch(repo, branch, last, save))
        if not rest:
            print(__doc__.strip())
            return 2
        return trend(rest)
    runs = []
    for arg in argv:
        path, _, ref = arg.partition("=")
        runs.append((path, float(ref) if ref else None, jobs_of(path)))
    names = []
    for _, _, jobs in runs:
        for j in jobs:
            if j.get("name") not in names:
                names.append(j.get("name"))
    for name in names:
        cols, order = [], []
        for path, ref, jobs in runs:
            job = next((j for j in jobs if j.get("name") == name), None)
            steps = {}
            for s in (job or {}).get("steps", []):
                steps[s["name"]] = seconds(s)
                if s["name"] not in order:
                    order.append(s["name"])
            how = "re2c make"
            if ref is None:
                ref = steps.get(REF_STEP)
                how = "the whole re2c step"
            cols.append((path, ref, how, steps))
        print("### %s\n" % name)
        for path, ref, how, _ in cols:
            print("- %s: reference %s s (%s)" % (path, "%.2f" % ref if ref else "none", how))
        print()
        print("| Step | " + " | ".join("s | units" for _ in cols) + " |")
        print("| --- | " + " | ".join("---: | ---:" for _ in cols) + " |")
        for step in order:
            cells = []
            for _, ref, _, steps in cols:
                v = steps.get(step)
                cells.append("-" if v is None else "%.0f" % v)
                cells.append("-" if v is None or not ref else "%.2f" % (v / ref))
            print("| %s | %s |" % (step, " | ".join(cells)))
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
