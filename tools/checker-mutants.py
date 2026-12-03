#!/usr/bin/env python3
"""Mutation testing of the checker's refusals: each refusal site skipped in
turn, and the tests that run it asked whether any of them notices.

    python3 -I tools/checker-mutants.py sites [ROOT]
    python3 -I tools/checker-mutants.py build OUT
    python3 -I tools/checker-mutants.py run OUT MAP [--jobs J] [--until S] [--sites A-B] [--also TEST...]
    python3 -I tools/checker-mutants.py pairs OUT
    python3 -I tools/checker-mutants.py report OUT

A refusal site is one call of the checker's `fail`, `fail_alone` or
`fail_hint` in compiler/checker.av and compiler/checker/*.av (a call in a
comment or a definition is not one). `sites` lists them, numbered from 1 in
file and line order: N, the file, the line, the form, the line's text.

`build OUT` copies this checkout (from the checkout root; results/ and .git
left out) to OUT/work, rewrites every site there into the same call through
a guard (`fail_at(N, ...)`, `fail_alone_at`, `fail_hint_at`, defined beside
`fail` in the copy's checker.av), and builds the copy's C' with its B (`sh
tools/letters.sh c-llvm`): one compiler for every mutant. The guard reads
the internal variable AVANT_CHECKER_SKIP: when it names a site, that call
records nothing and the checker goes on as if the refusal were not written
(the mutant); unset or 0, every site refuses as written. OUT/sites.tsv is
the list the copy was rewritten with. The checkout itself is not changed.

`run OUT MAP` runs the mutants: MAP is a test map (tools/test-map.sh's
directory, of any tree: the sites' lines are carried to the map's tree
through `git diff`, a site on a line the map's tree does not have reads the
hits of its function there). For each site, the test files whose run
executed its line run in OUT/work, fastest first by the map's times, one at
a time, with AVANT_CHECKER_SKIP=N and AVANT_COMPILER the copy's C', each
under a time limit (four times its time in the map, at least 120 s), until
one fails: the mutant is `killed` by that file (a status other than 0, a
time-out included). When none fails it `survived`; when no test file runs
the line it is `unreached`. J mutants run at once (default 2); --until S
bounds the run to S seconds from its start (a step of a campaign: the
results are appended to OUT/results.tsv and a later run takes the sites not
yet in it). Within the bound a test file starts only when its expected
time (the baseline's, else the map's) ends before it, and a file still
running at the bound (the machine's load made it slower) is stopped then;
a site whose files are not all run is not a result yet: the files it
passed are kept in OUT/progress.tsv and the next run goes on from its next
file. A file stopped at the bound is run whole by the next run, first,
whatever its time, so a file longer than the bound still ends; the baseline
keeps the same bound. --sites A-B limits the run to those numbers; --also TEST adds a test
file to every site's list (a new test written for survivors). Before the
first mutant every listed test file runs once with no site skipped, and a
file that fails there is left out of every list (named in OUT/baseline.tsv).

`pairs OUT` tests the defensive refusals: a site that an earlier refusal
always shadows (a backup) survives every single mutant, since the earlier
one still refuses. Each program of tests/refusals/pairs/ (this checkout's)
names its backup and the sites shadowing it by a piece of their line
(`// backup: FILE: FRAGMENT`, `// shadow: FILE: FRAGMENT`, FILE#K for the
K-th of identical lines) and what the backup says (`// backup refuses:
TEXT`). With the shadows skipped (AVANT_CHECKER_SKIP=S1,S2,...) the backup
must refuse the program with that text; with the backup skipped as well
the text must be gone: then the pair kills the backup. OUT/pairs.tsv has
one row per program; the status is 1 when a pair does not both refuse and
kill.

`report OUT` prints the score (killed of reached and of all sites) and one
line per survivor and unreached site; a survivor its pair kills (pairs.tsv)
counts as killed in the score of all sites.

Its cost per run: the build about 2 minutes on one CPU; each mutant the
time of its test files up to the first that fails (a few seconds for a site
that test_errors.av kills, the sum of its files for a survivor).
Status 0, 1 when a step failed, 2 on a usage error.
"""
import os
import re
import shutil
import subprocess
import sys
import threading
import time

FORMS = ("fail_hint", "fail_alone", "fail")


def checker_files(root):
    fs = ["compiler/checker.av"]
    d = os.path.join(root, "compiler/checker")
    fs += sorted("compiler/checker/" + f for f in os.listdir(d) if f.endswith(".av"))
    return fs


# A call of one of the forms: bare in checker.av (a method of the class
# itself, `fail(` or `self.fail(`), through `checker_self.` in the files of
# compiler/checker/.
CALL = re.compile(r"(?<![A-Za-z0-9_])((?:checker_self\.|self\.)?)(fail_hint|fail_alone|fail)\(")


def find_sites(root):
    sites = []
    for f in checker_files(root):
        with open(os.path.join(root, f)) as h:
            lines = h.read().split("\n")
        for i, ln in enumerate(lines):
            s = ln.lstrip()
            if s.startswith("//"):
                continue
            code = ln.split("//")[0] if '"' not in ln else ln
            for m in CALL.finditer(code):
                pre = code[:m.start()]
                if re.search(r"\bfn\s*$", pre) or pre.count('"') % 2 == 1:
                    continue
                sites.append((f, i + 1, m.group(2), m.start(), ln.strip()))
    return sites


GUARD = '''
  // The mutation campaign's guard (tools/checker-mutants.py): every
  // refusal site of this copy calls through one of these with its number;
  // the sites AVANT_CHECKER_SKIP names (one number, or several separated
  // by commas: a pair) record nothing.
  mutant_read: Bool = false
  mutant_sites: Array(Int) = []

  pub fn mutant_skips(site: Int): Bool {
    if !self.mutant_read {
      self.mutant_read = true
      if v = process.env("AVANT_CHECKER_SKIP") {
        for part in v.split(",") {
          n = part.to_i() ?? 0
          if n > 0 {
            self.mutant_sites.push(n)
          }
        }
      }
    }
    self.mutant_sites.has(site)
  }

  pub fn fail_at(site: Int, loc: Location, message: String) {
    if !mutant_skips(site) {
      fail(loc, message)
    }
  }

  pub fn fail_alone_at(site: Int, loc: Location, message: String) {
    if !mutant_skips(site) {
      fail_alone(loc, message)
    }
  }

  pub fn fail_hint_at(site: Int, loc: Location, message: String, hint: String) {
    if !mutant_skips(site) {
      fail_hint(loc, message, hint)
    }
  }
'''


def rewrite(root, sites):
    by_file = {}
    for n, (f, line, form, col, _) in enumerate(sites, 1):
        by_file.setdefault(f, []).append((line, col, form, n))
    for f, ss in by_file.items():
        p = os.path.join(root, f)
        with open(p) as h:
            lines = h.read().split("\n")
        # Right to left within a line, so earlier columns stay put.
        for line, col, form, n in sorted(ss, key=lambda t: (t[0], -t[1])):
            ln = lines[line - 1]
            m = CALL.match(ln, col)
            assert m and m.group(2) == form, (f, line, ln)
            lines[line - 1] = ln[:m.start()] + m.group(1) + form + "_at(" + str(n) + ", " + ln[m.end():]
        with open(p, "w") as h:
            h.write("\n".join(lines))
    p = os.path.join(root, "compiler/checker.av")
    with open(p) as h:
        s = h.read()
    if "import std.process\n" not in s:
        s = "import std.process\n" + s
    anchor = "\n  pub fn pull_resolve {"
    assert anchor in s
    s = s.replace(anchor, GUARD + anchor, 1)
    with open(p, "w") as h:
        h.write(s)


def cmd_sites(root):
    for n, (f, line, form, _, text) in enumerate(find_sites(root), 1):
        print("%d\t%s\t%d\t%s\t%s" % (n, f, line, form, text))
    return 0


def cmd_build(out):
    root = os.getcwd()
    work = os.path.join(out, "work")
    if os.path.exists(work):
        shutil.rmtree(work)
    os.makedirs(out, exist_ok=True)
    ign = shutil.ignore_patterns("results", ".git")
    shutil.copytree(root, work, symlinks=True, ignore=ign)
    sites = find_sites(work)
    for f in checker_files(work):
        os.makedirs(os.path.dirname(os.path.join(out, "orig", f)), exist_ok=True)
        shutil.copy(os.path.join(work, f), os.path.join(out, "orig", f))
    with open(os.path.join(out, "sites.tsv"), "w") as h:
        for n, (f, line, form, _, text) in enumerate(sites, 1):
            h.write("%d\t%s\t%d\t%s\t%s\n" % (n, f, line, form, text))
    with open(os.path.join(out, "tree.txt"), "w") as h:
        h.write(subprocess.run(["git", "rev-parse", "HEAD^{tree}"], capture_output=True, text=True).stdout)
        h.write(subprocess.run(["git", "status", "--short"], capture_output=True, text=True).stdout)
    rewrite(work, sites)
    log = os.path.join(out, "build.log")
    with open(log, "w") as lg:
        r = subprocess.run(["sh", "tools/letters.sh", "c-llvm"], cwd=work, stdin=subprocess.DEVNULL, stdout=lg, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        sys.stderr.write("checker-mutants: the mutant compiler did not build (%s)\n" % log)
        return 1
    print("%d sites; %s" % (len(sites), os.path.join(work, "bin/avant-c-llvm")))
    return 0


def read_sites(out):
    sites = []
    with open(os.path.join(out, "sites.tsv")) as h:
        for ln in h:
            n, f, line, form, text = ln.rstrip("\n").split("\t", 4)
            sites.append((int(n), f, int(line), form, text))
    return sites


def parse_ranges(s):
    out = []
    for part in s.split(","):
        if not part:
            continue
        a, _, b = part.partition("-")
        out.append((int(a), int(b or a)))
    return out


def load_map(mp):
    hits = {}
    d = os.path.join(mp, "hits")
    for t in os.listdir(d):
        if not t.endswith(".tsv"):
            continue
        name = "tests/cases/" + t[:-4] + ".av"
        with open(os.path.join(d, t)) as h:
            for ln in h:
                f, _, r = ln.rstrip("\n").partition("\t")
                if f.startswith("compiler/checker"):
                    hits.setdefault(f, {})[name] = parse_ranges(r)
    times = {}
    rt = os.path.join(mp, "runs.tsv")
    if os.path.exists(rt):
        with open(rt) as h:
            for ln in h:
                p = ln.rstrip("\n").split("\t")
                if len(p) >= 3:
                    try:
                        times[p[0]] = float(p[2])
                    except ValueError:
                        pass
    tree = ""
    with open(os.path.join(mp, "MANIFEST")) as h:
        for ln in h:
            if ln.startswith("tree: "):
                tree = ln[6:].strip()
                break
    return hits, times, tree


def line_carrier(work_root, tree, f, src_text):
    """A function from a line of the work copy's original file (src_text)
    to (map_line, None) or (None, (lo, hi)) for a line the map's tree does
    not have (lo..hi: the enclosing function there)."""
    old = subprocess.run(["git", "show", "%s:%s" % (tree, f)], capture_output=True, text=True).stdout
    import difflib
    a = old.split("\n")
    b = src_text.split("\n")
    sm = difflib.SequenceMatcher(a=a, b=b, autojunk=False)
    m = {}
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            for k in range(i2 - i1):
                m[j1 + k + 1] = i1 + k + 1
    starts = [i + 1 for i, ln in enumerate(a) if re.match(r"^ {0,2}(pub +)?(fn|class|struct)[ (]", ln)]

    def carry(line):
        if line in m:
            return m[line], None
        # The nearest carried line above gives the place in the map's tree.
        k = line
        while k > 0 and k not in m:
            k -= 1
        at = m.get(k, 1)
        lo = max([s for s in starts if s <= at] or [1])
        hi = min([s - 1 for s in starts if s > at] or [len(a)])
        return None, (lo, hi)
    return carry


def tests_for(hits, f, mline, span):
    out = []
    for t, rs in hits.get(f, {}).items():
        for a, b in rs:
            if (mline is not None and a <= mline <= b) or (span is not None and a <= span[1] and b >= span[0]):
                out.append(t)
                break
    return out


STOPPED = -1000


def run_test(work, test, site, limit, logdir, stop_at=None):
    """One test file with site N skipped: its status and time. STOPPED
    when it was still running at stop_at (time.time()), stopped then."""
    env = dict(os.environ)
    env["AVANT_CHECKER_SKIP"] = str(site)
    env["AVANT_COMPILER"] = "./bin/avant-c-llvm"
    env.pop("AVANT_BACKEND", None)
    tmp = os.path.join(logdir, "tmp-%d-%s" % (site, os.path.basename(test)[:-3]))
    os.makedirs(tmp, exist_ok=True)
    env["TMPDIR"] = tmp
    log = os.path.join(logdir, "%d-%s.log" % (site, os.path.basename(test)[:-3]))
    t0 = time.time()
    with open(log, "wb") as lg:
        try:
            pr = subprocess.Popen(["timeout", "-k", "10", str(int(limit)), "./bin/avant-c-llvm", "test", "--jobs", "2", test],
                                  cwd=work, env=env, stdin=subprocess.DEVNULL, stdout=lg, stderr=subprocess.STDOUT)
            rc = None
            while rc is None:
                try:
                    rc = pr.wait(timeout=1.0)
                except subprocess.TimeoutExpired:
                    if stop_at is not None and time.time() >= stop_at:
                        # TERM to timeout, which passes it on: the runner
                        # stops its own jobs.
                        pr.terminate()
                        try:
                            pr.wait(timeout=30)
                        except subprocess.TimeoutExpired:
                            pr.kill()
                            pr.wait()
                        rc = STOPPED
        except OSError:
            rc = 255
    shutil.rmtree(tmp, ignore_errors=True)
    dt = time.time() - t0
    if rc == 0 or rc == STOPPED:
        os.remove(log)
    else:
        # Keep the end of a killing run's log only.
        with open(log, "rb") as h:
            data = h.read()
        with open(log, "wb") as h:
            h.write(data[-4000:])
    return rc, dt


def cmd_run(out, mp, args):
    jobs, until, want_sites, also = 2, None, None, []
    i = 0
    while i < len(args):
        if args[i] == "--jobs":
            jobs = int(args[i + 1]); i += 2
        elif args[i] == "--until":
            until = float(args[i + 1]); i += 2
        elif args[i] == "--sites":
            want_sites = set()
            for part in args[i + 1].split(","):
                part = part.strip()
                if not part:
                    continue
                a, _, b = part.partition("-")
                for k in range(int(a), int(b or a) + 1):
                    want_sites.add(k)
            i += 2
        elif args[i] == "--also":
            also.append(args[i + 1]); i += 2
        else:
            sys.stderr.write("checker-mutants: unknown option %s\n" % args[i]); return 2
    begun = time.time()
    deadline = None if until is None else begun + until
    work = os.path.join(out, "work")
    sites = read_sites(out)
    hits, times, tree = load_map(mp)
    # Each file's text before the rewrite (kept by build): its lines are
    # the sites' lines.
    orig = {}
    for f in set(x[1] for x in sites):
        with open(os.path.join(out, "orig", f)) as h:
            orig[f] = h.read()
    carriers = {f: line_carrier(work, tree, f, orig[f]) for f in orig}
    logdir = os.path.join(out, "logs")
    os.makedirs(logdir, exist_ok=True)
    resf = os.path.join(out, "results.tsv")
    done = set()
    if os.path.exists(resf):
        with open(resf) as h:
            for ln in h:
                done.add(int(ln.split("\t", 1)[0]))
    # A site's files already run by an earlier step (passed: rc 0), and
    # those stopped at an earlier step's bound (rc STOPPED: run whole now).
    progf = os.path.join(out, "progress.tsv")
    passed, whole = {}, set()
    if os.path.exists(progf):
        with open(progf) as h:
            for ln in h:
                n, t, rc, dt = ln.rstrip("\n").split("\t")
                if int(rc) == 0:
                    passed.setdefault(int(n), {})[t] = float(dt)
                else:
                    whole.add((int(n), t))

    def fits(t):
        # A file starts within the bound only when it is expected to end
        # before it.
        return deadline is None or time.time() + times.get(t, 60.0) <= deadline
    # The baseline: every test file any site lists, once, nothing skipped.
    basef = os.path.join(out, "baseline.tsv")
    bad = set()
    plan = []
    for n, f, line, form, text in sites:
        if want_sites is not None and n not in want_sites:
            continue
        ml, span = carriers[f](line)
        ts = tests_for(hits, f, ml, span) + [t for t in also]
        ts = sorted(set(ts), key=lambda t: (times.get(t, 60.0), t))
        plan.append((n, f, line, ts))
    listed = sorted(set(t for p in plan for t in p[3]))
    based = {}
    if os.path.exists(basef):
        with open(basef) as h:
            for ln in h:
                t, rc, dt = ln.rstrip("\n").split("\t")
                based[t] = (int(rc), float(dt))
    todo = [t for t in listed if t not in based]
    if todo:
        lock = threading.Lock()

        def base_one():
            while True:
                with lock:
                    if not todo or not fits(todo[0]):
                        return
                    t = todo.pop(0)
                rc, dt = run_test(work, t, 0, max(240, 4 * times.get(t, 60.0)), logdir, deadline)
                if rc == STOPPED:
                    continue
                with lock:
                    based[t] = (rc, dt)
                    with open(basef, "a") as h:
                        h.write("%s\t%d\t%.1f\n" % (t, rc, dt))
        th = [threading.Thread(target=base_one) for _ in range(jobs)]
        for x in th:
            x.start()
        for x in th:
            x.join()
        if todo or len(based) < len(listed):
            left = sorted(t for t in listed if t not in based)
            print("checker-mutants: the bound came in the baseline; %d test files left for the next run: %s" % (len(left), " ".join(left)))
            return 0
    for t, (rc, dt) in based.items():
        if rc != 0:
            bad.add(t)
        else:
            times[t] = dt
    queue = [p for p in plan if p[0] not in done]
    # A site with a file stopped at the last bound goes first, so that
    # file runs whole at the start of this run.
    queue.sort(key=lambda p: 0 if any((p[0], t) in whole for t in p[3]) else 1)
    lock = threading.Lock()
    held = []

    def note(n, t, rc, dt):
        with lock:
            with open(progf, "a") as h:
                h.write("%d\t%s\t%d\t%.1f\n" % (n, t, rc, dt))

    def one():
        while True:
            with lock:
                if not queue or deadline is not None and time.time() >= deadline:
                    return
                n, f, line, ts = queue.pop(0)
            ts = sorted([t for t in ts if t not in bad], key=lambda t: (times.get(t, 60.0), t))
            ts.sort(key=lambda t: 0 if (n, t) in whole else 1)
            verdict, by, ran = "unreached", "", 0.0
            finished = True
            if ts:
                verdict = "survived"
                for t in ts:
                    if t in passed.get(n, {}):
                        ran += passed[n][t]
                        continue
                    run_whole = (n, t) in whole
                    if not run_whole and not fits(t):
                        finished = False
                        break
                    rc, dt = run_test(work, t, n, max(120, 4 * times.get(t, 60.0)), logdir, None if run_whole else deadline)
                    if rc == STOPPED:
                        note(n, t, rc, dt)
                        finished = False
                        break
                    ran += dt
                    if rc != 0:
                        verdict, by = "killed", "%s (status %d)" % (t, rc)
                        break
                    note(n, t, rc, dt)
            with lock:
                if not finished:
                    held.append(n)
                    continue
                with open(resf, "a") as h:
                    h.write("%d\t%s\t%d\t%s\t%s\t%d\t%.1f\n" % (n, f, line, verdict, by, len(ts), ran))
    th = [threading.Thread(target=one) for _ in range(jobs)]
    for x in th:
        x.start()
    for x in th:
        x.join()
    print("checker-mutants: %d sites in this run's range, %d left (%d of them begun, to go on from their next file), %.0f s" % (len(plan), len(queue) + len(held), len(held), time.time() - begun))
    return 0


PAIRS_DIR = "tests/refusals/pairs"


def read_pair(path):
    """A pair program's head: its plain refusal (`// refused:`), the
    backup site (`// backup: FILE: FRAGMENT`), the sites that shadow it
    (`// shadow: FILE: FRAGMENT`, one or more) and what the backup must
    say once they are skipped (`// backup refuses: TEXT`, one or more)."""
    hd = {"refused": [], "backup": [], "shadow": [], "refuses": []}
    with open(path) as h:
        for ln in h:
            ln = ln.rstrip("\n")
            if not ln.startswith("//"):
                if ln.strip():
                    break
                continue
            for key, tag in (("refuses", "// backup refuses: "), ("backup", "// backup: "), ("shadow", "// shadow: "), ("refused", "// refused: ")):
                if ln.startswith(tag):
                    v = ln[len(tag):]
                    if key in ("backup", "shadow"):
                        f, _, frag = v.partition(": ")
                        v = (f.strip(), frag)
                    hd[key].append(v)
                    break
    return hd


def pair_files(root):
    d = os.path.join(root, PAIRS_DIR)
    if not os.path.isdir(d):
        return []
    out = []
    for nm in sorted(os.listdir(d)):
        p = os.path.join(d, nm)
        if os.path.isdir(p):
            p = os.path.join(p, "main.av")
        elif not nm.endswith(".av"):
            continue
        out.append((nm, p))
    return out


def resolve_site(sites, f, frag):
    """The one site of file f whose line holds frag; an error text when
    none or several do."""
    k = 0
    if "#" in f:
        f, _, kk = f.partition("#")
        k = int(kk)
    got = [n for n, sf, line, form, text in sites if sf == f and frag in text]
    if k > 0:
        if len(got) < k:
            return None, "%d sites of %s hold %r, not %d" % (len(got), f, frag, k)
        return got[k - 1], ""
    if len(got) != 1:
        return None, "%d sites of %s hold %r" % (len(got), f, frag)
    return got[0], ""


def run_check(work, prog, skip, logdir, tag):
    env = dict(os.environ)
    env["AVANT_CHECKER_SKIP"] = ",".join(str(x) for x in skip)
    env.pop("AVANT_BACKEND", None)
    tmp = os.path.join(logdir, "tmp-pair-%s" % tag)
    os.makedirs(tmp, exist_ok=True)
    env["TMPDIR"] = tmp
    try:
        r = subprocess.run(["timeout", "-k", "5", "60", "./bin/avant-c-llvm", "dump", "--check", prog],
                           cwd=work, env=env, stdin=subprocess.DEVNULL, capture_output=True)
        rc, out = r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace")
    except OSError:
        rc, out = 255, ""
    shutil.rmtree(tmp, ignore_errors=True)
    return rc, out


def cmd_pairs(out):
    """Each pair program of the copy: with its shadows skipped the backup
    must refuse it with its text (`refuses`); with the backup skipped as
    well that text must be gone (`kills`). A backup is killed by its pair
    when both hold."""
    work = os.path.join(out, "work")
    sites = read_sites(out)
    logdir = os.path.join(out, "logs")
    os.makedirs(logdir, exist_ok=True)
    rows = []
    bad = 0
    # The pair programs of this checkout (written after the copy was
    # built, as a campaign's new tests are), checked by the copy's C'.
    for nm, prog in pair_files(os.getcwd()):
        hd = read_pair(prog)
        rel = os.path.abspath(prog)
        err = ""
        if len(hd["backup"]) != 1 or not hd["shadow"] or not hd["refuses"]:
            err = "the head needs one backup, a shadow and a backup refuses line"
        b, e = (None, "")
        shadows = []
        if not err:
            b, e = resolve_site(sites, *hd["backup"][0])
            err = e
            for sf, frag in hd["shadow"]:
                n, e = resolve_site(sites, sf, frag)
                if e:
                    err = err or e
                else:
                    shadows.append(n)
        if err:
            rows.append((nm, "", "", "error", "error", err))
            bad += 1
            continue
        rc1, o1 = run_check(work, rel, shadows, logdir, nm + "-1")
        refuses = rc1 == 1 and all(t in o1 for t in hd["refuses"])
        rc2, o2 = run_check(work, rel, shadows + [b], logdir, nm + "-2")
        kills = not (rc2 == 1 and all(t in o2 for t in hd["refuses"]))
        note = ""
        if not refuses:
            note = "with the shadows skipped: status %d, said: %s" % (rc1, (o1.split("\n") or [""])[0][:200])
        elif not kills:
            note = "the backup skipped too, the text stays: %s" % ((o2.split("\n") or [""])[0][:200])
        rows.append((nm, str(b), ",".join(str(x) for x in shadows), "yes" if refuses else "NO", "yes" if kills else "NO", note))
        if not (refuses and kills):
            bad += 1
    with open(os.path.join(out, "pairs.tsv"), "w") as h:
        h.write("program\tbackup\tshadows\trefuses\tkills\tnote\n")
        for r in rows:
            h.write("\t".join(r) + "\n")
    print("checker-mutants: %d pairs, %d kill their backup, %d do not" % (len(rows), len(rows) - bad, bad))
    for r in rows:
        if r[3] != "yes" or r[4] != "yes":
            print("%s\t%s\t%s" % (r[0], r[3] + "/" + r[4], r[5]))
    return 0 if bad == 0 else 1


def pair_kills(out):
    got = {}
    p = os.path.join(out, "pairs.tsv")
    if os.path.exists(p):
        with open(p) as h:
            next(h, None)
            for ln in h:
                r = ln.rstrip("\n").split("\t")
                if len(r) >= 5 and r[3] == "yes" and r[4] == "yes":
                    got.setdefault(int(r[1]), []).append(r[0])
    return got


def cmd_report(out):
    sites = {s[0]: s for s in read_sites(out)}
    res = {}
    with open(os.path.join(out, "results.tsv")) as h:
        for ln in h:
            p = ln.rstrip("\n").split("\t")
            res[int(p[0])] = p
    pk = pair_kills(out)
    k = sum(1 for p in res.values() if p[3] == "killed")
    s = sum(1 for p in res.values() if p[3] == "survived")
    u = sum(1 for p in res.values() if p[3] == "unreached")
    kp = sum(1 for n, p in res.items() if p[3] != "killed" and n in pk)
    print("sites %d, run %d: killed %d, survived %d, unreached %d; of the survivors %d killed by their pair" % (len(sites), len(res), k, s, u, kp))
    if res:
        print("score: %.1f%% of all run (killed / run), %.1f%% of those reached" % (100.0 * k / len(res), 100.0 * k / max(1, k + s)))
        print("score with the pairs: %.1f%% of all sites (killed, or a backup its pair kills, / every site)" % (100.0 * (k + kp) / max(1, len(sites))))
    for n in sorted(res):
        p = res[n]
        if p[3] != "killed":
            how = p[3]
            if n in pk:
                how = "pair-killed (%s)" % ", ".join(pk[n])
            print("%s\t%d\t%s:%s\t%s" % (how, n, p[1], p[2], sites[n][4][:140]))
    return 0

def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    c = argv[1]
    if c == "sites":
        return cmd_sites(argv[2] if len(argv) > 2 else ".")
    if c == "build" and len(argv) == 3:
        return cmd_build(argv[2])
    if c == "run" and len(argv) >= 4:
        return cmd_run(argv[2], argv[3], argv[4:])
    if c == "pairs" and len(argv) == 3:
        return cmd_pairs(argv[2])
    if c == "report" and len(argv) == 3:
        return cmd_report(argv[2])
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
