#!/bin/sh
# tools/seed-floor.sh on a fake checkout with a stub letters: the floor read
# from the documents, the seed it builds from, a floor that does not build.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/seed-floor.sh WORK
#
# WORK is a new scratch directory. A git repository in WORK/repo carries the
# real tools/seed-floor.sh, a CONTRIBUTING.md naming v0.3.0 as the oldest
# seed, a stub tools/letters.sh (which says v0.3.0 too, prints its default
# seed, records the seed and steps it was given, and fails when the seed
# holds BROKEN) and examples/hello.av with its expected output.
#   seed-floor-builds: the floor's seed (bin/v0.3.0) builds `runtime b`, B
#     runs hello, the line says so, status 0, and the scratch worktree is gone;
#   seed-floor-red: a floor seed whose B does not build is status 1 with the
#     build's last line;
#   seed-floor-beside: a floor seed not in bin/ but unpacked beside the
#     default seed's link target is found there;
#   seed-floor-missing: no seed of the floor is status 2 naming the release;
#   seed-floor-disagree: documents that name different floors are status 1
#     naming both;
#   seed-floor-wrong-output: a B that runs hello with another output is status
#     1;
#   seed-floor-docs: this checkout's CONTRIBUTING.md and tools/letters.sh
#     name the same floor.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/seed-floor.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
r=$w/repo
mkdir -p "$r/tools" "$r/examples" "$r/tests/expected" "$r/bin/v0.3.0" "$r/bin/v0.9.0" "$w/tmp"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
cp "$root/tools/seed-floor.sh" "$r/tools/seed-floor.sh"
printf 'The compiler is built by a published release, the seed: **v0.3.0 or later**, unpacked at `bin/v0.9.0`.\n' > "$r/CONTRIBUTING.md"
echo 'fn main { puts("Hello") }' > "$r/examples/hello.av"
echo 'Hello' > "$r/tests/expected/hello.out"
printf '#!/bin/sh\necho seed\n' > "$r/bin/v0.3.0/avant"; cp "$r/bin/v0.3.0/avant" "$r/bin/v0.9.0/avant"; chmod +x "$r/bin/v0.3.0/avant" "$r/bin/v0.9.0/avant"
cat > "$r/tools/letters.sh" <<'STUB'
#!/bin/sh
# A seed must be older than nothing: it must be v0.3.0 or later.
[ "${1:-}" = --print-seed ] && { echo bin/v0.9.0; exit 0; }
echo "$(readlink -f "$LETTERS_SEED") $*" >> "${STUB_LOG:-/dev/null}"
[ "$LETTERS_SEED" = "bin/v0.3.0" ] || [ "$LETTERS_SEED" = "bin/v0.4.0" ] || { echo "stub letters: the seed is not named as bin/vX.Y.Z: $LETTERS_SEED"; exit 1; }
grep -q BROKEN "$LETTERS_SEED/avant" && { echo "link: undefined reference to avant_gone"; exit 1; }
mkdir -p bin
if grep -q WRONGHELLO "$LETTERS_SEED/avant"; then printf '#!/bin/sh\necho Goodbye\n' > bin/avant-b
else printf '#!/bin/sh\ncat tests/expected/hello.out\n' > bin/avant-b; fi
chmod +x bin/avant-b
STUB
printf 'bin/\n' > "$r/.gitignore"
g() { git -C "$r" -c user.name=t -c user.email=t@t "$@" > /dev/null 2>&1; }
g init -q . && g add -A && g commit -q -m base
run() { # OUTNAME: seed-floor from the repo
  (cd "$r" && TMPDIR="$w/tmp" STUB_LOG="$w/log" sh tools/seed-floor.sh "$w/$1" < /dev/null 2>&1)
}
: > "$w/log"
o=$(run o1); rc=$?
[ $rc -eq 0 ] && [ "$(cat "$w/log")" = "$r/bin/v0.3.0 runtime b" ] && echo "$o" | grep -q '^seed-floor: v0.3.0 builds B ([0-9]* s) and B runs examples/hello.av$' \
  && [ "$(git -C "$r" worktree list | wc -l)" = 1 ] && [ ! -e "$w/o1/work" ]
say seed-floor-builds $? "rc=$rc $o log=$(cat "$w/log")"
echo BROKEN >> "$r/bin/v0.3.0/avant"
o=$(run o2); rc=$?
[ $rc -eq 1 ] && echo "$o" | grep -q '^seed-floor: v0.3.0 does not build B (rc=1, [0-9]* s; .*letters.log: link: undefined reference to avant_gone)$' && [ "$(git -C "$r" worktree list | wc -l)" = 1 ]
say seed-floor-red $? "rc=$rc $o"
printf '#!/bin/sh\necho seed WRONGHELLO\n' > "$r/bin/v0.3.0/avant"
o=$(run o3); rc=$?
[ $rc -eq 1 ] && echo "$o" | grep -q '^seed-floor: v0.3.0 builds B, but B does not run examples/hello.av as expected' && [ "$(git -C "$r" worktree list | wc -l)" = 1 ]
say seed-floor-wrong-output $? "rc=$rc $o"
# the floor's seed beside the default seed's link target
mkdir -p "$w/other/v0.9.0" "$w/other/v0.3.0"
printf '#!/bin/sh\necho seed\n' > "$w/other/v0.3.0/avant"; chmod +x "$w/other/v0.3.0/avant"
cp "$w/other/v0.3.0/avant" "$w/other/v0.9.0/avant"
mv "$r/bin/v0.3.0" "$w/gone"; rm -rf "$r/bin/v0.9.0"; ln -s "$w/other/v0.9.0" "$r/bin/v0.9.0"
: > "$w/log"
o=$(run o4); rc=$?
[ $rc -eq 0 ] && [ "$(cat "$w/log")" = "$w/other/v0.3.0 runtime b" ]
say seed-floor-beside $? "rc=$rc $o log=$(cat "$w/log")"
rm -rf "$w/other/v0.3.0"
o=$(run o5); rc=$?
[ $rc -eq 2 ] && echo "$o" | grep -q 'no seed v0.3.0 here (unpack the release at bin/v0.3.0, or SEED_FLOOR_DIR)'
say seed-floor-missing $? "rc=$rc $o"
sed -i 's/it must be v0.3.0 or later/it must be v0.4.0 or later/' "$r/tools/letters.sh"
o=$(run o6); rc=$?
[ $rc -eq 1 ] && [ "$o" = 'seed-floor: the documents name different floors: CONTRIBUTING.md v0.3.0, tools/letters.sh v0.4.0' ]
say seed-floor-disagree $? "rc=$rc $o"
a=$(sed -n 's/.*\*\*\(v[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\) or later\*\*.*/\1/p' "$root/CONTRIBUTING.md" | head -n 1)
b=$(sed -n 's/.*it must be \(v[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\) or later.*/\1/p' "$root/tools/letters.sh" | head -n 1)
[ -n "$a" ] && [ "$a" = "$b" ]
say seed-floor-docs $? "CONTRIBUTING.md '$a', tools/letters.sh '$b'"
ls "$w/tmp" | grep -q . && echo "FAIL: seed-floor-litter: $(ls "$w/tmp" | tr '\n' ' ')"
echo done
