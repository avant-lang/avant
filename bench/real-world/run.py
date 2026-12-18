#!/usr/bin/env python3
"""Real World 5-language benchmark runner.

Each language implements the same input->output contract using its fastest
idiomatic production-grade libraries (labeled clearly in the output tables).
"""
import argparse
import gzip
import hashlib
import os
import re
import resource
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = os.path.dirname(os.path.abspath(__file__))
LANGS = ["avant", "c", "rust", "go", "crystal"]
LABELS = {
    "avant": "Avant (stdlib, pure)",
    "c": "C (yyjson/libdeflate/lz4/pigz/epoll)",
    "rust": "Rust (serde_json/libdeflater/zlib-rs/lz4_flex/rayon/hyper)",
    "go": "Go (go-json/klauspost/pgzip/pierrec/fasthttp)",
    "crystal": "Crystal (stdlib + liblz4 FFI, -Dpreview_mt)",
}

def generate_data(d):
    depts = ["eng", "sales", "ops", "finance", "product", "security", "data", "support"]
    words = ["alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel",
             "india", "juliet", "kilo", "lima", "mike", "november", "oscar", "papa"]
    with open(os.path.join(d, "records.json"), "w") as f:
        f.write("[")
        for i in range(100_000):
            if i:
                f.write(",")
            dept = depts[(i * 7 + 3) % len(depts)]
            act = "true" if (i % 3 != 0) else "false"
            sc = (i * 1103515245 + 12345) & 0x3fff
            w = words[(i * 13) % len(words)]
            f.write(f'{{"id":{i},"user":"user_{w}_{i}","dept":"{dept}","active":{act},"score":{sc}}}')
        f.write("]")

    # Realistic varied JSON/text corpus (~16 MB) by concatenating records + varied notes.
    rec_bytes = open(os.path.join(d, "records.json"), "rb").read()
    with open(os.path.join(d, "corpus.json"), "wb") as f:
        f.write(rec_bytes)
        # Append extra varied lines to reach ~16 MB with non-trivial entropy.
        for i in range(80_000):
            w1 = words[i % len(words)]
            w2 = words[(i * 5 + 3) % len(words)]
            f.write(f'{{"ev":{i},"msg":"request {w1}->{w2} latency={i%997}ms code={200 if i%5 else 502}"}}\n'.encode())

    # 16 KiB WebSocket payload.
    with open(os.path.join(d, "ws_msg.json"), "wb") as f:
        f.write(rec_bytes[:16384])

    # 500k pipe-delimited access log lines.
    paths = [f"/api/v1/resource/{i}" for i in range(64)]
    statuses = ["200", "200", "200", "200", "201", "304", "404", "500"]
    with open(os.path.join(d, "access.log"), "w") as f:
        for i in range(500_000):
            p = paths[(i * 31 + 7) % len(paths)]
            st = statuses[(i * 17) % len(statuses)]
            nb = 128 + ((i * 257) % 16384)
            lat = 50 + ((i * 97) % 5000)
            f.write(f"{1700000000 + i}|GET|{p}|{st}|{nb}|{lat}\n")

    # 200k x 256-byte deterministic binary records (~51.2 MB).
    buf = bytearray(200_000 * 256)
    state = 0x123456789abcdef0
    block = bytearray(4096)
    for off in range(0, len(buf), 4096):
        state = (state * 6364136223846793005 + 1442695040888963407) & 0xffffffffffffffff
        seed_b = state.to_bytes(8, "little")
        for j in range(0, 4096, 8):
            block[j:j+8] = seed_b
        buf[off:off+4096] = block
    with open(os.path.join(d, "records_bin.dat"), "wb") as f:
        f.write(buf)

def run_cmd(cmd, cwd=None, env=None):
    t0 = time.monotonic()
    r = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True)
    dt = time.monotonic() - t0
    if r.returncode != 0:
        raise RuntimeError(f"Command failed ({r.returncode}): {' '.join(cmd)}\n{r.stderr}\n{r.stdout}")
    return dt, r.stdout, r.stderr

def build_all(avant_bin, out_dir):
    bins = {}
    srvs = {}
    ctimes = {}

    print("Building Avant ...", file=sys.stderr)
    bins["avant"] = os.path.join(out_dir, "rw_avant")
    srvs["avant"] = os.path.join(out_dir, "rw_avant_srv")
    ctimes["avant"], _, _ = run_cmd([avant_bin, "compile", os.path.join(ROOT, "avant/main.av"), bins["avant"], "--release", "--cpu=v3"])
    run_cmd([avant_bin, "compile", os.path.join(ROOT, "avant/server.av"), srvs["avant"], "--release", "--cpu=v3"])

    print("Building C ...", file=sys.stderr)
    bins["c"] = os.path.join(out_dir, "rw_c")
    srvs["c"] = os.path.join(out_dir, "rw_c_srv")
    ctimes["c"], _, _ = run_cmd([
        "clang", "-O3", "-march=x86-64-v3", os.path.join(ROOT, "c/main.c"), "-o", bins["c"],
        "-lyyjson", "-ldeflate", "-lz", "-llz4", "-lcrypto", "-lpthread",
    ])
    run_cmd([
        "clang", "-O3", "-march=x86-64-v3", os.path.join(ROOT, "c/server.c"), "-o", srvs["c"],
        "-lyyjson", "-lpthread",
    ])

    print("Building Rust ...", file=sys.stderr)
    rust_dir = os.path.join(ROOT, "rust")
    renv = dict(os.environ, RUSTFLAGS="-C target-cpu=x86-64-v3")
    ctimes["rust"], _, _ = run_cmd(["cargo", "build", "--release", "--target-dir", os.path.join(out_dir, "rust_target")], cwd=rust_dir, env=renv)
    bins["rust"] = os.path.join(out_dir, "rust_target/release/rw_rust")
    srvs["rust"] = os.path.join(out_dir, "rust_target/release/rw_rust_srv")

    print("Building Go ...", file=sys.stderr)
    go_dir = os.path.join(ROOT, "go")
    genv = dict(os.environ, GOAMD64="v3")
    run_cmd(["go", "mod", "tidy"], cwd=go_dir, env=genv)
    bins["go"] = os.path.join(out_dir, "rw_go")
    srvs["go"] = os.path.join(out_dir, "rw_go_srv")
    ctimes["go"], _, _ = run_cmd(["go", "build", "-o", bins["go"], "."], cwd=go_dir, env=genv)
    run_cmd(["go", "build", "-o", srvs["go"], "./srv"], cwd=go_dir, env=genv)

    print("Building Crystal ...", file=sys.stderr)
    bins["crystal"] = os.path.join(out_dir, "rw_cr")
    srvs["crystal"] = os.path.join(out_dir, "rw_cr_srv")
    ctimes["crystal"], _, _ = run_cmd([
        "crystal", "build", "--release", "--mcpu=x86-64-v3", "-Dpreview_mt",
        os.path.join(ROOT, "crystal/main.cr"), "-o", bins["crystal"],
    ])
    run_cmd([
        "crystal", "build", "--release", "--mcpu=x86-64-v3",
        os.path.join(ROOT, "crystal/server.cr"), "-o", srvs["crystal"],
    ])

    return bins, srvs, ctimes

def timed_run(cmd, env=None):
    r = subprocess.run(["/usr/bin/time", "-f", "RSS %M"] + cmd, capture_output=True, text=True, env=env)
    rss = 0
    for line in r.stderr.splitlines():
        if line.startswith("RSS "):
            rss = int(line.split()[1])
    if r.returncode != 0:
        raise RuntimeError(f"Run failed: {' '.join(cmd)}\n{r.stderr}\n{r.stdout}")
    metrics = []
    for line in r.stdout.splitlines():
        if line.startswith("ok "):
            parts = line.split()
            metrics.append((parts[1], int(parts[2]), parts[3]))
    return metrics, rss

def bench_http(lang, srv_bin, port):
    proc = subprocess.Popen([srv_bin, str(port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=0.5) as resp:
                    if resp.read() == b'{"status":"ok"}':
                        break
            except Exception:
                time.sleep(0.05)
        # Verify functional endpoints.
        u = urllib.request.urlopen(f"http://127.0.0.1:{port}/users/42", timeout=1).read()
        assert u == b'{"id":42,"name":"user_42","active":true,"score":985}', f"{lang} /users/42 got {u}"
        req = urllib.request.Request(f"http://127.0.0.1:{port}/sum", data=b'{"a":12,"b":30}', headers={"Content-Type": "application/json"})
        s = urllib.request.urlopen(req, timeout=1).read()
        assert s == b'{"sum":42}', f"{lang} /sum got {s}"

        r = subprocess.run(["wrk", "-t4", "-c128", "-d5s", f"http://127.0.0.1:{port}/users/42"], capture_output=True, text=True)
        m = re.search(r"Requests/sec:\s+([0-9.]+)", r.stdout)
        rps = float(m.group(1)) if m else 0.0
        # Read VmHWM from /proc/<pid>/status.
        rss_kb = 0
        try:
            for line in open(f"/proc/{proc.pid}/status"):
                if line.startswith("VmHWM:"):
                    rss_kb = int(line.split()[1])
        except Exception:
            pass
        return rps, rss_kb
    finally:
        try:
            urllib.request.urlopen(f"http://127.0.0.1:{port}/quit", timeout=0.5).read()
        except Exception:
            pass
        try:
            proc.wait(timeout=1)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--avant", default=os.path.join(ROOT, "../../bin/avant-c-llvm"))
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--filter", default="")
    args = ap.parse_args()

    # Raise open-file limit for HTTP benchmark.
    try:
        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        resource.setrlimit(resource.RLIMIT_NOFILE, (min(65536, hard), hard))
    except Exception:
        pass

    tmp = tempfile.mkdtemp(prefix="avant-rw-")
    try:
        data_dir = os.path.join(tmp, "data")
        os.makedirs(data_dir)
        print(f"Generating corpus in {data_dir} ...", file=sys.stderr)
        generate_data(data_dir)
        corpus_sha = hashlib.sha256(open(os.path.join(data_dir, "corpus.json"), "rb").read()).hexdigest()
        ws_sha = hashlib.sha256(open(os.path.join(data_dir, "ws_msg.json"), "rb").read()).hexdigest()

        bins, srvs, ctimes = build_all(os.path.abspath(args.avant), tmp)

        cli_cases = ["json_ingest", "gzip_seq", "gzip_par", "deflate_sync", "lz4_block", "log_etl", "parallel_crc"]
        if args.filter:
            cli_cases = [c for c in cli_cases if args.filter in c]

        times = {}
        rss_map = {}
        chks = {}
        metric_order = []

        for case in cli_cases:
            for lang in LANGS:
                if case == "gzip_par" and lang == "crystal":
                    continue
                if case == "gzip_par" and lang == "c":
                    # Run pigz -c -p 16 for C parallel gzip.
                    ts, rs = [], []
                    out_gz = os.path.join(tmp, "pigz.gz")
                    for _ in range(args.rounds):
                        t0 = time.monotonic()
                        with open(out_gz, "wb") as fo:
                            r = subprocess.run(["/usr/bin/time", "-f", "RSS %M", "pigz", "-c", "-p", "16", os.path.join(data_dir, "corpus.json")], stdout=fo, stderr=subprocess.PIPE, text=True)
                        dt_ms = int((time.monotonic() - t0) * 1000)
                        rss = next((int(l.split()[1]) for l in r.stderr.splitlines() if l.startswith("RSS ")), 0)
                        ts.append(dt_ms)
                        rs.append(rss)
                    back_sha = hashlib.sha256(gzip.open(out_gz, "rb").read()).hexdigest()
                    assert back_sha == corpus_sha, "pigz roundtrip mismatch"
                    mname = "gzip_par_comp"
                    if mname not in metric_order:
                        metric_order.append(mname)
                    times[(mname, "c")] = int(statistics.median(ts))
                    rss_map[(mname, "c")] = int(statistics.median(rs))
                    chks.setdefault(mname, {})["c"] = back_sha
                    continue

                env = dict(os.environ)
                if lang == "crystal":
                    env["CRYSTAL_WORKERS"] = "16"
                per_m = {}
                rs = []
                for _ in range(args.rounds):
                    ms, rss = timed_run([bins[lang], case, data_dir], env=env)
                    rs.append(rss)
                    for mname, dt_ms, chk in ms:
                        if mname not in metric_order:
                            metric_order.append(mname)
                        per_m.setdefault(mname, []).append(dt_ms)
                        chks.setdefault(mname, {})[lang] = chk
                med_rss = int(statistics.median(rs))
                for mname, vals in per_m.items():
                    times[(mname, lang)] = int(statistics.median(vals))
                    rss_map[(mname, lang)] = med_rss

        # Check exact digests for deterministic cases.
        exact_cases = {"json_ingest", "gzip_seq_decomp", "gzip_par_comp", "deflate_sync_decomp", "lz4_decomp", "log_etl", "parallel_crc"}
        mismatches = []
        for mname in metric_order:
            if mname in exact_cases:
                vals = set(chks.get(mname, {}).values())
                if len(vals) > 1:
                    mismatches.append((mname, chks[mname]))

        print("### Real World: Compute & Compression Wall Time (ms, median of %d rounds, x86-64-v3)" % args.rounds)
        print()
        print("| Workload | Avant | C | Rust | Go | Crystal | Avant / Fastest |")
        print("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
        for mname in metric_order:
            av = times.get((mname, "avant"))
            present = [times[(mname, l)] for l in LANGS if (mname, l) in times]
            best = max(1, min(present))
            ratio = f"{av / best:.2f}×" if av is not None else "—"
            cells = [str(times[(mname, l)]) if (mname, l) in times else "—" for l in LANGS]
            print(f"| `{mname}` | {' | '.join(cells)} | {ratio} |")

        print()
        print("### Real World: Peak RSS (MB, median of %d rounds)" % args.rounds)
        print()
        print("| Workload | Avant | C | Rust | Go | Crystal | Avant / Lowest RSS |")
        print("| --- | ---: | ---: | ---: | ---: | ---: | ---: |")
        for mname in metric_order:
            av = rss_map.get((mname, "avant"))
            present = [rss_map[(mname, l)] for l in LANGS if (mname, l) in rss_map and rss_map[(mname, l)] > 0]
            best = max(1, min(present, default=0))
            ratio = f"{av / best:.2f}×" if av is not None else "—"
            cells = [f"{rss_map[(mname, l)]/1024:.1f}" if (mname, l) in rss_map else "—" for l in LANGS]
            print(f"| `{mname}` | {' | '.join(cells)} | {ratio} |")

        if not args.filter or "json_api" in args.filter:
            print()
            print("### Real World: HTTP JSON Routing API (`GET /users/42`, `wrk -t4 -c128 -d5s`)")
            print()
            print("| Language | Stack | Req/s | Peak RSS (MB) | vs Best |")
            print("| --- | --- | ---: | ---: | ---: |")
            http_res = {}
            for idx, lang in enumerate(LANGS):
                rps, rss_kb = bench_http(lang, srvs[lang], 18410 + idx)
                http_res[lang] = (rps, rss_kb)
            best_rps = max(v[0] for v in http_res.values())
            for lang in LANGS:
                rps, rss_kb = http_res[lang]
                rel = f"{rps / best_rps:.2f}×" if best_rps > 0 else "—"
                print(f"| `{lang}` | {LABELS[lang]} | {rps:,.0f} | {rss_kb/1024:.1f} | {rel} |")

        if not args.filter or "footprint" in args.filter:
            print()
            print("### Real World: Operational Footprint")
            print()
            print("| Language | CLI Binary (KB) | Server Binary (KB) | CLI Compile (s) | Cold RSS (MB) |")
            print("| --- | ---: | ---: | ---: | ---: |")
            for lang in LANGS:
                cli_kb = os.path.getsize(bins[lang]) // 1024
                srv_kb = os.path.getsize(srvs[lang]) // 1024
                _, cold_rss = timed_run([bins[lang], "noop"])
                print(f"| `{lang}` | {cli_kb:,} | {srv_kb:,} | {ctimes[lang]:.2f} | {cold_rss/1024:.1f} |")

        if mismatches:
            print("\nCHECKSUM MISMATCHES:", file=sys.stderr)
            for m, d in mismatches:
                print(f"  {m}: {d}", file=sys.stderr)
            sys.exit(1)
        print("\nAll deterministic checksums verified across all 5 languages.", file=sys.stderr)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

if __name__ == "__main__":
    main()
