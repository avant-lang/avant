#!/usr/bin/env python3
"""Mutation testing of the checker's refusals: each refusal site skipped in
turn, and the tests that run it asked whether any of them notices.

    python3 -I tools/checker-mutants.py sites [ROOT]
    python3 -I tools/checker-mutants.py build OUT
    python3 -I tools/checker-mutants.py run OUT MAP [--jobs J] [--until S] [--sites A-B] [--also TEST...]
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
starts no new mutant after S seconds (a step of a campaign: the results
are appended to OUT/results.tsv and a later run takes the sites not yet in
it); --sites A-B limits the run to those numbers; --also TEST adds a test
file to every site's list (a new test written for survivors). Before the
first mutant every listed test file runs once with no site skipped, and a
file that fails there is left out of every list (named in OUT/baseline.tsv).

`report OUT` prints the score (killed of reached and of all sites) and one
line per survivor and unreached site.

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
  // the site AVANT_CHECKER_SKIP names records nothing.
  mutant_site: Int = -2

  pub fn mutant_skips(site: Int): Bool {
    if self.mutant_site == -2 {
      self.mutant_site = 0
      if v = process.env("AVANT_CHECKER_SKIP") {
        self.mutant_site = v.to_i() ?? 0
      }
    }
    site == self.mutant_site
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


def run_test(work, test, site, limit, logdir):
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
            r = subprocess.run(["timeout", "-k", "10", str(int(limit)), "./bin/avant-c-llvm", "test", "--jobs", "2", test],
                               cwd=work, env=env, stdin=subprocess.DEVNULL, stdout=lg, stderr=subprocess.STDOUT)
            rc = r.returncode
        except OSError:
            rc = 255
    shutil.rmtree(tmp, ignore_errors=True)
    dt = time.time() - t0
    if rc == 0:
        os.remove(log)
    else:
        # Keep the end of a killing run's log only.
        with open(log, "rb") as h:
            data = h.read()
        with open(log, "wb") as h:
            h.write(data[-4000:])
    return rc, dt


def cmd_run(out, mp, args):
    jobs, until, rng, also = 2, None, None, []
    i = 0
    while i < len(args):
        if args[i] == "--jobs":
            jobs = int(args[i + 1]); i += 2
        elif args[i] == "--until":
            until = float(args[i + 1]); i += 2
        elif args[i] == "--sites":
            a, _, b = args[i + 1].partition("-"); rng = (int(a), int(b or a)); i += 2
        elif args[i] == "--also":
            also.append(args[i + 1]); i += 2
        else:
            sys.stderr.write("checker-mutants: unknown option %s\n" % args[i]); return 2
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
    # The baseline: every test file any site lists, once, nothing skipped.
    basef = os.path.join(out, "baseline.tsv")
    bad = set()
    plan = []
    for n, f, line, form, text in sites:
        if rng and not (rng[0] <= n <= rng[1]):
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
                    if not todo:
                        return
                    t = todo.pop(0)
                rc, dt = run_test(work, t, 0, max(240, 4 * times.get(t, 60.0)), logdir)
                with lock:
                    based[t] = (rc, dt)
                    with open(basef, "a") as h:
                        h.write("%s\t%d\t%.1f\n" % (t, rc, dt))
        th = [threading.Thread(target=base_one) for _ in range(jobs)]
        for x in th:
            x.start()
        for x in th:
            x.join()
    for t, (rc, dt) in based.items():
        if rc != 0:
            bad.add(t)
        else:
            times[t] = dt
    start = time.time()
    queue = [p for p in plan if p[0] not in done]
    lock = threading.Lock()

    def one():
        while True:
            with lock:
                if not queue or (until is not None and time.time() - start > until):
                    return
                n, f, line, ts = queue.pop(0)
            ts = sorted([t for t in ts if t not in bad], key=lambda t: (times.get(t, 60.0), t))
            verdict, by, ran = "unreached", "", 0.0
            if ts:
                verdict = "survived"
                for t in ts:
                    rc, dt = run_test(work, t, n, max(120, 4 * times.get(t, 60.0)), logdir)
                    ran += dt
                    if rc != 0:
                        verdict, by = "killed", "%s (status %d)" % (t, rc)
                        break
            with lock:
                with open(resf, "a") as h:
                    h.write("%d\t%s\t%d\t%s\t%s\t%d\t%.1f\n" % (n, f, line, verdict, by, len(ts), ran))
    th = [threading.Thread(target=one) for _ in range(jobs)]
    for x in th:
        x.start()
    for x in th:
        x.join()
    print("checker-mutants: %d sites in this run's range, %d left" % (len(plan), len(queue)))
    return 0


def cmd_report(out):
    sites = {s[0]: s for s in read_sites(out)}
    res = {}
    with open(os.path.join(out, "results.tsv")) as h:
        for ln in h:
            p = ln.rstrip("\n").split("\t")
            res[int(p[0])] = p
    k = sum(1 for p in res.values() if p[3] == "killed")
    s = sum(1 for p in res.values() if p[3] == "survived")
    u = sum(1 for p in res.values() if p[3] == "unreached")
    print("sites %d, run %d: killed %d, survived %d, unreached %d" % (len(sites), len(res), k, s, u))
    if res:
        print("score: %.1f%% of all run (killed / run), %.1f%% of those reached" % (100.0 * k / len(res), 100.0 * k / max(1, k + s)))
    for n in sorted(res):
        p = res[n]
        if p[3] != "killed":
            print("%s\t%d\t%s:%s\t%s" % (p[3], n, p[1], p[2], sites[n][4][:140]))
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
    if c == "report" and len(argv) == 3:
        return cmd_report(argv[2])
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
