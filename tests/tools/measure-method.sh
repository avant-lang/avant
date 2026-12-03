#!/bin/sh
# The measuring method's rule and loop: tools/rounds.py's verdict (the
# pooled rule and the per-layout rule with its gap), its loop without a
# warm-up, --stop-settled, and the timed hold (tools/hold.py). Run by
# tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/measure-method.sh WORK
#
# WORK is a new scratch directory.
#   verdict-pooled: a row whose head runs are all above every base run
#     loses beyond its spread;
#   verdict-layout: one above at three layouts of four by 2% (the ranges
#     meet at the fourth) loses by the per-layout rule;
#   verdict-gap: one above at every layout by 0.2% only (under the 0.5%
#     gap) is within its spread, and with --pl-gap 0.001 it loses;
#   verdict-faster: one below at three layouts by 2% gains by it;
#   verdict-sessions: a task timed one layout a session reads the runs of
#     all its sessions;
#   repeat-not-repeated: a row flagged by the per-layout rule alone at equal
#     instructions whose repeat session does not flag it reads within, the
#     table naming its repeat; a pooled verdict is not touched;
#   repeat-repeated: one its repeat flags again keeps its flag, named;
#   repeat-unequal-stands: a flag at unequal instructions stands without a
#     repeat; one at equal instructions without a repeat keeps its flag,
#     named as needing a repeat, also on standard output;
#   repeat-plan: --repeat-plan writes one hold.py chunk that times the rows
#     needing a repeat as their session did (rounds, RUN_JS, sides, layouts);
#   loop-no-warm-up: a fake task counts its runs: N rounds run it N times
#     a side, and session.txt says there is no warm-up;
#   loop-warm-up: --warm-up runs it once more;
#   stop-settled: a task whose runs meet on both sides (each run is fast
#     or slow in turn, the base slow first and the head fast first) leaves the rotation at the first round
#     where the walls it recorded meet (round 2 of 4 on an idle machine), and is named; a task whose head is
#     far slower runs every round; the round is read from the recorded walls, so a loaded machine, which adds
#     to each wall what it likes, moves neither the expectation nor the verdict;
#   stop-exempt: --stop-exempt keeps the meeting task every round;
#   stop-needs-two: --stop-settled with one side is refused;
#   hold-longest-first: tools/hold.py on two nodes, unpinned, takes the
#     chunks longest first as nodes come free (by the plan's lengths), runs
#     each with LEDGER_NODE set, and logs each in the walls form;
#   hold-after: the after steps run once every chunk has ended, logged
#     node=all;
#   hold-walls: an earlier walls file's lengths win over the plan's;
#   hold-fail: a chunk that fails makes the hold exit 1, and the others
#     still run;
#   hold-usage: a plan line of another form is refused;
#   stitched-same: tools/base-cache.sh --stitched-of gives two LangArena
#     parts whose stitched programs differ only in the part's own path one
#     directory, whose programs name it instead, with the arguments, the
#     helper and the task files beside them and SOURCE naming the first;
#   stitched-other: a part whose programs differ gives another;
#   stitched-refused: a directory that is not a part is refused.
# Prints one line per check, `ok: NAME` or `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/measure-method.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
mkdir -p "$w"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
R="python3 -I -B $root/tools/rounds.py"

# 1. The verdict on fabricated sessions: RUN SESSION ROUND SIDE TASK LAYOUT WALL_NS
run() {
  d=$w/$1/raw/round-$2; mkdir -p "$d"
  slug=$(echo "$4" | tr -d ':' | tr A-Z a-z)
  printf 'id\t%s--%s\nround\t%s\nwall_ns\t%d\nrss_kb\t1000\nexit\t0\noutput\tok\ntask\t%s\nside\t%s\nlayout\t%s\nundisturbed\tyes\n' \
    "$3" "$slug" "$2" "$6" "$4" "$3" "$5" > "$d/$3--$slug.run"
}
mkdir -p "$w/v1"; printf 'short\t0.2\nsides\tbase head\nlayouts\t0 16 32 48\n' > "$w/v1/params.tsv"
k=0
for L in 0 16 32 48; do
  for i in 1 2 3; do
    k=$((k + 1))
    run v1 $k base A::Pooled $L $((1000000000 + i * 1000000)); run v1 $k head A::Pooled $L $((1100000000 + i * 1000000))
    # B: 2% slower at 0, 16, 32; at 48 the head's runs meet the base's.
    if [ $L = 48 ]; then run v1 $k base B::Layout $L $((1000000000 + i * 10000000)); run v1 $k head B::Layout $L $((1005000000 + i * 1000000))
    else run v1 $k base B::Layout $L $((1000000000 + L * 10000000 + i * 1000000)); run v1 $k head B::Layout $L $((1020000000 + L * 10000000 + i * 1000000)); fi
    # C: 0.2% slower at every layout, the ranges apart; the pooled ranges meet through the layouts' own spread.
    run v1 $k base C::Small $L $((1000000000 + L * 10000000 + i * 100000)); run v1 $k head C::Small $L $((1002500000 + L * 10000000 + i * 100000))
    # D: 2% faster at 0, 16, 32.
    if [ $L = 48 ]; then run v1 $k base D::Faster $L $((1000000000 + i * 1000000)); run v1 $k head D::Faster $L $((1001000000 + i * 1000000))
    else run v1 $k base D::Faster $L $((1000000000 + L * 10000000 + i * 1000000)); run v1 $k head D::Faster $L $((980000000 + L * 10000000 + i * 1000000)); fi
  done
done
$R verdict --out "$w/v1out" "$w/v1" < /dev/null > "$w/v1.log" 2>&1; rc=$?
row() { grep "^| $1 " "$w/v1out/layouts.md" | awk -F'|' '{ print $(NF-1) }' | sed 's/^ *//; s/ *$//'; }
[ $rc -eq 0 ] && [ "$(row A::Pooled)" = "loses beyond spread" ]
say verdict-pooled $? "rc=$rc '$(row A::Pooled)' $(cat "$w/v1.log")"
[ "$(row B::Layout)" = "loses by the per-layout rule" ]
say verdict-layout $? "'$(row B::Layout)'"
$R verdict --pl-gap 0.001 --out "$w/v1gap" "$w/v1" < /dev/null > /dev/null 2>&1
g=$(grep "^| C::Small " "$w/v1gap/layouts.md" | awk -F'|' '{ print $(NF-1) }' | sed 's/^ *//; s/ *$//')
[ "$(row C::Small)" = "within spread" ] && [ "$g" = "loses by the per-layout rule" ]
say verdict-gap $? "0.5%: '$(row C::Small)', 0.1%: '$g'"
[ "$(row D::Faster)" = "gains by the per-layout rule" ]
say verdict-faster $? "'$(row D::Faster)'"
# The same B rows, one layout a session.
for L in 0 16 32 48; do
  mkdir -p "$w/s$L"; printf 'short\t0.2\nsides\tbase head\nlayouts\t%s\n' $L > "$w/s$L/params.tsv"
  for i in 1 2 3; do
    if [ $L = 48 ]; then run s$L $i base B::Layout $L $((1000000000 + i * 10000000)); run s$L $i head B::Layout $L $((1005000000 + i * 1000000))
    else run s$L $i base B::Layout $L $((1000000000 + L * 10000000 + i * 1000000)); run s$L $i head B::Layout $L $((1020000000 + L * 10000000 + i * 1000000)); fi
  done
done
$R verdict --layouts 0,16,32,48 --out "$w/sout" "$w/s0" "$w/s16" "$w/s32" "$w/s48" < /dev/null > "$w/s.log" 2>&1; rc=$?
[ $rc -eq 0 ] && grep -q '^| B::Layout .*| 3 / 0 | .* | loses by the per-layout rule |$' "$w/sout/layouts.md"
say verdict-sessions $? "rc=$rc $(grep 'B::Layout' "$w/sout/layouts.md")"

# 1b. A second session decides a per-layout flag at equal instructions.
printf 'rounds: 12 (no warm-up)\nrun_js: %s/run.js\nside base: %s/lay/base\nside head: %s/lay/head\n' "$w" "$w" "$w" > "$w/v1/session.txt"
# The repeat: B::Layout's head now meets the base everywhere; D::Faster faster again at three layouts.
mkdir -p "$w/rep"; printf 'short\t0.2\nsides\tbase head\nlayouts\t0 16 32 48\n' > "$w/rep/params.tsv"
k=0
for L in 0 16 32 48; do
  for i in 1 2 3; do
    k=$((k + 1))
    run rep $k base B::Layout $L $((1000000000 + L * 10000000 + i * 1000000)); run rep $k head B::Layout $L $((1001000000 + L * 10000000 + i * 1000000))
    if [ $L = 48 ]; then run rep $k base D::Faster $L $((1000000000 + i * 1000000)); run rep $k head D::Faster $L $((1001000000 + i * 1000000))
    else run rep $k base D::Faster $L $((1000000000 + L * 10000000 + i * 1000000)); run rep $k head D::Faster $L $((980000000 + L * 10000000 + i * 1000000)); fi
  done
done
# Counts: every row equal but D::Faster's, 2% fewer instructions in a second set.
printf 'a_pooled\t100\nb_layout\t100\nc_small\t100\nd_faster\t100\n' > "$w/ins-base.tsv"; cp "$w/ins-base.tsv" "$w/ins-head.tsv"
sed 's/^d_faster\t100$/d_faster\t98/' "$w/ins-base.tsv" > "$w/ins-head2.tsv"
$R verdict --out "$w/r1" --counts "$w/ins-base.tsv" "$w/ins-head.tsv" --repeat "$w/rep" "$w/v1" < /dev/null > "$w/r1.log" 2>&1; rc=$?
rrow() { grep "^| $2 " "$w/$1/layouts.md" | awk -F'|' '{ print $(NF-1) }' | sed 's/^ *//; s/ *$//'; }
rnote() { grep "^| $2 " "$w/$1/layouts.md" | awk -F'|' '{ print $(NF-2) }' | sed 's/^ *//; s/ *$//'; }
case "$(rnote r1 B::Layout)" in "loses by the per-layout rule (repeat "*"; not repeated)") ok=0 ;; *) ok=1 ;; esac
[ $rc -eq 0 ] && [ $ok = 0 ] && [ "$(rrow r1 B::Layout)" = "within spread" ] && [ "$(rrow r1 A::Pooled)" = "loses beyond spread" ]
say repeat-not-repeated $? "rc=$rc '$(rnote r1 B::Layout)' '$(rrow r1 B::Layout)' $(cat "$w/r1.log")"
case "$(rnote r1 D::Faster)" in "repeated (repeat "*"gains by the per-layout rule)") ok=0 ;; *) ok=1 ;; esac
[ $ok = 0 ] && [ "$(rrow r1 D::Faster)" = "gains by the per-layout rule" ]
say repeat-repeated $? "'$(rnote r1 D::Faster)' '$(rrow r1 D::Faster)'"
$R verdict --out "$w/r2" --counts "$w/ins-base.tsv" "$w/ins-head2.tsv" --repeat-plan "$w/plan" --repeat-out "$w/again" "$w/v1" < /dev/null > "$w/r2.log" 2>&1; rc=$?
[ $rc -eq 0 ] && [ "$(rrow r2 D::Faster)" = "gains by the per-layout rule" ] && [ -z "$(rnote r2 D::Faster)" ] \
  && [ "$(rrow r2 B::Layout)" = "loses by the per-layout rule" ] && [ "$(rnote r2 B::Layout)" = "needs a repeat" ] \
  && grep -qx 'needs a repeat: B::Layout' "$w/r2.log"
say repeat-unequal-stands $? "rc=$rc '$(rrow r2 D::Faster)' '$(rnote r2 B::Layout)' $(cat "$w/r2.log")"
grep -q "^chunk repeat -- python3 -I .*/tools/rounds.py langarena --rounds 12 --timeout 300 --run-js '$w/run.js' --side 'base=$w/lay/base' --side 'head=$w/lay/head' --out '$w/again/1' --layouts 0,16,32,48 'B::Layout'\$" "$w/plan" \
  && [ "$(grep -c '^chunk ' "$w/plan")" = 1 ]
say repeat-plan $? "$(cat "$w/plan" 2>/dev/null)"

# 2. The loop. Each fake task appends a line to its side's count file at every run.
lp=$w/loop
mkdir -p "$lp/base/0" "$lp/head/0"
for sd in base head; do
  # Fake::Meets: fast and slow in turn, on both sides, so their ranges meet from the second round on.
  # (the base slow first, the head fast first: apart after round 1, meeting after round 2)
  # (0.4 s against 0.01 s: wider than what a loaded machine adds to a run)
  odd=$([ $sd = base ] && echo 0.4 || echo 0.01); even=$([ $sd = base ] && echo 0.01 || echo 0.4)
  printf '#!/bin/sh\necho x >> %s/%s.meets\nn=$(wc -l < %s/%s.meets)\nif [ $((n %% 2)) = 1 ]; then sleep %s; else sleep %s; fi\necho 111\n' \
    "$lp" "$sd" "$lp" "$sd" "$odd" "$even" > "$lp/$sd/0/fake_meets"
  # Fake::Apart: the head 0.8 s slower than the base, every run.
  printf '#!/bin/sh\necho x >> %s/%s.apart\n[ %s = head ] && sleep 0.8\necho 222\n' "$lp" "$sd" "$sd" > "$lp/$sd/0/fake_apart"
done
chmod +x "$lp"/*/0/fake_*
printf '[\n  {\n    "name": "Fake::Meets",\n    "checksum": 111,\n  },\n  {\n    "name": "Fake::Apart",\n    "checksum": 222,\n  },\n]\n' > "$lp/run.js"
# --retries 0: a run is never run again, whatever the machine's load (the outside
# CPU time the rule reads spans the spawner's own start, so a program of a few
# milliseconds on a loaded machine can read above even the loosened limit, and a
# run again is one more run in the counts below).
loop() { # OUT ROUNDS FLAGS...
  o=$1; n=$2; shift 2; rm -f "$lp"/*.meets "$lp"/*.apart
  $R langarena --rounds "$n" --run-js "$lp/run.js" --out "$lp/$o" --side base="$lp/base" --side head="$lp/head" --layouts 0 --allow-governor \
    --cpu-tolerance 1 --max-involuntary 100000 --max-outside 100 --retries 0 "$@" < /dev/null > "$lp/$o.log" 2>&1
}
loop nowarm 2 Fake::Apart; rc=$?
[ $rc -eq 0 ] && [ "$(wc -l < "$lp/base.apart")" = 2 ] && [ "$(wc -l < "$lp/head.apart")" = 2 ] && grep -qx 'rounds: 2 (no warm-up)' "$lp/nowarm/session.txt"
say loop-no-warm-up $? "rc=$rc runs $(cat "$lp/base.apart" 2>/dev/null | wc -l); $(tail -2 "$lp/nowarm.log" | tr '\n' ';')"
loop warm 2 --warm-up Fake::Apart; rc=$?
[ $rc -eq 0 ] && [ "$(wc -l < "$lp/base.apart")" = 3 ] && grep -qx 'rounds: 2 (after one unmeasured warm-up of every row)' "$lp/warm/session.txt"
say loop-warm-up $? "rc=$rc runs $(cat "$lp/base.apart" 2>/dev/null | wc -l)"
# The round after which a fake task's rows leave the rotation, read from the walls the runs recorded: the first
# round whose runs so far, on each side, have ranges that meet (the rule of tools/rounds.py's settled, one layout);
# 0 when none of the first N - 1 rounds does (the last round is never followed by a decision). The fakes sleep
# for fixed times, but the wall a run records is the sleep plus whatever the machine's load adds, so the case
# does not expect a round: it expects the loop to leave at the round the recorded walls allow, whatever the
# load made of them (on an idle machine that is round 2 for Fake::Meets and none for Fake::Apart).
leave_round() { # DIR SLUG N
  r=1; blo=; bhi=; hlo=; hhi=
  while [ $r -lt "$3" ]; do
    bw=$(awk -F'\t' '$1 == "wall_ns" { print $2 }' "$1/raw/round-$r/base--$2.run" 2>/dev/null)
    hw=$(awk -F'\t' '$1 == "wall_ns" { print $2 }' "$1/raw/round-$r/head--$2.run" 2>/dev/null)
    [ -n "$bw" ] && [ -n "$hw" ] || break
    { [ -z "$blo" ] || [ "$bw" -lt "$blo" ]; } && blo=$bw
    { [ -z "$bhi" ] || [ "$bw" -gt "$bhi" ]; } && bhi=$bw
    { [ -z "$hlo" ] || [ "$hw" -lt "$hlo" ]; } && hlo=$hw
    { [ -z "$hhi" ] || [ "$hw" -gt "$hhi" ]; } && hhi=$hw
    if [ "$hlo" -le "$bhi" ] && [ "$hhi" -ge "$blo" ]; then echo "$r"; return; fi
    r=$((r + 1))
  done
  echo 0
}
# stop_case SLUG COUNTFILE: the loop ran the task's rows up to the round it left at (all 4 when the walls never
# met) and said so, and no round after it.
stop_case() {
  lr=$(leave_round "$lp/stop" "$1" 4); e=$lr; [ "$lr" = 0 ] && e=4
  [ "$(wc -l < "$lp/$2" 2>/dev/null)" = "$e" ] && [ -e "$lp/stop/raw/round-$e/head--$1.run" ] \
    && { [ "$e" = 4 ] || [ ! -e "$lp/stop/raw/round-$((e + 1))/head--$1.run" ]; } \
    && { [ "$lr" = 0 ] || grep "^round $lr: settled, leaving the rotation: " "$lp/stop/session.txt" | grep -Eq "base--$1( .*)? head--$1( |\$)"; } \
    && { [ "$lr" != 0 ] || ! grep -q "settled, leaving the rotation: .*$1" "$lp/stop/session.txt"; }
}
loop stop 4 --stop-settled; rc=$?
[ $rc -eq 0 ] && stop_case fake_meets base.meets && stop_case fake_apart head.apart \
  && grep -q '^stop: a row whose verdict is settled' "$lp/stop/session.txt"
say stop-settled $? "rc=$rc meets left at $(leave_round "$lp/stop" fake_meets 4) ran $(cat "$lp/base.meets" 2>/dev/null | wc -l), apart left at $(leave_round "$lp/stop" fake_apart 4) ran $(cat "$lp/head.apart" 2>/dev/null | wc -l); $(grep settled "$lp/stop/session.txt" 2>/dev/null)"
loop exempt 4 --stop-settled --stop-exempt Fake::Meets; rc=$?
[ $rc -eq 0 ] && [ "$(wc -l < "$lp/base.meets")" = 4 ] && ! grep -q 'leaving the rotation: .*fake_meets' "$lp/exempt/session.txt"
say stop-exempt $? "rc=$rc meets $(cat "$lp/base.meets" 2>/dev/null | wc -l)"
$R langarena --rounds 2 --run-js "$lp/run.js" --out "$lp/one" --side base="$lp/base" --layouts 0 --allow-governor --stop-settled < /dev/null > "$lp/one.log" 2>&1; rc=$?
[ $rc -ne 0 ] && grep -q 'stop-settled needs two sides' "$lp/one.log"
say stop-needs-two $? "rc=$rc $(cat "$lp/one.log")"
# 3. The hold.
h=$w/hold; mkdir -p "$h"
cat > "$h/plan" <<PLAN
# two nodes, four chunks and one step after them
chunk a 0.1 -- echo "start a \$LEDGER_NODE" >> $h/order; sleep 0.1
chunk b 1.2 -- echo "start b \$LEDGER_NODE" >> $h/order; sleep 1.2
chunk c 0.4 -- echo "start c \$LEDGER_NODE" >> $h/order; sleep 0.4
chunk d 0.8 -- echo "start d \$LEDGER_NODE" >> $h/order; sleep 0.8
after t16 -- echo "after \${LEDGER_NODE:-none}" >> $h/order
PLAN
python3 -I -B "$root/tools/hold.py" "$h/plan" --nodes 0,1 --pin none --log "$h/walls" < /dev/null > "$h/log" 2>&1; rc=$?
first=$(head -2 "$h/order" | awk '{ print $2 }' | sort | tr '\n' ' ')
[ $rc -eq 0 ] && [ "$first" = "b d " ] && [ "$(sed -n 3p "$h/order" | awk '{ print $2 }')" = c ] && [ "$(sed -n 4p "$h/order" | awk '{ print $2 }')" = a ] \
  && [ "$(grep -c ' node=[01] wall=[0-9]*s rc=0$' "$h/walls")" = 4 ] && grep -q '^start [ab] [01]$' "$h/order"
say hold-longest-first $? "rc=$rc order $(tr '\n' ';' < "$h/order") walls $(tr '\n' ';' < "$h/walls")"
[ "$(tail -1 "$h/order")" = "after none" ] && grep -q '^t16 node=all wall=[0-9]*s rc=0$' "$h/walls"
say hold-after $? "$(tail -1 "$h/order"); $(grep t16 "$h/walls")"
printf 'layouts a node=2 wall=900s rc=0\nb node=1 wall=0s rc=0\n' > "$h/prev"
python3 -I -B "$root/tools/hold.py" "$h/plan" --walls "$h/prev" --dry-run < /dev/null > "$h/dry" 2>&1; rc=$?
[ $rc -eq 0 ] && [ "$(head -1 "$h/dry")" = "a	900	walls" ] && [ "$(sed -n 2p "$h/dry" | cut -f1,3)" = "d	plan" ] && grep -q '^b	0	walls$' "$h/dry" && grep -q '^estimate: ' "$h/dry"
say hold-walls $? "rc=$rc $(tr '\n' ';' < "$h/dry")"
printf 'chunk ok -- echo ran >> %s/ran\nchunk bad -- exit 3\nafter post -- echo post >> %s/ran\n' "$h" "$h" > "$h/plan2"
python3 -I -B "$root/tools/hold.py" "$h/plan2" --nodes 0 --pin none --log "$h/walls2" < /dev/null > "$h/log2" 2>&1; rc=$?
[ $rc -eq 1 ] && [ "$(cat "$h/ran" | tr '\n' ' ')" = "ran post " ] && grep -q '^bad node=0 wall=[0-9]*s rc=3$' "$h/walls2" && grep -q 'not 0: bad' "$h/log2"
say hold-fail $? "rc=$rc $(cat "$h/ran" 2>/dev/null | tr '\n' ' '); $(cat "$h/log2")"
printf 'chunk x 0.1 echo no separator\n' > "$h/plan3"
python3 -I -B "$root/tools/hold.py" "$h/plan3" --pin none < /dev/null > "$h/log3" 2>&1; rc=$?
[ $rc -eq 2 ] && grep -q 'plan3:1: not ' "$h/log3"
say hold-usage $? "rc=$rc $(cat "$h/log3")"
# 4. The stitched programs keyed by content (tools/base-cache.sh --stitched-of).
st=$w/stitched
part() { # DIR TEXT: a fake LangArena part whose stitched program names DIR
  mkdir -p "$1/avant/langarena/tmp" "$1/avant/langarena/tasks" "$1/args"
  printf '// helper\n' > "$1/avant/langarena/helper.av"; printf 'fn task() {}\n' > "$1/avant/langarena/tasks/x.av"
  printf -- '--release\n--cpu=v3\n' > "$1/args/x"
  printf '// file: %s/avant/langarena/helper.av\n// file: %s/avant/langarena/tasks/x.av\n%s\n' "$1" "$1" "$2" > "$1/avant/langarena/tmp/x.av"
}
part "$st/cache-one/aaaa/la-1" 'fn main() { 1 }'
part "$st/cache-two/bbbbbbbb/la-22" 'fn main() { 1 }'
part "$st/cache-two/cccc/la-3" 'fn main() { 2 }'
c1=$(BASE_CACHE=$st/bc sh "$root/tools/base-cache.sh" --stitched-of "$st/cache-one/aaaa/la-1" < /dev/null 2> "$st/e1"); r1=$?
c2=$(BASE_CACHE=$st/bc sh "$root/tools/base-cache.sh" --stitched-of "$st/cache-two/bbbbbbbb/la-22" < /dev/null 2> "$st/e2"); r2=$?
c3=$(BASE_CACHE=$st/bc sh "$root/tools/base-cache.sh" --stitched-of "$st/cache-two/cccc/la-3" < /dev/null 2> "$st/e3"); r3=$?
[ $r1 -eq 0 ] && [ $r2 -eq 0 ] && [ -n "$c1" ] && [ "$c1" = "$c2" ] && [ -f "$c1/COMPLETE" ] \
  && grep -qx "// file: $c1/avant/langarena/helper.av" "$c1/avant/langarena/tmp/x.av" && ! grep -q 'cache-one' "$c1/avant/langarena/tmp/x.av" \
  && [ -f "$c1/args/x" ] && [ -f "$c1/avant/langarena/tasks/x.av" ] && [ "$(cat "$c1/SOURCE")" = "$st/cache-one/aaaa/la-1" ]
say stitched-same $? "rc=$r1/$r2 '$c1' '$c2' $(cat "$st/e1" "$st/e2")"
[ $r3 -eq 0 ] && [ -n "$c3" ] && [ "$c3" != "$c1" ]
say stitched-other $? "rc=$r3 '$c3' '$c1'"
mkdir -p "$st/notapart"
BASE_CACHE=$st/bc sh "$root/tools/base-cache.sh" --stitched-of "$st/notapart" < /dev/null > /dev/null 2> "$st/e4"; r4=$?
[ $r4 -eq 2 ] && grep -q 'is not a LangArena part' "$st/e4"
say stitched-refused $? "rc=$r4 $(cat "$st/e4")"
echo done
