#!/usr/bin/env python3
"""san-report.py — the reports of one sanitizer pass, grouped by site.

    python3 -I tools/san-report.py DIR [DIR...]

Each DIR holds the report files a pass's processes wrote (the
sanitizers' log_path: one file per process that reported, named
PREFIX.PID). Every report is reduced to a signature: its kind and the
first frames that are not the sanitizer's own (an allocator, an
interceptor) nor the C library's, so the same defect reached from many
programs is one line. A leak that the program's own code allocated
(its main or an Avant function calling the C library's allocator
through a binding, as the C boundary's tests do) is counted apart. Prints one line per signature, most reports
first: the count, the processes, the kind, the frames and one file that
holds it; then the totals, and the suppressions the sanitizers say they
used (LeakSanitizer's "Suppressions used" block and ThreadSanitizer's
"Matched N suppressions" one; UndefinedBehaviorSanitizer counts none). Status 0 when no report is
left, 1 when one is, 2 on a usage error.
"""

import os
import re
import sys

# A frame: AddressSanitizer's and UndefinedBehaviorSanitizer's form
# (`#N 0xPC in FUNCTION FILE`), or ThreadSanitizer's (`#N FUNCTION FILE`).
FRAME = re.compile(r"^\s*#(\d+) (?:0x[0-9a-f]+ in )?([^\s(]\S*)(?: (.*))?$")
FRAME_NOFN = re.compile(r"^\s*#(\d+) 0x[0-9a-f]+ +\((.*)\)")
UB = re.compile(r"^(\S+?):(\d+):(\d+): runtime error: (.*)$")
SUPP = re.compile(r"^\s*(\d+)\s+(?:\d+\s+)?(\S+.*)$")

# Frames that say where the sanitizer or the C library is, not where the
# program is.
SKIP_FN = re.compile(
    r"^(malloc|calloc|realloc|free|strdup|strndup|posix_memalign|aligned_alloc|"
    r"memalign|valloc|__interceptor_\w+|__asan_\w+|__tsan_\w+|__ubsan_\w+|"
    r"__sanitizer\w*|__lsan\w*|operator|__libc_start_\w+|_start|"
    r"QuickCheckForUnpoisonedRegion|memcpy|memmove|memset|pthread_create)$"
)
SKIP_PATH = ("compiler-rt/lib/",)


def keep(fn, rest):
    if SKIP_FN.match(fn) or fn.startswith("__sanitizer::") or fn.startswith("__asan::") or fn.startswith("__tsan::"):
        return False
    return not any(p in (rest or "") for p in SKIP_PATH)


def frames(lines, start, n=2):
    """The first n program frames of the stack that starts after line start."""
    out = []
    i = start
    seen = False
    while i < len(lines):
        m = FRAME.match(lines[i])
        if not m:
            m2 = FRAME_NOFN.match(lines[i])
            if m2:
                seen = True
                i += 1
                continue
            if seen:
                break
            i += 1
            if i - start > 3:
                break
            continue
        seen = True
        fn, rest = m.group(2), m.group(3)
        if keep(fn, rest):
            out.append(fn)
            if len(out) == n:
                break
        i += 1
    return out


def reports(path):
    """(kind, frames) of each report in one file, and its suppressions."""
    try:
        with open(path, errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        return [], []
    found = []
    supp = []
    in_supp = False
    in_tsan = False
    for i, line in enumerate(lines):
        if "Suppressions used:" in line:
            in_supp = True
            continue
        if "ThreadSanitizer: Matched " in line:
            # ThreadSanitizer's own form: `Matched N suppressions (pid=P):`
            # then one `COUNT PATTERN` line for each pattern it matched.
            in_tsan = True
            continue
        if in_tsan:
            m = re.match(r"^\s*(\d+)\s+(\S.*)$", line)
            if m:
                supp.append((m.group(2).strip(), int(m.group(1))))
                continue
            in_tsan = False
        if in_supp:
            m = SUPP.match(line)
            if m:
                supp.append((m.group(2).strip(), int(m.group(1))))
                continue
            if line.strip() and not line.strip().startswith("count"):
                in_supp = False
        m = UB.match(line)
        if m:
            found.append(("undefined: " + re.sub(r"0x[0-9a-f]+|-?\d+", "N", m.group(4))[:90],
                          ["%s:%s" % (os.path.basename(m.group(1)), m.group(2))]))
            continue
        if line.startswith("Direct leak of") or line.startswith("Indirect leak of"):
            kind = "leak (direct)" if line.startswith("Direct") else "leak (indirect)"
            found.append((kind, frames(lines, i + 1)))
            continue
        m = re.search(r"ERROR: AddressSanitizer: ([\w-]+)", line)
        if m:
            found.append(("address: " + m.group(1), frames(lines, i + 1)))
            continue
        m = re.search(r"WARNING: ThreadSanitizer: (.+?)(?: \(pid=\d+\))?$", line)
        if m:
            # A race names two accesses: the first program frame of each.
            a = frames(lines, i + 1, 1)
            j = i + 1
            while j < len(lines) and not re.match(r"^\s*(Previous|Mutex|Thread|Location)", lines[j]) and j < i + 60:
                j += 1
            b = frames(lines, j + 1, 1) if j < len(lines) and lines[j].lstrip().startswith("Previous") else []
            found.append(("thread: " + m.group(1), a + b))
            continue
        m = re.search(r"ERROR: (\w+Sanitizer): (.+?)(?: on | \(|$)", line)
        if m and "LeakSanitizer: detected memory leaks" not in line:
            found.append((m.group(1) + ": " + m.group(2), frames(lines, i + 1)))
    return found, supp


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    sig = {}
    supp = {}
    own = [0]
    files = 0
    for d in argv[1:]:
        if not os.path.isdir(d):
            continue
        for name in sorted(os.listdir(d)):
            p = os.path.join(d, name)
            if not os.path.isfile(p):
                continue
            files += 1
            found, used = reports(p)
            for kind, fr in found:
                # A leak allocated straight from the program's code (its
                # main or an Avant function calling the C library's
                # allocator through a binding) is the program's own memory,
                # not the runtime's: counted apart.
                if kind.startswith("leak") and fr and (fr[0] == "main" or fr[0].startswith("av.")):
                    own[0] += 1
                    continue
                key = (kind, " < ".join(fr) or "?")
                e = sig.setdefault(key, [0, set(), p])
                e[0] += 1
                e[1].add(p)
            for s, n in used:
                supp[s] = supp.get(s, 0) + n
    total = 0
    for (kind, fr), (n, procs, example) in sorted(sig.items(), key=lambda kv: (-kv[1][0], kv[0])):
        total += n
        print("%6d %5d  %-28s %s  (%s)" % (n, len(procs), kind, fr, example))
    print("reports: %d at %d sites in %d files" % (total, len(sig), files))
    if own[0]:
        print("programs' own C memory: %d leaks allocated by the programs' code through a binding (not counted)" % own[0])
    for s, n in sorted(supp.items(), key=lambda kv: -kv[1]):
        print("suppressed: %6d  %s" % (n, s))
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
