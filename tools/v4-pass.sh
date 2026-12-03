#!/bin/sh
# v4-pass.sh — the x86-64-v4 (AVX-512) code tested on a machine without
# AVX-512: the run goldens and the standard library's tests compiled for
# --cpu=v4 and run under Intel SDE (the Software Development Emulator),
# which emulates a Sapphire Rapids CPU on any x86-64 host.
#
#   sh tools/v4-pass.sh OUT [goldens] [std]      (from the checkout root; default both)
#
# The compiles run natively on this machine (C' compiling for v4); only the
# programs run under SDE (and the programs they start). goldens: tools/run-goldens.sh's examples and
# fixtures sets (GOLDEN_MODE --debug) through a compiler wrapper that
# compiles each program for v4 and leaves a launcher in its place that runs
# it under SDE (a program's argv[0] is then the binary's own path, not
# ./prog); std: the tests/cases/test_std_*.av files but the HTTP and regex
# ones (V4_STD_ALL=1: every one) through `avant test` with
# the internal variables AVANT_TEST_CPU=v4 and AVANT_TEST_WRAP (each test
# process under SDE; the compilers a test starts itself run natively, at
# their default level). A program that runs v4 code where SDE emulates no
# AVX-512 would stop at its start (the runtime's CPU check), so a green pass
# is a pass of v4 code. SDE ends a program a signal killed with status 127:
# a golden difference that is only that (its output and message the
# golden's) is counted apart, named, not red.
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
# SDE's words: the chip, and its log under OUT, not in the working
# directory. SDE follows the children a program starts (its
# -no-follow-child fails a child's exec here, where ptrace is limited to
# descendants), so a test that starts the compiler runs it emulated: 86 s
# for one small compile. Those children are not the v4 code under test.
sdew="$sde $chip -pin-log-file $out/pin-log.txt"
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
  printf '#!/bin/sh\nexec %s -- %s "\$@"\n' "$sdew" "\$real" > "\$bin"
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
      # SDE ends a program that a signal killed with status 127 (abort()'s
      # 134 natively): a difference that is only that, its output and
      # message the golden's, is the emulator's, counted apart.
      sig=0; other=0
      for d in "$out"/goldens/diff/*.txt; do
        [ -f "$d" ] || continue
        if [ "$(wc -l < "$d")" -eq 1 ] && grep -q '^== .*: exit 127, golden 1[3-9][0-9]$' "$d"; then sig=$((sig + 1)); else other=$((other + 1)); fi
      done
      [ $rc -ne 0 ] && [ $other -eq 0 ] && [ $sig -gt 0 ] && rc=0
      v=green; [ $rc -eq 0 ] || { v="RED (status $rc)"; bad=1; }
      [ $sig -eq 0 ] || v="$v ($sig killed by a signal, status 127 under SDE, output and message the golden's: $(cat "$out"/goldens/diff/*.txt | grep '^== ' | grep 'exit 127' | sed 's/^== //; s/: exit.*//' | tr '\n' ' '))"
      echo "goldens (examples, fixtures) at v4 under SDE $chip: $v, $(tail -n 1 "$out/goldens.log" | cut -c1-200); $((t1 - t0)) s" >> "$out/summary.txt" ;;
    std)
      t0=$(now)
      # The std tests whose checks run in their own process (a few start a
      # child or compile a fixture); V4_STD_ALL=1 adds the HTTP and regex
      # tests, which compile and start dozens of programs (each emulated:
      # more than 11 minutes each, measured).
      if [ "${V4_STD_ALL:-0}" = 1 ]; then files=$(ls tests/cases/test_std_*.av | LC_ALL=C sort)
      else files=$(ls tests/cases/test_std_*.av | LC_ALL=C sort | grep -v -e test_std_http -e test_std_regex); fi
      # shellcheck disable=SC2086 # one word per file
      env -u AVANT_COMPILER AVANT_TEST_CPU=v4 AVANT_TEST_WRAP="$sdew --" \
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
