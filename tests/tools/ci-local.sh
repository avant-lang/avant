#!/bin/sh
# tools/ci-local.sh and tools/ci-local.py without a container: the plan and
# the job scripts the rehearsal writes, on the real workflows and on a small
# fake one. Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/ci-local.sh WORK
#
#   real-plan: the real seed, release, native, diff and scheduled
#     workflows convert with nothing the rehearsal cannot do, every job of
#     each but release's publish, each after the jobs it needs (cflite's
#     actions run Docker themselves: it is not rehearsed here);
#   expr-env: ${{ env.X }}, ${{ github.workspace }} and A || B are replaced,
#     in the job's environment and in a step's script;
#   expr-hash: ${{ hashFiles('PATH') }} is the file's sha256;
#   step-order: the steps run in their order, each named, with the step's
#     own env;
#   if-output: an `if:` on a step's output is a shell test of that output;
#   if-always: `if: always()` runs after a failed step, a plain step not;
#   refuse-action: an action the rehearsal cannot do is refused, status 2,
#     named;
#   refuse-if: so is a condition it cannot read;
#   job-runs: the job script, run on this machine with /ci/ paths moved
#     under WORK, runs the steps, says each one's status and exits 1 when
#     one failed;
#   actions-pinned: every action the workflows use is pinned by a commit,
#     its release tag in a comment;
#   at-once, stop-kills, refuse-few: tools/ci-local.sh itself on a fake
#     checkout of two one-job workflows with a stub docker: the two run at
#     once, each on a CPU set of its own (where this process may use two
#     CPUs); a TERM during a job kills its container by name and ends the
#     rehearsal at once, status 143; a container of more CPUs than the
#     process may use is refused, status 2.
# Prints one line per check, `ok: NAME`, `skip: NAME: why` (no PyYAML) or
# `FAIL: NAME: why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/ci-local.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
rm -rf "$w"; mkdir -p "$w" || exit 2
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
py=$root/tools/ci-local.py
# How many times longer than on an idle machine a bound may run: one plus the
# one-minute load per CPU (at most 20): a stop that must end "at once" is about
# the stop, not about how late a loaded machine starts each process.
lf=$(awk -v n="$(nproc 2> /dev/null || echo 1)" '{ f = 1 + int($1 / n); if (f > 20) f = 20; print f }' /proc/loadavg 2> /dev/null || echo 1)
[ -n "$lf" ] || lf=1
# PyYAML reads the workflows; a machine without it (python3-yaml) skips every check, said
if ! python3 -I -c 'import yaml' 2> /dev/null; then
  for n in real-plan expr-env expr-hash step-order if-output if-always refuse-action refuse-if job-runs actions-pinned at-once stop-kills refuse-few; do
    echo "skip: $n: python3 has no PyYAML here (python3-yaml)"
  done
  echo done; exit 0
fi

# real-plan
CI_LOCAL_DRY=1 sh "$root/tools/ci-local.sh" "$w/dry" seed release native diff scheduled > "$w/dry.out" 2>&1
rc=$?
want="seed:seed seed:address seed:undefined seed:thread seed:checked seed:stress-age-1 seed:stress-age-2 seed:stress-age-3 seed:v4 seed:install-check release:binary release:install-check native:native diff:diff"
want="$want scheduled:fuzz-std scheduled:fuzz-http scheduled:fuzz-frontend scheduled:mutants scheduled:plants scheduled:gen scheduled:chaos scheduled:soak"
got=$(sed -n 's/^\([a-z0-9-]*:[a-z0-9-]*\): green (dry.*/\1/p' "$w/dry/summary.txt" | tr '\n' ' ' | sed 's/ $//')
[ $rc -eq 0 ] && [ "$got" = "$want" ]; say real-plan $? "status $rc, jobs '$got' ($(tail -3 "$w/dry.out" | tr '\n' ' '))"

# actions-pinned: every `uses:` of the real workflows names a commit and its tag
uses=$(grep -h -E '^ *(- )?uses:' "$root"/.github/workflows/*.yml)
bad=$(printf '%s\n' "$uses" | grep -v -E 'uses: [A-Za-z0-9_.-]+/[A-Za-z0-9_./-]+@[0-9a-f]{40} # v[0-9][0-9.]*$')
[ -n "$uses" ] && [ -z "$bad" ]; say actions-pinned $? "not pinned by a commit with its tag: $(echo "$bad" | tr '\n' ';')"

# a fake checkout with one workflow
f=$w/repo; mkdir -p "$f/.github/workflows" "$f/tools"
printf 'x\n' > "$f/tools/pin.sh"
cat > "$f/.github/workflows/t.yml" << 'EOF'
name: t
env:
  TOP: top-value
jobs:
  one:
    runs-on: ubuntu-26.04
    env:
      ROOTED: ${{ github.workspace }}/sub
      PICK: ${{ github.event.inputs.tag || github.ref_name }}
      KEY: k-${{ hashFiles('tools/pin.sh') }}
    steps:
      - uses: actions/checkout@v7
      - name: First ${{ env.TOP }}
        env:
          OWN: own-value
        run: |
          echo "first $TOP $ROOTED $PICK $OWN ${{ env.TOP }}" >> /ci/out/trace
      - name: Cache it
        id: c
        uses: actions/cache@v4
        with:
          path: /ci/out/cached
          key: ${{ env.KEY }}
      - name: Only on a miss
        if: steps.c.outputs.cache-hit != 'true'
        run: echo "miss" >> /ci/out/trace
      - name: Fails
        run: exit 3
      - name: Not after a failure
        run: echo "not" >> /ci/out/trace
      - name: Always
        if: always()
        run: echo "always $KEY" >> /ci/out/trace
  bad-action:
    runs-on: ubuntu-26.04
    steps:
      - uses: someone/else@v1
  bad-if:
    runs-on: ubuntu-26.04
    steps:
      - name: x
        if: github.ref == 'refs/heads/master' && contains(x, y)
        run: true
EOF
mkdir -p "$w/one"
python3 -I "$py" "$f/.github/workflows/t.yml" one "$w/one" github.ref_name=v9.9.9 > "$w/one.meta" 2> "$w/one.err"
rc=$?
grep -q '^export ROOTED=/home/runner/work/avant/avant/sub$' "$w/one/job.sh" && grep -q '^export PICK=v9.9.9$' "$w/one/job.sh" \
  && grep -q 'echo "first $TOP $ROOTED $PICK $OWN top-value"' "$w/one/step-02.sh" && grep -q "First top-value" "$w/one/job.sh"
say expr-env $? "status $rc: $(cat "$w/one.err")"
sum=$(sha256sum "$f/tools/pin.sh" | cut -d' ' -f1)
grep -q "^export KEY=k-$sum\$" "$w/one/job.sh"; say expr-hash $? "$(grep KEY "$w/one/job.sh")"
grep -q '"${ci_out_c_cache_hit:-}" != true' "$w/one/job.sh"; say if-output $? "$(grep 'Only on a miss' "$w/one/job.sh")"
python3 -I "$py" "$f/.github/workflows/t.yml" bad-action "$w/ba" > /dev/null 2> "$w/ba.err"
rc=$?
[ $rc -eq 2 ] && grep -q "cannot rehearse the action 'someone/else@v1'" "$w/ba.err"; say refuse-action $? "status $rc: $(cat "$w/ba.err")"
mkdir -p "$w/bi"
python3 -I "$py" "$f/.github/workflows/t.yml" bad-if "$w/bi" > /dev/null 2> "$w/bi.err"
rc=$?
[ $rc -eq 2 ] && grep -q "cannot rehearse the condition" "$w/bi.err"; say refuse-if $? "status $rc: $(cat "$w/bi.err")"

# job-runs: the script with its container paths moved under WORK
run=$w/run; mkdir -p "$run/ws" "$run/out" "$run/cache" "$run/artifacts"
sed -e "s#/home/runner/work/avant/avant#$run/ws#g" -e "s#/home/runner/work/_temp#$run/temp#g" -e "s#/ci/job#$w/one#g" \
    -e "s#/ci/out#$run/out#g" -e "s#/ci/cache#$run/cache#g" -e "s#/ci/artifacts#$run/artifacts#g" "$w/one/job.sh" > "$run/job.sh"
for s in "$w/one"/step-*.sh; do sed -i "s#/ci/out#$run/out#g" "$s"; done
bash "$run/job.sh" > "$run/log" 2>&1 < /dev/null
rc=$?
order=$(sed -n 's/^ci-local: step \([0-9]*\) \([a-zA-Z]*\) .*/\1 \2/p' "$run/log" | tr '\n' ',')
[ $rc -eq 1 ] && [ "$order" = "1 ok,2 ok,3 ok,4 ok,5 FAILED,6 skipped,7 ok," ]; say job-runs $? "status $rc, steps '$order'"
trace=$(tr '\n' '|' < "$run/out/trace")
[ "$trace" = "first top-value $run/ws/sub v9.9.9 own-value top-value|miss|always k-$sum|" ]; say step-order $? "trace '$trace'"
grep -q 'ci-local: step 7 ok' "$run/log" && ! grep -q '^not$' "$run/out/trace"; say if-always $? "$(grep 'step [67]' "$run/log")"

# A fake checkout with two one-job workflows and a stub docker, for the
# rehearsal's own running: the workflows at once on CPU sets of their own, a
# stop that kills the containers, and a refusal of too few CPUs.
fr=$w/fake; mkdir -p "$fr/tools" "$fr/.github/workflows"
cp "$root/tools/ci-local.sh" "$root/tools/ci-local.py" "$fr/tools/"
printf '[package]\nname = "fake"\nversion = "0.0.1"\n' > "$fr/avant.toml"
for n in one two; do
  cat > "$fr/.github/workflows/$n.yml" << EOF
name: $n
jobs:
  job:
    runs-on: ubuntu-26.04
    steps:
      - name: step
        run: true
EOF
done
git -C "$fr" init -q && git -C "$fr" add -A && git -C "$fr" -c user.name=t -c user.email=t@t commit -q -m fake
# The stub docker: `image inspect` finds every image; `run` records its name,
# its --cpuset-cpus and its start, sleeps STUB_SLEEP seconds (its pid in
# STUB_DIR/NAME.pid) and records its end; `kill NAME` records the kill and
# ends that run.
cat > "$w/docker" << 'EOF'
#!/bin/sh
d=$STUB_DIR
case "$1" in
  image) exit 0 ;;
  kill) echo "kill $2" >> "$d/calls"; [ -s "$d/$2.pid" ] && kill "$(cat "$d/$2.pid")" 2> /dev/null; exit 0 ;;
  run)
    shift; name=""; cpus=""
    while [ $# -gt 0 ]; do case "$1" in --name) name=$2; shift ;; --cpuset-cpus) cpus=$2; shift ;; esac; shift; done
    echo "start $name $cpus $(date +%s.%N)" >> "$d/calls"
    sleep "${STUB_SLEEP:-2}" & echo $! > "$d/$name.pid"; wait $!
    echo "end $name $(date +%s.%N)" >> "$d/calls"
    exit 0 ;;
esac
exit 0
EOF
chmod +x "$w/docker"
ncpus=$(sed -n 's/^Cpus_allowed_list:[[:space:]]*//p' /proc/self/status | tr ',' '\n' | awk -F- '{ n += ($2 == "" ? 1 : $2 - $1 + 1) } END { print n }')

# at-once: the two workflows at once, each on its own set of one CPU
mkdir -p "$w/s1"
if [ "$ncpus" -ge 2 ]; then
  (cd "$fr" && STUB_DIR="$w/s1" STUB_SLEEP=3 DOCKER="$w/docker" CI_LOCAL_CPUS=1 LEDGER_CPUS=2 CI_LOCAL_CACHE="$w/cache" \
    sh tools/ci-local.sh "$w/r1" one two > "$w/r1.out" 2>&1 < /dev/null); rc=$?
  starts=$(grep -c '^start ' "$w/s1/calls" 2> /dev/null)
  sets=$(awk '$1 == "start" { print $3 }' "$w/s1/calls" 2> /dev/null | sort -u | wc -l)
  # overlap: the second start comes before the first end
  over=$(awk '$1 == "start" { s[++n] = $4 } $1 == "end" && !e { e = $3 } END { print (n == 2 && s[2] < e) ? 1 : 0 }' "$w/s1/calls" 2> /dev/null)
  [ $rc -eq 0 ] && [ "$starts" = 2 ] && [ "$sets" = 2 ] && [ "$over" = 1 ] && grep -q '^ci-local: 2 workflows, up to 2 at once, 1 CPUs each$' "$w/r1/summary.txt"
  say at-once $? "status $rc, starts $starts, sets $sets, overlap $over; $(tr '\n' ';' < "$w/s1/calls" 2> /dev/null) $(tr '\n' ';' < "$w/r1/summary.txt" 2> /dev/null)"
else
  echo "skip: at-once: this process may use one CPU"
fi

# stop-kills: a TERM during a job kills its container (`docker kill NAME`) and the rehearsal ends at once
mkdir -p "$w/s2"
(cd "$fr" && STUB_DIR="$w/s2" STUB_SLEEP=120 DOCKER="$w/docker" CI_LOCAL_CACHE="$w/cache" CI_LOCAL_CPUS=1 CI_LOCAL_AT_ONCE=1 \
  exec sh tools/ci-local.sh "$w/r2" one > "$w/r2.out" 2>&1 < /dev/null) &
cp=$!
i=0; while ! grep -q '^start ' "$w/s2/calls" 2> /dev/null && [ $i -lt $((300 * lf)) ]; do sleep 0.1; i=$((i + 1)); done
t0=$(date +%s)
kill -TERM $cp; wait $cp; rc=$?
t1=$(date +%s)
name=$(awk '$1 == "start" { print $2; exit }' "$w/s2/calls" 2> /dev/null)
sp=$(cat "$w/s2/$name.pid" 2> /dev/null)
# The stub's `docker kill` signals the container's process; it is gone a
# moment later (a loaded machine runs the signal's end late): looked at for
# up to 5 s, scaled, before it counts as left.
left=0
if [ -n "$sp" ]; then
  i=0; while kill -0 "$sp" 2> /dev/null && [ $i -lt $((50 * lf)) ]; do sleep 0.1; i=$((i + 1)); done
  kill -0 "$sp" 2> /dev/null && left=1
fi
[ $rc -eq 143 ] && [ -n "$name" ] && grep -qx "kill $name" "$w/s2/calls" && [ $left = 0 ] && [ $((t1 - t0)) -lt $((10 * lf)) ] \
  && grep -q '^ci-local: stopped by a signal; every container killed$' "$w/r2/summary.txt"
say stop-kills $? "status $rc after $((t1 - t0)) s, container '$name', left $left; $(tr '\n' ';' < "$w/s2/calls" 2> /dev/null)"
[ -n "$sp" ] && kill "$sp" 2> /dev/null

# refuse-few: a container of more CPUs than the process may use is refused, named
(cd "$fr" && DOCKER="$w/docker" CI_LOCAL_CACHE="$w/cache" CI_LOCAL_CPUS=100000 sh tools/ci-local.sh "$w/r3" one > "$w/r3.out" 2>&1 < /dev/null); rc=$?
[ $rc -eq 2 ] && grep -q 'fewer than the 100000 a job.s container gets' "$w/r3.out"
say refuse-few $? "status $rc: $(head -c 300 "$w/r3.out")"
echo done
