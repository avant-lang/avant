#!/bin/sh
# The release check: for a release's tree, each reliability instrument's
# last green run, read from the instruments' own output directories, and
# the exit criteria against their bars.
#
#   sh tools/release-check.sh TREE OUT [EVIDENCE]
#   sh tools/release-check.sh --reads INSTRUMENT [KEY]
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
# and the suite's start order, which no build or test result reads), and,
# when the list names a green final made on TREE itself, also in README.md
# and BENCHMARKS.md: the documents a release's final carried over
# (tools/wave-final.sh's WAVE_REUSE) accepts, whose checks and the test
# files that read them that final ran on TREE (a release commits its
# measured tables to them after its measurement).
#
# A long campaign's run (fuzz, fuzz-frontend, http-diff, gen, heap-matrix,
# plant, soak) made on other code is carried, its numbers counted and
# printed as carried, when none of the files it reads changed between
# COMMIT and TREE (each instrument declares them, by fuzz target, plant
# kind and soak kind; `sh tools/release-check.sh --reads INSTRUMENT [KEY]`
# prints them; a soak's are its driver, programs and load, not its reader:
# every soak is re-read from its rows by the current reader), or when the
# list names a confirmation run on TREE's code:
#
#   confirm  COMMIT  PATH  of=INSTRUMENT [key=TARGET|KIND] [run=LABEL]
#
# read as the instrument's own output and green for that part (a fuzz
# target run with no crash, a plant kind killed at 95% or more, a soak
# that passed over 1.25 load hours or more (a quarter hour's warm-up and an
# hour of the exact rest reading), generated programs that all
# agree, ...); a confirmation
# made on other code counts too when the files its instrument reads for
# that part are unchanged between its commit and TREE; run= names the
# carried run by its path's last two parts when more than one could be
# meant. Every other instrument runs on TREE's code.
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
#                   score). A kind's numbers are its plants' over every
#                   listed campaign that counts, each plant once as its
#                   last listed run read it; the unplanted base row is not
#                   a kind
#   heap-matrix, heap-matrix-release
#                   tools/heap-matrix.sh's OUT (summary.txt), bare and
#                   --release
#   checked         tools/la-modes.sh's OUT under AVANT_CHECK_VERDICTS=1
#   checked-suite   the suite's log under AVANT_CHECK_VERDICTS=1 (its last
#                   line "0 failed, N passed")
#   gen             a directory of tools/gen-diff.sh runs (every
#                   summary.txt below it, added up)
#   gen-seed        a tools/gen-diff.sh run of one seed the corpus left
#                   open (a disagreement, a refusal or a program that did
#                   not compile, as its summary's not-agreeing rows name
#                   it), NOTE `seed=N`: it closes that seed when it agrees
#   fuzz            a tools/fuzz.sh OUT (summary.tsv), or a directory of the
#                   libFuzzer logs tools/http-seam.sh fuzz runs leave
#                   (TARGET-rN.log); added up by target: its CPU-hours,
#                   crashes and plateau by edges (the time since the run
#                   that last raised the most edges found its last new
#                   coverage; the features of a parser written in Avant
#                   are not in the summary). A crash is open when a run on
#                   the release's code has it (made on it, carried with its
#                   files unchanged, or a confirmation run); a carried
#                   run's crash that the target's confirmation on the
#                   release's code does not have again is printed as found
#                   and fixed. Slow units (summary.tsv's slow column) are
#                   printed beside and never count as crashes; a summary
#                   without that column is read by kind from the files of
#                   OUT/TARGET/crashes/ where they are there. Every target
#                   the release has (tests/fuzz/'s and the HTTP server's)
#                   is read: one with no run that counts is not met
#   fuzz-frontend   a tools/fuzz.sh frontend OUT (summary.txt), one line a
#                   step; green when its findings are none (a step with
#                   findings of several kinds, `findings hang=27 trap=7;`,
#                   is read and red)
#   http-diff       tools/http-seam.sh diff's output
#   chaos           tools/chaos.sh's OUT (summary.txt)
#   soak            a tools/soak.sh OUT, NOTE `kind=K` for http, ws, spawn,
#                   pipeline or selfbuild: its stored rows re-read by this
#                   checkout's tools/soak/verdict.py (its verdict.txt only
#                   where OUT has no soak.json)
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
# and criteria.md (each exit criterion's number against its bar, carried
# numbers marked so); both are printed. The status is 0 when every instrument is present and green and
# every criterion met, 1 otherwise, 2 on a usage error.
set -eu
usage() { sed -n '2,/^set -eu/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
if [ "${1:-}" = --reads ]; then
  [ $# -ge 2 ] || usage
  set -- reads HEAD "" "" "$2" "${3:-}"
else
  [ $# -ge 2 ] || usage
  mkdir -p "$2"
  evidence=${3:-$2/evidence.txt}
  [ -f "$evidence" ] || { echo "release-check: no evidence list $evidence" >&2; exit 2; }
  git -C "$root" rev-parse -q --verify "$1^{tree}" > /dev/null || { echo "release-check: $1 is not a commit or tree here" >&2; exit 2; }
  set -- check "$1" "$2" "$evidence" "" ""
fi
exec python3 -I - "$root" "$@" <<'PY'
import glob, os, re, subprocess, sys
import xml.etree.ElementTree as ET

root, mode, tree, out, evidence, reads_inst, reads_key = sys.argv[1:8]
edir = os.path.dirname(os.path.abspath(evidence))

def git(*a):
    return subprocess.run(["git", "-C", root] + list(a), capture_output=True, text=True)

tree_id = git("rev-parse", tree + "^{tree}").stdout.strip()

# Non-code paths that cannot affect compiled runtime/compiler/stdlib proofs
# when a green final has already verified TREE itself.
DOCS = ("README.md", "BENCHMARKS.md", "CONTRIBUTING.md")
NON_CODE_PREFIXES = ("docs/", ".github/", "tests/released/")
NON_CODE_FILES = ("tools/soak/verdict.py", "tools/release-check.sh")
docs_final = None  # the label of that final, set once the list is read

def is_non_code_path(n):
    return n in DOCS or n in NON_CODE_FILES or any(n.startswith(p) for p in NON_CODE_PREFIXES)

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
    if docs_final:
        other = [n for n in other if not is_non_code_path(n)]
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
    docs = [n for n in names if is_non_code_path(n)]
    if docs:
        return True, "differs only in %s (non-code paths checked by the final on this tree, %s)" % (", ".join(names), docs_final)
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

# --- what each campaign reads ---------------------------------------------
# A long campaign's run counts for a release whose code differs from the
# run's when none of the files the campaign reads changed between the two
# (git pathspecs, read at the release); otherwise the evidence must list a
# confirmation run on the release's code. The instruments of a final (the
# sanitizer passes, coverage, the checked mode, the suite's rounds, ...)
# are not carried: they run on the release's code.
HTTP_SERVER = ["runtime/avant_http.c", "runtime/http/", "runtime/third_party/picohttpparser", "runtime/third_party/uSockets"]
FUZZ_C = {
    "json": ["runtime/avant_json.c", "runtime/third_party/yyjson"],
    "json_decode": ["runtime/avant_json.c", "runtime/third_party/yyjson", "compiler/checker/json_codec.av"],
    "regex": ["runtime/avant_re.c", "runtime/third_party/pcre2", "compiler/re2c_pat.av"],
    "regex_diff": ["runtime/avant_re.c", "runtime/third_party/pcre2", "compiler/re2c_pat.av"],
    "base64": ["runtime/avant_base64.c", "runtime/third_party/base64"],
    "zlib": ["runtime/avant_zlib.c", "runtime/third_party/zlib", "runtime/third_party/crc32-chromium"],
    "utf8": ["runtime/avant_str.c"],
}
HTTP_TARGETS = ("request", "stream", "ws", "response")
PLANT_COMMON = ["tools/plant.sh", "tools/plant.py", "tests/fixtures/heap/"]
# A soak's run is its driver, its programs and its load (tools/soak.sh and
# tools/soak/ but the reader); the reader (tools/soak/verdict.py) is not
# part of the run: a carried or confirmation soak is read again from its
# stored rows by this checkout's reader (r_soak), so a change to the reader
# alone leaves every soak carried and re-judged, never stale.
# A soak's confirmation: an hour of load after the exact reading's warm-up
# (tools/soak/verdict.py's WARM_EXACT, a quarter hour). The long-horizon
# effects (fragmentation, slow growth outside the heap, rare events) are the
# stage's eight-hour soaks' and the scheduled soaks', not a confirmation's.
SOAK_CONFIRM_HOURS = 1.25
SOAK_COMMON = ["tools/soak.sh", "tools/soak/", ":(exclude)tools/soak/verdict.py", "runtime/avant_gc_*", "runtime/avant_task.c"]

def fuzz_reads(target):
    """The target's parser: its harness, the std modules it imports and the
    functions it extracts, and the C it reaches (the target's program is
    compiled by the release's compiler; a compiler change alone does not
    make a campaign stale)."""
    if target in HTTP_TARGETS:
        return HTTP_SERVER + ["tests/fuzz/http/", "tests/third_party/llhttp", "tools/http-seam.sh"]
    paths = ["tests/fuzz/%s/" % target, "tests/fuzz/kit.av", "tests/fuzz/kit.c", "tests/fuzz/kit_engine.c", "tools/fuzz.sh"]
    src = git("show", "%s:tests/fuzz/%s/target.av" % (tree_id, target)).stdout
    paths += ["lib/std/%s.av" % m for m in re.findall(r"^import std\.(\w+)", src, re.M)]
    paths += re.findall(r"^// extract: (\S+)", src, re.M)
    paths += FUZZ_C.get(target, [])
    return sorted(set(paths))

def reads_of(inst, key):
    """The paths a campaign reads, or None when the instrument is not carried."""
    if inst == "fuzz":
        return fuzz_reads(key)
    if inst == "fuzz-frontend":
        return ["compiler/", ":(exclude)compiler/llvm/", "lib/std/", "tests/fuzz/frontend/", "tools/fuzz.sh"]
    if inst == "http-diff":
        return HTTP_SERVER + ["tests/fuzz/http/", "tests/third_party/llhttp", "tools/http-seam.sh"]
    if inst == "gen":
        return ["compiler/", "runtime/", "lib/", "tests/gen/", "tools/gen-diff.sh"]
    if inst in ("heap-matrix", "heap-matrix-release"):
        return ["runtime/", "compiler/llvm/", "tools/heap-matrix.sh", "tools/heap-matrix.py", "tests/fixtures/heap/"]
    if inst == "plant":
        return {"card": ["runtime/avant_gc_remset.c", "runtime/avant_gc_sticky.c", "runtime/avant_gc_internal.h"],
                "emitter": ["compiler/llvm/"],
                "atomic": ["runtime/avant_gc_*", "compiler/llvm/emit_gc.av"]}.get(key, ["runtime/"]) + PLANT_COMMON
    if inst == "soak":
        return {"http": HTTP_SERVER + ["lib/std/http.av"], "ws": HTTP_SERVER + ["lib/std/ws.av", "lib/std/http.av"],
                "spawn": ["lib/std/sync.av"], "pipeline": ["lib/std/sync.av"],
                "selfbuild": ["compiler/", "runtime/", "lib/"]}.get(key, ["runtime/", "lib/"]) + SOAK_COMMON
    return None

if mode == "reads":
    paths = reads_of(reads_inst, reads_key)
    if paths is None:
        print("release-check: %s is not carried: it runs on the release's code" % reads_inst, file=sys.stderr)
        sys.exit(1)
    print("\n".join(paths))
    sys.exit(0)

def changed_reads(commit, paths):
    """The files of PATHS that differ between COMMIT and the release."""
    t = git("rev-parse", "-q", "--verify", commit + "^{tree}").stdout.strip()
    if not t:
        return ["(unknown commit)"]
    return git("diff", "--name-only", t, tree_id, "--", *paths).stdout.split()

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
        # The campaign's unplanted base (`base base`) is not a plant.
        if len(w) < 4 or not w[1] or w[1] == "base":
            continue
        k = kinds.setdefault(w[1], {"killed": 0, "survived": [], "equivalent": 0, "plants": {}})
        if w[0] in eq:
            k["equivalent"] += 1
            k["plants"][w[0]] = "equivalent"
        elif w[3].startswith("killed-by"):
            k["killed"] += 1
            k["plants"][w[0]] = "killed"
        else:
            k["survived"].append(w[0])
            k["plants"][w[0]] = "survived"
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
        # A seed left open: a disagreement's report line, or a row of the
        # summary's "not agreeing" list (refused, not compiled, disagree).
        open_seeds += re.findall(r"NOT AGREE (\d+)", s)
        open_seeds += re.findall(r"^(\d+)\t(?:refused|compile-failed|disagree)\t", s, re.M)
    if not tot["programs"]:
        return False, "no gen-diff summary below it", {}
    tot["open_seeds"] = sorted(set(open_seeds))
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
        slow = len(re.findall(r"Test unit written to \S*slow-unit-", s))
        if not done:
            continue
        execs, cov, ft, rate = (int(x) for x in done[-1])
        recs.append({"target": os.path.basename(f).rsplit("-r", 1)[0], "seconds": str(execs / rate if rate else 0),
                     "edges": str(cov), "features": str(ft), "crashes": str(crashes), "slow": str(slow), "plateau_s": "0"})
    return recs

def crash_files(d):
    """(crashes, slow units) among the inputs libFuzzer wrote into D."""
    names = [n for n in os.listdir(d) if not n.endswith(".log")]
    slow = len([n for n in names if n.startswith("slow-unit-")])
    return len(names) - slow, slow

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
    if "slow" not in head:
        # A summary written before slow units were counted apart: each row's
        # crashes are every file of OUT/TARGET/crashes/ at its end, slow
        # units among them and an earlier run's again. Where that directory
        # is there, its files give the target's counts by kind, on its last
        # row; the summary's own counts otherwise.
        base = p if os.path.isdir(p) else os.path.dirname(p)
        for tg in sorted(set(x.get("target", "?") for x in recs)):
            d = os.path.join(base, tg, "crashes")
            if not os.path.isdir(d):
                continue
            trs = [x for x in recs if x.get("target") == tg]
            for x in trs:
                x["crashes"], x["slow"] = "0", "0"
            c, sl = crash_files(d)
            trs[-1]["crashes"], trs[-1]["slow"] = str(c), str(sl)
    return True, "%d runs" % len(recs), {"rows": recs}

def r_frontend(run):
    s = read(os.path.join(run["path"], "summary.txt")) or ""
    m = re.search(r"jobs (\d+) seconds (\d+): (\d+) mutants.*findings ([^;]+);", s)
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
    """A soak's verdict as this checkout's reader gives it from the run's
    stored rows (tools/soak/verdict.py OUT --read: nothing written), not
    the verdict.txt the run's own reader wrote; a directory with no
    soak.json (no rows to read) gives its stored verdict.txt, said so."""
    p = run["path"]
    d = p if os.path.isdir(p) else os.path.dirname(p)
    if os.path.exists(os.path.join(d, "soak.json")):
        s = subprocess.run([sys.executable, "-I", os.path.join(root, "tools", "soak", "verdict.py"), d, "--read"],
                           capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout
        how = "re-read by the current reader: "
    else:
        s = read(os.path.join(p, "verdict.txt") if os.path.isdir(p) else p) or ""
        how = "its stored verdict.txt (no soak.json to re-read): "
    m = re.search(r"soak (\w+): ([\d.]+) of ([\d.]+) load hours; verdict (\w+)", s)
    if not m:
        return False, how + "no verdict line", {}
    return m.group(4) == "PASS", how + m.group(0), {"kind": m.group(1), "hours": float(m.group(2))}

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

def run_keys(r):
    """The parts a run is carried by: a fuzz run's targets, a plant
    campaign's kinds, a soak's kind; one part otherwise."""
    if r["inst"] == "fuzz":
        return sorted(set(x.get("target", "?") for x in r["facts"].get("rows", [])))
    if r["inst"] == "plant":
        return sorted(r["facts"].get("kinds", {}))
    if r["inst"] == "soak":
        return [r["notes"].get("kind") or r["facts"].get("kind") or "?"]
    return [None]

def confirms_key(c, key):
    """Whether confirmation run C, green on the release's code, covers KEY."""
    of = c["notes"].get("of")
    f = c["facts"]
    if of == "fuzz":
        rows = [x for x in f.get("rows", []) if x.get("target") == key]
        return bool(rows) and all(float(x.get("crashes", "0") or 0) == 0 for x in rows)
    if of == "plant":
        v = f.get("kinds", {}).get(key)
        if not v:
            return False
        n = v["killed"] + len(v["survived"])
        return n > 0 and v["killed"] >= 0.95 * n
    if of == "soak":
        # A soak's confirmation runs SOAK_CONFIRM_HOURS load hours, read by
        # the exact rest reading (its held memory steady within the first
        # piece); a shorter one is named, not counted.
        return (c["notes"].get("kind") or f.get("kind")) == key and f.get("hours", 0) >= SOAK_CONFIRM_HOURS
    if of == "gen":
        return f.get("disagree", 1) == 0 and f.get("refused", 1) == 0 and f.get("compile-failed", 1) == 0
    return True

def label(r):
    """A run's name in the table: its path's last two parts."""
    p = r["path"].rstrip("/")
    return os.path.basename(os.path.dirname(p)) + "/" + os.path.basename(p)

# A green final made on TREE itself, which lets runs differ from it in the
# documents (DOCS) as well.
for r in runs:
    if r["inst"] == "final" and os.path.exists(r["path"]):
        t = git("rev-parse", "-q", "--verify", r["commit"] + "^{tree}").stdout.strip()
        green, _, facts = r_final(r)
        named = facts.get("named")
        if t == tree_id and green and (named is None or r["commit"].startswith(named) or named.startswith(r["commit"])):
            docs_final = label(r)

for r in runs:
    inst = r["inst"]
    if inst == "confirm":
        of = r["notes"].get("of")
        if of not in READERS or reads_of(of, r["notes"].get("key")) is None:
            print("release-check: %s:%d: a confirm line needs of=INSTRUMENT, a carried one (fuzz, fuzz-frontend, http-diff, gen, heap-matrix, plant, soak)" % (evidence, r["line"]), file=sys.stderr)
            sys.exit(2)
        reader = READERS[of]
    elif inst not in READERS:
        print("release-check: %s:%d: unknown instrument %s" % (evidence, r["line"], inst), file=sys.stderr)
        sys.exit(2)
    else:
        reader = READERS[inst]
    eq, why = code_equal(r["commit"])
    r["eq"], r["eq_why"] = eq, why
    if not os.path.exists(r["path"]):
        r["green"], r["read"], r["facts"] = False, "missing: " + r["path"], {}
    else:
        r["green"], r["read"], r["facts"] = reader(r)
    named = r["facts"].get("named")
    r["named_ok"] = named is None or r["commit"].startswith(named) or named.startswith(r["commit"])

def confirm_here(c, key):
    """Whether confirmation run C counts for the release's code: made on
    it, or on code where the files its instrument reads for KEY are the
    release's (the carry rule, applied to the confirmation itself)."""
    if c["eq"]:
        return True
    paths = reads_of(c["notes"].get("of"), key)
    return paths is not None and not changed_reads(c["commit"], paths)

confirms = [c for c in runs if c["inst"] == "confirm" and c["green"] and c["named_ok"]]
for r in runs:
    # keys: part -> (counts, how): on this code, carried with its files
    # unchanged, carried with a confirmation run, or needing one.
    r["keys"] = {}
    if r["inst"] == "confirm":
        key = r["notes"].get("key")
        if r["eq"]:
            r["keys"][key] = (True, "")
        elif confirm_here(r, key):
            r["keys"][key] = (True, "made on %s: the files it reads unchanged" % r["commit"][:8])
        else:
            r["keys"][key] = (False, "")
        r["ok"] = bool(r["green"] and r["named_ok"] and all(v[0] for v in r["keys"].values()))
        r["carried"] = not r["eq"] and r["ok"]
        continue
    for key in run_keys(r):
        if r["eq"]:
            r["keys"][key] = (True, "")
            continue
        paths = reads_of(r["inst"], key)
        if paths is None:
            r["keys"][key] = (False, "")
            continue
        changed = changed_reads(r["commit"], paths)
        if not changed:
            r["keys"][key] = (True, "carried from %s: the files it reads unchanged" % r["commit"][:8])
            continue
        cs = [c for c in confirms if c["notes"].get("of") == r["inst"] and c["notes"].get("key") in (None, key)
              and c["notes"].get("run", label(r)) == label(r) and confirms_key(c, key) and confirm_here(c, key)]
        if cs:
            r["keys"][key] = (True, "carried from %s, confirmed by %s" % (r["commit"][:8], label(cs[-1])))
            r.setdefault("confirmed", set()).add(key)
        else:
            shown = ", ".join(changed[:3]) + (" ..." if len(changed) > 3 else "")
            short = [label(c) for c in confirms if r["inst"] == "soak" and c["notes"].get("of") == "soak"
                     and c["notes"].get("key") in (None, key) and (c["notes"].get("kind") or c["facts"].get("kind")) == key
                     and c["facts"].get("hours", 0) < SOAK_CONFIRM_HOURS]
            r["keys"][key] = (False, "needs a confirmation run (%d of the files it reads changed: %s)%s" % (
                len(changed), shown, "; shorter than %.2f load hours, not counted: %s" % (SOAK_CONFIRM_HOURS, ", ".join(short)) if short else ""))
    r["ok"] = bool(r["green"] and r["named_ok"] and all(v[0] for v in r["keys"].values()))
    r["carried"] = not r["eq"] and r["ok"]

def good_key(r, key):
    """Whether run R's part KEY counts for the release (and how)."""
    v = r["keys"].get(key, (False, ""))
    return bool(r["green"] and r["named_ok"] and v[0]), v[1]

def last(inst):
    rs = [r for r in runs if r["inst"] == inst]
    return rs[-1] if rs else None

def last_by(inst, key):
    res = {}
    for r in runs:
        if r["inst"] == inst:
            res[key(r)] = r
    return res

# --- instruments.md --------------------------------------------------------
rows = ["| Instrument | Commit | Code is the tree's | Verdict | Read |", "| --- | --- | --- | --- | --- |"]
all_ok = True
def row(name, r):
    global all_ok
    if r is None:
        rows.append("| %s | — | — | **missing** | no run listed |" % name)
        all_ok = False
        return
    if not r["green"]:
        v = "**red**"
    elif not r["named_ok"]:
        v = "**ran on %s**" % r["facts"].get("named")
    elif r["eq"]:
        v = "green"
    elif r["inst"] == "confirm":
        v = ("green (%s)" % next(iter(r["keys"].values()))[1]) if r["ok"] else "**not this tree**"
    elif reads_of(r["inst"], run_keys(r)[0]) is None:
        v = "**not this tree**"
    else:
        # One phrase a part, the parts with the same phrase together.
        by = {}
        for key, (ok, how) in sorted(r["keys"].items(), key=lambda kv: str(kv[0])):
            by.setdefault(how, []).append(key)
        bits = []
        for how, keys in by.items():
            named = ", ".join(k for k in keys if k)
            bits.append((named + ": " if named and len(r["keys"]) > 1 else "") + how)
        v = ("green (%s)" if r["ok"] else "**%s**") % "; ".join(bits)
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
for r in runs:
    if r["inst"] == "confirm":
        row("confirm (of %s%s)" % (r["notes"].get("of"), " " + r["notes"]["key"] if r["notes"].get("key") else ""), r)
        if not r["ok"]:
            all_ok = False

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
# A crash is open when a run on the release's code has it: a run made on
# it, a carried run whose files are unchanged, a confirmation run. A
# carried run's crash that its target's confirmation on the release's
# code does not have again was found and fixed: printed, not counted
# against the bar. Slow units (an input slower than libFuzzer's
# -report_slow_units that did not fail) are printed beside, never counted.
def num(rec, k):
    try:
        return float(rec.get(k, "0") or 0)
    except ValueError:
        return 0.0
targets, carried_t, found = {}, set(), {}
def tally(tg):
    return found.setdefault(tg, {"open": 0, "fixed": 0, "slow": 0})
for r in runs:
    if r["inst"] == "fuzz":
        for rec in r["facts"].get("rows", []):
            tg = rec.get("target", "?")
            ok, how = good_key(r, tg)
            if ok:
                targets.setdefault(tg, []).append(rec)
                if how:
                    carried_t.add(tg)
                t = tally(tg)
                t["fixed" if tg in r.get("confirmed", ()) else "open"] += num(rec, "crashes")
                t["slow"] += num(rec, "slow")
    elif r["inst"] == "confirm" and r["notes"].get("of") == "fuzz" and r["green"] and r["named_ok"]:
        for rec in r["facts"].get("rows", []):
            tg = rec.get("target", "?")
            if r["notes"].get("key") in (None, tg) and confirm_here(r, tg):
                tally(tg)["open"] += num(rec, "crashes")
                tally(tg)["slow"] += num(rec, "slow")
# Every target the release has (tests/fuzz/'s and the HTTP server's): one
# with no run that counts is not met, not left out.
known = set(HTTP_TARGETS)
for n in git("ls-tree", "-r", "--name-only", tree_id, "tests/fuzz").stdout.split():
    m = re.match(r"tests/fuzz/(.+)/target\.av$", n)
    if m:
        known.add(m.group(1))
e3, parts = True, []
def crash_words(tg):
    t = found.get(tg, {"open": 0, "fixed": 0, "slow": 0})
    w = ""
    if t["open"]:
        w += ", %d crash%s" % (t["open"], "" if t["open"] == 1 else "es")
    if t["fixed"]:
        w += ", %d found and fixed (not again on this code)" % t["fixed"]
    if t["slow"]:
        w += ", %d slow unit%s" % (t["slow"], "" if t["slow"] == 1 else "s")
    return w, t["open"]
for tg in sorted(known | set(targets)):
    recs = targets.get(tg)
    if not recs:
        e3 = False
        parts.append("%s: no run that counts%s" % (tg, crash_words(tg)[0]))
        continue
    cpu_h = sum(num(x, "seconds") for x in recs) / 3600
    words, crashes = crash_words(tg)
    # The plateau, by edges: the time since the run that last raised the
    # campaign's most edges found its last new coverage (each run starts
    # from the checked-in corpus, so a later run that only finds the same
    # edges again adds its whole time).
    best, k = -1, 0
    for i, x in enumerate(recs):
        if num(x, "edges") > best:
            best, k = num(x, "edges"), i
    plateau = num(recs[k], "seconds") - num(recs[k], "last_new_s") + sum(num(x, "seconds") for x in recs[k + 1:])
    if k == len(recs) - 1:
        plateau = num(recs[k], "plateau_s")
    http = tg in ("request", "stream", "ws", "response")
    need = 4.0 if http else 2.0
    ok = cpu_h >= need and crashes == 0 and (http or plateau >= 1800)
    e3 = e3 and ok
    parts.append("%s %.2f h%s%s%s" % (tg, cpu_h, "" if http else ", plateau %d s" % plateau, words, " (carried)" if tg in carried_t else ""))
if not targets and not known:
    e3 = False
    parts.append("no fuzz campaign")
fe = [r for r in runs if r["inst"] == "fuzz-frontend" and r["ok"]]
fe_h = sum(r["facts"]["cpu_s"] for r in fe) / 3600
fe_m = sum(r["facts"]["mutants"] for r in fe)
e3 = e3 and fe_h >= 10
parts.append("front end %.1f CPU-hours, %d mutants%s" % (fe_h, fe_m, " (carried)" if any(r["carried"] for r in fe) else ""))
fin = last("final")
junit = fin["facts"].get("junit", {}) if fin and fin["ok"] else {}
rep = junit.get("tests/cases/test_fuzz_corpus.av")
e3 = e3 and rep is not None and rep[0] == 0 and rep[1] <= 30
parts.append("replay %s" % ("%.1f s" % rep[1] if rep else "not in the final"))
hd = last("http-diff")
e3 = e3 and hd is not None and hd["ok"] and hd["facts"].get("requests", 0) >= 1_000_000
parts.append((hd["read"] + (" (carried)" if hd["carried"] else "")) if hd else "no HTTP differential")
criterion("E3", "each std target ≥ 2 CPU-hours with a 30-minute plateau; HTTP ≥ 4; front end ≥ 10 CPU-hours; replay ≤ 30 s; 0 end-of-request disagreements on 1 M", "; ".join(parts), e3)

g = last("gen")
closed = set(r["notes"].get("seed") for r in runs if r["inst"] == "gen-seed" and r["ok"])
if g and g["ok"]:
    f = g["facts"]
    open_n = f["disagree"] + f["refused"] + f["compile-failed"] - len([s for s in f["open_seeds"] if s in closed])
    e4 = f["programs"] >= 50000 and open_n <= 0 and f["tasks"] >= 10000
    criterion("E4", "50,000 programs, 0 open disagreements and refusals, ≥ 10,000 with tasks", g["read"] + (" (carried)" if g["carried"] else "") + "; open %d (closed by a later run: %s)" % (max(open_n, 0), ", ".join(sorted(closed)) or "none"), e4)
else:
    criterion("E4", "50,000 programs, 0 open disagreements and refusals, ≥ 10,000 with tasks", g["read"] if g else "missing", False)

m1, r1 = okrun("heap-matrix"); m2, r2 = okrun("heap-matrix-release")
def shown(r):
    return "missing" if r is None else r["read"] + (" (carried)" if r["carried"] else "")
criterion("E5", "every cell green in every mode, bare and --release", "bare: %s; --release: %s" % (shown(r1), shown(r2)), m1 and m2)

# A kind's numbers are its plants' over every listed campaign that counts,
# each plant once, as its last listed run read it.
plants = {}
for r in runs:
    if r["inst"] == "plant":
        for kind, v in r["facts"].get("kinds", {}).items():
            ok, how = good_key(r, kind)
            if ok:
                for pid, state in v["plants"].items():
                    plants.setdefault(kind, {})[pid] = (state, bool(how))
kinds, carried_k = {}, set()
for kind, ps_ in plants.items():
    states = [st for st, _ in ps_.values()]
    kinds[kind] = {"killed": states.count("killed"), "survived": [pid for pid, (st, _) in ps_.items() if st == "survived"]}
    if any(c for _, c in ps_.values()):
        carried_k.add(kind)
# Every kind tools/plant.sh plants; a kind without a run on this tree's
# code is not met.
PLANT_KINDS = ["atomic", "barrier", "card", "emitter", "moved", "overwrite", "root", "scope"]
e6 = bool(kinds)
ps = ["%s: no run that counts" % k for k in PLANT_KINDS if k not in kinds]
e6 = e6 and not ps
for kind, v in sorted(kinds.items()):
    n = v["killed"] + len(v["survived"])
    score = 100.0 * v["killed"] / n if n else 100.0
    e6 = e6 and score >= 95
    ps.append("%s %d/%d (%.1f%%)%s" % (kind, v["killed"], n, score, " (carried)" if kind in carried_k else ""))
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
    ss.append("%s %s" % (kind, r["read"].split("; ")[-1] + " (%.2f h)" % r["facts"].get("hours", 0) + (" (carried)" if r["carried"] else "") if r and r["facts"] else "missing"))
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
