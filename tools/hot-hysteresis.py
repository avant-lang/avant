#!/usr/bin/env python3
"""Apply hysteresis and append-only ordering to runtime/hot.txt.

Reads the current runtime/hot.txt and 3 profile CSV/TSV files (each line:
`<object> <function> <max_pct_across_programs>`), computes the median share
per (object, function), keeps existing entries whose median >= 1.5%, drops
existing entries whose median < 1.5%, and appends newly qualifying entries
whose median >= 2.5% in sorted order at the end so existing entries keep
their placement.

Usage:
  python3 tools/hot-hysteresis.py runtime/hot.txt run1.txt run2.txt run3.txt [--write]
"""

import statistics
import sys
from pathlib import Path

JOIN_PCT = 2.5
LEAVE_PCT = 1.5


def read_hot(path: Path):
    comments = []
    entries = []
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            if not entries:
                comments.append(raw)
            continue
        parts = line.split()
        if len(parts) >= 2:
            entries.append((parts[0], parts[1]))
    return comments, entries


def read_profile(path: Path):
    pcts = {}
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.replace(",", " ").split()
        if len(parts) >= 3:
            key = (parts[0], parts[1])
            val = float(parts[2].rstrip("%"))
            if val > pcts.get(key, 0.0):
                pcts[key] = val
    return pcts


def main():
    args = [a for a in sys.argv[1:] if a != "--write"]
    write = "--write" in sys.argv[1:]
    if len(args) < 4:
        sys.stderr.write(
            "usage: hot-hysteresis.py <hot.txt> <run1> <run2> <run3> [--write]\n"
        )
        return 2
    hot_path = Path(args[0])
    comments, current = read_hot(hot_path)
    runs = [read_profile(Path(p)) for p in args[1:4]]

    all_keys = set(current)
    for r in runs:
        all_keys.update(r.keys())

    med = {k: statistics.median([r.get(k, 0.0) for r in runs]) for k in all_keys}

    kept = [k for k in current if med.get(k, 0.0) >= LEAVE_PCT]
    dropped = [k for k in current if med.get(k, 0.0) < LEAVE_PCT]
    current_set = set(current)
    joined = sorted(
        k for k in all_keys if k not in current_set and med.get(k, 0.0) >= JOIN_PCT
    )

    out_lines = list(comments)
    for o, f in kept + joined:
        out_lines.append(f"{o} {f}")
    out_text = "\n".join(out_lines) + "\n"

    if write:
        hot_path.write_text(out_text)
    else:
        sys.stdout.write(out_text)

    sys.stderr.write(
        f"hot-hysteresis: kept={len(kept)} dropped={len(dropped)} joined={len(joined)}\n"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
