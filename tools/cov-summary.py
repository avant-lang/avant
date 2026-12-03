#!/usr/bin/env python3
"""cov-summary.py: one summary of the native job's three coverage reports.

    python3 -I tools/cov-summary.py NAME=LCOV...      (from the checkout root)

Each NAME=LCOV is one part (compiler=coverage/compiler.lcov,
lib/std=coverage/lcov.info, runtime=coverage/runtime.lcov in the workflow).
Each part's files are read as Codecov reads the upload: a path is made
relative to the checkout, a path that is not a file of the repository is
taken by a unique suffix match against `git ls-files` (the compiler's
report names lib/std files by their base name), otherwise left out
(`<avant>` and the like: code the compiler generates), and a file under
codecov.yml's `ignore:` globs is left out. Per part it prints the files,
the lines hit of the lines found (DA), the branches taken of the branches
found (BRDA), and Codecov's figure: a line with branches of which some but
not all were taken is a partial, and Codecov's percentage is hits over
hits, partials and misses, so it reads below the plain line figure.
Then each directory with every report merged by file (lib/std's files
appear in the compiler's report too, as B runs them): Codecov's directory
figures.

Prints `coverage: ...` lines and, when GITHUB_STEP_SUMMARY is set, appends
a Markdown table to it. Status 0 always but on a usage error (2): the
summary is information, never a gate.
"""
import fnmatch
import os
import subprocess
import sys


def ignores(root):
    """codecov.yml's `ignore:` globs (read without a YAML library)."""
    globs, inside = [], False
    try:
        with open(os.path.join(root, "codecov.yml"), encoding="utf-8") as f:
            for line in f:
                s = line.rstrip("\n")
                if not s.strip() or s.lstrip().startswith("#"):
                    continue
                if not s.startswith((" ", "-")):
                    inside = s.split(":", 1)[0].strip() == "ignore"
                    continue
                if inside and s.strip().startswith("- "):
                    globs.append(s.strip()[2:].strip().strip("'\""))
    except OSError:
        pass
    return globs


def ignored(path, globs):
    for g in globs:
        if fnmatch.fnmatch(path, g) or (g.endswith("/**") and path.startswith(g[:-2])):
            return True
    return False


def repo_files(root):
    r = subprocess.run(["git", "-C", root, "ls-files"], capture_output=True, text=True)
    return r.stdout.split() if r.returncode == 0 else []


def resolve(sf, root, files, fileset):
    p = sf
    for pre in (root.rstrip("/") + "/", os.path.realpath(root).rstrip("/") + "/", "/home/runner/work/avant/avant/"):
        if p.startswith(pre):
            p = p[len(pre):]
            break
    if p in fileset:
        return p
    if p.startswith("<"):
        return None
    hits = [f for f in files if f == p or f.endswith("/" + p)]
    return hits[0] if len(hits) == 1 else None


def read(path, root, files, fileset, globs):
    """{repo path: (lines {n: hits}, branches {n: [taken...]})}, and what was left out."""
    res, left = {}, {"generated or not in the repository": 0, "ignored by codecov.yml": 0}
    cur = None
    try:
        f = open(path, encoding="utf-8", errors="replace")
    except OSError:
        return None, left
    with f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("SF:"):
                p = resolve(line[3:], root, files, fileset)
                if p is None:
                    left["generated or not in the repository"] += 1
                    cur = None
                elif ignored(p, globs):
                    left["ignored by codecov.yml"] += 1
                    cur = None
                else:
                    cur = res.setdefault(p, ({}, {}))
            elif cur is None:
                continue
            elif line.startswith("DA:"):
                n, h = line[3:].split(",")[:2]
                cur[0][int(n)] = cur[0].get(int(n), 0) + int(float(h))
            elif line.startswith("BRDA:"):
                n, _, _, t = line[5:].split(",")[:4]
                cur[1].setdefault(int(n), []).append(0 if t in ("-", "") else int(float(t)))
    return res, left


def pct(a, b):
    return "%.2f%%" % (100.0 * a / b) if b else "n/a"


def summary(res):
    lf = lh = bf = bh = hits = partials = misses = 0
    for lines, branches in res.values():
        for n, h in lines.items():
            lf += 1
            lh += h > 0
            br = branches.get(n)
            if h == 0:
                misses += 1
            elif br and sum(1 for t in br if t > 0) < len(br):
                partials += 1
            else:
                hits += 1
        for br in branches.values():
            bf += len(br)
            bh += sum(1 for t in br if t > 0)
    return {"files": len(res), "lf": lf, "lh": lh, "bf": bf, "bh": bh, "codecov": pct(hits, hits + partials + misses),
            "partials": partials}


def merge(parts):
    """Every part's files merged by path (Codecov's file and directory views
    add the hits of every upload of a file), grouped by directory: lib/X
    for the library, the first directory otherwise."""
    merged = {}
    for res in parts:
        for k, (lines, branches) in res.items():
            ml, mb = merged.setdefault(k, ({}, {}))
            for n, h in lines.items():
                ml[n] = ml.get(n, 0) + h
            for n, t in branches.items():
                # branch i of a line is branch i in every report; a report
                # with more of them (another instantiation) adds the rest
                old = mb.get(n, [])
                mb[n] = [(old[i] if i < len(old) else 0) + (t[i] if i < len(t) else 0) for i in range(max(len(old), len(t)))]
    groups = {}
    for k, v in merged.items():
        w = k.split("/")
        g = "/".join(w[:2]) if w[0] == "lib" and len(w) > 2 else w[0]
        groups.setdefault(g, {})[k] = v
    return groups


def main(argv):
    if not argv or any("=" not in a for a in argv):
        sys.stderr.write(__doc__)
        return 2
    root = os.getcwd()
    files = repo_files(root)
    fileset = set(files)
    globs = ignores(root)
    rows = []
    for a in argv:
        name, path = a.split("=", 1)
        res, left = read(path, root, files, fileset, globs)
        if res is None:
            print("coverage: %s: no report %s" % (name, path))
            rows.append((name, None, left))
            continue
        s = summary(res)
        rows.append((name, s, left))
        out = ", ".join("%d %s" % (v, k) for k, v in left.items() if v)
        print("coverage: %s: %d files, lines %d of %d (%s), branches %d of %d (%s); Codecov's figure %s (%d partial lines)%s"
              % (name, s["files"], s["lh"], s["lf"], pct(s["lh"], s["lf"]), s["bh"], s["bf"], pct(s["bh"], s["bf"]),
                 s["codecov"], s["partials"], "; left out: " + out if out else ""))
    read_parts = []
    for a in argv:
        res, _ = read(a.split("=", 1)[1], root, files, fileset, globs)
        if res is not None:
            read_parts.append(res)
    for g, res in sorted(merge(read_parts).items()):
        s = summary(res)
        print("coverage: %s/ (every report merged, Codecov's directory figure): %d files, lines %d of %d (%s); Codecov's figure %s"
              % (g, s["files"], s["lh"], s["lf"], pct(s["lh"], s["lf"]), s["codecov"]))
    md = os.environ.get("GITHUB_STEP_SUMMARY")
    if md:
        try:
            with open(md, "a", encoding="utf-8") as f:
                f.write("### Coverage\n\n| Part | Files | Lines | Branches | Codecov's figure |\n| --- | ---: | ---: | ---: | ---: |\n")
                for name, s, _ in rows:
                    if s is None:
                        f.write("| %s | no report | | | |\n" % name)
                    else:
                        f.write("| %s | %d | %s (%d of %d) | %s (%d of %d) | %s |\n" % (
                            name, s["files"], pct(s["lh"], s["lf"]), s["lh"], s["lf"], pct(s["bh"], s["bf"]), s["bh"], s["bf"],
                            s["codecov"]))
                f.write("\nThe paths codecov.yml ignores are left out, as Codecov leaves them out; Codecov's figure counts a line "
                        "with some of its branches untaken as a partial, not a hit.\n")
        except OSError as e:
            print("coverage: cannot write the step summary: %s" % e)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
