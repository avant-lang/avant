#!/bin/sh
# ci-local.sh — the CI workflows' jobs rehearsed on this machine, before a push.
#
#   sh tools/ci-local.sh OUT [WORKFLOW[:JOB,JOB...]]...     (from the checkout root)
#
# Each job named (default: every job of `seed`, the pull request's gate) runs
# in a clean container of its runner's image (ubuntu-26.04 → ubuntu:26.04,
# ubuntu-24.04 → ubuntu:24.04), as an unprivileged user `runner` with
# passwordless sudo and none of this machine's tools (no perf, no LLVM, no
# seed in bin/), on a shallow clone of the commit (CI_LOCAL_REF, default HEAD;
# HEAD detached at it, as actions/checkout leaves it) at the runner's
# workspace path, with no system-call filter of the container's own (a
# hosted runner is a virtual machine). tools/ci-local.py turns the job into a
# script of its `run:` steps, its expressions and the few actions the
# workflows take (checkout, cache, upload and download of artifacts;
# Codecov's uploads are skipped); a step or an expression it cannot rehearse
# is named, before anything runs, and its job is not run (red). Jobs run
# after the jobs they `needs:` and pass artifacts on as on GitHub. The
# `publish` job of `release` never runs (it writes to GitHub).
#
# Each container has a hosted runner's stack limit, CI_LOCAL_STACK KiB (default
# 16384, soft; the hard limit unlimited): GitHub's ubuntu-26.04 images since
# ubuntu26/20261122.9 run jobs under a 16 MiB stack limit, where the images
# before them, Docker's default and most Linux hosts have 8 MiB, and the
# stack limit is what a program's main thread, pool workers and C threads
# get (a stack overflow's message names it, and a deep recursion's depth
# follows it); a rehearsal under 8 MiB passed where the pull request's jobs
# read 16. Every job's first step (step 0, not in the workflow) prints the
# container's environment as .github/runner-env.sh reads it (the kernel, the
# CPUs, the memory, the cgroup's limits, ulimit -a soft and hard), as the
# hosted jobs print it in their runner speed step, so the next difference
# between a runner and a container shows in the two logs.
#
# Each container gets CI_LOCAL_CPUS CPUs (default 4, a hosted runner's) of
# those this process may use, and the host network (apt, LLVM's release, the
# seed's download). The jobs run as on GitHub: every job named, of every
# workflow named, starts at once unless it `needs:` another job named, which
# it starts after (a need that is not green skips it, named); each on a CPU
# set of its own: the CPUs this process may use are cut into sets of
# CI_LOCAL_CPUS, and a job takes a free set (a lock file per set in
# CI_LOCAL_CACHE, so two rehearsals at once never share one either). With
# CI_LOCAL_RUNNER (the lock runner's command words, its word `@CPUS@` the
# CPUs a job declares) each job, and each image build and the archive
# checks, is one runner call of its own, named `ci-local: WF:JOB`, that
# declares its CPUs and waits for them in the runner's queue: run the
# rehearsal outside the runner then, so a workflow of many jobs holds no
# single shared run for the sum of them. As many jobs run at once as there
# are sets (inside a runner call, without CI_LOCAL_RUNNER: as many as
# LEDGER_CPUS, the CPUs `ledger run --cpus N` granted, holds), at least one;
# CI_LOCAL_AT_ONCE=N says otherwise (1: one after another). The summary
# gives the plan first (`ci-local: plan: ROUND WF:JOB CPUS [after NEEDS]`:
# the jobs as they would start if each took the same time) and how many
# CPUs the rehearsal declares at its widest. A process that may use fewer
# than CI_LOCAL_CPUS CPUs is refused (status 2), and each job's CPUs are
# named in the summary: the checks need no CPU by number (they read their
# own affinity mask), but one that checks four CPUs at once is skipped in a
# container of fewer. A job's time is its container's, from its start (a
# runner's wait for the lock left out), as is CI_LOCAL_TIMEOUT's bound. A
# TERM, INT or HUP stops every running container (`docker kill`) and every
# runner call still waiting before the rehearsal exits, so none holds the
# machine after it. The image is the runner's base with what a hosted runner has
# and the base image lacks (sudo, ca-certificates, curl, git, xz-utils,
# gnupg, python3, file, bc, and build-essential: a hosted runner has a C
# compiler, which the install check's smoke test links with): built once as
# avant-ci-local:VERSION-HASH.
# LLVM's 630 MB cache is kept across rehearsals in CI_LOCAL_CACHE (default
# ~/.cache/avant-ci-local). DOCKER names the client (default docker; `sudo
# docker` where the socket is root's).
#
# What it cannot show: a change of GitHub's runner image itself (its
# preinstalled packages, apt's architecture variants), the network, and
# GitHub's own services. What it shows: a step that fails for this
# repository's reasons on a clean ubuntu-26.04 without this machine's tools.
#
#   OUT/JOB.log          the job's output (each step between ::group:: lines)
#   OUT/summary.txt      one line per job and per failed step, per workflow's CPUs, per check of an archive
#   OUT/jobs/JOB/        the job's script and steps; OUT/artifacts/ the artifacts
#
# With CI_LOCAL_CANON=DIR (canonical sources, DIR/*.av) and CI_LOCAL_COMPARE=
# ARCHIVE the archives the rehearsal built are checked too (tools/ci-archives.sh:
# the canonical binaries of the seed and release archives compared with each
# other, with the release's tables when CI_LOCAL_CANON_SUMS=FILE is given, the
# seed archive against another build of the commit).
#
# With CI_LOCAL_BASE=REV the rehearsal is of a pull request into REV: the clone
# holds REV's commit too (fetched with depth 1, as a job fetches its base),
# and the jobs see it as github.event.pull_request.base.sha, the
# diff-aware jobs' base.
#
# CI_LOCAL_CONTEXT="NAME=VALUE ..." sets more of GitHub's context for every job, such
# as a manual run's inputs (github.event.inputs.NAME=VALUE): a scheduled workflow's
# jobs are rehearsed so, once each, at their smallest sizes.
#
# Environment: CI_LOCAL_REF, CI_LOCAL_BASE, CI_LOCAL_CONTEXT, CI_LOCAL_CPUS, CI_LOCAL_STACK, CI_LOCAL_RUNNER, CI_LOCAL_AT_ONCE, CI_LOCAL_CACHE, CI_LOCAL_TAG
# (release: the tag, default v and avant.toml's version), CI_LOCAL_TIMEOUT
# (seconds a job may take, default 5400), DOCKER, CI_LOCAL_FROM (an earlier
# rehearsal's OUT of the same commit: its green jobs and artifacts reused), CI_LOCAL_DRY=1 (write every
# job's script and the plan, run nothing: its test, and a check that a
# workflow holds nothing the rehearsal cannot do).
# Status 0 when every job is green, 1 otherwise, 2 on a usage error.
set -u
[ $# -ge 1 ] || { sed -n '2,/^set -u/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//' >&2; exit 2; }
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2
out=$(realpath -m "$1"); shift
[ -e "$out" ] && { echo "ci-local.sh: $out exists" >&2; exit 2; }
docker=${DOCKER:-docker}
ref=${CI_LOCAL_REF:-HEAD}
ncpu=${CI_LOCAL_CPUS:-4}
stack_kib=${CI_LOCAL_STACK:-16384}
case $stack_kib in ''|*[!0-9]*) echo "ci-local.sh: CI_LOCAL_STACK must be KiB, a number" >&2; exit 2 ;; esac
cache=${CI_LOCAL_CACHE:-$HOME/.cache/avant-ci-local}
limit=${CI_LOCAL_TIMEOUT:-5400}
commit=$(git rev-parse --verify "$ref^{commit}" 2> /dev/null) || { echo "ci-local.sh: no commit $ref" >&2; exit 2; }
version=$(git show "$commit:avant.toml" | sed -n 's/^version *= *"\([^"]*\)".*/\1/p' | head -n 1)
tag=${CI_LOCAL_TAG:-v$version}
[ $# -gt 0 ] || set -- seed
mkdir -p "$out/jobs" "$out/artifacts" "$cache" || exit 2
: > "$out/summary.txt"
# CI_LOCAL_FROM=OUT of an earlier rehearsal of the same commit: its green jobs count as green here and its artifacts
# are copied, so a later job is rehearsed again alone
if [ -n "${CI_LOCAL_FROM:-}" ]; then
  grep -q "^ci-local: commit $(git rev-parse --verify "$ref^{commit}") " "$CI_LOCAL_FROM/summary.txt" 2> /dev/null \
    || { echo "ci-local.sh: $CI_LOCAL_FROM is not a rehearsal of $ref" >&2; exit 2; }
  cp -a "$CI_LOCAL_FROM/artifacts/." "$out/artifacts/" && grep -E '^[a-z-]+:[a-z-]+: green' "$CI_LOCAL_FROM/summary.txt" | sed 's/: green (/: green (from an earlier rehearsal: /' >> "$out/summary.txt"
fi
echo "ci-local: commit $commit (tree $(git rev-parse "$commit^{tree}")), $ncpu CPUs" >> "$out/summary.txt"
# The commit as actions/checkout leaves it: a shallow clone, HEAD detached at it, so the steps that read git (the
# archive's commit time, the build record's commit) see what they see on GitHub. The workflows are read from it too,
# not from this checkout's working tree.
{ mkdir -p "$out/commit" && git -C "$out/commit" init -q && \
  git -C "$out/commit" fetch -q --depth 1 "file://$root" "$commit" && git -C "$out/commit" checkout -q --detach FETCH_HEAD; } \
  > "$out/checkout.log" 2>&1 || { echo "ci-local.sh: the checkout of $commit failed ($out/checkout.log)" >&2; exit 2; }
# CI_LOCAL_BASE: the pull request's base commit, in the clone beside it (HEAD stays the commit).
pr=""
if [ -n "${CI_LOCAL_BASE:-}" ]; then
  basec=$(git rev-parse --verify "${CI_LOCAL_BASE}^{commit}" 2> /dev/null) || { echo "ci-local.sh: no commit $CI_LOCAL_BASE" >&2; exit 2; }
  git -C "$out/commit" fetch -q --depth 1 "file://$root" "$basec" >> "$out/checkout.log" 2>&1 || { echo "ci-local.sh: the base $basec could not be fetched ($out/checkout.log)" >&2; exit 2; }
  pr="github.event.pull_request.base.sha=$basec"
  echo "ci-local: a pull request into $basec (CI_LOCAL_BASE=$CI_LOCAL_BASE)" >> "$out/summary.txt"
fi

# The CPU sets: the CPUs this process may use, in order, cut into sets of $ncpu (a last, smaller one is left out).
allowed=$(sed -n 's/^Cpus_allowed_list:[[:space:]]*//p' /proc/self/status)
sets=$(printf '%s\n' "$allowed" | tr ',' '\n' | awk -F- -v n="$ncpu" '
  { lo = $1; hi = ($2 == "" ? $1 : $2); for (c = lo; c <= hi; c++) { s = s (k % n ? "," : "") c; k++; if (k % n == 0) { print s; s = "" } } }')
nsets=$(printf '%s' "$sets" | grep -c .)
if [ "$nsets" -eq 0 ]; then
  echo "ci-local.sh: this process may use the CPUs $allowed, fewer than the $ncpu a job's container gets (CI_LOCAL_CPUS)" >&2
  exit 2
fi
[ "$ncpu" -ge 4 ] || echo "ci-local: $ncpu CPUs a container, fewer than a hosted runner's 4: a check of four CPUs at once is skipped in it" >> "$out/summary.txt"

# image RUNS_ON: the rehearsal's image for a runner label, built when missing.
image() {
  case "$1" in
    ubuntu-26.04) base=ubuntu:26.04 ;;
    ubuntu-24.04) base=ubuntu:24.04 ;;
    *) echo "ci-local.sh: no image for runs-on $1" >&2; return 1 ;;
  esac
  d="$out/image-$1"; mkdir -p "$d"
  # built (or found) once a rehearsal: the workflows at once ask for it again
  [ -s "$d/tag" ] && { cat "$d/tag"; return 0; }
  cat > "$d/Dockerfile" << EOF
FROM $base
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \\
      sudo ca-certificates curl git xz-utils gnupg python3 file bc build-essential \\
    && rm -rf /var/lib/apt/lists/*
RUN (getent passwd $(id -u) | cut -d: -f1 | xargs -r userdel -r 2> /dev/null || true) \\
    && useradd -m -u $(id -u) -s /bin/bash runner \\
    && echo 'runner ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/runner \\
    && mkdir -p /home/runner/work/avant/avant && chown -R runner /home/runner/work
USER runner
EOF
  tagname="avant-ci-local:$1-$(sha256sum "$d/Dockerfile" | cut -c1-12)"
  if ! $docker image inspect "$tagname" > /dev/null 2>&1; then
    echo "ci-local: building $tagname from $base" >> "$out/summary.txt"
    echo "ci-local: building $tagname from $base" >&2
    # shellcheck disable=SC2086 # DOCKER may be two words
    via "ci-local: image $1" "$ncpu" $docker build -q -t "$tagname" "$d" > "$d/build.log" 2>&1 < /dev/null \
      || { echo "ci-local.sh: the image $tagname did not build ($d/build.log)" >&2; return 1; }
  fi
  echo "$tagname" > "$d/tag"
  echo "$tagname"
}

# The jobs to run: each argument's jobs (default all but publish), in the workflow's order.
plan=""
for arg in "$@"; do
  wf=${arg%%:*}; f=$out/commit/.github/workflows/$wf.yml
  [ -f "$f" ] || { echo "ci-local.sh: no workflow $f" >&2; exit 2; }
  case "$arg" in
    *:*) jobs=$(printf '%s' "${arg#*:}" | tr ',' ' ') ;;
    *) jobs=$(python3 -I -c 'import sys, yaml; print(" ".join(j for j in yaml.safe_load(open(sys.argv[1]))["jobs"] if j != "publish"))' "$f") || exit 2 ;;
  esac
  for j in $jobs; do case " $plan " in *" $wf:$j "*) ;; *) plan="$plan $wf:$j" ;; esac; done
done

# Each job's script, written once before anything runs, its runs-on and needs in OUT/jobs/WF-JOB/meta (none when the
# rehearsal cannot do the job: said on standard error, and in the summary when its turn comes).
for wj in $plan; do
  wf=${wj%%:*}; j=${wj#*:}; jd="$out/jobs/$wf-$j"; mkdir -p "$jd"
  python3 -I tools/ci-local.py "$out/commit/.github/workflows/$wf.yml" "$j" "$jd" "github.ref=refs/tags/$tag" "github.ref_name=$tag" ${pr:+"$pr"} ${CI_LOCAL_CONTEXT:-} > "$jd/meta" \
    || rm -f "$jd/meta"
done
# deps WF:JOB: the jobs of the plan it needs (a need outside the plan is only checked green when the job starts)
deps() {
  for d_n in $(sed -n 's/^needs //p' "$out/jobs/${1%%:*}-${1#*:}/meta" 2> /dev/null); do
    case " $plan " in *" ${1%%:*}:$d_n "*) echo "${1%%:*}:$d_n" ;; esac
  done
}

# The runner (CI_LOCAL_RUNNER): its command words for one job, `@CPUS@` its CPUs, the step named; none: as it is.
runner=${CI_LOCAL_RUNNER:-}
via() { # STEP CPUS COMMAND...
  v_step=$1 v_cpus=$2; shift 2
  if [ -n "$runner" ]; then
    # shellcheck disable=SC2046 # the runner's words
    $(printf '%s' "$runner" | sed "s/@CPUS@/$v_cpus/g") --step "$v_step" -- "$@"
  else "$@"; fi
}
# via_exec STEP CPUS COMMAND...: the same in place of the calling (background) shell, so its pid is the runner's
via_exec() {
  v_step=$1 v_cpus=$2; shift 2
  if [ -n "$runner" ]; then
    # shellcheck disable=SC2046 # the runner's words
    exec $(printf '%s' "$runner" | sed "s/@CPUS@/$v_cpus/g") --step "$v_step" -- "$@"
  else exec "$@"; fi
}

# The running jobs, one file each in $out/running (the container's name, holding the pid of the job's runner or
# docker client), so a stop finds them; a stop kills the containers, the runners still waiting and the jobs' shells.
mkdir -p "$out/running" "$out/ended"
stop_all() {
  for f in "$out"/running/*; do
    [ -e "$f" ] || continue
    $docker kill "$(basename "$f")" > /dev/null 2>&1
    [ -s "$f" ] && kill "$(cat "$f")" 2> /dev/null
  done
  for p in ${started:-}; do kill "${p#*=}" 2> /dev/null; done
  echo "ci-local: stopped by a signal; every container killed" >> "$out/summary.txt"
}
trap 'stop_all; exit 143' TERM
trap 'stop_all; exit 130' INT
trap 'stop_all; exit 129' HUP

# job WF JOB CPUSET: one job in its container; its line in the summary
job() {
  wf=$1; j=$2; cpus=$3; jd="$out/jobs/$wf-$j"; mkdir -p "$out/out-$wf-$j"
  [ -s "$jd/meta" ] || { echo "$wf:$j: cannot rehearse (see above)" >> "$out/summary.txt"; return 1; }
  meta=$(cat "$jd/meta")
  for n in $(printf '%s\n' "$meta" | sed -n 's/^needs //p'); do
    grep -q "^$wf:$n: green" "$out/summary.txt" || { echo "$wf:$j: skipped: it needs $n, which is not green" >> "$out/summary.txt"; return 1; }
  done
  if [ "${CI_LOCAL_DRY:-0}" = 1 ]; then
    echo "$wf:$j: green (dry: written, not run; runs-on $(printf '%s\n' "$meta" | sed -n 's/^runs-on //p'))" >> "$out/summary.txt"; return 0
  fi
  img=$(cat "$out/image-$(printf '%s\n' "$meta" | sed -n 's/^runs-on //p')/tag" 2> /dev/null) && [ -n "$img" ] \
    || { echo "$wf:$j: RED: no image for its runner" >> "$out/summary.txt"; return 1; }
  # the workspace as actions/checkout leaves it, a copy of the commit's shallow clone
  src="$out/src-$wf-$j"; cp -a "$out/commit" "$src" || { echo "$wf:$j: RED: the workspace copy failed" >> "$out/summary.txt"; return 1; }
  name="ci-local-$$-$wf-$j"
  echo "ci-local: $wf:$j in $img on CPUs $cpus" >> "$out/summary.txt"
  echo "ci-local: $wf:$j in $img on CPUs $cpus (log $out/$wf-$j.log)"
  # seccomp unconfined: a hosted runner is a virtual machine, with no container's system-call filter (tools/la-run.c
  # installs a seccomp filter of its own, which the container's default profile refuses). Started in the background
  # and waited for, so a signal reaches the trap at once, not when the container ends. Through the runner, the job's
  # time (and CI_LOCAL_TIMEOUT) is from its container's start, the runner's wait for the lock left out.
  : > "$out/running/$name"
  # shellcheck disable=SC2086 # DOCKER may be two words
  via_exec "ci-local: $wf:$j" "$ncpu" sh -c 'date +%s > "$1"; shift; exec "$@"' t "$jd/start" \
    timeout -k 30 "$limit" $docker run --rm --name "$name" --network host --cpuset-cpus "$cpus" --ulimit "stack=$((stack_kib * 1024)):-1" --security-opt seccomp=unconfined \
    -v "$jd:/ci/job:ro" -v "$out/artifacts:/ci/artifacts" -v "$cache:/ci/cache" -v "$out/out-$wf-$j:/ci/out" \
    -v "$src:/home/runner/work/avant/avant" -w /home/runner/work/avant/avant "$img" bash /ci/job/job.sh \
    > "$out/$wf-$j.log" 2>&1 < /dev/null &
  echo $! > "$out/running/$name"
  wait $!
  rc=$?
  rm -f "$out/running/$name"
  t1=$(date +%s); t0=$(cat "$jd/start" 2> /dev/null); [ -n "$t0" ] || t0=$t1
  if [ $rc -eq 0 ]; then
    echo "$wf:$j: green ($((t1 - t0)) s)" >> "$out/summary.txt"
    if [ "${CI_LOCAL_KEEP_SRC:-0}" != 1 ]; then rm -rf "$src" 2> /dev/null || true; fi
    return 0
  fi
  echo "$wf:$j: RED, status $rc ($((t1 - t0)) s; $out/$wf-$j.log)" >> "$out/summary.txt"
  grep '^ci-local: step [0-9]* FAILED' "$out/$wf-$j.log" | sed 's/^/  /' >> "$out/summary.txt"
  return 1
}

# run_on_set WF JOB: the job on a free CPU set, which it holds (a lock file in the cache) to its end; then its mark in
# $out/ended, the set already let go.
run_on_set() {
  while :; do
    for set in $sets; do
      lock="$cache/cpus-$(printf '%s' "$set" | tr ',' '-').lock"
      exec 9> "$lock"
      if flock -n 9; then
        job "$1" "$2" "$set"; r=$?
        exec 9>&-
        echo "$r" > "$out/ended/$1:$2"
        return "$r"
      fi
      exec 9>&-
    done
    sleep 2
  done
}

# The images, built one after another before the jobs start (each runner label once).
if [ "${CI_LOCAL_DRY:-0}" != 1 ]; then
  for wj in $plan; do sed -n 's/^runs-on //p' "$out/jobs/${wj%%:*}-${wj#*:}/meta" 2> /dev/null; done | awk '!seen[$0]++' \
    | while IFS= read -r label; do image "$label" > /dev/null || true; done
fi

# How many jobs at once: as many as the CPU sets (with CI_LOCAL_RUNNER each job is a runner call of its own, which
# declares its set's CPUs and waits for them in the runner's queue); inside a runner call of its own, as many sets as
# LEDGER_CPUS (the CPUs `ledger run --cpus N` granted) holds; at least one. CI_LOCAL_AT_ONCE=N says otherwise.
if [ -n "$runner" ] || [ -z "${LEDGER_CPUS:-}" ]; then at_once=$nsets; else at_once=$((LEDGER_CPUS / ncpu)); fi
at_once=${CI_LOCAL_AT_ONCE:-$at_once}
[ "$at_once" -ge 1 ] 2> /dev/null || at_once=1
[ "$at_once" -le "$nsets" ] || at_once=$nsets
njobs=$(printf '%s\n' $plan | grep -c .)
wfs=$(for wj in $plan; do echo "${wj%%:*}"; done | awk '!seen[$0]++' | grep -c .)
widest=$at_once; [ "$njobs" -lt "$widest" ] && widest=$njobs
echo "ci-local: $njobs jobs of $wfs workflows, up to $at_once at once, $ncpu CPUs each (at the widest $((widest * ncpu)) CPUs)${runner:+, each job a runner call of its own}" >> "$out/summary.txt"

# The plan as the jobs would start if each took the same time: in rounds, a job in the first round whose needs have
# ended, the first free CPU set in order (`ci-local: plan: ROUND WF:JOB CPUS`). A real run starts a job as soon as its
# needs have ended and a set is free, so its sets and rounds may differ; the order of a job after its needs holds.
p_done=""; p_left=$plan; p_round=0
while [ -n "$p_left" ]; do
  p_round=$((p_round + 1)); p_k=0; p_next=""; p_now=""
  for wj in $p_left; do
    p_ok=1; for d in $(deps "$wj"); do case " $p_done " in *" $d "*) ;; *) p_ok=0 ;; esac; done
    if [ $p_ok = 1 ] && [ $p_k -lt "$at_once" ]; then
      p_k=$((p_k + 1)); p_now="$p_now $wj"
      p_after=$(deps "$wj" | tr '\n' ',' | sed 's/,$//')
      echo "ci-local: plan: $p_round $wj $(printf '%s\n' "$sets" | sed -n "${p_k}p")${p_after:+ after $p_after}" >> "$out/summary.txt"
    else p_next="$p_next $wj"; fi
  done
  [ -n "$p_now" ] || break
  p_done="$p_done $p_now"; p_left=$p_next
done
order=$(sed -n 's/^ci-local: plan: [0-9]* \([^ ]*\) .*/\1/p' "$out/summary.txt" | tr '\n' ' ')

# The jobs: a dry run writes each in the plan's order; a real one starts each once the jobs it needs have ended
# (green or not: a job whose need is not green is skipped, named), up to $at_once at once, each on a free set.
if [ "${CI_LOCAL_DRY:-0}" = 1 ]; then
  for wj in $order; do job "${wj%%:*}" "${wj#*:}" "(dry)"; done
else
  started=""; pending=$order
  while [ -n "$pending" ] || [ -n "$started" ]; do
    live=""; n=0
    for e in $started; do
      if [ -e "$out/ended/${e%%=*}" ]; then wait "${e#*=}" 2> /dev/null; else live="$live $e"; n=$((n + 1)); fi
    done
    started=$live; left=""
    for wj in $pending; do
      go=1; for d in $(deps "$wj"); do [ -e "$out/ended/$d" ] || go=0; done
      if [ $go = 1 ] && [ $n -lt "$at_once" ]; then
        (trap 'exit 143' TERM; trap 'exit 130' INT; run_on_set "${wj%%:*}" "${wj#*:}") &
        started="$started $wj=$!"; n=$((n + 1))
      else left="$left $wj"; fi
    done
    pending=$left
    if [ -n "$pending" ] || [ -n "$started" ]; then sleep 1; fi
  done
fi
started=""

# The archives the rehearsal built: the canonical binaries, and the seed-archive against another build of the commit.
if [ "${CI_LOCAL_DRY:-0}" != 1 ]; then via "ci-local: archive checks" 4 sh tools/ci-archives.sh "$out" < /dev/null; fi
bad=$(grep -c -E '^[a-z-]+:[a-z-]+: (RED|cannot rehearse|skipped)|^(canon:[a-z-]+|compare): RED' "$out/summary.txt")
cat "$out/summary.txt"
if [ $bad -eq 0 ]; then echo "ci-local: every job green"; exit 0; fi
echo "ci-local: red"; exit 1
