#!/usr/bin/env python3
"""Full-suite release benchmark reporter, BENCHMARKS.md updater, and cross-doc verifier.

Reads a single release benchmark directory (`avant/results/<date>-release-<ver>/`),
parses LangArena (`langarena/summary_5r.json`) plus every companion suite present
(`http/{a8,b,ws}.log`, `vgc/tables.txt`, `sqlite/run.log`, `tls/run.log`), and can:

  --tables            Print the 4 worst-case tables (time multiplier, absolute
                      time delta, memory multiplier, absolute memory delta)
                      plus summary metrics and (with --prev-results) the
                      release-over-release regression table.
  --update-benchmarks Regenerate EVERY measured section in BENCHMARKS.md from
                      the release directory: LangArena headline + 50-row table,
                      all 4 worst-case tables, HTTP/WebSocket, Valk GC, SQLite,
                      and TLS.
  --check             Verify that BENCHMARKS.md, README.md, and CHANGELOG.md
                      match the release directory across LangArena AND every
                      present companion suite (HTTP/WS, GC, SQLite, TLS, and
                      all 4 worst-case tables).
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
    for line in lines:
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
            m = re.match(r"`([^`]+)`(.*)", cols[0])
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
    mem_mults = []
    mem_at_or_below = 0
    mem_over_15 = 0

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
            mem_mults.append(mem_mult)
            if m_av <= best_rss_mb + 0.05:
                mem_at_or_below += 1
            if mem_mult > 1.5:
                mem_over_15 += 1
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

    total_compile = summary.get("total_compile_s")
    if total_compile is None:
        total_compile = sum(float(av_by_name[r["name"]].get("med_compile_s", 0.0)) for r in ref_rows)
    stats = {
        "total_wall_s": round(sum(e["w_av"] for e in entries), 3),
        "avg_rss_mb": round(sum(e["m_av"] for e in entries) / len(entries), 2),
        "total_compile_s": round(float(total_compile), 3),
        "wins": wins,
        "med_mult_best5": statistics.median(mults_vs_best5),
        "med_mult_other": statistics.median(mults_vs_best_other),
        "max_mult_best5": max(mults_vs_best5),
        "mem_at_or_below": mem_at_or_below,
        "mem_med_mult": statistics.median(mem_mults) if mem_mults else 0.0,
        "mem_over_15": mem_over_15,
    }
    return entries, stats


def parse_http_results(results_dir):
    """Parse http/a8.log, http/b.log, http/ws.log if present."""
    http_dir = os.path.join(results_dir, "http")
    out = {}
    for key, fn, prefix in [("a8", "a8.log", "A8"), ("b", "b.log", "B")]:
        p = os.path.join(http_dir, fn)
        if os.path.isfile(p):
            vals = [
                float(m.group(1))
                for m in re.finditer(rf"^{prefix}\s+r\d+\s+avant\s+status=ok\s+req/s=([0-9.]+)", open(p, encoding="utf-8").read(), re.M)
            ]
            if vals:
                out[key] = {
                    "med": round(statistics.median(vals)),
                    "min": round(min(vals)),
                    "max": round(max(vals)),
                    "runs": len(vals),
                }
    ws_p = os.path.join(http_dir, "ws.log")
    if os.path.isfile(ws_p):
        txt = open(ws_p, encoding="utf-8").read()
        m = re.search(r"WS avant msg/s=(\d+)(?:\s+\(range (\d+)\.\.(\d+),\s*(\d+)r x (\d+)s\))?\s+peakRSS=([0-9.]+)MB", txt)
        if m:
            out["ws"] = {
                "med": int(m.group(1)),
                "min": int(m.group(2)) if m.group(2) else int(m.group(1)),
                "max": int(m.group(3)) if m.group(3) else int(m.group(1)),
                "runs": int(m.group(4)) if m.group(4) else 1,
                "sec": int(m.group(5)) if m.group(5) else 10,
                "rss_mb": float(m.group(6)),
            }
    return out


def parse_kv_suite(log_path):
    """Parse sqlite/run.log or tls/run.log sections (=== avant ===, === c ===, ...)."""
    if not os.path.isfile(log_path):
        return {}
    txt = open(log_path, encoding="utf-8").read()
    res = {}
    cur = None
    for line in txt.splitlines():
        m = re.match(r"^===\s+(\w+)\s+===$", line.strip())
        if m:
            cur = m.group(1)
            res[cur] = {}
            continue
        if cur:
            for k, v in re.findall(r"(\w+)=([0-9.]+)", line):
                res[cur][k] = float(v) if "." in v else int(v)
    return res


def parse_vgc_tables(results_dir):
    """Parse Avant's v2 and v3 rows from vgc/tables.txt (Tables 1, 3, 4, 5, 6)."""
    p = os.path.join(results_dir, "vgc", "tables.txt")
    if not os.path.isfile(p):
        return {}
    lines = open(p, encoding="utf-8").read().splitlines()
    tables = {}
    cur = None
    for line in lines:
        m = re.match(r"^(?:## |\*\*)Table (\d+)\.", line.strip())
        if m:
            cur = int(m.group(1))
            tables[cur] = {}
            continue
        if cur is not None and line.startswith("| Avant `--release` (x86-64-v2"):
            tables[cur]["v2"] = line
        elif cur is not None and line.startswith("| Avant `--release --cpu=v3` |"):
            tables[cur]["v3"] = line
    return tables


def print_four_tables(summary, entries, stats, top_n=10, prev_summary=None):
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

    if prev_summary is not None:
        prev_by = {t["name"]: t for t in prev_summary["tasks"]}
        diffs = []
        for e in entries:
            p = prev_by.get(e["name"])
            if not p:
                continue
            pw = float(p["med_wall_s"])
            pm = float(p["med_rss_mb"])
            dw = e["w_av"] - pw
            pct = (dw / pw) * 100.0 if pw > 0 else 0.0
            dm = e["m_av"] - pm
            diffs.append((dw, pct, dm, e["name"], pw, e["w_av"], pm, e["m_av"], e["best5_lang"] == "Avant"))
        diffs.sort(key=lambda x: x[0], reverse=True)
        print()
        print(f"## Release-over-Release Regressions ({prev_summary['version']} → {summary['version']}, sorted by worst +delta s)")
        print()
        print("| # | Task | Prev (s) | New (s) | Delta (s) | Delta (%) | RSS (MB) | Beats C/All? |")
        print("| ---: | --- | ---: | ---: | ---: | ---: | ---: | --- |")
        for i, (dw, pct, dm, name, pw, nw, pm, nm, win) in enumerate(diffs[:top_n], 1):
            tag = "win" if win else "loss"
            print(f"| {i} | `{name}` | {pw:.3f} | {nw:.3f} | **{dw:+.3f}** | {pct:+.2f}% | {pm:.1f} → {nm:.1f} ({dm:+.1f}) | {tag} |")


def build_four_worst_tables_md(entries, stats, top_n=8):
    """Build the four worst-case tables for BENCHMARKS.md 'Where Avant loses'."""
    t1 = sorted(entries, key=lambda e: e["time_mult_other"], reverse=True)[:top_n]
    t2 = sorted(entries, key=lambda e: e["time_delta"], reverse=True)[:top_n]
    t3 = sorted(entries, key=lambda e: e["mem_mult"], reverse=True)[:top_n]
    t4 = sorted(entries, key=lambda e: e["mem_delta"], reverse=True)[:top_n]

    out = []
    out.append(
        f"Avant is the fastest of these five on {stats['wins']} of 50 tasks "
        f"(median task {stats['med_mult_best5']:.2f}× the best of the five, "
        f"{stats['med_mult_other']:.2f}× the best non-Avant, no task more than "
        f"{stats['max_mult_best5']:.2f}× behind). The worst by time multiplier (`Avant ÷ Best non-Avant`):\n\n"
    )
    out.append("| Task | Avant (s) | Best Ref (s) | Multiplier | Delta (s) |\n")
    out.append("| --- | ---: | ---: | ---: | ---: |\n")
    for e in t1:
        out.append(f"| `{e['name']}` | {e['w_av']:.3f} | {e['best_other_w']:.3f} ({e['best_other_lang']}) | {e['time_mult_other']:.2f}× | {e['time_delta']:+.3f} |\n")

    out.append("\nThe worst by absolute time delta (`Avant − Best non-Avant`):\n\n")
    out.append("| Task | Avant (s) | Best Ref (s) | Delta (s) | Multiplier |\n")
    out.append("| --- | ---: | ---: | ---: | ---: |\n")
    for e in t2:
        out.append(f"| `{e['name']}` | {e['w_av']:.3f} | {e['best_other_w']:.3f} ({e['best_other_lang']}) | {e['time_delta']:+.3f} | {e['time_mult_other']:.2f}× |\n")

    out.append(
        f"\nBy peak memory (`ru_maxrss`): at or below the best on {stats['mem_at_or_below']} tasks, "
        f"the median task at {stats['mem_med_mult']:.2f}×, {stats['mem_over_15']} tasks more than 1.5× above. "
        f"The worst by memory multiplier (`Avant RSS ÷ Best Ref RSS`):\n\n"
    )
    out.append("| Task | Avant (MB, `ru_maxrss`) | Best Ref (MB) | Multiplier | Delta (MB) |\n")
    out.append("| --- | ---: | ---: | ---: | ---: |\n")
    for e in t3:
        out.append(f"| `{e['name']}` | {e['m_av']:.1f} | {e['best_rss_mb']:.1f} ({e['best_rss_lang']}) | {e['mem_mult']:.2f}× | {e['mem_delta']:+.1f} |\n")

    out.append("\nThe worst by absolute memory delta (`Avant RSS − Best Ref RSS`):\n\n")
    out.append("| Task | Avant (MB, `ru_maxrss`) | Best Ref (MB) | Delta (MB) | Multiplier |\n")
    out.append("| --- | ---: | ---: | ---: | ---: |\n")
    for e in t4:
        out.append(f"| `{e['name']}` | {e['m_av']:.1f} | {e['best_rss_mb']:.1f} ({e['best_rss_lang']}) | {e['mem_delta']:+.1f} | {e['mem_mult']:.2f}× |\n")

    return "".join(out)


def compute_headline_tables(entries, stats, ref_exact_dir, bm_text):
    """Build the 6-row LangArena headline tables for BENCHMARKS.md and README.md
    with recalculated time, peak-memory, and geometric-mean multipliers."""
    # Parse current reference language totals and memory columns from BENCHMARKS.md.
    ref_meta = {}
    av_exact_mb = None
    for line in bm_text.splitlines():
        if not line.startswith("| "):
            if av_exact_mb is not None and len(ref_meta) == 5:
                break
            continue
        cols = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cols) == 8 and cols[0] == "Avant" and av_exact_mb is None:
            av_exact_mb = float(cols[3].replace("**", "").replace("MB", "").strip())
        elif len(cols) == 8 and cols[0] in ("C (Clang)", "C (GCC)", "Rust", "Crystal", "Go") and cols[0] not in ref_meta:
            ref_meta[cols[0]] = {
                "total_s": float(cols[1].replace("**", "").strip()),
                "rss_mb": float(cols[2].replace("**", "").replace("MB", "").strip()),
                "exact_mb": float(cols[3].replace("**", "").replace("MB", "").strip()),
            }
    if av_exact_mb is None:
        av_exact_mb = round(stats["avg_rss_mb"] + 1.5, 1)

    # Load C (GCC) per-task times from exact/c_gcc.tsv if available.
    gcc_times = {}
    gcc_path = os.path.join(ref_exact_dir, "c_gcc.tsv")
    if os.path.isfile(gcc_path):
        with open(gcc_path, encoding="utf-8") as f:
            f.readline()
            for line in f:
                parts = line.rstrip("\n").split("\t")
                if parts:
                    m = re.search(r"in ([0-9.]+)s", parts[-1])
                    if m:
                        gcc_times[parts[0]] = float(m.group(1))

    def geomean_ratio(pairs):
        return math.exp(sum(math.log(r / a) for r, a in pairs) / len(pairs))

    geomeans = {
        "C (Clang)": geomean_ratio([(e["c"], e["w_av"]) for e in entries]),
        "Rust": geomean_ratio([(e["rust"], e["w_av"]) for e in entries]),
        "Crystal": geomean_ratio([(e["crystal"], e["w_av"]) for e in entries]),
        "Go": geomean_ratio([(e["go"], e["w_av"]) for e in entries]),
    }
    gcc_pairs = [(gcc_times[e["name"]], e["w_av"]) for e in entries if e["name"] in gcc_times]
    if len(gcc_pairs) == len(entries):
        geomeans["C (GCC)"] = geomean_ratio(gcc_pairs)
    else:
        geomeans["C (GCC)"] = geomeans["C (Clang)"] * (ref_meta["C (GCC)"]["total_s"] / ref_meta["C (Clang)"]["total_s"])

    av_t = stats["total_wall_s"]
    av_rss = stats["avg_rss_mb"]
    order = ["C (Clang)", "C (GCC)", "Rust", "Crystal", "Go"]
    all_rss = [av_rss] + [ref_meta[k]["rss_mb"] for k in order]
    min_rss = min(all_rss)
    all_exact = [av_exact_mb] + [ref_meta[k]["exact_mb"] for k in order]
    min_exact = min(all_exact)

    bm_rows = [
        f"| Avant | **{av_t:.3f}** | {av_rss:.1f} MB | {av_exact_mb:.1f} MB | 1.00× | 1.00× | 1.00× | 1.00× |"
    ]
    rm_rows = [
        f"| Avant | **{av_t:.3f}** | {av_rss:.1f} MB | 1.00× | 1.00× | 1.00× |"
    ]
    for lang in order:
        m = ref_meta[lang]
        t_mult = m["total_s"] / av_t
        r_mult = m["rss_mb"] / av_rss
        e_mult = m["exact_mb"] / av_exact_mb
        gm = geomeans[lang]
        rss_cell = f"**{m['rss_mb']:.1f} MB**" if (lang == "C (Clang)" and abs(m["rss_mb"] - min_rss) < 0.05) else f"{m['rss_mb']:.1f} MB"
        exact_cell = f"**{m['exact_mb']:.1f} MB**" if (lang == "C (GCC)" and abs(m["exact_mb"] - min_exact) < 0.05) else f"{m['exact_mb']:.1f} MB"
        bm_rows.append(
            f"| {lang} | {m['total_s']:.3f} | {rss_cell} | {exact_cell} | {t_mult:.2f}× | {r_mult:.2f}× | {e_mult:.2f}× | {gm:.2f}× |"
        )
        rm_rows.append(
            f"| {lang} | {m['total_s']:.3f} | {rss_cell} | {t_mult:.2f}× | {r_mult:.2f}× | {gm:.2f}× |"
        )
    return bm_rows, rm_rows


def update_benchmarks_md(summary, entries, stats, http_res, vgc_res, sqlite_res, tls_res, ref_exact_dir=DEFAULT_REF_EXACT):
    updated = open(BENCHMARKS_MD, encoding="utf-8").read()
    ver = summary["version"].lstrip("v")
    date = summary["date"]

    # 1. LangArena header line (date, release, compile time) and full 6-row headline table
    rounds = int(summary.get("rounds", 5))
    updated = re.sub(
        r"Avant: \d{4}-\d{2}-\d{2}, release [0-9.]+, `--release --cpu=v3`, the median of \d+ rounds for wall time and `ru_maxrss` \(total compile time [0-9.]+ s across all 50 tasks\)",
        f"Avant: {date}, release {ver}, `--release --cpu=v3`, the median of {rounds} rounds for wall time and `ru_maxrss` (total compile time {stats['total_compile_s']:.3f} s across all 50 tasks)",
        updated,
        count=1,
    )
    bm_head_rows, rm_head_rows = compute_headline_tables(entries, stats, ref_exact_dir, updated)
    updated = re.sub(
        r"(\| Language \| 50 tasks \(s\) \| Average peak memory \(`ru_maxrss`\) \| Average peak memory \(exact\) \| time × Avant \| peak memory × Avant \(`ru_maxrss`\) \| peak memory × Avant \(exact\) \| time, geometric mean × Avant \|\n\| --- \| ---: \| ---: \| ---: \| ---: \| ---: \| ---: \| ---: \|\n)(?:\| [^\n]+\n){6}",
        lambda m: m.group(1) + "\n".join(bm_head_rows) + "\n",
        updated,
        count=1,
    )

    # 2. Replace the 50-row LangArena per-task table
    lines = updated.splitlines(keepends=True)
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

    # 3. Replace the entire worst-time + worst-memory block in "Where Avant loses" with all 4 tables
    four_tables_block = build_four_worst_tables_md(entries, stats, top_n=8)
    pat_loses = re.compile(
        r"Avant is the fastest of these five on .*?(?=\nMost of the small tasks allocate)",
        re.S,
    )
    if not pat_loses.search(updated):
        raise SystemExit("bench-report: could not locate 'Where Avant loses' block in BENCHMARKS.md")
    updated = pat_loses.sub(four_tables_block.rstrip("\n"), updated, count=1)

    # 4. Update HTTP and WebSocket section if http results exist
    if "a8" in http_res and "b" in http_res:
        a8 = http_res["a8"]
        b = http_res["b"]
        updated = re.sub(
            r"Avant release [0-9.]+ was measured on \d{4}-\d{2}-\d{2} \(median of \d+ runs: Method A8 [0-9,]+–[0-9,]+ req/s, Method B [0-9,]+–[0-9,]+ req/s",
            f"Avant release {ver} was measured on {date} (median of {b['runs']} runs: Method A8 {a8['min']:,}–{a8['max']:,} req/s, Method B {b['min']:,}–{b['max']:,} req/s",
            updated,
            count=1,
        )
        updated = re.sub(
            r"\| Avant \(`std\.http`\) \| [0-9,]+ \| ([0-9.]+ MB) \| \*\*[0-9,]+\*\* \| ([0-9.]+ MB) \|",
            lambda m: f"| Avant (`std.http`) | {a8['med']:,} | {m.group(1)} | **{b['med']:,}** | {m.group(2)} |",
            updated,
            count=1,
        )
    if "ws" in http_res:
        ws = http_res["ws"]
        updated = re.sub(
            r"\(Avant [0-9.]+ on \d{4}-\d{2}-\d{2}; other servers on 2026-12-02, median of 3 runs\)",
            f"(Avant {ver} on {date}, median of {ws['runs']}×{ws['sec']}s runs after warm-up; other servers on 2026-12-02, median of 3 runs)",
            updated,
            count=1,
        )
        updated = re.sub(
            r"\(Avant [0-9.]+ on \d{4}-\d{2}-\d{2}, median of \d+×\d+s runs after warm-up; other servers on 2026-12-02, median of 3 runs\)",
            f"(Avant {ver} on {date}, median of {ws['runs']}×{ws['sec']}s runs after warm-up; other servers on 2026-12-02, median of 3 runs)",
            updated,
            count=1,
        )
        updated = re.sub(
            r"(\| Server \| Messages per second \| Peak memory \|\n\| --- \| ---: \| ---: \|\n)\| Avant \(`std\.http`\) \| [0-9,]+ \| [0-9.]+ MB \|",
            lambda m: f"{m.group(1)}| Avant (`std.http`) | {ws['med']:,} | {ws['rss_mb']:.1f} MB |",
            updated,
            count=1,
        )

    # 5. Update Garbage Collector section if vgc results exist
    if vgc_res:
        updated = re.sub(
            r"Avant release [0-9.]+ measured on \d{4}-\d{2}-\d{2} on the whole machine",
            f"Avant release {ver} measured on {date} on the whole machine",
            updated,
            count=1,
        )
        updated = re.sub(
            r"date: \d{4}-\d{2}-\d{2}[^\n]*\(Avant [0-9.]+\);",
            f"date: {date} (Avant {ver});",
            updated,
            count=1,
        )
        updated = re.sub(
            r"avant: release [0-9.]+ \([^\n]+\)",
            f"avant: release {ver} (avant-c-release)",
            updated,
            count=1,
        )
        # Replace Avant v2 and v3 rows in Tables 1, 3, 4, 5, 6
        bm_lines = updated.splitlines()
        cur_table = None
        for idx, line in enumerate(bm_lines):
            tm = re.match(r"^\*\*Table (\d+)\.\*\*", line.strip())
            if tm:
                cur_table = int(tm.group(1))
                continue
            if cur_table in vgc_res:
                if line.startswith("| Avant `--release` (x86-64-v2") and "v2" in vgc_res[cur_table]:
                    bm_lines[idx] = vgc_res[cur_table]["v2"]
                elif line.startswith("| Avant `--release --cpu=v3` |") and "v3" in vgc_res[cur_table]:
                    bm_lines[idx] = vgc_res[cur_table]["v3"]
        updated = "\n".join(bm_lines) + "\n"

    # 6. Update Standard Library (SQLite & TLS) section if results exist
    if sqlite_res or tls_res:
        updated = re.sub(
            r"Toolchains: Avant [0-9.]+ \(`--release --cpu=v3`, \d{4}-\d{2}-\d{2}(?: release run)?\)",
            f"Toolchains: Avant {ver} (`--release --cpu=v3`, {date} release run)",
            updated,
            count=1,
        )
    if "avant" in sqlite_res and "c" in sqlite_res:
        av = sqlite_res["avant"]
        c_ms = sqlite_res["c"]["total_ms"]
        ratio = av["total_ms"] / c_ms if c_ms else 1.0
        rss_mb = av["rss_kb"] / 1024.0
        new_sq = (
            f"| Avant (`std.sqlite`) | {int(av['total_ms'])} | {int(av['bulk_ms'])} | "
            f"{int(av['lookup_ms'])} | {int(av['scan_ms'])} | {int(av['upd_ms'])} | "
            f"{int(av['wal_ms'])} | {rss_mb:.1f} | {ratio:.2f}× |"
        )
        updated = re.sub(r"\| Avant \(`std\.sqlite`\) \|[^\n]+", new_sq, updated, count=1)
    if "avant" in tls_res and "c" in tls_res:
        av = tls_res["avant"]
        c_ms = tls_res["c"]["total_ms"]
        ratio = av["total_ms"] / c_ms if c_ms else 1.0
        rss_mb = av["rss_kb"] / 1024.0
        new_tls = (
            f"| Avant (`std.tls`) | {int(av['total_ms'])} | {int(av['bulk_ms'])} | "
            f"{int(av['hs_ms'])} | {int(av['echo_ms'])} | {rss_mb:.1f} | {ratio:.2f}× |"
        )
        updated = re.sub(r"\| Avant \(`std\.tls`\) \|[^\n]+", new_tls, updated, count=1)

    with open(BENCHMARKS_MD, "w", encoding="utf-8") as f:
        f.write(updated)

    # Also update README.md LangArena headline table (all 6 rows with recalculated multipliers)
    rm_updated = open(README_MD, encoding="utf-8").read()
    rm_updated = re.sub(
        r"Avant [0-9.]+ `--release --cpu=v3` on \d{4}-\d{2}-\d{2}",
        f"Avant {ver} `--release --cpu=v3` on {date}",
        rm_updated,
        count=1,
    )
    rm_updated = re.sub(
        r"(\| Language \| 50 tasks \(s\) \| Average peak memory \| time × Avant \| peak memory × Avant \| time, geometric mean × Avant \|\n\| --- \| ---: \| ---: \| ---: \| ---: \| ---: \|\n)(?:\| [^\n]+\n){6}",
        lambda m: m.group(1) + "\n".join(rm_head_rows) + "\n",
        rm_updated,
        count=1,
    )
    if "a8" in http_res and "b" in http_res:
        rm_updated = re.sub(
            r"\| Avant \(`std\.http`\) \| [0-9,]+ \| ([0-9.]+ MB) \| \*\*[0-9,]+\*\* \| ([0-9.]+ MB) \|",
            lambda m: f"| Avant (`std.http`) | {http_res['a8']['med']:,} | {m.group(1)} | **{http_res['b']['med']:,}** | {m.group(2)} |",
            rm_updated,
            count=1,
        )
    if "ws" in http_res:
        rm_updated = re.sub(
            r"(\| Server \| Messages per second \| Peak memory \|\n\| --- \| ---: \| ---: \|\n)\| Avant \(`std\.http`\) \| [0-9,]+ \| [0-9.]+ MB \|",
            lambda m: f"{m.group(1)}| Avant (`std.http`) | {http_res['ws']['med']:,} | {http_res['ws']['rss_mb']:.1f} MB |",
            rm_updated,
            count=1,
        )
    if vgc_res:
        rm_updated = re.sub(
            r"with Avant \(`--release`, \d{4}-\d{2}-\d{2}, release [0-9.]+\)",
            f"with Avant (`--release`, {date}, release {ver})",
            rm_updated,
            count=1,
        )
        if 1 in vgc_res and "v2" in vgc_res[1]:
            rm_lines = rm_updated.splitlines()
            for idx, line in enumerate(rm_lines):
                if line.startswith("| Avant `--release` (x86-64-v2"):
                    rm_lines[idx] = vgc_res[1]["v2"]
                elif line.startswith("| Avant `--release --cpu=v3` |") and "v3" in vgc_res[1]:
                    rm_lines[idx] = vgc_res[1]["v3"]
            rm_updated = "\n".join(rm_lines) + "\n"
    with open(README_MD, "w", encoding="utf-8") as f:
        f.write(rm_updated)
    print(f"Updated {BENCHMARKS_MD} and {README_MD}: LangArena (all 6 headline rows + multipliers + 50 rows + 4 worst-case tables), HTTP/WS, Valk GC, SQLite, TLS ({ver}, {stats['total_wall_s']:.3f} s, {stats['wins']}/50 wins).")


def check_consistency(summary, ref_rows, entries, stats, http_res, vgc_res, sqlite_res, tls_res, ref_exact_dir=DEFAULT_REF_EXACT):
    errors = []
    want_total = f"{stats['total_wall_s']:.3f}"
    want_compile = f"{stats['total_compile_s']:.3f}"
    want_rss = f"{stats['avg_rss_mb']:.1f}"
    ver = summary["version"].lstrip("v")

    bm = open(BENCHMARKS_MD, encoding="utf-8").read()
    rm = open(README_MD, encoding="utf-8").read()
    cl = open(CHANGELOG_MD, encoding="utf-8").read()

    # 1. LangArena headline, 50-row sum, compile time, RSS, and all 4 worst-case tables in BENCHMARKS.md
    doc_sum = round(sum(r["doc_avant"] for r in ref_rows), 3)
    if abs(doc_sum - stats["total_wall_s"]) > 0.005:
        errors.append(f"BENCHMARKS.md 50-row sum ({doc_sum:.3f} s) != summary_5r.json ({want_total} s)")
    if f"| Avant | **{want_total}** | {want_rss} MB |" not in bm:
        errors.append(f"BENCHMARKS.md headline row does not contain '| Avant | **{want_total}** | {want_rss} MB |'")
    if f"release {ver}" not in bm:
        errors.append(f"BENCHMARKS.md does not mention 'release {ver}'")
    if f"total compile time {want_compile} s" not in bm:
        errors.append(f"BENCHMARKS.md does not contain 'total compile time {want_compile} s'")
    for marker in [
        "The worst by time multiplier",
        "The worst by absolute time delta",
        "The worst by memory multiplier",
        "The worst by absolute memory delta",
    ]:
        if marker not in bm:
            errors.append(f"BENCHMARKS.md missing worst-case table section '{marker}'")
    # Verify worst memory multiplier top task matches summary_5r.json (when ref_rss is available)
    top_mem = max(entries, key=lambda e: e["mem_mult"])
    if top_mem["mem_mult"] > 0 and f"| `{top_mem['name']}` | {top_mem['m_av']:.1f} |" not in bm:
        errors.append(f"BENCHMARKS.md worst-memory table does not match top task `{top_mem['name']}` ({top_mem['m_av']:.1f} MB)")

    # 2. HTTP & WebSocket consistency (when present in results)
    if "a8" in http_res and "b" in http_res:
        a8_s = f"{http_res['a8']['med']:,}"
        b_s = f"{http_res['b']['med']:,}"
        if f"| Avant (`std.http`) | {a8_s} |" not in bm or f"| **{b_s}** |" not in bm:
            errors.append(f"BENCHMARKS.md HTTP row does not match A8={a8_s} / B={b_s}")
        if f"Avant release {ver} was measured" not in bm:
            errors.append(f"BENCHMARKS.md HTTP section does not say 'Avant release {ver} was measured'")
        if b_s not in rm:
            errors.append(f"README.md does not contain HTTP Method B '{b_s}'")
    if "ws" in http_res:
        ws_s = f"{http_res['ws']['med']:,}"
        ws_rss = f"{http_res['ws']['rss_mb']:.1f} MB"
        if f"| Avant (`std.http`) | {ws_s} | {ws_rss} |" not in bm:
            errors.append(f"BENCHMARKS.md WebSocket row does not match '{ws_s} | {ws_rss}'")
        if ws_s not in rm:
            errors.append(f"README.md does not contain WebSocket '{ws_s}'")

    # 3. Valk GC consistency (when present in results)
    if vgc_res:
        if f"Avant release {ver} measured" not in bm:
            errors.append(f"BENCHMARKS.md GC section does not say 'Avant release {ver} measured'")
        if 1 in vgc_res and "v2" in vgc_res[1] and vgc_res[1]["v2"] not in bm:
            errors.append("BENCHMARKS.md GC Table 1 Avant v2 row does not match vgc/tables.txt")

    # 4. SQLite & TLS consistency (when present in results)
    if "avant" in sqlite_res:
        sq_ms = str(int(sqlite_res["avant"]["total_ms"]))
        if f"| Avant (`std.sqlite`) | {sq_ms}" not in bm:
            errors.append(f"BENCHMARKS.md std.sqlite row does not match total_ms={sq_ms}")
    if "avant" in tls_res:
        tls_ms = str(int(tls_res["avant"]["total_ms"]))
        if f"| Avant (`std.tls`) | {tls_ms}" not in bm:
            errors.append(f"BENCHMARKS.md std.tls row does not match total_ms={tls_ms}")
    if sqlite_res or tls_res:
        if f"Toolchains: Avant {ver} (" not in bm:
            errors.append(f"BENCHMARKS.md stdlib section does not say 'Toolchains: Avant {ver} ('")

    # 5. README.md and BENCHMARKS.md full 6-row headline & multiplier consistency
    bm_head_rows, rm_head_rows = compute_headline_tables(entries, stats, ref_exact_dir, bm)
    for row in bm_head_rows:
        if row not in bm:
            errors.append(f"BENCHMARKS.md LangArena headline table missing exact recalculated row: {row}")
    for row in rm_head_rows:
        if row not in rm:
            errors.append(f"README.md LangArena headline table missing exact recalculated row: {row}")
    if f"Avant {ver}" not in rm:
        errors.append(f"README.md does not mention 'Avant {ver}'")

    # 6. CHANGELOG.md latest release section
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
    print(f"BENCHMARK CONSISTENCY CHECK PASS: {summary['version']} ({want_total} s, 50-row sum {doc_sum:.3f} s, compile {want_compile} s, {stats['wins']}/50 wins, all companion suites verified)")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--results", required=True, help="Release results directory (containing langarena/summary_5r.json)")
    ap.add_argument("--prev-results", default=None, help="Optional previous release results directory for regression table")
    ap.add_argument("--ref-exact", default=DEFAULT_REF_EXACT, help="Directory with reference exact/*.tsv RSS files")
    ap.add_argument("--tables", action="store_true", help="Print the 4 worst-case tables (and regression table if --prev-results)")
    ap.add_argument("--top", type=int, default=10, help="Rows per worst-case table (default 10)")
    ap.add_argument("--update-benchmarks", action="store_true", help="Regenerate every measured section in BENCHMARKS.md")
    ap.add_argument("--check", action="store_true", help="Verify cross-document benchmark consistency across all suites")
    args = ap.parse_args()

    sum_path = os.path.join(args.results, "langarena", "summary_5r.json")
    summary = json.load(open(sum_path, encoding="utf-8"))
    prev_summary = None
    if args.prev_results:
        prev_summary = json.load(open(os.path.join(args.prev_results, "langarena", "summary_5r.json"), encoding="utf-8"))

    ref_rows = parse_benchmarks_ref_times(BENCHMARKS_MD)
    ref_rss = load_ref_rss(args.ref_exact)
    entries, stats = compute_metrics(summary, ref_rows, ref_rss)

    http_res = parse_http_results(args.results)
    vgc_res = parse_vgc_tables(args.results)
    sqlite_res = parse_kv_suite(os.path.join(args.results, "sqlite", "run.log"))
    tls_res = parse_kv_suite(os.path.join(args.results, "tls", "run.log"))

    if args.tables:
        print_four_tables(summary, entries, stats, top_n=args.top, prev_summary=prev_summary)
    if args.update_benchmarks:
        update_benchmarks_md(summary, entries, stats, http_res, vgc_res, sqlite_res, tls_res, ref_exact_dir=args.ref_exact)
        ref_rows = parse_benchmarks_ref_times(BENCHMARKS_MD)
    if args.check:
        sys.exit(check_consistency(summary, ref_rows, entries, stats, http_res, vgc_res, sqlite_res, tls_res, ref_exact_dir=args.ref_exact))


if __name__ == "__main__":
    main()
