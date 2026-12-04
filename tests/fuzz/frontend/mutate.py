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

In process (the default): the mutants are not given to a compiler process
each but to tests/fuzz/frontend/harness.av, the same front-end code
compiled once (--release, by FRONTEND_COMPILER) into one program that
reads a list of mutants and runs `dump`'s and `format --check`'s steps on
each in turn, printing each one's diagnostics between two marker lines
(its head says how); each job gives it batches of FRONTEND_BATCH mutants
(default 200). Its output is classified as a compiler process's is. A
mutant that stops the harness (a signal, a trap, a stack overflow: its
begin marker has no end) or holds it past the limit (no marker for
FRONTEND_TIMEOUT seconds) is run again alone through FRONTEND_COMPILER as
before, and that run is what is classified; the harness starts again after
it. The harness's limit is FRONTEND_HARNESS_TIMEOUT (default a quarter of
FRONTEND_TIMEOUT): the harness is the --release build, faster than the
--debug compiler, so a mutant that would pass the compiler's limit passes
the harness's first and is then timed by the compiler itself. A mutant that stops the harness but not the compiler is a finding of
its own kind, `harness` (a difference between the two builds, or state
one mutant left for the next). The harness is built once into
FRONTEND_HARNESS_DIR (default OUT/harness), keyed by the sha256 of the
compiler binary, harness.av and every compiler/ source, and reused while
they are the same; the build takes about a minute. FRONTEND_INPROCESS=0
runs a compiler process per mutant instead. A successful `dump`'s MIR
text is made and dropped in process, not printed (the per-process run
prints it).

Environment: FRONTEND_COMPILER (default bin/avant-c-llvm), FRONTEND_SEED,
FRONTEND_JOBS, FRONTEND_TIMEOUT, FRONTEND_MAX_BYTES, FRONTEND_MAX_NEST
(default 3000), FRONTEND_INPROCESS (default 1), FRONTEND_BATCH,
FRONTEND_HARNESS_DIR, FRONTEND_HARNESS_TIMEOUT.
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
    rb'"""(?:\\.|"(?!"")|[^"\\])*"""'
    rb'|"(?:\\.|\$\{[^}]*\}|[^"\\\n])*"'
    rb"|'(?:\\.|[^'\\\n])'"
    rb"|//[^\n]*"
    rb"|0x[0-9a-fA-F_]+|[0-9][0-9_]*(?:\.[0-9_]+)?(?:e[+-]?[0-9]+)?"
    rb"|[A-Za-z_][A-Za-z0-9_]*[?!]?"
    rb"|\.\.=?|::|->|=>|==|!=|<=|>=|&&|\|\||<<|>>|\?\?|\?\.|&[+\-*]|[-+*/%&|^]=|\S"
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


def harness_key(compiler):
    h = hashlib.sha256()
    h.update(open(compiler, "rb").read())
    h.update(open(os.path.join(ROOT, "tests", "fuzz", "frontend", "harness.av"), "rb").read())
    for d, dirs, names in os.walk(os.path.join(ROOT, "compiler")):
        dirs.sort()
        for n in sorted(names):
            if n.endswith(".av"):
                p = os.path.join(d, n)
                h.update(os.path.relpath(p, ROOT).encode() + b"\0")
                h.update(open(p, "rb").read())
    return h.hexdigest()


def build_harness(compiler, hdir, tmp):
    """The harness binary for this compiler and these sources, built once."""
    key = harness_key(compiler)
    exe = os.path.join(hdir, key[:16], "harness")
    if os.path.exists(exe):
        return exe
    src = os.path.join(hdir, key[:16], "src")
    os.makedirs(src, exist_ok=True)
    cdir = os.path.join(ROOT, "compiler")
    for n in sorted(os.listdir(cdir)):
        link = os.path.join(src, n)
        if not os.path.lexists(link):
            os.symlink(os.path.join(cdir, n), link)
    main_src = open(os.path.join(cdir, "main.av"), "rb").read()
    imports = b"".join(l + b"\n" for l in main_src.split(b"\n") if l.startswith(b"import "))
    body = open(os.path.join(ROOT, "tests", "fuzz", "frontend", "harness.av"), "rb").read()
    root = os.path.join(src, "fuzz_harness.av")
    with open(root, "wb") as f:
        f.write(imports + b"\n" + body)
    env = dict(os.environ)
    env["TMPDIR"] = tmp
    log = os.path.join(hdir, key[:16], "build.log")
    with open(log, "wb") as f:
        rc = subprocess.run([compiler, "compile", root, exe + ".new", "--release"], stdin=subprocess.DEVNULL,
                            stdout=f, stderr=subprocess.STDOUT, env=env).returncode
    if rc != 0:
        sys.stderr.write("mutate.py: the harness does not build: %s\n" % log)
        sys.exit(2)
    os.replace(exe + ".new", exe)
    return exe


class Harness:
    """One job's harness process over batches of mutants."""

    def __init__(self, exe, compiler, out, job, limit, hlimit):
        self.exe = exe
        self.compiler = compiler
        self.limit = limit
        self.hlimit = hlimit
        self.dir = os.path.join(out, "work", "j%d" % job)
        self.tmp = os.path.join(out, "tmp", "j%d" % job)
        os.makedirs(self.dir, exist_ok=True)
        os.makedirs(self.tmp, exist_ok=True)
        self.restarts = 0

    def run(self, batch):
        """batch: [(k, name, text, fmt)]; returns [(k, name, text, res)] as task() does."""
        paths = []
        for i, (k, name, text, fmt) in enumerate(batch):
            p = os.path.join(self.dir, "m%d.av" % i)
            with open(p, "wb") as f:
                f.write(text)
            paths.append(p)
        results = [None] * len(batch)
        start = 0
        while start < len(batch):
            got, stop = self.run_from(batch, paths, start)
            for i, res in got.items():
                results[i] = res
            if stop is None:
                break
            # The mutant the harness stopped or hung on, alone through the
            # compiler, as the per-process fuzzer runs it.
            i, verb, partial, timed_out = stop
            self.restarts += 1
            k, name, text, fmt = batch[i]
            res = list(results[i] or [])
            verbs = ["dump", "format"] if fmt else ["dump"]
            for v in verbs[len(res):]:
                args = ["dump"] if v == "dump" else ["format", "--check"]
                rc, o, t = run_one(self.compiler, paths[i], args, self.tmp, self.limit)
                if v == verb and not timed_out and not classify(rc, o, t, v)[0]:
                    # The compiler alone has no finding where the harness
                    # stopped: kept as the harness's own kind. (Past the
                    # harness's shorter limit, the compiler's run decides.)
                    o = "harness: the harness stopped on this mutant (the compiler alone: status %d)\n%s" % (rc, partial)
                    rc, t = -1000, False
                res.append((v, (rc, o, t)))
            results[i] = res
            start = i + 1
        return [(batch[i][0], batch[i][1], batch[i][2], results[i]) for i in range(len(batch))]

    def run_from(self, batch, paths, start):
        lst = os.path.join(self.dir, "list.txt")
        with open(lst, "w") as f:
            for i in range(start, len(batch)):
                f.write(paths[i] + (" format" if batch[i][3] else "") + "\n")
        outp = os.path.join(self.dir, "out.txt")
        env = dict(os.environ)
        env["TMPDIR"] = self.tmp
        env.setdefault("AVANT_ROOT", ROOT)
        with open(outp, "wb") as f:
            p = subprocess.Popen([self.exe, lst], stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT, env=env)
            seen = 0
            last = time.monotonic()
            timed_out = False
            while p.poll() is None:
                time.sleep(0.02)
                n = os.path.getsize(outp)
                if n != seen:
                    seen = n
                    last = time.monotonic()
                elif time.monotonic() - last > self.hlimit:
                    # No line for the limit: the open mutant holds the
                    # harness (its own diagnostics may still be printing).
                    with open(outp, "rb") as r:
                        tail = r.read()[-4096:]
                    if tail.rfind(b"\x01B ") > tail.rfind(b"\x01E "):
                        timed_out = True
                        p.kill()
                        p.wait()
                        break
                    last = time.monotonic()
        data = open(outp, "rb").read().decode("utf-8", "replace")
        got = {}
        cur = None
        buf = []
        for line in data.split("\n"):
            if line.startswith("\x01B "):
                f = line.split()
                cur = (start + int(f[1]), f[2])
                buf = []
            elif line.startswith("\x01E ") and cur is not None:
                f = line.split()
                got.setdefault(cur[0], []).append((cur[1], (int(f[3]), "\n".join(buf)[:20000], False)))
                cur = None
            elif cur is not None:
                buf.append(line)
        if cur is None:
            if p.returncode != 0 or len(set(got)) != len(batch) - start:
                # Ended between mutants, or without reading the list: the
                # next mutant it has no line for is the stop.
                nxt = start + len(set(got))
                if nxt < len(batch):
                    return got, (nxt, "dump", data[-2000:], False)
            return got, None
        return got, (cur[0], cur[1], "\n".join(buf)[-8000:], timed_out)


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
    inproc = os.environ.get("FRONTEND_INPROCESS", "1") != "0"
    batch_n = max(1, env_int("FRONTEND_BATCH", 200))
    files = corpus(env_int("FRONTEND_MAX_BYTES", 20000))
    if not files:
        sys.stderr.write("mutate.py: no corpus\n")
        return 2
    pool = sorted({t for _, d in files for t in tokens(d) if not t.isspace() and len(t) < 40})
    for d in ("work", "findings", "tmp"):
        os.makedirs(os.path.join(out, d), exist_ok=True)
    harnesses = []
    if inproc:
        hdir = os.path.abspath(os.environ.get("FRONTEND_HARNESS_DIR", os.path.join(out, "harness")))
        exe = build_harness(compiler, hdir, os.path.join(out, "tmp"))
        hlimit = float(os.environ.get("FRONTEND_HARNESS_TIMEOUT", max(1.0, limit / 4.0)))
        harnesses = [Harness(exe, compiler, out, j, limit, hlimit) for j in range(jobs)]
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
        return [(k, name, text, res)]

    free = list(range(jobs))

    def batch_task(j, batch):
        try:
            return harnesses[j].run(batch)
        finally:
            free.append(j)

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        pending = set()
        k = 0
        while True:
            if inproc:
                while free and time.monotonic() - t0 < secs:
                    batch = []
                    for _ in range(batch_n):
                        name, text = mutate(rng, files, pool, max_nest)
                        batch.append((k, name, text, rng.randrange(4) == 0))
                        k += 1
                    pending.add(ex.submit(batch_task, free.pop(), batch))
            else:
                while len(pending) < jobs * 2 and time.monotonic() - t0 < secs:
                    name, text = mutate(rng, files, pool, max_nest)
                    pending.add(ex.submit(task, k, name, text, rng.randrange(4) == 0))
                    k += 1
            if not pending:
                break
            done, pending = concurrent.futures.wait(pending, return_when=concurrent.futures.FIRST_COMPLETED)
            for fut in done:
                for kk, name, text, res in fut.result():
                    mutants += 1
                    for verb, (rc, text_out, timed_out) in res:
                        runs += 1
                        if rc == -1000:
                            kind, msg = "harness", text_out.split("\n")[0][:200]
                        else:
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
    restarts = sum(h.restarts for h in harnesses)
    with open(os.path.join(out, "summary.txt"), "a") as f:
        f.write("seed %d jobs %d seconds %d: %d mutants, %d runs, %.1f mutants/s, corpus %d files; %s; findings %s; unique %d\n" % (
            seed, jobs, secs, mutants, runs, mutants / wall if wall else 0, len(files),
            ("in process, batches of %d, %d harness restarts" % (batch_n, restarts)) if inproc else "a process per run",
            " ".join("%s=%d" % kv for kv in sorted(counts.items())) or "none", len(seen)))
    print(open(os.path.join(out, "summary.txt")).read().strip().split("\n")[-1])
    return 1 if seen else 0


if __name__ == "__main__":
    sys.exit(main())
