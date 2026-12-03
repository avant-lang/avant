#!/bin/sh
# tools/cov-summary.py on made-up LCOV reports in a fake checkout (a git
# repository holding lib/std/a.av, compiler/c.av, tests/t.av and a
# codecov.yml ignoring tests/**). Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/cov-summary.sh WORK
#
#   cov-parts: one line a part, its files, lines and branches;
#   cov-ignore: a file under codecov.yml's ignore and a generated name
#     (<avant>) are left out, and said so;
#   cov-partial: a hit line with a branch not taken is Codecov's partial,
#     its figure below the plain line figure;
#   cov-suffix: a report naming a library file by its base name (a.av) is
#     read as that file, merged with the library's own report in the
#     directory line;
#   cov-summary-md: the Markdown table is appended to GITHUB_STEP_SUMMARY;
#   cov-soft: a missing report is said and the status stays 0.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/cov-summary.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"; mkdir -p "$w/r/lib/std" "$w/r/compiler" "$w/r/tests" || exit 2
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
r=$w/r
for f in lib/std/a.av compiler/c.av tests/t.av; do echo x > "$r/$f"; done
printf 'coverage:\n  status:\n    project: false\nignore:\n  - "tests/**"\n  - "tools/**"\n' > "$r/codecov.yml"
git -C "$r" init -q && git -C "$r" add -A && git -C "$r" -c user.name=t -c user.email=t@t commit -q -m fake
# lib: a.av 4 lines, 3 hit, line 2 hit with one of two branches taken; tests/t.av and <avant> left out
cat > "$w/lib.lcov" <<EOF
TN:
SF:$r/lib/std/a.av
DA:1,5
DA:2,3
DA:3,1
DA:4,0
BRDA:2,0,0,3
BRDA:2,0,1,0
end_of_record
SF:$r/tests/t.av
DA:1,1
end_of_record
SF:<avant>
DA:1,1
end_of_record
EOF
# compiler: c.av 2 lines hit; a.av by its base name, line 4 hit
cat > "$w/comp.lcov" <<'EOF'
TN:
SF:compiler/c.av
DA:1,1
DA:2,2
end_of_record
SF:a.av
DA:4,7
end_of_record
EOF
o=$w/out.txt
(cd "$r" && env GITHUB_STEP_SUMMARY="$w/summary.md" python3 -I "$root/tools/cov-summary.py" compiler="$w/comp.lcov" lib/std="$w/lib.lcov" runtime="$w/none.lcov" > "$o" 2>&1); rc=$?
grep -q '^coverage: compiler: 2 files, lines 3 of 3 (100.00%)' "$o" && grep -q '^coverage: lib/std: 1 files, lines 3 of 4 (75.00%), branches 1 of 2 (50.00%)' "$o"
say cov-parts $? "$(cat "$o")"
grep -q '^coverage: lib/std: .*left out: 1 generated or not in the repository, 1 ignored by codecov.yml$' "$o"
say cov-ignore $? "$(grep 'lib/std:' "$o")"
grep -q "^coverage: lib/std: .*Codecov's figure 50.00% (1 partial lines)" "$o"
say cov-partial $? "$(grep 'lib/std:' "$o")"
grep -q "^coverage: lib/std/ (every report merged, Codecov's directory figure): 1 files, lines 4 of 4 (100.00%)" "$o"
say cov-suffix $? "$(grep 'merged' "$o")"
grep -q '^| lib/std | 1 | 75.00% (3 of 4) | 50.00% (1 of 2) | 50.00% |$' "$w/summary.md" 2> /dev/null
say cov-summary-md $? "$(cat "$w/summary.md" 2> /dev/null)"
[ $rc -eq 0 ] && grep -q '^coverage: runtime: no report ' "$o"
say cov-soft $? "status $rc: $(grep runtime "$o")"
echo done
