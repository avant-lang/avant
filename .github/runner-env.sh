#!/bin/sh
# What a job's results may depend on in the machine it runs on, printed so
# that a hosted runner's log and a rehearsal's (tools/ci-local.sh, whose
# containers stand in for the runners) can be compared line by line: the
# runner image (ImageOS and ImageVersion, set on GitHub's hosted runners),
# the kernel, the CPUs the process may use, the memory, the cgroup's
# limits (memory.max, cpu.max, pids.max: a server's memory ceiling and the
# task pool read such limits) and every resource limit, soft and hard
# (ulimit -a: the stack limit is the main thread's stack, and a pool
# worker's and a C thread's take their size from it, so a stack overflow's
# message names it; hosted runner images since ubuntu26/20261122.9 set 16
# MiB, the images before them and most Linux hosts 8 MiB).
#
#   sh .github/runner-env.sh
#
# Prints `runner-env: NAME: VALUE` lines; never fails the job.
say() { echo "runner-env: $1: $2"; }
say image "${ImageOS:-not a hosted runner image} ${ImageVersion:-}"
say kernel "$(uname -srm)"
say os "$(. /etc/os-release 2> /dev/null && echo "$PRETTY_NAME")"
say cpus "nproc $(nproc 2> /dev/null), online $(getconf _NPROCESSORS_ONLN 2> /dev/null)"
say memory "$(awk '$1 == "MemTotal:" { printf "%.1f GiB", $2 / 1048576 }' /proc/meminfo 2> /dev/null)"
cg=$(sed -n 's/^0:://p' /proc/self/cgroup 2> /dev/null)
say cgroup "${cg:-none (v1 or none)}"
for f in memory.max memory.high cpu.max pids.max; do
  v=$(cat "/sys/fs/cgroup${cg}/$f" 2> /dev/null) || v="(none)"
  say "cgroup $f" "$v"
done
say "stack limit" "soft $(ulimit -S -s) KiB, hard $(ulimit -H -s)"
ulimit -S -a 2> /dev/null | sed 's/^/runner-env: ulimit soft: /'
ulimit -H -a 2> /dev/null | sed 's/^/runner-env: ulimit hard: /'
exit 0
