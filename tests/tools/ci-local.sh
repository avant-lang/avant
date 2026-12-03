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
#   env-step: its first step, step 0 (not the workflow's), prints the
#     machine's environment (runner-env: lines: the CPUs, ulimit -a) before
#     the workflow's first step;
#   actions-pinned: every action the workflows use is pinned by a commit,
#     its release tag in a comment;
#   plan-order: the dry run's plan starts each job in a later round than
#     the jobs it needs, never two jobs of a round on one CPU, and the
#     seed workflow's jobs without a need in its first round (when there
#     are sets enough), the summary's job lines in the plan's order;
#   at-once, jobs-at-once, stop-kills, refuse-few: tools/ci-local.sh itself
#     on a fake checkout of two one-job workflows and one of three jobs
#     with a stub docker: the two workflows run at once, each on a CPU set
#     of its own (where this process may use two CPUs); the jobs of one
#     workflow run at once on sets of their own, a job that needs another
#     after it, each (and the archive checks) one call
#     of CI_LOCAL_RUNNER declaring its CPUs and named for it; a TERM during
#     a job kills its container by name and ends the rehearsal at once,
#     status 143; a container of more CPUs than the process may use is
#     refused, status 2;
#   container-stack: every container runs with a hosted runner's stack
#     limit, 16 MiB soft and the hard limit unlimited (docker's --ulimit),
#     and CI_LOCAL_STACK sets another.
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
  for n in real-plan plan-order expr-env expr-hash step-order if-output if-always refuse-action refuse-if job-runs env-step actions-pinned at-once jobs-at-once stop-kills refuse-few container-stack; do
    echo "skip: $n: python3 has no PyYAML here (python3-yaml)"
  done
  echo done; exit 0
fi

# real-plan
CI_LOCAL_DRY=1 sh "$root/tools/ci-local.sh" "$w/dry" seed release native diff scheduled > "$w/dry.out" 2>&1
rc=$?
want="seed:seed seed:address seed:undefined seed:thread seed:checked seed:stress-age-1 seed:stress-age-2 seed:stress-age-3 seed:v4 seed:install-check release:binary release:install-check native:native diff:fuzz diff:mutants diff:plants"
want="$want scheduled:fuzz-std scheduled:fuzz-http scheduled:fuzz-frontend scheduled:mutants scheduled:plants scheduled:gen scheduled:chaos scheduled:soak"
got=$(sed -n 's/^\([a-z0-9-]*:[a-z0-9-]*\): green (dry.*/\1/p' "$w/dry/summary.txt" | sort | tr '\n' ' ' | sed 's/ $//')
want=$(printf '%s\n' $want | sort | tr '\n' ' ' | sed 's/ $//')
[ $rc -eq 0 ] && [ "$got" = "$want" ]; say real-plan $? "status $rc, jobs '$got' ($(tail -3 "$w/dry.out" | tr '\n' ' '))"

# plan-order: the dry run's plan (`ci-local: plan: ROUND WF:JOB CPUS [after NEEDS]`) starts every job after the jobs it
# needs, in a later round; no two jobs of a round share a CPU; the summary writes the jobs in the plan's order; the
# seed workflow's jobs without a need (all but its install check) start in the first round when the sets allow
awk '
  /^ci-local: plan: / { r = $3; j = $4; round[j] = r; n++; order[n] = j
    split($5, c, ","); for (k in c) { if ((r, c[k]) in used) bad = bad " cpu " c[k] " twice in round " r; used[r, c[k]] = 1 }
    if ($6 == "after") { m = split($7, a, ","); for (k = 1; k <= m; k++) if (!(a[k] in round) || round[a[k]] >= r) bad = bad " " j " not after " a[k] } }
  /: green \(dry/ { g++; sub(/: green.*/, ""); if (order[g] != $0) bad = bad " order " g ": " $0 }
  END { if (n == 0) bad = " no plan"; printf "%s", bad }' "$w/dry/summary.txt" > "$w/plan.bad"
nsets=$(sed -n 's/^ci-local: [0-9]* jobs of [0-9]* workflows, up to \([0-9]*\) at once.*/\1/p' "$w/dry/summary.txt")
first=$(grep -c '^ci-local: plan: 1 seed:' "$w/dry/summary.txt")
[ ! -s "$w/plan.bad" ] && { [ "${nsets:-0}" -lt 9 ] || [ "$first" = 9 ]; } \
  && grep -q "^ci-local: plan: [0-9]* seed:install-check [0-9,]* after seed:seed$" "$w/dry/summary.txt"
say plan-order $? "$(cat "$w/plan.bad"); sets $nsets, seed's first round $first; $(grep '^ci-local: plan' "$w/dry/summary.txt" | tr '\n' ';')"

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
[ $rc -eq 1 ] && [ "$order" = "0 ok,1 ok,2 ok,3 ok,4 ok,5 FAILED,6 skipped,7 ok," ]; say job-runs $? "status $rc, steps '$order'"
awk '/^runner-env: cpus:/ { c = NR } /ulimit|stack\(kbytes\)|stack size/ && !u { u = NR } /^ci-local: step 1 / { s = NR } END { exit !(c && u && s && c < s && u < s) }' "$run/log"
say env-step $? "$(sed -n '1,/^ci-local: step 1 /p' "$run/log" | head -20 | tr '\n' ';')"
trace=$(tr '\n' '|' < "$run/out/trace")
[ "$trace" = "first top-value $run/ws/sub v9.9.9 own-value top-value|miss|always k-$sum|" ]; say step-order $? "trace '$trace'"
grep -q 'ci-local: step 7 ok' "$run/log" && ! grep -q '^not$' "$run/out/trace"; say if-always $? "$(grep 'step [67]' "$run/log")"

# A fake checkout with two one-job workflows, a workflow of three jobs (the
# third needs the first) and a stub docker, for the rehearsal's own running:
# the workflows at once on CPU sets of their own, the jobs of one workflow
# at once, each a runner call of its own, a stop that kills the containers,
# and a refusal of too few CPUs.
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
cat > "$fr/.github/workflows/three.yml" << EOF
name: three
jobs:
  a:
    runs-on: ubuntu-26.04
    steps:
      - run: true
  b:
    runs-on: ubuntu-26.04
    steps:
      - run: true
  c:
    runs-on: ubuntu-26.04
    needs: a
    steps:
      - run: true
EOF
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
    shift; name=""; cpus=""; ul=""
    while [ $# -gt 0 ]; do case "$1" in --name) name=$2; shift ;; --cpuset-cpus) cpus=$2; shift ;; --ulimit) ul="$ul $2"; shift ;; esac; shift; done
    echo "start $name $cpus $(date +%s.%N)" >> "$d/calls"
    echo "ulimit $name$ul" >> "$d/ulimits"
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
  [ $rc -eq 0 ] && [ "$starts" = 2 ] && [ "$sets" = 2 ] && [ "$over" = 1 ] && grep -q '^ci-local: 2 jobs of 2 workflows, up to 2 at once, 1 CPUs each (at the widest 2 CPUs)$' "$w/r1/summary.txt"
  say at-once $? "status $rc, starts $starts, sets $sets, overlap $over; $(tr '\n' ';' < "$w/s1/calls" 2> /dev/null) $(tr '\n' ';' < "$w/r1/summary.txt" 2> /dev/null)"
else
  echo "skip: at-once: this process may use one CPU"
fi

# container-stack: a container has the 16 MiB stack, the hard limit unlimited; CI_LOCAL_STACK=8192 gives 8 MiB
mkdir -p "$w/s5" "$w/s6"
(cd "$fr" && STUB_DIR="$w/s5" STUB_SLEEP=0 DOCKER="$w/docker" CI_LOCAL_CPUS=1 CI_LOCAL_CACHE="$w/cache" \
  sh tools/ci-local.sh "$w/r5" one > "$w/r5.out" 2>&1 < /dev/null)
(cd "$fr" && STUB_DIR="$w/s6" STUB_SLEEP=0 DOCKER="$w/docker" CI_LOCAL_CPUS=1 CI_LOCAL_STACK=8192 CI_LOCAL_CACHE="$w/cache" \
  sh tools/ci-local.sh "$w/r6" one > "$w/r6.out" 2>&1 < /dev/null)
grep -q ' stack=16777216:-1$' "$w/s5/ulimits" 2> /dev/null && grep -q ' stack=8388608:-1$' "$w/s6/ulimits" 2> /dev/null
say container-stack $? "default: $(tr '\n' ';' < "$w/s5/ulimits" 2> /dev/null); CI_LOCAL_STACK=8192: $(tr '\n' ';' < "$w/s6/ulimits" 2> /dev/null)"

# jobs-at-once: the three jobs of one workflow through a stub runner (which logs its words and runs the command): a and b
# at once on sets of their own, c after a has ended; each job one runner call declaring its CPUs and named for its job
cat > "$w/runner" << 'EOF'
#!/bin/sh
step=""; cpus=""
while [ $# -gt 0 ] && [ "$1" != -- ]; do case "$1" in --step) step=$2; shift ;; --cpus) cpus=$2; shift ;; esac; shift; done
shift
echo "runner cpus=$cpus step=$step" >> "$STUB_DIR/runner"
exec "$@"
EOF
mkdir -p "$w/s4"
if [ "$ncpus" -ge 2 ]; then
  (cd "$fr" && STUB_DIR="$w/s4" STUB_SLEEP=3 DOCKER="$w/docker" CI_LOCAL_CPUS=1 CI_LOCAL_CACHE="$w/cache" CI_LOCAL_RUNNER="sh $w/runner --cpus @CPUS@" \
    sh tools/ci-local.sh "$w/r4" three > "$w/r4.out" 2>&1 < /dev/null); rc=$?
  at() { awk -v k="$1" -v j="$2" -v f="$3" '$1 == k && $2 ~ ("-three-" j "$") { print $f }' "$w/s4/calls" 2> /dev/null; }
  ja=$(at start a 4); jb=$(at start b 4); jc=$(at start c 4); ea=$(at end a 3); eb=$(at end b 3); sa=$(at start a 3); sb=$(at start b 3)
  ok=$(awk -v a="$ja" -v b="$jb" -v c="$jc" -v ea="$ea" -v eb="$eb" 'BEGIN { print (a != "" && b != "" && c != "" && a < eb && b < ea && c >= ea) ? 1 : 0 }')
  calls=$(sort "$w/s4/runner" 2> /dev/null | tr '\n' ';')
  [ $rc -eq 0 ] && [ "$ok" = 1 ] && [ -n "$sa" ] && [ "$sa" != "$sb" ] \
    && [ "$calls" = "runner cpus=1 step=ci-local: three:a;runner cpus=1 step=ci-local: three:b;runner cpus=1 step=ci-local: three:c;runner cpus=4 step=ci-local: archive checks;" ] \
    && grep -q '^ci-local: plan: 1 three:a ' "$w/r4/summary.txt" && grep -q '^ci-local: plan: 1 three:b ' "$w/r4/summary.txt" \
    && grep -q '^ci-local: plan: 2 three:c [0-9,]* after three:a$' "$w/r4/summary.txt" && grep -q ', each job a runner call of its own$' "$w/r4/summary.txt"
  say jobs-at-once $? "status $rc, at once $ok, sets $sa/$sb; runner calls $calls; $(tr '\n' ';' < "$w/s4/calls" 2> /dev/null) $(tr '\n' ';' < "$w/r4/summary.txt" 2> /dev/null)"
else
  echo "skip: jobs-at-once: this process may use one CPU"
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
