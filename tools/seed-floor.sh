#!/bin/sh
# seed-floor.sh — B builds from the oldest seed the documents name.
#
#   sh tools/seed-floor.sh OUT        (from the checkout root)
#
# CONTRIBUTING.md names the oldest release that can build the compiler (its
# seed paragraph: `**vX.Y.Z or later**`) and tools/letters.sh's header says it
# again (`it must be vX.Y.Z or later`). Nothing else checks the claim, and a
# change to what the runtime exports or how it links can make the oldest
# seed's B stop linking while both documents still name it. This builds the
# runtime and B (`tools/letters.sh runtime b`) from that seed, in a scratch
# worktree of HEAD (OUT/work/avant, removed at the end; the committed tree, not
# uncommitted changes), and has B compile and run examples/hello.av against
# tests/expected/hello.out. Run it where the runtime's exports, its link
# objects or the build's use of the seed change, and before a release names
# a different floor. The cost is the runtime's build and one compile of the
# compiler by the seed: a minute or two on 8 CPUs here.
#
# The seed's directory (holding `avant`): SEED_FLOOR_DIR, else bin/vX.Y.Z of
# this checkout, else vX.Y.Z beside the directory the default seed's link
# points into (a worktree's bin/v0.52.0 links the main checkout's bin/, where
# the older releases are unpacked). OUT/letters.log has the build's output.
# Prints one line, `seed-floor: vX.Y.Z builds B and B runs examples/hello.av`
# or `seed-floor: vX.Y.Z does not build ...` with the log's last line; status
# 0, 1 when the floor's B does not build or run, or the two documents name
# different floors, 2 on a usage error or when the floor's seed is not here.
set -u
[ $# -eq 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1")
[ -e "$out" ] && { echo "seed-floor.sh: $out exists" >&2; exit 2; }
floor=$(sed -n 's/.*\*\*\(v[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\) or later\*\*.*/\1/p' CONTRIBUTING.md | head -n 1)
floor2=$(sed -n 's/.*it must be \(v[0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\) or later.*/\1/p' tools/letters.sh | head -n 1)
[ -n "$floor" ] || { echo "seed-floor.sh: CONTRIBUTING.md names no oldest seed (**vX.Y.Z or later**)" >&2; exit 2; }
if [ "$floor" != "$floor2" ]; then
  echo "seed-floor: the documents name different floors: CONTRIBUTING.md $floor, tools/letters.sh ${floor2:-none}"
  exit 1
fi
seed=${SEED_FLOOR_DIR:-}
if [ -z "$seed" ]; then
  if [ -x "bin/$floor/avant" ]; then seed=bin/$floor
  else
    ds=$(sh tools/letters.sh --print-seed 2> /dev/null < /dev/null)
    [ -n "$ds" ] && [ -e "$ds" ] && [ -x "$(dirname "$(realpath "$ds")")/$floor/avant" ] && seed=$(dirname "$(realpath "$ds")")/$floor
  fi
fi
[ -n "$seed" ] && [ -x "$seed/avant" ] || { echo "seed-floor.sh: no seed $floor here (unpack the release at bin/$floor, or SEED_FLOOR_DIR)" >&2; exit 2; }
seed=$(realpath "$seed")
mkdir -p "$out" || exit 2
work=$out/work/avant
git worktree add -q --detach "$work" HEAD > /dev/null 2> "$out/worktree.log" < /dev/null || { echo "seed-floor.sh: git worktree add failed ($out/worktree.log)" >&2; exit 2; }
cleanup() { git -C "$root" worktree remove --force "$work" > /dev/null 2>&1; rm -rf "$out/work"; }
trap 'cleanup; exit 130' INT TERM HUP
mkdir -p "$work/bin"
[ -f bin/re2c ] && cp bin/re2c "$work/bin/re2c"
# The seed as the letters find it in a checkout: unpacked (here linked) under
# bin/ and named by a path relative to the checkout. A seed named by its own
# absolute path takes the runtime of the tree around it, not the work tree's,
# and a floor then fails to link for a runtime that is not the tree's.
ln -s "$seed" "$work/bin/$floor"
t0=$(date +%s)
(cd "$work" && LETTERS_SEED=bin/$floor timeout -k 10 1800 sh tools/letters.sh runtime b < /dev/null > "$out/letters.log" 2>&1)
rc=$?
t1=$(date +%s)
if [ $rc -ne 0 ]; then
  echo "seed-floor: $floor does not build B (rc=$rc, $((t1 - t0)) s; $out/letters.log: $(tail -n 1 "$out/letters.log" | cut -c1-200))"
  cleanup; exit 1
fi
(cd "$work" && timeout -k 10 300 ./bin/avant-b run examples/hello.av < /dev/null > "$out/hello.out" 2> "$out/hello.err")
hrc=$?
if [ $hrc -ne 0 ] || ! cmp -s "$out/hello.out" "$work/tests/expected/hello.out"; then
  echo "seed-floor: $floor builds B, but B does not run examples/hello.av as expected (rc=$hrc; $out/hello.out, hello.err)"
  cleanup; exit 1
fi
echo "seed-floor: $floor builds B ($((t1 - t0)) s) and B runs examples/hello.av"
cleanup
exit 0
