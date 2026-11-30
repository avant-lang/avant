#!/usr/bin/env python3
"""A command bounded by the CPU time of its process tree and by a stall, not by the wall clock.

    python3 -I tools/cpu-bound.py [--stall SECONDS] CPU_SECONDS -- COMMAND...

Runs COMMAND (standard input, output and error the caller's) and stops it,
with everything it started, when

  * its whole process tree has used more than CPU_SECONDS of CPU time (user
    and system, of the processes alive and of those already ended), or
  * nothing in the tree has moved for SECONDS (default 600): no CPU time
    used, no process started or ended.

The tree is looked at every 2 s. A step that waits for its turn is not
stuck: while a `ledger run` process of the tree (the lock runner: an
argument named `ledger` followed by `run`) has no child, it is still
waiting for the machine lock, a whole-machine request or the CPU budget
(it starts its command as a child only once it holds them), so the stall
clock does not run then, and the CPU time such a waiting runner spends
looking at the lock does not count against the bound either. A loaded
machine slows the tree only by the share of a CPU each process gets, never
to none, and the CPU time a piece of work needs does not grow with the
load: so a bound on the work tells a slow run from a stuck one where a
bound on the wall clock read the queue's wait and a slow machine as a hang.

This process is the tree's child subreaper, so a process whose parent ended
stays in the tree, counted and stopped with it; it ends when every process
of the tree has ended. A stop sends TERM to every process of the tree, KILL
10 s later to whatever is left, says why on standard error (`cpu-bound:
stopped: WHY`) and ends with status 124 (as timeout(1)). A TERM, INT or
HUP to this process stops the tree the same way, status 128 + the
signal's number. Otherwise the status is COMMAND's (128 + n for a death by
signal n). Status 2 on a usage error.
"""
import ctypes
import os
import signal
import sys
import time

LOOK = 2.0  # seconds between two looks at the tree
GRACE = 10.0  # seconds between TERM and KILL
HZ = os.sysconf("SC_CLK_TCK")


def usage():
    sys.stderr.write(__doc__)
    sys.exit(2)


def stat_of(pid):
    """(ppid, own ticks, reaped children's ticks) of PID, or None when it is gone."""
    try:
        with open("/proc/%d/stat" % pid, "rb") as f:
            s = f.read().decode("ascii", "replace")
    except OSError:
        return None
    f = s[s.rfind(")") + 2:].split()
    if len(f) < 15:
        return None
    return int(f[1]), int(f[11]) + int(f[12]), int(f[13]) + int(f[14])


def is_runner(pid):
    """Whether PID is a `ledger run` process: an argument named `ledger` followed by `run`."""
    try:
        with open("/proc/%d/cmdline" % pid, "rb") as f:
            argv = f.read().split(b"\0")
    except OSError:
        return False
    return any(os.path.basename(a) == b"ledger" and argv[i + 1] == b"run" for i, a in enumerate(argv[:-1]))


def tree(me):
    """{pid: (ppid, own, reaped)} of every live descendant of ME."""
    procs = {}
    for d in os.listdir("/proc"):
        if d.isdigit():
            st = stat_of(int(d))
            if st:
                procs[int(d)] = st
    kids = {}
    for p, st in procs.items():
        kids.setdefault(st[0], []).append(p)
    out, todo = {}, list(kids.get(me, []))
    while todo:
        p = todo.pop()
        if p in procs and p not in out:
            out[p] = procs[p]
            todo.extend(kids.get(p, []))
    return out, kids


def stop_tree(me):
    """TERM to the tree, KILL after GRACE to whatever is left; reaps as it goes."""
    t, _ = tree(me)
    for p in t:
        try:
            os.kill(p, signal.SIGTERM)
        except OSError:
            pass
    end = time.monotonic() + GRACE
    while time.monotonic() < end:
        reap()
        if not tree(me)[0]:
            return
        time.sleep(0.1)
    t, _ = tree(me)
    for p in t:
        try:
            os.kill(p, signal.SIGKILL)
        except OSError:
            pass
    while True:
        try:
            os.waitpid(-1, 0)
        except ChildProcessError:
            return
        except InterruptedError:
            pass


status = {}  # the command's status once it is reaped


def reap():
    """Reaps every ended child (the command, and any orphan of the tree reparented here); False when none is left."""
    while True:
        try:
            p, st = os.waitpid(-1, os.WNOHANG)
        except ChildProcessError:
            return False
        if p == 0:
            return True
        if p == status.get("pid"):
            status["code"] = os.waitstatus_to_exitcode(st)


def main(argv):
    stall = 600.0
    while argv and argv[0].startswith("--") and argv[0] != "--":
        if argv[0] == "--stall" and len(argv) > 1:
            try:
                stall = float(argv[1])
            except ValueError:
                usage()
            argv = argv[2:]
        else:
            usage()
    if len(argv) < 3 or argv[1] != "--":
        usage()
    try:
        limit = float(argv[0])
    except ValueError:
        usage()
    if limit <= 0 or stall <= 0:
        usage()
    cmd = argv[2:]
    me = os.getpid()
    # PR_SET_CHILD_SUBREAPER (36): an orphan of the tree comes here, not to init, so it stays counted and stopped
    try:
        ctypes.CDLL(None, use_errno=True).prctl(36, 1, 0, 0, 0)
    except (OSError, AttributeError):
        pass
    got = {}
    for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(s, lambda n, _f: got.setdefault("sig", n))
    pid = os.fork()
    if pid == 0:
        for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
            signal.signal(s, signal.SIG_DFL)
        try:
            os.execvp(cmd[0], cmd)
        except OSError as e:
            sys.stderr.write("cpu-bound: %s: %s\n" % (cmd[0], e.strerror))
            os._exit(127)
    status["pid"] = pid
    waiting = {}  # pid of a `ledger run` seen waiting: its own ticks when last seen (they do not count)
    moved = last = time.monotonic()
    sig_before, why = None, ""
    while True:
        if "sig" in got:
            n = got["sig"]
            sys.stderr.write("cpu-bound: stopped by signal %d: %s\n" % (n, " ".join(cmd)))
            stop_tree(me)
            return 128 + n
        if not reap():
            break
        now = time.monotonic()
        if now - last < LOOK:
            time.sleep(0.1)
            continue
        last = now
        t, kids = tree(me)
        mine = stat_of(me)
        ticks = (mine[2] if mine else 0) + sum(own + reaped for _, own, reaped in t.values())
        queued = False
        for p, (_, own, _r) in t.items():
            if p in waiting or not kids.get(p):
                if is_runner(p):
                    waiting[p] = own
                    queued = queued or not kids.get(p)
        ticks -= sum(waiting.values())
        sig = (ticks, frozenset(t))
        if sig != sig_before or queued:
            sig_before, moved = sig, now
        if ticks > limit * HZ:
            why = "its tree used more than %g s of CPU time" % limit
        elif now - moved >= stall:
            why = "nothing of its tree moved for %g s (no CPU time used, no process started or ended, no lock runner waiting)" % stall
        if why:
            sys.stderr.write("cpu-bound: stopped: %s: %s\n" % (why, " ".join(cmd)))
            stop_tree(me)
            return 124
    return status.get("code", 1)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
