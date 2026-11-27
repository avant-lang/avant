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
# stops the rehearsal before it starts. Jobs run in their `needs:` order and
# pass artifacts on as on GitHub. The `publish` job of `release` never runs
# (it writes to GitHub).
#
# Each container gets CI_LOCAL_CPUS CPUs (default 4, a hosted runner's) of
# those this process may use, and the host network (apt, LLVM's release, the
# seed's download). The workflows named run at once, each its jobs in order,
# each on a CPU set of its own: the CPUs this process may use are cut into
# sets of CI_LOCAL_CPUS, and a workflow takes a free set (a lock file per set
# in CI_LOCAL_CACHE, so two rehearsals at once never share one either). As
# many run at once as LEDGER_CPUS (the CPUs `ledger run --cpus N` granted;
# else every CPU this process may use) holds sets, at least one;
# CI_LOCAL_AT_ONCE=N says otherwise (1: one after another). A process that may
# use fewer than CI_LOCAL_CPUS CPUs is refused (status 2), and each workflow's
# CPUs are named in the summary: the checks need no CPU by number (they read
# their own affinity mask), but one that checks four CPUs at once is skipped
# in a container of fewer. A TERM, INT or HUP stops every running container
# (`docker kill`) before the rehearsal exits, so none holds the machine after
# it. The image is the runner's base with what a hosted runner has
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
# With CI_LOCAL_CANON=DIR (the release record's canonical sources, DIR/*.av)
# and CI_LOCAL_CANON_SUMS=FILE (their binaries' sha256 lines, `SUM  PATH/NAME`),
# each archive the rehearsal built (the seed workflow's seed-archive, the
# release workflow's release-archive) is unpacked and compiles every source
# (`--release --cpu=v3`, as the published tables were built): the summary's
# `canon:ARTIFACT:` line says how many of them are the listed bytes
# (tools/canon-check.sh). With CI_LOCAL_COMPARE=ARCHIVE (an archive of the same
# commit built elsewhere: the pull request's seed-archive, or an earlier
# rehearsal's), the seed-archive is compared with it (tools/archive-same.sh):
# the same bytes, or the same files with only versions.txt's commit line and
# the entries' times apart (a pull request builds GitHub's merge commit).
#
# Environment: CI_LOCAL_REF, CI_LOCAL_CPUS, CI_LOCAL_AT_ONCE, CI_LOCAL_CACHE, CI_LOCAL_TAG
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
    $docker build -q -t "$tagname" "$d" > "$d/build.log" 2>&1 || { echo "ci-local.sh: the image $tagname did not build ($d/build.log)" >&2; return 1; }
  fi
  echo "$tagname" > "$d/tag"
  echo "$tagname"
}

# The jobs to run, in order: each argument's jobs (default all but publish), each after the jobs it needs.
plan=""
for arg in "$@"; do
  wf=${arg%%:*}; f=$out/commit/.github/workflows/$wf.yml
  [ -f "$f" ] || { echo "ci-local.sh: no workflow $f" >&2; exit 2; }
  case "$arg" in
    *:*) jobs=$(printf '%s' "${arg#*:}" | tr ',' ' ') ;;
    *) jobs=$(python3 -I -c 'import sys, yaml; print(" ".join(j for j in yaml.safe_load(open(sys.argv[1]))["jobs"] if j != "publish"))' "$f") || exit 2 ;;
  esac
  for j in $jobs; do plan="$plan $wf:$j"; done
done

# The running containers, one file each in $out/running (its name), so a stop finds them; a stop kills them and the
# workflows' shells.
mkdir -p "$out/running"
stop_all() {
  for f in "$out"/running/*; do [ -e "$f" ] && $docker kill "$(basename "$f")" > /dev/null 2>&1; done
  for p in ${chains:-}; do kill "$p" 2> /dev/null; done
  echo "ci-local: stopped by a signal; every container killed" >> "$out/summary.txt"
}
trap 'stop_all; exit 143' TERM
trap 'stop_all; exit 130' INT
trap 'stop_all; exit 129' HUP

# job WF JOB CPUSET: one job in its container; its line in the summary
job() {
  wf=$1; j=$2; cpus=$3; jd="$out/jobs/$wf-$j"; mkdir -p "$jd" "$out/out-$wf-$j"
  meta=$(python3 -I tools/ci-local.py "$out/commit/.github/workflows/$wf.yml" "$j" "$jd" "github.ref=refs/tags/$tag" "github.ref_name=$tag") \
    || { echo "$wf:$j: cannot rehearse (see above)" >> "$out/summary.txt"; return 1; }
  for n in $(printf '%s\n' "$meta" | sed -n 's/^needs //p'); do
    grep -q "^$wf:$n: green" "$out/summary.txt" || { echo "$wf:$j: skipped: it needs $n, which is not green" >> "$out/summary.txt"; return 1; }
  done
  if [ "${CI_LOCAL_DRY:-0}" = 1 ]; then
    echo "$wf:$j: green (dry: written, not run; runs-on $(printf '%s\n' "$meta" | sed -n 's/^runs-on //p'))" >> "$out/summary.txt"; return 0
  fi
  img=$(image "$(printf '%s\n' "$meta" | sed -n 's/^runs-on //p')") || { echo "$wf:$j: RED: no image for its runner" >> "$out/summary.txt"; return 1; }
  # the workspace as actions/checkout leaves it, a copy of the commit's shallow clone
  src="$out/src-$wf-$j"; cp -a "$out/commit" "$src" || { echo "$wf:$j: RED: the workspace copy failed" >> "$out/summary.txt"; return 1; }
  name="ci-local-$$-$wf-$j"
  echo "ci-local: $wf:$j in $img on CPUs $cpus" >> "$out/summary.txt"
  echo "ci-local: $wf:$j in $img on CPUs $cpus (log $out/$wf-$j.log)"
  t0=$(date +%s)
  # seccomp unconfined: a hosted runner is a virtual machine, with no container's system-call filter (tools/la-run.c
  # installs a seccomp filter of its own, which the container's default profile refuses). Started in the background
  # and waited for, so a signal reaches the trap at once, not when the container ends.
  : > "$out/running/$name"
  timeout -k 30 "$limit" $docker run --rm --name "$name" --network host --cpuset-cpus "$cpus" --security-opt seccomp=unconfined \
    -v "$jd:/ci/job:ro" -v "$out/artifacts:/ci/artifacts" -v "$cache:/ci/cache" -v "$out/out-$wf-$j:/ci/out" \
    -v "$src:/home/runner/work/avant/avant" -w /home/runner/work/avant/avant "$img" bash /ci/job/job.sh \
    > "$out/$wf-$j.log" 2>&1 < /dev/null &
  wait $!
  rc=$?
  rm -f "$out/running/$name"
  t1=$(date +%s)
  if [ $rc -eq 0 ]; then echo "$wf:$j: green ($((t1 - t0)) s)" >> "$out/summary.txt"; return 0; fi
  echo "$wf:$j: RED, status $rc ($((t1 - t0)) s; $out/$wf-$j.log)" >> "$out/summary.txt"
  grep '^ci-local: step [0-9]* FAILED' "$out/$wf-$j.log" | sed 's/^/  /' >> "$out/summary.txt"
  return 1
}

# chain WF JOB...: a workflow's jobs in order on a free CPU set, which it holds (a lock file in the cache) to its end
chain() {
  wf=$1; shift
  while :; do
    k=0
    for set in $sets; do
      k=$((k + 1)); lock="$cache/cpus-$(printf '%s' "$set" | tr ',' '-').lock"
      exec 9> "$lock"
      if flock -n 9; then
        echo "ci-local: $wf on CPUs $set" >> "$out/summary.txt"
        for j in "$@"; do job "$wf" "$j" "$set"; done
        return 0
      fi
      exec 9>&-
    done
    sleep 2
  done
}

# The images, built one after another before the workflows start (each runner label once).
if [ "${CI_LOCAL_DRY:-0}" != 1 ]; then
  for wj in $plan; do
    wf=${wj%%:*}; j=${wj#*:}; jd="$out/jobs/$wf-$j"; mkdir -p "$jd"
    python3 -I tools/ci-local.py "$out/commit/.github/workflows/$wf.yml" "$j" "$jd" "github.ref=refs/tags/$tag" "github.ref_name=$tag" 2> /dev/null | sed -n 's/^runs-on //p'
  done | awk '!seen[$0]++' | while IFS= read -r label; do image "$label" > /dev/null || true; done
fi

# The workflows, each one chain; up to $at_once at once (one after another for a dry run, whose summary keeps the
# plan's order).
budget=${LEDGER_CPUS:-$(printf '%s\n' "$sets" | tr ',' '\n' | grep -c .)}
at_once=${CI_LOCAL_AT_ONCE:-$((budget / ncpu))}
[ "$at_once" -ge 1 ] 2> /dev/null || at_once=1
[ "${CI_LOCAL_DRY:-0}" != 1 ] || at_once=1
wfs=$(for wj in $plan; do echo "${wj%%:*}"; done | awk '!seen[$0]++')
echo "ci-local: $(printf '%s\n' "$wfs" | grep -c .) workflows, up to $at_once at once, $ncpu CPUs each" >> "$out/summary.txt"
chains=""; n=0
for wf in $wfs; do
  jobs_of=$(for wj in $plan; do [ "${wj%%:*}" = "$wf" ] && echo "${wj#*:}"; done)
  # shellcheck disable=SC2086
  (trap 'exit 143' TERM; trap 'exit 130' INT; chain "$wf" $jobs_of) &
  chains="$chains $!"; n=$((n + 1))
  if [ $n -ge "$at_once" ]; then
    for p in $chains; do wait "$p"; done
    chains=""; n=0
  fi
done
for p in $chains; do wait "$p"; done
chains=""

# The archives the rehearsal built: the canonical binaries, and the seed-archive against another build of the commit.
if [ "${CI_LOCAL_DRY:-0}" != 1 ]; then
  if [ -n "${CI_LOCAL_CANON:-}" ]; then
    for a in seed-archive release-archive; do
      tgz=$out/artifacts/$a/dist/avant-linux-x86_64.tar.gz
      [ -f "$tgz" ] || continue
      if sh tools/canon-check.sh "$tgz" "$CI_LOCAL_CANON" "${CI_LOCAL_CANON_SUMS:?CI_LOCAL_CANON needs CI_LOCAL_CANON_SUMS}" "$out/canon-$a" > "$out/canon-$a.log" 2>&1; then
        echo "canon:$a: $(tail -n 1 "$out/canon-$a.log")" >> "$out/summary.txt"
      else
        echo "canon:$a: RED: $(tail -n 1 "$out/canon-$a.log") ($out/canon-$a.log)" >> "$out/summary.txt"
      fi
    done
  fi
  if [ -n "${CI_LOCAL_COMPARE:-}" ]; then
    tgz=$out/artifacts/seed-archive/dist/avant-linux-x86_64.tar.gz
    if sh tools/archive-same.sh "$CI_LOCAL_COMPARE" "$tgz" > "$out/compare.log" 2>&1; then
      echo "compare: $(tail -n 1 "$out/compare.log")" >> "$out/summary.txt"
    else
      echo "compare: RED: $(tail -n 1 "$out/compare.log") ($out/compare.log)" >> "$out/summary.txt"
    fi
  fi
fi
bad=$(grep -c -E '^[a-z-]+:[a-z-]+: (RED|cannot rehearse|skipped)|^(canon:[a-z-]+|compare): RED' "$out/summary.txt")
cat "$out/summary.txt"
if [ $bad -eq 0 ]; then echo "ci-local: every job green"; exit 0; fi
echo "ci-local: red"; exit 1
