#!/bin/sh
# tools/path-sweep.sh: a command that fails at some path lengths and not
# others is named by its lengths.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/path-sweep.sh WORK
#
#   sweep-lengths: a command that fails when its working directory's name
#     is 5 or 9 letters long: `lengths 12, failed 2: 5 9`, status 1, and
#     the two failures' logs kept with the status;
#   sweep-dir: @DIR@ is the run's directory, which is also its TMPDIR and
#     its working directory;
#   sweep-green: a command that never fails: `failed 0`, status 0, no log;
#   sweep-status: -s 3 counts a status 3 as the expected one;
#   sweep-usage: no `--` is status 2.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/path-sweep.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"; mkdir -p "$w"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
t=$root/tools/path-sweep.sh

o=$(sh "$t" -n 12 -j 4 "$w/a" -- sh -c 'n=$(basename "$PWD"); case ${#n} in 5|9) echo bad; exit 7 ;; esac; exit 0' 2>&1); rc=$?
ok=1; [ "$rc" = 1 ] && [ "$o" = "lengths 12, failed 2: 5 9" ] && grep -q "^status 7$" "$w/a/fail-5.log" && grep -q "^bad$" "$w/a/fail-9.log" && [ ! -e "$w/a/fail-4.log" ] && ok=0
say sweep-lengths $ok "status $rc: $o"

o=$(sh "$t" -n 3 "$w/b" -- sh -c '[ "$1" = "$PWD" ] && [ "$TMPDIR" = "$PWD" ] || exit 1' sh @DIR@ 2>&1); rc=$?
ok=1; [ "$rc" = 0 ] && [ "$o" = "lengths 3, failed 0" ] && ok=0
say sweep-dir $ok "status $rc: $o"

o=$(sh "$t" -n 4 "$w/c" -- true 2>&1); rc=$?
ok=1; [ "$rc" = 0 ] && [ "$o" = "lengths 4, failed 0" ] && [ -z "$(ls "$w/c" | grep fail)" ] && ok=0
say sweep-green $ok "status $rc: $o"

o=$(sh "$t" -n 2 -s 3 "$w/d" -- sh -c 'exit 3' 2>&1); rc=$?
ok=1; [ "$rc" = 0 ] && ok=0
say sweep-status $ok "status $rc: $o"

sh "$t" "$w/e" true > /dev/null 2>&1; rc=$?
ok=1; [ "$rc" = 2 ] && ok=0
say sweep-usage $ok "status $rc"
echo done
