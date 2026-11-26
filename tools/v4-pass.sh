#!/bin/sh
# v4-pass.sh — the x86-64-v4 (AVX-512) code tested on a machine without
# AVX-512: the run goldens and the standard library's tests compiled for
# --cpu=v4 and run under Intel SDE (the Software Development Emulator),
# which emulates a Sapphire Rapids CPU on any x86-64 host.
#
#   sh tools/v4-pass.sh OUT [goldens] [std]      (from the checkout root; default both)
#
# The compiles run natively on this machine (C' compiling for v4); only the
# programs run under SDE. goldens: tools/run-goldens.sh's examples and
# fixtures sets (GOLDEN_MODE --debug) through a compiler wrapper that
# compiles each program for v4 and leaves a launcher in its place that runs
# it under SDE (a program's argv[0] is then the binary's own path, not
# ./prog); std: every tests/cases/test_std_*.av through `avant test` with
# the internal variables AVANT_TEST_CPU=v4 and AVANT_TEST_WRAP (each test
# process under SDE; the compilers a test starts itself run natively, at
# their default level). A program that runs v4 code where SDE emulates no
# AVX-512 would stop at its start (the runtime's CPU check), so a green pass
# is a pass of v4 code.
#
# SDE is V4_SDE (default /opt/intel-sde-10.13.1/sde64, else sde64 on PATH),
# its chip V4_CHIP (default -spr). It is a test tool under Intel's licence,
# never shipped: download the Linux kit from Intel's SDE page and check its
# sha256 there. GOLDEN_RUN_LIMIT (default 600 s a program) and
# V4_FILE_LIMIT (default 1800 s a test file) bound the emulated runs.
#
#   OUT/goldens/          run-goldens.sh's report (summary.txt)
#   OUT/std.log, OUT/std-junit.xml   the std tests' run
#   OUT/summary.txt       one line per part with its verdict and wall, then
#                         `V4 PASS` or `V4 RED`
# Status 0 when every part is green, 1 otherwise, 2 on a usage error or
# without SDE.
set -u
[ $# -ge 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1"); shift
[ $# -gt 0 ] || set -- goldens std
sde=${V4_SDE:-/opt/intel-sde-10.13.1/sde64}
[ -x "$sde" ] || sde=$(command -v sde64 2> /dev/null) || sde=""
[ -n "$sde" ] && [ -x "$sde" ] || { echo "v4-pass.sh: no Intel SDE (V4_SDE, /opt/intel-sde-10.13.1/sde64 or sde64 on PATH)" >&2; exit 2; }
chip=${V4_CHIP:--spr}
c=$root/bin/avant-c-llvm
[ -x "$c" ] || { echo "v4-pass.sh: no $c (sh tools/letters.sh)" >&2; exit 2; }
mkdir -p "$out" || exit 2
: > "$out/summary.txt"
bad=0
now() { date +%s; }

for part in "$@"; do
  case "$part" in
    goldens)
      w=$out/wrap; mkdir -p "$w"
      # The wrapper: `compile SRC BIN ARGS...` compiles for v4 into BIN.v4 and
      # writes BIN as a launcher that runs it under SDE; every other use is
      # the compiler itself.
      cat > "$w/avant" << EOF
#!/bin/sh
if [ "\${1:-}" = compile ] && [ \$# -ge 3 ]; then
  src=\$2; bin=\$3; shift 3
  "$c" compile "\$src" "\$bin.v4" "\$@" --cpu=v4 || exit \$?
  real=\$(realpath "\$bin.v4")
  printf '#!/bin/sh\nexec %s %s -- %s "\$@"\n' "$sde" "$chip" "\$real" > "\$bin"
  chmod +x "\$bin"
  exit 0
fi
exec "$c" "\$@"
EOF
      chmod +x "$w/avant"
      t0=$(now)
      GOLDEN_COMPILER="$w/avant" GOLDEN_OUT="$out/goldens" GOLDEN_RUN_LIMIT=${GOLDEN_RUN_LIMIT:-600} \
        sh tools/run-goldens.sh --set examples,fixtures < /dev/null > "$out/goldens.log" 2>&1
      rc=$?; t1=$(now)
      v=green; [ $rc -eq 0 ] || { v="RED (status $rc)"; bad=1; }
      echo "goldens (examples, fixtures) at v4 under SDE $chip: $v, $(tail -n 1 "$out/goldens.log" | cut -c1-200); $((t1 - t0)) s" >> "$out/summary.txt" ;;
    std)
      t0=$(now)
      files=$(ls tests/cases/test_std_*.av | LC_ALL=C sort)
      # shellcheck disable=SC2086 # one word per file
      env -u AVANT_COMPILER AVANT_TEST_CPU=v4 AVANT_TEST_WRAP="$sde $chip --" \
        "$c" test --file-limit "${V4_FILE_LIMIT:-1800}" --junit "$out/std-junit.xml" $files < /dev/null > "$out/std.log" 2>&1
      rc=$?; t1=$(now)
      v=green; [ $rc -eq 0 ] || { v="RED (status $rc)"; bad=1; }
      echo "std tests ($(echo "$files" | wc -l) files) at v4 under SDE $chip: $v, $(tail -n 1 "$out/std.log"); $(grep '^cpu: ' "$out/std.log" | cut -c1-160); $((t1 - t0)) s" >> "$out/summary.txt" ;;
    *) echo "v4-pass.sh: no part $part (goldens, std)" >&2; exit 2 ;;
  esac
done
if [ $bad -eq 0 ]; then echo "V4 PASS" >> "$out/summary.txt"; else echo "V4 RED" >> "$out/summary.txt"; fi
cat "$out/summary.txt"
[ $bad -eq 0 ]
