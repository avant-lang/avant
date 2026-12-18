#!/bin/sh
# Run the Autobahn|Testsuite WebSocket server conformance suite against
# std.http (tests/autobahn/server.av).
#
#   sh tools/autobahn.sh [OUT_DIR]
#
# Uses `wstest` when on PATH, else `docker` (`crossbario/autobahn-testsuite`).
# Runs the 301 core RFC 6455 cases (~19 s) by default; pass AUTOBAHN_ALL=1
# to run all 517 cases including sections 12.* and 13.* (RFC 7692
# permessage-deflate, run in per-group batches so PyPy report memory stays
# bounded).
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
out=${1:-/tmp/avant-autobahn}
compiler=${AVANT_BENCH_COMPILER:-$root/bin/avant-c-llvm}
[ -x "$compiler" ] || compiler=$root/bin/avant-b
[ -x "$compiler" ] || { echo "autobahn: missing compiler (build bin/avant-c-llvm or bin/avant-b first)" >&2; exit 2; }

docker_cmd=${AUTOBAHN_DOCKER:-docker}
mode=""
if command -v wstest > /dev/null 2>&1; then
  mode=wstest
elif $docker_cmd info > /dev/null 2>&1; then
  mode=docker
else
  echo "autobahn: requires \`wstest\` on PATH or a usable \`docker\` daemon (crossbario/autobahn-testsuite; set AUTOBAHN_DOCKER='sudo docker' if needed)" >&2
  exit 2
fi

mkdir -p "$out/config" "$out/reports/servers"
out=$(CDPATH= cd -- "$out" && pwd)

run_wstest() {
  cfg_path=$1
  if [ "$mode" = wstest ]; then
    python3 - "$cfg_path" "$out/reports/servers" <<'PY'
import json, sys
with open(sys.argv[1]) as f:
    cfg = json.load(f)
cfg["outdir"] = sys.argv[2]
with open(sys.argv[1], "w") as f:
    json.dump(cfg, f, indent=2)
PY
    wstest -m fuzzingclient -s "$cfg_path"
  else
    $docker_cmd run --rm --network=host \
      -v "$out/config:/config:ro" \
      -v "$out/reports:/reports" \
      crossbario/autobahn-testsuite:latest \
      wstest -m fuzzingclient -s "/config/$(basename "$cfg_path")"
  fi
}

: > "$out/all.tsv"
collect_batch() {
  label=$1
  python3 - "$label" "$out/reports/servers/index.json" "$out/all.tsv" <<'PY'
import collections, json, sys
label, path, dst = sys.argv[1], sys.argv[2], sys.argv[3]
with open(path) as f:
    data = json.load(f)
agent = next(iter(data.values()))
counts = collections.Counter(v.get("behavior", "UNKNOWN") for v in agent.values())
print(f"autobahn [{label}]: {len(agent)} cases: " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())))
with open(dst, "a") as out_f:
    for k, v in sorted(agent.items()):
        out_f.write(f"{k}\t{v.get('behavior', 'UNKNOWN')}\n")
PY
}

"$compiler" compile "$root/tests/autobahn/server.av" "$out/server" --release
port_file="$out/server.port"
rm -f "$port_file"
"$out/server" 9001 "$port_file" &
srv_pid=$!
trap 'kill -TERM "$srv_pid" 2>/dev/null || true; wait "$srv_pid" 2>/dev/null || true' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

i=0
while [ ! -s "$port_file" ] && [ "$i" -lt 100 ]; do
  sleep 0.05
  i=$((i + 1))
done
[ -s "$port_file" ] || { echo "autobahn: server failed to start on 127.0.0.1:9001" >&2; exit 1; }

cp "$root/tests/autobahn/fuzzingclient.json" "$out/config/fuzzingclient.json"
run_wstest "$out/config/fuzzingclient.json"
collect_batch "core"

if [ "${AUTOBAHN_ALL:-0}" = 1 ]; then
  for grp in "12.1.*" "12.2.*" "12.3.*" "12.4.*" "12.5.*" "13.1.*" "13.2.*" "13.3.*" "13.4.*" "13.5.*" "13.6.*" "13.7.*"; do
    cat > "$out/config/batch.json" <<EOF
{"outdir": "/reports/servers", "servers": [{"agent": "avant-std-http", "url": "ws://127.0.0.1:9001"}], "cases": ["$grp"], "exclude-cases": [], "exclude-agent-cases": {}}
EOF
    rm -f "$out/reports/servers/index.json"
    run_wstest "$out/config/batch.json" > /dev/null
    collect_batch "$grp"
  done
fi

python3 - "$out/all.tsv" <<'PY'
import collections, sys
counts = collections.Counter()
failed = []
total = 0
with open(sys.argv[1]) as f:
    for line in f:
        k, b = line.rstrip("\n").split("\t")
        counts[b] += 1
        total += 1
        if b in ("FAILED", "UNEXPECTED"):
            failed.append(k)
print(f"autobahn: {total} cases: " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())))
if failed:
    print("autobahn: failed cases: " + " ".join(sorted(failed)[:30]) + (" ..." if len(failed) > 30 else ""))
    sys.exit(1)
PY
