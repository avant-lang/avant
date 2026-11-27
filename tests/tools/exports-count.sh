#!/bin/sh
# tools/exports-count.sh: the exports list's parser and the count, on a small
# object made here.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/exports-count.sh WORK
#
# WORK is a new scratch directory. A C file defines two default-visibility
# globals and one hidden global (and a static, which no list names); its
# object and a list of the same three names are the starting point.
#   exports-ok: the line counts the names (3: 2 ABI, 1 runtime-internal)
#     and the definitions (3 globally, 1 hidden), status 0; comments, blank
#     lines and a comment after the section marker are not names;
#   exports-real: the checkout's own list read as the script reads it: the
#     counts are those of the file's non-comment lines on either side of
#     `# runtime-internal`, and its object, when one is built here, matches;
#   exports-missing: a name in the list the object does not define is
#     `not defined: NAME`, status 1;
#   exports-extra: a global the list does not name is `not listed: NAME`;
#   exports-visibility: a hidden global listed in the ABI section, and a
#     default one listed as runtime-internal, are `wrong visibility`;
#   exports-usage: no object, or no list, is status 2.
# Prints one line per check, `ok: NAME`, `skip: NAME: why` or `FAIL: NAME:
# why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/exports-count.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
mkdir -p "$w/obj" "$w/tmp"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
cc=${CC:-cc}
if ! command -v "$cc" > /dev/null 2>&1 || ! command -v readelf > /dev/null 2>&1 || ! command -v nm > /dev/null 2>&1; then
  for n in exports-ok exports-real exports-missing exports-extra exports-visibility exports-usage; do echo "skip: $n: no cc, nm or readelf"; done
  echo done; exit 0
fi
cat > "$w/rt.c" <<'C'
int avant_one = 1;
int avant_two(void) { return 2; }
__attribute__((visibility("hidden"))) int avant_inner(void) { return 3; }
static int local_only(void) { return 4; }
int avant_three(void) { return local_only(); }
C
"$cc" -c -o "$w/obj/avant_rt.o" "$w/rt.c" || { echo "FAIL: exports-ok: the stub object does not compile"; echo done; exit 0; }
cat > "$w/list" <<'L'
# The header.
#
# The ABI (a comment line
# in two parts).
avant_one
avant_three
avant_two

# runtime-internal
# the hidden ones
avant_inner
L
tx() { TMPDIR="$w/tmp" sh "$root/tools/exports-count.sh" "$@" < /dev/null 2>&1; }
o=$(tx "$w/obj" "$w/list"); rc=$?
[ $rc -eq 0 ] && [ "$o" = 'exports: 4 names in avant_rt.exports (3 ABI, 1 runtime-internal); avant_rt.o defines the same 4 globally (1 of them hidden)' ]
say exports-ok $? "rc=$rc $o"
# the checkout's own list
abi=$(sed -n '/^# runtime-internal$/q; /^[^#]/p' "$root/runtime/avant_rt.exports" | grep -c .)
ints=$(sed -n '/^# runtime-internal$/,$p' "$root/runtime/avant_rt.exports" | grep -c '^[^#]')
all=$(grep -c '^[^#]' "$root/runtime/avant_rt.exports")
want="exports: $all names in avant_rt.exports ($abi ABI, $ints runtime-internal)"
if [ -f "$root/runtime/build/avant_rt.o" ]; then
  o=$(tx "$root/runtime/build"); rc=$?
  [ $rc -eq 0 ] && [ "$abi" -gt 0 ] && [ "$ints" -gt 0 ] && [ $((abi + ints)) -eq "$all" ] && case $o in "$want"*"avant_rt.o defines the same $all globally ("$ints" of them hidden)") true ;; *) false ;; esac
  say exports-real $? "rc=$rc $o (want $want)"
else
  [ $((abi + ints)) -eq "$all" ] && [ "$abi" -gt 0 ] && [ "$ints" -gt 0 ]
  say exports-real $? "abi=$abi int=$ints all=$all (no object built here)"
fi
grep -v '^avant_two$' "$w/list" > "$w/list-missing"
echo avant_gone >> "$w/list-missing"
o=$(tx "$w/obj" "$w/list-missing"); rc=$?
[ $rc -eq 1 ] && printf '%s\n' "$o" | grep -qx 'not defined: avant_gone' && printf '%s\n' "$o" | grep -qx 'not listed: avant_two' && printf '%s\n' "$o" | head -n 1 | grep -q '^exports: avant_rt.o differs from avant_rt.exports'
say exports-missing $? "rc=$rc $(echo "$o" | tr '\n' ';')"
grep -v '^avant_one$' "$w/list" > "$w/list-extra"
o=$(tx "$w/obj" "$w/list-extra"); rc=$?
[ $rc -eq 1 ] && [ "$(printf '%s\n' "$o" | sed -n '2,$p')" = 'not listed: avant_one' ]
say exports-extra $? "rc=$rc $(echo "$o" | tr '\n' ';')"
# avant_inner is hidden in the object: listing it in the ABI section, and a default-visibility name in the internal one
printf '# the ABI\navant_inner\navant_one\navant_three\navant_two\n# runtime-internal\n' > "$w/list-vis1"
printf '# the ABI\navant_one\navant_three\n# runtime-internal\navant_two\navant_inner\n' > "$w/list-vis2"
o1=$(tx "$w/obj" "$w/list-vis1"); r1=$?
o2=$(tx "$w/obj" "$w/list-vis2"); r2=$?
[ $r1 -eq 1 ] && [ $r2 -eq 1 ] && printf '%s\n' "$o2" | grep -qx 'wrong visibility: avant_two (listed as runtime-internal)' \
  && printf '%s\n' "$o1" | grep -qx 'wrong visibility: avant_inner (listed as ABI)'
say exports-visibility $? "r1=$r1 r2=$r2 $(echo "$o1" | tr '\n' ';') / $(echo "$o2" | tr '\n' ';')"
tx "$w/nodir" "$w/list" > /dev/null; ra=$?
tx "$w/obj" "$w/nolist" > /dev/null; rb=$?
[ $ra -eq 2 ] && [ $rb -eq 2 ]
say exports-usage $? "ra=$ra rb=$rb"
echo done
