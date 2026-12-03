#!/bin/sh
# The heap-state matrix: every cell of tests/fixtures/heap/matrix/ (a
# primitive that stores, moves or removes a reference, the state its
# container is in, the stored element's age; tools/heap-matrix.py writes
# them and says what each dimension holds) compiled with the compiler under
# test and run under the collector modes.
#
#   sh tools/heap-matrix.sh run OUT [--modes M,M|all] [--only GLOB]...
#
# Modes: verify (AVANT_GC_VERIFY=1) and stress (AVANT_GC_STRESS=1) by
# default; all adds plain, age (AVANT_GC_STRESS=1 with AVANT_GC_STRESS_AGE=16,
# HEAP_MATRIX_STRESS_AGE to change it: every small object kept young and
# moved at each collection through its first 16), young (AVANT_YOUNG_MB=1)
# and nursery (AVANT_NURSERY=0). A cell is green in a mode when it exits 0, prints
# exactly "ok" and writes nothing on stderr (no verifier report); under
# verify the aged and tenured cells also run with AVANT_GC_STATS=1, and the
# counter that shows the collector made their state (young_here,
# young_retires) must not be 0. OUT gets results.tsv (cell, mode, green or
# red, why), summary.txt and, for each red run, log/CELL.MODE.
#
# Settings: AVANT_COMPILER, the compiler (default bin/avant-c-llvm, C');
# AVANT_ROOT, as for any compile (a runtime copy with a planted defect, say);
# HEAP_MATRIX_FLAGS, compile flags (--debug, --release; default none, the
# compile command's default); HEAP_MATRIX_FIRST=1, stop at the first red
# run (the rest are counted as not run: a planted defect needs one);
# HEAP_MATRIX_JOBS, the programs at once (default LEDGER_CPUS when ledger run
# granted CPUs, else 4). Every collector variable of the caller's
# environment is unset first, so a mode is exactly the one it names.
# Status 0 when every run is green, 1 when one is red, 2 on a usage error.
# Stdin from /dev/null.
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
exec python3 -I "$here/heap-matrix.py" "$@"
