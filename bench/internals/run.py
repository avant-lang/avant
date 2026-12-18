#!/usr/bin/env python3
"""Core Internals benchmark runner (Avant, C Clang, Rust, Go, Crystal).

Builds all five binaries into a temporary directory, runs each case in its own
isolated subprocess (measuring wall time in ms and peak RSS in KB via wait4),
verifies checksum parity across languages (except buf_fmt_f64 which differs in
exact shortest-float formatting rules), and prints comparison tables.

Usage: python3 bench/internals/run.py [--avant BIN] [--rounds N] [--filter SUBSTR]
"""
import argparse, os, shutil, statistics, subprocess, sys, tempfile

CASES = [
    "hash_int_insert", "hash_int_hit", "hash_int_miss", "hash_int_update",
    "hash_int_churn", "hash_int_iter", "hash_str_short_insert",
    "hash_str_short_hit", "hash_str_long_hit",
    "str_find", "str_split", "str_replace", "str_trim", "str_lower",
    "str_join", "str_starts_ends",
    "arr_push_grow", "arr_push_res", "arr_sort_rand", "arr_sort_sorted",
    "arr_sort_rev", "arr_sort_few", "arr_sum", "arr_reverse",
    "buf_push_byte", "buf_push_str", "buf_fmt_i64", "buf_fmt_f64",
]
IGNORE_CHK = {"buf_fmt_f64"}
LANGS = ["avant", "c", "rust", "go", "crystal"]

def run_one(bin_path, case):
    # Use a tiny C helper (or /usr/bin/time) so peak RSS does not inherit
    # Python's own ~12 MB RSS across fork().
    p = subprocess.run(
        ["/usr/bin/time", "-f", "RSS %M", bin_path, case],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False,
    )
    if p.returncode != 0:
        raise RuntimeError(f"{bin_path} {case} failed (rc={p.returncode}): {p.stderr.strip()}")
    out = p.stdout.strip()
    parts = out.split()
    if len(parts) != 4 or parts[0] != "ok":
        raise RuntimeError(f"bad output from {bin_path} {case}: {out!r}")
    rss_kb = 0
    for line in p.stderr.splitlines():
        if line.startswith("RSS "):
            rss_kb = int(line.split()[1])
    return int(parts[2]), rss_kb, parts[3]

def main():
    ap = argparse.ArgumentParser()
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.abspath(os.path.join(here, "..", ".."))
    ap.add_argument("--avant", default=os.path.join(root, "bin", "avant-c-llvm"))
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--filter", default="")
    args = ap.parse_args()

    avant_bin = args.avant
    if not os.path.exists(avant_bin):
        avant_bin = os.path.join(root, "bin", "avant-b")
    cases = [c for c in CASES if args.filter in c]

    tmp = tempfile.mkdtemp(prefix="avant-internals-")
    try:
        bins = {}
        print(f"Building in {tmp} ...", file=sys.stderr)
        subprocess.check_call([avant_bin, "compile", os.path.join(here, "bench.av"), os.path.join(tmp, "bench_av"), "--release", "--cpu=v3"])
        bins["avant"] = os.path.join(tmp, "bench_av")
        subprocess.check_call(["clang", "-O3", "-march=x86-64-v3", os.path.join(here, "bench.c"), "-o", os.path.join(tmp, "bench_c")])
        bins["c"] = os.path.join(tmp, "bench_c")
        subprocess.check_call(["rustc", "-O", "-C", "target-cpu=x86-64-v3", os.path.join(here, "bench.rs"), "-o", os.path.join(tmp, "bench_rs")])
        bins["rust"] = os.path.join(tmp, "bench_rs")
        env_go = os.environ.copy()
        env_go["GOAMD64"] = "v3"
        subprocess.check_call(["go", "build", "-o", os.path.join(tmp, "bench_go"), os.path.join(here, "bench.go")], env=env_go)
        bins["go"] = os.path.join(tmp, "bench_go")
        subprocess.check_call(["crystal", "build", "--release", "--mcpu=x86-64-v3", os.path.join(here, "bench.cr"), "-o", os.path.join(tmp, "bench_cr")])
        bins["crystal"] = os.path.join(tmp, "bench_cr")

        results = {}
        rss_res = {}
        mismatches = []
        for c in cases:
            chks = {}
            for lang in LANGS:
                ts, rs = [], []
                for _ in range(args.rounds):
                    dt, rk, chk = run_one(bins[lang], c)
                    ts.append(dt)
                    rs.append(rk)
                    chks[lang] = chk
                results[(c, lang)] = int(statistics.median(ts))
                rss_res[(c, lang)] = int(statistics.median(rs))
            if c not in IGNORE_CHK and len(set(chks.values())) != 1:
                mismatches.append((c, chks))

        print(f"### Core Internals: Wall Time (ms, median of {args.rounds} rounds, x86-64-v3)")
        print()
        print("| Case | Avant | C (Clang) | Rust | Go | Crystal | Avant / Fastest |")
        print("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
        for c in cases:
            av = results[(c, "avant")]
            vals = [results[(c, l)] for l in LANGS]
            best = max(1, min(v for v in vals if v >= 0))
            ratio = av / best if av > 0 else 1.0
            print(f"| `{c}` | {av} | {results[(c,'c')]} | {results[(c,'rust')]} | {results[(c,'go')]} | {results[(c,'crystal')]} | {ratio:.2f}× |")

        print()
        print(f"### Core Internals: Peak RSS (MB, median of {args.rounds} rounds)")
        print()
        print("| Case | Avant | C (Clang) | Rust | Go | Crystal | Avant / Lowest RSS |")
        print("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
        for c in cases:
            av_r = rss_res[(c, "avant")]
            best_r = max(1, min((rss_res[(c, l)] for l in LANGS if rss_res[(c, l)] > 0), default=0))
            ratio_r = av_r / best_r
            row = " | ".join(f"{rss_res[(c,l)]/1024:.1f}" for l in LANGS)
            print(f"| `{c}` | {row} | {ratio_r:.2f}× |")

        if mismatches:
            print("\nCHECKSUM MISMATCHES:", file=sys.stderr)
            for c, chks in mismatches:
                print(f"  {c}: {chks}", file=sys.stderr)
            sys.exit(1)
        print(f"\nAll checksums verified across {len(LANGS)} languages ({len(cases) - len(IGNORE_CHK & set(cases))} exact).", file=sys.stderr)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

if __name__ == "__main__":
    main()
