#!/usr/bin/env python3
"""LangArena 4-table performance diagnostic report & release benchmark verifier.

Reads a release benchmark directory (containing langarena/summary_5r.json),
compares Avant against the reference languages (C, Rust, Crystal, Go) in both
wall time and peak memory (ru_maxrss), and can:

  --tables            Print the 4 worst-case tables (time multiplier, absolute
                      time delta, memory multiplier, absolute memory delta)
                      plus summary metrics (total, wins, median multiplier).
  --update-benchmarks Regenerate the 50-row LangArena per-task table and
                      worst-time / worst-memory tables in BENCHMARKS.md.
  --check             Verify that BENCHMARKS.md (headline + sum of 50 rows),
                      README.md, and CHANGELOG.md all match summary_5r.json.
"""

import argparse
import json
import math
import os
import re
import statistics
import sys


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_REF_EXACT = os.path.join(ROOT, "results", "2026-12-02-release-0.53.0b", "bench", "exact")
BENCHMARKS_MD = os.path.join(ROOT, "BENCHMARKS.md")
README_MD = os.path.join(ROOT, "README.md")
CHANGELOG_MD = os.path.join(ROOT, "CHANGELOG.md")


def parse_benchmarks_ref_times(path):
    """Parse the 50-row per-task table in BENCHMARKS.md for reference wall times,
    task flags (dagger / double-dagger), and Avant's currently documented column."""
    rows = []
    text = open(path, encoding="utf-8").read()
    lines = text.splitlines()
    in_table = False
    for idx, line in enumerate(lines):
        if line.strip() == "| Task | Avant | C | Rust | Crystal | Go |":
            in_table = True
            continue
        if in_table:
            if line.strip().startswith("| ---"):
                continue
            if not line.strip().startswith("|"):
                break
            cols = [c.strip() for c in line.strip().strip("|").split("|")]
            if len(cols) != 6:
                continue
            task_cell = cols[0]
            m = re.match(r"`([^`]+)`(.*)", task_cell)
            if not m:
                continue
            name = m.group(1)
            suffix = m.group(2).strip()
            def parse_num(cell):
                clean = cell.replace("**", "").strip()
                bad = "‡" in clean
                clean = clean.replace("‡", "").strip()
                return float(clean), bad
            av, _ = parse_num(cols[1])
            c_val, c_bad = parse_num(cols[2])
            rs_val, _ = parse_num(cols[3])
            cr_val, _ = parse_num(cols[4])
            go_val, _ = parse_num(cols[5])
            rows.append({
                "name": name,
                "suffix": suffix,
                "doc_avant": av,
                "c": c_val,
                "c_bad": c_bad,
                "rust": rs_val,
                "crystal": cr_val,
                "go": go_val,
            })
    if len(rows) != 50:
        raise SystemExit(f"bench-report: expected 50 rows in {path}, found {len(rows)}")
    return rows


def load_ref_rss(exact_dir):
    """Load ru_maxrss (in MB) per task for C (Clang), C (GCC), Rust, Crystal, Go."""
    langs = {
        "C (Clang)": "c_clang.tsv",
        "C (GCC)": "c_gcc.tsv",
        "Rust": "rust.tsv",
        "Crystal": "crystal.tsv",
        "Go": "go.tsv",
    }
    by_task = {}
    for label, fn in langs.items():
        p = os.path.join(exact_dir, fn)
        if not os.path.isfile(p):
            continue
        with open(p, encoding="utf-8") as f:
            header = f.readline().strip().split("\t")
            idx_task = header.index("task")
            idx_rss = header.index("maxrss_kb")
            for line in f:
                parts = line.rstrip("\n").split("\t")
                if len(parts) <= idx_rss:
                    continue
                t = parts[idx_task]
                mb = float(parts[idx_rss]) / 1024.0
                by_task.setdefault(t, {})[label] = mb
    return by_task


def compute_metrics(summary, ref_rows, ref_rss):
    av_by_name = {t["name"]: t for t in summary["tasks"]}
    entries = []
    wins = 0
    mults_vs_best5 = []
    mults_vs_best_other = []

    for r in ref_rows:
        name = r["name"]
        av = av_by_name[name]
        w_av = float(av["med_wall_s"])
        m_av = float(av["med_rss_mb"])

        others = [
            ("Rust", r["rust"]),
            ("Crystal", r["crystal"]),
            ("Go", r["go"]),
        ]
        if not r["c_bad"]:
            others.append(("C (Clang)", r["c"]))
        best_other_lang, best_other_w = min(others, key=lambda x: x[1])
        all5 = others + [("Avant", w_av)]
        best5_lang, best5_w = min(all5, key=lambda x: x[1])
        if best5_lang == "Avant":
            wins += 1

        time_mult_best5 = w_av / best5_w
        time_mult_other = w_av / best_other_w
        time_delta = w_av - best_other_w
        mults_vs_best5.append(time_mult_best5)
        mults_vs_best_other.append(time_mult_other)

        rss_map = ref_rss.get(name, {})
        if rss_map:
            best_rss_lang, best_rss_mb = min(rss_map.items(), key=lambda x: x[1])
            mem_mult = m_av / best_rss_mb
            mem_delta = m_av - best_rss_mb
        else:
            best_rss_lang, best_rss_mb, mem_mult, mem_delta = "?", 0.0, 0.0, 0.0

        entries.append({
            "name": name,
            "suffix": r["suffix"],
            "w_av": w_av,
            "m_av": m_av,
            "c": r["c"],
            "c_bad": r["c_bad"],
            "rust": r["rust"],
            "crystal": r["crystal"],
            "go": r["go"],
            "best_other_lang": best_other_lang,
            "best_other_w": best_other_w,
            "best5_lang": best5_lang,
            "best5_w": best5_w,
            "time_mult_best5": time_mult_best5,
            "time_mult_other": time_mult_other,
            "time_delta": time_delta,
            "best_rss_lang": best_rss_lang,
            "best_rss_mb": best_rss_mb,
            "mem_mult": mem_mult,
            "mem_delta": mem_delta,
            "rss_map": rss_map,
        })

    stats = {
        "total_wall_s": round(sum(e["w_av"] for e in entries), 3),
        "avg_rss_mb": round(sum(e["m_av"] for e in entries) / len(entries), 2),
        "total_compile_s": round(float(summary["total_compile_s"]), 3),
        "wins": wins,
        "med_mult_best5": statistics.median(mults_vs_best5),
        "med_mult_other": statistics.median(mults_vs_best_other),
        "max_mult_best5": max(mults_vs_best5),
    }
    return entries, stats


def print_four_tables(summary, entries, stats, top_n=10):
    print(f"# LangArena 4-Table Diagnostic Report — {summary['version']} ({summary['date']})")
    print()
    print(f"- **Total wall (50 tasks, 5r median):** {stats['total_wall_s']:.3f} s")
    print(f"- **Average peak RSS:** {stats['avg_rss_mb']:.2f} MB")
    print(f"- **Total compile time (50 tasks):** {stats['total_compile_s']:.3f} s")
    print(f"- **Wins (Avant fastest of 5):** {stats['wins']} / 50")
    print(f"- **Median task vs. best of 5:** {stats['med_mult_best5']:.2f}× (max {stats['max_mult_best5']:.2f}×)")
    print(f"- **Median task vs. best non-Avant:** {stats['med_mult_other']:.2f}×")
    print()

    print("## Table 1 — Worst Time Multiplier (Avant ÷ Best non-Avant, descending)")
    print()
    print("| # | Task | Avant (s) | Best Ref (s) | Multiplier | Delta (s) |")
    print("| ---: | --- | ---: | ---: | ---: | ---: |")
    t1 = sorted(entries, key=lambda e: e["time_mult_other"], reverse=True)
    for i, e in enumerate(t1[:top_n], 1):
        print(f"| {i} | `{e['name']}` | {e['w_av']:.3f} | {e['best_other_w']:.3f} ({e['best_other_lang']}) | **{e['time_mult_other']:.2f}×** | {e['time_delta']:+.3f} |")
    print()

    print("## Table 2 — Worst Absolute Time Delta (Avant − Best non-Avant, descending)")
    print()
    print("| # | Task | Avant (s) | Best Ref (s) | Delta (s) | Multiplier |")
    print("| ---: | --- | ---: | ---: | ---: | ---: |")
    t2 = sorted(entries, key=lambda e: e["time_delta"], reverse=True)
    for i, e in enumerate(t2[:top_n], 1):
        print(f"| {i} | `{e['name']}` | {e['w_av']:.3f} | {e['best_other_w']:.3f} ({e['best_other_lang']}) | **{e['time_delta']:+.3f}** | {e['time_mult_other']:.2f}× |")
    print()

    print("## Table 3 — Worst Memory Multiplier (Avant RSS ÷ Best Ref RSS, descending)")
    print()
    print("| # | Task | Avant RSS (MB) | Best Ref RSS (MB) | Multiplier | Delta (MB) |")
    print("| ---: | --- | ---: | ---: | ---: | ---: |")
    t3 = sorted(entries, key=lambda e: e["mem_mult"], reverse=True)
    for i, e in enumerate(t3[:top_n], 1):
        print(f"| {i} | `{e['name']}` | {e['m_av']:.1f} | {e['best_rss_mb']:.1f} ({e['best_rss_lang']}) | **{e['mem_mult']:.2f}×** | {e['mem_delta']:+.1f} |")
    print()

    print("## Table 4 — Worst Absolute Memory Delta (Avant RSS − Best Ref RSS, descending)")
    print()
    print("| # | Task | Avant RSS (MB) | Best Ref RSS (MB) | Delta (MB) | Multiplier |")
    print("| ---: | --- | ---: | ---: | ---: | ---: |")
    t4 = sorted(entries, key=lambda e: e["mem_delta"], reverse=True)
    for i, e in enumerate(t4[:top_n], 1):
        print(f"| {i} | `{e['name']}` | {e['m_av']:.1f} | {e['best_rss_mb']:.1f} ({e['best_rss_lang']}) | **{e['mem_delta']:+.1f}** | {e['mem_mult']:.2f}× |")


def update_benchmarks_md(entries, stats):
    text = open(BENCHMARKS_MD, encoding="utf-8").read()
    lines = text.splitlines(keepends=True)

    # Replace the 50-row LangArena per-task table
    start = None
    end = None
    for i, line in enumerate(lines):
        if line.strip() == "| Task | Avant | C | Rust | Crystal | Go |":
            start = i + 2
            continue
        if start is not None and end is None and not line.strip().startswith("|"):
            end = i
            break
    if start is None or end is None:
        raise SystemExit("bench-report: could not locate 50-row table in BENCHMARKS.md")

    new_rows = []
    for e in entries:
        label = f"`{e['name']}`" + (f" {e['suffix']}" if e["suffix"] else "")
        vals = [
            ("Avant", e["w_av"], False),
            ("C", e["c"], e["c_bad"]),
            ("Rust", e["rust"], False),
            ("Crystal", e["crystal"], False),
            ("Go", e["go"], False),
        ]
        valid = [v for _, v, bad in vals if not bad]
        best = min(valid)
        cells = []
        for _, v, bad in vals:
            s = f"{v:.3f}"
            if bad:
                s = f"{s} ‡"
            elif abs(v - best) < 1e-9:
                s = f"**{s}**"
            cells.append(s)
        new_rows.append(f"| {label} | " + " | ".join(cells) + " |\n")

    lines[start:end] = new_rows
    updated = "".join(lines)

    # Update the "Where Avant loses" summary line and worst-time table
    losers = sorted([e for e in entries if e["time_mult_best5"] > 1.0], key=lambda e: e["time_mult_best5"], reverse=True)
    worst_time_lines = [
        f"Avant is the fastest of these five on {stats['wins']} of 50 tasks (median task {stats['med_mult_best5']:.2f}× the best of the five, {stats['med_mult_other']:.2f}× the best non-Avant, no task more than {stats['max_mult_best5']:.2f}× behind). The worst by time:\n",
        "\n",
        "| Task | Avant (s) | Best (s) | Behind by |\n",
        "| --- | ---: | ---: | ---: |\n",
    ]
    for e in losers[:8]:
        worst_time_lines.append(f"| `{e['name']}` | {e['w_av']:.3f} | {e['best_other_w']:.3f} ({e['best_other_lang']}) | {e['time_mult_best5']:.2f}× |\n")

    pat = re.compile(
        r"Avant is the fastest of these five on .*?\n\n\| Task \| Avant \(s\) \| Best \(s\) \| Behind by \|\n\| --- \| ---: \| ---: \| ---: \|\n(?:\| `[^`]+` \|[^\n]*\n)+",
        re.S,
    )
    if not pat.search(updated):
        raise SystemExit("bench-report: could not locate worst-time table in BENCHMARKS.md")
    updated = pat.sub("".join(worst_time_lines), updated, count=1)

    with open(BENCHMARKS_MD, "w", encoding="utf-8") as f:
        f.write(updated)
    print(f"Updated {BENCHMARKS_MD}: 50 per-task rows + worst-time table ({stats['total_wall_s']:.3f} s, {stats['wins']}/50 wins).")


def check_consistency(summary, ref_rows, stats):
    errors = []
    want_total = f"{stats['total_wall_s']:.3f}"
    want_compile = f"{stats['total_compile_s']:.3f}"
    ver = summary["version"].lstrip("v")

    # 1. Check BENCHMARKS.md headline vs 50-row sum vs summary_5r.json
    bm = open(BENCHMARKS_MD, encoding="utf-8").read()
    doc_sum = round(sum(r["doc_avant"] for r in ref_rows), 3)
    if abs(doc_sum - stats["total_wall_s"]) > 0.005:
        errors.append(f"BENCHMARKS.md 50-row sum ({doc_sum:.3f} s) != summary_5r.json ({want_total} s)")
    if f"| Avant | **{want_total}** |" not in bm:
        errors.append(f"BENCHMARKS.md headline row does not contain '| Avant | **{want_total}** |'")
    if f"release {ver}" not in bm:
        errors.append(f"BENCHMARKS.md does not mention 'release {ver}'")
    if f"total compile time {want_compile} s" not in bm:
        errors.append(f"BENCHMARKS.md does not contain 'total compile time {want_compile} s'")

    # 2. Check README.md headline
    rm = open(README_MD, encoding="utf-8").read()
    if f"| Avant | **{want_total}** |" not in rm:
        errors.append(f"README.md headline row does not contain '| Avant | **{want_total}** |'")
    if f"Avant {ver}" not in rm:
        errors.append(f"README.md does not mention 'Avant {ver}'")

    # 3. Check CHANGELOG.md latest release section
    cl = open(CHANGELOG_MD, encoding="utf-8").read()
    m = re.search(rf"## {re.escape(ver)} - [^\n]+\n(.*?)(?=\n## |\Z)", cl, re.S)
    if not m:
        errors.append(f"CHANGELOG.md missing section '## {ver} - ...'")
    else:
        sec = m.group(1)
        if f"{want_total} s" not in sec:
            errors.append(f"CHANGELOG.md ## {ver} does not contain '{want_total} s'")
        if f"{want_compile} s" not in sec:
            errors.append(f"CHANGELOG.md ## {ver} does not contain '{want_compile} s'")

    if errors:
        print("BENCHMARK CONSISTENCY CHECK FAIL:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    print(f"BENCHMARK CONSISTENCY CHECK PASS: {summary['version']} ({want_total} s, 50-row sum {doc_sum:.3f} s, compile {want_compile} s, {stats['wins']}/50 wins)")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--results", required=True, help="Release results directory (containing langarena/summary_5r.json)")
    ap.add_argument("--ref-exact", default=DEFAULT_REF_EXACT, help="Directory with reference exact/*.tsv RSS files")
    ap.add_argument("--tables", action="store_true", help="Print the 4 worst-case tables")
    ap.add_argument("--top", type=int, default=10, help="Rows per worst-case table (default 10)")
    ap.add_argument("--update-benchmarks", action="store_true", help="Regenerate 50-row table and worst-time table in BENCHMARKS.md")
    ap.add_argument("--check", action="store_true", help="Verify cross-document benchmark consistency")
    args = ap.parse_args()

    sum_path = os.path.join(args.results, "langarena", "summary_5r.json")
    summary = json.load(open(sum_path, encoding="utf-8"))
    ref_rows = parse_benchmarks_ref_times(BENCHMARKS_MD)
    ref_rss = load_ref_rss(args.ref_exact)
    entries, stats = compute_metrics(summary, ref_rows, ref_rss)

    if args.tables:
        print_four_tables(summary, entries, stats, top_n=args.top)
    if args.update_benchmarks:
        update_benchmarks_md(entries, stats)
        ref_rows = parse_benchmarks_ref_times(BENCHMARKS_MD)
    if args.check:
        sys.exit(check_consistency(summary, ref_rows, stats))


if __name__ == "__main__":
    main()
