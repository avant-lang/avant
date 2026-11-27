"""The front-end fuzzer: the suite's own programs, mutated by edits that
know Avant's tokens, each given to the compiler's front end.

    python3 -I tests/fuzz/frontend/mutate.py SECONDS OUT   (tools/fuzz.sh frontend)

The corpus is every .av file of examples/, tests/cases/, tests/fixtures/
and lib/std/ of at most FRONTEND_MAX_BYTES (default 20000) that imports
no module of its own directory (a mutant is compiled alone). Each mutant
is one to four edits of one file: a token deleted, repeated, swapped with
another, replaced or preceded by a token of another file, a line deleted
or repeated, a line of another file spliced in, or a token wrapped in
deep nesting (parentheses, brackets, braces, calls, string
interpolations, up to FRONTEND_MAX_NEST levels: the depth bounds of the
lexer, the parser and the checker). It is written to OUT/work/ and run
through `avant dump` (the lexer, the parser, the checker, the lowering
and the MIR verifier) and one mutant in four also through `avant format
--check`, each with a limit of FRONTEND_TIMEOUT seconds (default 10).

A finding is: a signal or an exit status other than 0 and 1, a run past
the limit, an "internal error", a MIR verifier's error, a trap of the
compiler itself ("avant runtime:"), a sanitizer's report, or an exit
status 1 with no message. Each kind of finding (its message with
the numbers taken out) is kept once, in OUT/findings/KIND-N.av with the
compiler's output in KIND-N.txt; OUT/summary.txt counts the mutants, the
mutants a second and the findings by kind, and OUT/log.txt has a line per
new finding. The run is deterministic for one FRONTEND_SEED (default 1)
and FRONTEND_JOBS (default 2, the parallel runs).

Environment: FRONTEND_COMPILER (default bin/avant-c-llvm), FRONTEND_SEED,
FRONTEND_JOBS, FRONTEND_TIMEOUT, FRONTEND_MAX_BYTES, FRONTEND_MAX_NEST
(default 3000).
"""
import concurrent.futures
import hashlib
import os
import random
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
TOKEN = re.compile(
    rb'"(?:\\.|\$\{[^}]*\}|[^"\\\n])*"'
    rb"|'(?:\\.|[^'\\\n])'"
    rb"|//[^\n]*"
    rb"|0x[0-9a-fA-F_]+|[0-9][0-9_]*(?:\.[0-9_]+)?(?:e[+-]?[0-9]+)?"
    rb"|[A-Za-z_][A-Za-z0-9_]*[?!]?"
    rb"|\.\.=?|::|->|=>|==|!=|<=|>=|&&|\|\||<<|>>|\?\?|[-+*/%&|^]=|\S"
    rb"|\s+"
)
NESTS = [
    (b"(", b")"),
    (b"[", b"]"),
    (b"{ ", b" }"),
    (b"f(", b")"),
    (b'"${', b'}"'),
    (b"-", b""),
    (b"!", b""),
    (b"if true { ", b" } else { 0 }"),
]


def env_int(name, default):
    try:
        return int(os.environ.get(name, default))
    except ValueError:
        return default


def corpus(max_bytes):
    files = []
    for top in ("examples", "tests/cases", "tests/fixtures", "lib/std"):
        for d, _, names in os.walk(os.path.join(ROOT, top)):
            for n in sorted(names):
                if not n.endswith(".av"):
                    continue
                p = os.path.join(d, n)
                data = open(p, "rb").read()
                if len(data) > max_bytes:
                    continue
                own = False
                for m in re.finditer(rb"^import ([A-Za-z_][A-Za-z0-9_.]*)", data, re.M):
                    mod = m.group(1).decode()
                    if not mod.startswith("std."):
                        own = True
                if not own:
                    files.append((os.path.relpath(p, ROOT), data))
    files.sort()
    return files


def tokens(data):
    return TOKEN.findall(data)


def significant(toks):
    return [i for i, t in enumerate(toks) if not t.isspace()]


def mutate(rng, files, pool, max_nest):
    name, data = files[rng.randrange(len(files))]
    toks = tokens(data)
    if not toks:
        return name, data
    for _ in range(rng.randint(1, 4)):
        sig = significant(toks)
        if not sig:
            break
        i = sig[rng.randrange(len(sig))]
        op = rng.randrange(10)
        if op == 0:
            del toks[i]
        elif op == 1:
            toks.insert(i, toks[i])
        elif op == 2:
            j = sig[rng.randrange(len(sig))]
            toks[i], toks[j] = toks[j], toks[i]
        elif op == 3:
            toks[i] = pool[rng.randrange(len(pool))]
        elif op == 4:
            toks.insert(i, pool[rng.randrange(len(pool))] + b" ")
        elif op in (5, 6):
            text = b"".join(toks)
            lines = text.split(b"\n")
            k = rng.randrange(len(lines))
            if op == 5:
                del lines[k]
            else:
                lines.insert(k, lines[k])
            toks = tokens(b"\n".join(lines))
        elif op == 7:
            _, other = files[rng.randrange(len(files))]
            olines = other.split(b"\n")
            text = b"".join(toks)
            lines = text.split(b"\n")
            k = rng.randrange(len(lines))
            lines.insert(k, olines[rng.randrange(len(olines))])
            toks = tokens(b"\n".join(lines))
        else:
            # Nesting goes around a value (a number or a name) where it
            # can: the depth reaches the parser and the checker, not only
            # a syntax error.
            vals = [j for j in sig if re.match(rb"[0-9A-Za-z_]", toks[j])]
            if vals:
                i = vals[rng.randrange(len(vals))]
            o, c = NESTS[rng.randrange(len(NESTS))]
            depth = rng.choice([8, 64, 300, 990, 1000, max_nest])
            toks[i] = o * depth + toks[i] + c * depth
    return name, b"".join(toks)


FINDING_TEXTS = [
    ("internal", re.compile(r"internal error")),
    ("verifier", re.compile(r"MIR verifier|broke the MIR verifier|\bV[0-9]+\b.*verif")),
    ("trap", re.compile(r"^avant runtime:", re.M)),
    ("sanitizer", re.compile(r"ERROR: AddressSanitizer|runtime error:|WARNING: ThreadSanitizer")),
]


EXCERPT = re.compile(r"^\s*[0-9]* *\|.*$", re.M)


def classify(rc, out, timed_out, verb):
    # The program's own lines quoted under a diagnostic (`12 | ...`,
    # `   | ^`) are its text, not the compiler's.
    out = EXCERPT.sub("", out)
    if timed_out:
        return "hang", "past the limit"
    for kind, pat in FINDING_TEXTS:
        m = pat.search(out)
        if m:
            line = out[max(0, out.rfind("\n", 0, m.start()) + 1):]
            return kind, line.split("\n")[0][:200]
    if rc < 0:
        return "signal", "signal %d" % -rc
    if rc not in (0, 1):
        return "status", "exit status %d" % rc
    if rc == 1 and not out.strip():
        return "silent", "exit status 1 with no message"
    return None, None


def signature(kind, msg):
    return kind + ":" + re.sub(r"[0-9]+", "N", re.sub(r"--> [^ ]*", "", msg))


def run_one(compiler, path, args, tmp, limit):
    env = dict(os.environ)
    env["TMPDIR"] = tmp
    try:
        p = subprocess.run([compiler] + args + [path], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, env=env, timeout=limit)
        return p.returncode, p.stdout[:20000].decode("utf-8", "replace"), False
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"")[:20000].decode("utf-8", "replace")
        return -9, out, True


def main():
    if len(sys.argv) != 3:
        sys.stderr.write(__doc__)
        return 2
    secs = int(sys.argv[1])
    out = os.path.abspath(sys.argv[2])
    compiler = os.environ.get("FRONTEND_COMPILER", os.path.join(ROOT, "bin", "avant-c-llvm"))
    seed = env_int("FRONTEND_SEED", 1)
    jobs = max(1, env_int("FRONTEND_JOBS", 2))
    limit = env_int("FRONTEND_TIMEOUT", 10)
    max_nest = env_int("FRONTEND_MAX_NEST", 3000)
    files = corpus(env_int("FRONTEND_MAX_BYTES", 20000))
    if not files:
        sys.stderr.write("mutate.py: no corpus\n")
        return 2
    pool = sorted({t for _, d in files for t in tokens(d) if not t.isspace() and len(t) < 40})
    for d in ("work", "findings", "tmp"):
        os.makedirs(os.path.join(out, d), exist_ok=True)
    rng = random.Random(seed)
    seen = {}
    counts = {}
    mutants = 0
    runs = 0
    log = open(os.path.join(out, "log.txt"), "a")
    t0 = time.monotonic()

    def task(k, name, text, fmt):
        path = os.path.join(out, "work", "m%d.av" % (k % (jobs * 4)))
        with open(path, "wb") as f:
            f.write(text)
        tmp = os.path.join(out, "tmp", "t%d" % (k % (jobs * 4)))
        os.makedirs(tmp, exist_ok=True)
        res = [("dump", run_one(compiler, path, ["dump"], tmp, limit))]
        if fmt:
            res.append(("format", run_one(compiler, path, ["format", "--check"], tmp, limit)))
        return k, name, text, res

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        pending = set()
        k = 0
        while True:
            while len(pending) < jobs * 2 and time.monotonic() - t0 < secs:
                name, text = mutate(rng, files, pool, max_nest)
                pending.add(ex.submit(task, k, name, text, rng.randrange(4) == 0))
                k += 1
            if not pending:
                break
            done, pending = concurrent.futures.wait(pending, return_when=concurrent.futures.FIRST_COMPLETED)
            for fut in done:
                kk, name, text, res = fut.result()
                mutants += 1
                for verb, (rc, text_out, timed_out) in res:
                    runs += 1
                    kind, msg = classify(rc, text_out, timed_out, verb)
                    if not kind:
                        continue
                    counts[kind] = counts.get(kind, 0) + 1
                    sig = signature(kind + "-" + verb, msg)
                    if sig in seen:
                        continue
                    n = len(seen) + 1
                    seen[sig] = n
                    base = os.path.join(out, "findings", "%s-%s-%d" % (kind, verb, n))
                    with open(base + ".av", "wb") as f:
                        f.write(text)
                    with open(base + ".txt", "w") as f:
                        f.write("from %s; avant %s; status %d%s\n%s" % (name, verb, rc, " (past the limit)" if timed_out else "", text_out[:8000]))
                    log.write("%.0f s %s %s (from %s): %s\n" % (time.monotonic() - t0, kind, verb, name, msg))
                    log.flush()
    wall = time.monotonic() - t0
    with open(os.path.join(out, "summary.txt"), "a") as f:
        f.write("seed %d jobs %d seconds %d: %d mutants, %d runs, %.1f mutants/s, corpus %d files; findings %s; unique %d\n" % (
            seed, jobs, secs, mutants, runs, mutants / wall if wall else 0, len(files),
            " ".join("%s=%d" % kv for kv in sorted(counts.items())) or "none", len(seen)))
    print(open(os.path.join(out, "summary.txt")).read().strip().split("\n")[-1])
    return 1 if seen else 0


if __name__ == "__main__":
    sys.exit(main())
