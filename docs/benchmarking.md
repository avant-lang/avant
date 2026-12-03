# Avant Benchmarking & Measurement Rules

Rules for honest, reproducible performance and memory measurement on Avant.

## General Discipline

- **Never measure concurrently** with builds, test suites, file-tree walks, or other workloads.
- **Interleave and rotate** before/after comparisons over multiple rounds (especially for sub-second tasks) so order effects and thermal/frequency drift cancel out.
- **Prove identical behavior first:** Every compared binary must produce the exact same checksum/output before timings or memory numbers are read.
- **Same working directory and path length:** Relative path strings and `argv[0]` length shift early allocations and can move instruction counts by ~0.1%.
- **Time hot loops, don't just count instructions:** Instruction counts can hide branch mispredictions, op-cache misses, or call overhead; always time hot-loop changes in cycles/wall time alongside `perf stat` instruction counts.

## Peak Memory Measurement

- **Measure the task's own peak RSS:** Never measure memory through a heavy wrapper (Python, Crystal, `perf`) that inflates a forked child's `ru_maxrss`. Use GNU `time` (`%M`) or `tools/la-run.c` directly on the target binary.
- **Check exact peaks alongside `ru_maxrss`:** The Linux kernel updates `ru_maxrss` in 256 KiB batches, so small (~40 KiB) binary/runtime size changes can cross a batch boundary and look like +0.1–0.3 MB noise.
- **Threaded instruction counts:** `perf stat -e instructions:u` sums across all threads; flag any threaded task where the main thread takes <95% of CPU time and report ranges across multiple runs.

## LangArena Equivalence & Honesty

- **Production first, pure-Avant twin beside it:** Tasks may call `std` (including C-backed bindings such as `yyjson`, PCRE2/re2c, `aklomp` base64), and every library-backed row is clearly marked in `README.md` and `BENCHMARKS.md`. Each library-backed task keeps a pure-Avant twin implementing the reference algorithm, measured alongside it.
- **Equivalent algorithms only:** Compare the same asymptotic work and data structures as the reference implementations. Never beat the scoreboard with benchmark-specific shortcuts or precomputation, and never hide a language cost behind a source workaround.
- **Separate source rewrites from compiler/runtime commits** so gains from task code and gains from the language are never conflated.
- **Code placement:** Because Zen-1 op-cache/alignment effects can shift hot loops by 2–5% at identical instruction counts, release measurements evaluate across five shifted code layouts (`tools/rounds.py`).

## Release Documentation & Consistency

- **Single source of truth:** All benchmark numbers quoted in `README.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `avant-ledgers/roadmap.md`, and `HANDOFF.md` for a release must come from the same final release measurement run (`results/<date>-release-<version>/`), with identical rounding and units everywhere. Never mix intermediate wave numbers with final release numbers.
- **Audit `BENCHMARKS.md` for staleness:** Whenever `BENCHMARKS.md` is refreshed for a new release, audit and update every version string, date, baseline comparison paragraph, and note so no outdated reference remains.
- **Keep `README.md` in sync:** Every new or changed language feature, stdlib module/method, or runtime behavior in a release must be documented in `README.md` (and verified with `tools/readme-check.sh` and `tools/readme-links.sh`) before cutting the release.
