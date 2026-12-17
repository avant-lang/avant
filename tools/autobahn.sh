#!/bin/sh
# Run the Autobahn|Testsuite WebSocket server conformance suite against
# std.http (tests/autobahn/server.av).
#
#   sh tools/autobahn.sh [OUT_DIR]
#
# Uses `wstest` when on PATH, else `docker` (`crossbario/autobahn-testsuite`).
# Excludes 12.* and 13.* (permessage-deflate, not implemented by std.http) by
# default; pass AUTOBAHN_ALL=1 to include them.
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

"$compiler" compile "$root/tests/autobahn/server.av" "$out/server" --release
if [ "${AUTOBAHN_ALL:-0}" = 1 ]; then
  sed 's/"exclude-cases": \["12\.\*", "13\.\*"\]/"exclude-cases": []/' \
    "$root/tests/autobahn/fuzzingclient.json" > "$out/config/fuzzingclient.json"
else
  cp "$root/tests/autobahn/fuzzingclient.json" "$out/config/fuzzingclient.json"
fi
if [ "$mode" = wstest ]; then
  python3 - "$out/config/fuzzingclient.json" "$out/reports/servers" <<'PY'
import json, sys
with open(sys.argv[1]) as f:
    cfg = json.load(f)
cfg["outdir"] = sys.argv[2]
with open(sys.argv[1], "w") as f:
    json.dump(cfg, f, indent=2)
PY
fi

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

if [ "$mode" = wstest ]; then
  wstest -m fuzzingclient -s "$out/config/fuzzingclient.json"
else
  $docker_cmd run --rm --network=host \
    -v "$out/config:/config:ro" \
    -v "$out/reports:/reports" \
    crossbario/autobahn-testsuite:latest \
    wstest -m fuzzingclient -s /config/fuzzingclient.json
fi

python3 - "$out/reports/servers/index.json" <<'PY'
import collections, json, sys
with open(sys.argv[1]) as f:
    data = json.load(f)
agent = next(iter(data.values()))
counts = collections.Counter(v.get("behavior", "UNKNOWN") for v in agent.values())
total = sum(counts.values())
print(f"autobahn: {total} cases: " + ", ".join(f"{k}={v}" for k, v in sorted(counts.items())))
failed = sorted(k for k, v in agent.items() if v.get("behavior") in ("FAILED", "UNEXPECTED"))
if failed:
    print("autobahn: failed cases: " + ", ".join(failed[:30]) + (" ..." if len(failed) > 30 else ""))
    sys.exit(1)
PY
