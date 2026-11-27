# Contributing to Avant

For working on Avant itself: the compiler, the runtime, the suite and the documentation. Using Avant, from installing it to testing your own code, is in the [README](README.md).

## Contents

- [How the compiler works](#how-the-compiler-works)
- [Building the compiler](#building-the-compiler)
- [The gate and the suite](#the-gate-and-the-suite)
- [Checking a change](#checking-a-change)
- [CI and the release checks](#ci-and-the-release-checks)
- [Sanitizers and the runtime's coverage](#sanitizers-and-the-runtimes-coverage)
- [Fuzzing](#fuzzing)
- [Generated programs: the differential](#generated-programs-the-differential)
- [Mutation testing of the checker](#mutation-testing-of-the-checker)
- [Checking the documentation](#checking-the-documentation)
- [The HTTP parsing on buffers](#the-http-parsing-on-buffers)

## How the compiler works

The compiler is written in Avant (`compiler/*.av`) and compiles itself. It lowers the checked program to its mid-level IR (MIR, `compiler/mir/`), then to LLVM IR (`compiler/llvm/`), compiled by the LLVM 22 linked in (`runtime/avant_llvm.c`); `cc` links the object with the runtime (`runtime/`, C).

```text
.av  →  parser and checker (compiler/*.av)  →  MIR  →  LLVM IR  →  in-process LLVM  →  object  →  cc  →  binary
```

`tests/goldens/runs/` freezes every program the retired back end (emitting [myc](https://github.com/kostya/myc) IR for a `myc-llvm` process) ran. The collector is `runtime/avant_gc_*.c`, one file per concern (listed in `runtime/avant_gc_internal.h`; settings in `runtime/avant_gc.h`). The compiler's sources obey the language's rules, field privacy included.

## Building the compiler

You need:

- a C compiler for the link (`cc`), the C library's development files and binutils (`ld`, `objcopy`);
- LLVM 22.1.8's static archives and its clang (`sh tools/install-llvm.sh` installs LLVM's official release, checked by sha256, into `/opt/llvm-22.1.8`; another LLVM 22 through `LLVM_CONFIG`): `runtime/build.sh` compiles the runtime with that clang, so a program's own code and the runtime's come from one LLVM (`CC=gcc sh runtime/build.sh` builds it with gcc instead; `sh runtime/build.sh --cc` names the compiler it would use) and `libzstd-dev`, which `runtime/build.sh` merges into `runtime/build/avant_llvm.o` (through `tools/build-llvm.sh`), linked only by the compiler;
- `re2c` for regex literals (on `PATH`, or the pinned static build: `sh tools/build-re2c.sh bin/re2c`);
- for the `bind` helper, `llvm-config` and libclang 20 (without them the build skips it with a notice).

Releases and CI build on `ubuntu-26.04` runners with the benchmarks' exact toolchain: gcc 15.2 (the link and the compiler's LLVM glue) and libclang 20 (for `bind`) from a fixed snapshot of Ubuntu's archive (`.github/install-toolchain.sh`), and LLVM's official 22.1.8 with its clang, which builds the runtime (`tools/install-llvm.sh`). The archive runs on glibc 2.38 and later; CI installs it on an `ubuntu-24.04` runner before each release. LLVM 22 is used over 20.1.8 for compile speed (the compiler's release build 18% faster, its self-compile 19.5%, the 50 LangArena tasks' release compiles 11.8%; a debug build of the compiler 6.7%, about 1 s, slower), with programs as fast (LangArena geometric mean 0.993, same memory) and the archive 4.7% larger; LLVM 20, 21 and 23 also build the compiler (`LLVM_CONFIG` names their `llvm-config`).

The compiler is built by a published release, the seed: **v0.51.0 or later**, unpacked at `bin/v0.52.0` (or wherever `LETTERS_SEED` points); older releases do not link the runtime's thread-local object (`runtime/build/avant_tls.o`) by themselves, so the compiler they build does not link.

```sh
sh runtime/build.sh
/path/to/avant compile compiler/main.av bin/avant --debug runtime/build/avant_llvm.o
./bin/avant run examples/hello.av
./bin/avant compile compiler/main.av bin/avant --debug runtime/build/avant_llvm.o   # rebuild with itself
```

`AVANT_ROOT` overrides where a compiler looks for `runtime/build` and `lib/std`; without it, a compiler built by `tools/letters.sh` reads the `lib/` its `OUT.versions.txt` names and links and compiles against the `runtime/` it names (its `lib:` and `runtime:` lines), wherever it is copied (if one is gone, it says so instead of reading another), and any other (a release, a bare copy) the nearest `lib/` in its directory or one above, and the runtime of the checkout around it or of its own install. `avant dump FILE.av` prints a program's MIR. `tools/bind.c` is the `avant bind` translator, built by `runtime/build.sh` into `runtime/build/avant-bind`; a compiler in a checkout runs that one, elsewhere the `avant-bind` beside itself.

## The gate and the suite

| Command | What it proves |
| --- | --- |
| `sh tools/letters.sh` | builds the runtime, B (`bin/avant-b`, built by the seed) and C′ (`bin/avant-c-llvm`, built by B); `b`, `c-llvm`, `d-llvm` (D′, built by C′) or `c-release` (the `--release` compiler a release ships) builds one. Beside each compiler it writes `OUT.versions.txt`, which `avant version` prints (the compiler carries no version, so it stays byte-identical across commits that do not change it); its `lib:` line names the `lib/` the compiler reads ([Building the compiler](#building-the-compiler)) |
| `sh tools/gate.sh` | the full gate: the runtime-C rooting lint (`tools/gc-lint.sh`) and the check that no tracked file names a planning-note identifier (`tools/no-ledger-refs.sh`) before the builds; B, C′, the suite on both; the README checks on `README.md`, `CONTRIBUTING.md` and `DESIGN.md` (`tools/readme-check.sh`, `tools/readme-links.sh`) and `avant format --check` over every tracked source (`tools/format-check.sh`); D′ and the fixed point (C′ and D′ emit the same LLVM IR for the compiler and are byte-identical) |
| `sh tools/run-goldens.sh` | compiles and runs every example, runnable fixture and LangArena task and compares stdout, stderr and exit status with its golden (`GOLDEN_MODE=--release`, or empty, for the other modes) |

The suite is the native test runner on the compiler's own tests:

```sh
AVANT_COMPILER=./bin/avant-b ./bin/avant-b test
AVANT_COMPILER=./bin/avant-c-llvm ./bin/avant-c-llvm test
```

`tests/cases/test_probe_matrix.av` checks seven checker rules, each a pair of programs (an unsafe one to refuse, a safe twin to accept) under every statement and expression wrapper, against `tests/probe/matrix.txt`; `AVANT_COMPILER=./bin/avant-c-llvm ./bin/avant-c-llvm run tests/probe_matrix.av` rewrites the table, committed only after its diff is read.

- Each `tests/cases/test_*.av` is one program; helpers shared by several live in `tests/cases/harness.av`. Run one file with `avant test tests/cases/test_ffi.av`, or one slice with `--shard 2/4`.
- The `[test] exclusive` files (they probe the collector, rewrite `PATH`, use git, or write their own coverage report) run alone, in a command without `--shard`; a shard that would include one needs `--skip-exclusive`. `test_fixed_point.av`, which compiles the compiler, is in `[test] first` so it starts first.
- For the compiler's suite, `--junit PATH` writes one case per check, with durations; output is printed per file as each finishes, and the summary totals the run.
- The compiler's own coverage report is an instrumented compiler build's hit file, written once after the processes updating it finish; it is not `avant test --coverage`, which reports the tests.
- Goldens live in `tests/goldens/`.

## Checking a change

These tools compare a change with its base on a machine shared by several checkouts. Each reads its usage from its header (`sed -n '2,/^set -u/p' tools/NAME.sh`).

| Command | What it gives |
| --- | --- |
| `sh tools/base-cache.sh REV` | the base cache's entry of `REV`'s tree, built once on the machine and read by every checkout after: the tree checked out with its runtime, B and C′ built, every corpus program's `__emit-ll` digest and the GC-statistics set (`tools/gcstats.sh`); `--la REV` adds its LangArena part: the 50 programs stitched by the harness, their compile arguments, digests and instruction counts. Keyed by the tree id, so never read for another tree; built under a lock file beside the entry, so two checkouts do not build it twice; complete only when its `COMPLETE` file exists (a stopped build is built again, never read). The cache's directory is `BASE_CACHE`, else the one named in `~/.config/avant/base-cache`, else `~/.cache/avant/base-cache`. When the base's C′ refuses some of the stitched programs (the harness writes the tasks in a spelling the base does not know), the part is complete all the same and names them in its `refused.txt`. `--prune DAYS` removes the entries unread for that long (`--dry-run` lists them): every call stamps the entry it returns, the tools that read one hold its lock shared, and an entry whose lock is held is kept |
| `sh tools/test-map.sh REV` | the test map of `REV`'s tree, beside its base cache entry: which lines of the compiler each test file's run executes, from the coverage job's instrumented compiler with the hits taken one test file at a time (about ten minutes). `change-check.sh` reads it when it is there |
| `sh tools/cases-check.sh OUT` | every `tests/cases/test_*.av` through C′'s `__emit-ll`, in a few seconds: a test file the compiler now refuses is named with its message before any suite runs |
| `sh tools/change-check.sh BASE HEAD OUT` | one line per commit of `BASE..HEAD`, each against the commit before it: the test files its changed files touch (by name, path or import), run by its C′, and with a test map (`tools/test-map.sh`) also those whose run executed a line the commit changes or the function around it, named apart; the corpus programs and LangArena programs whose `__emit-ll` moved, named and counted; the instruction counts of the LangArena programs whose code moved (all of them after a runtime change), as ratios, with their output checked. C′ is rebuilt only when `compiler/`, `lib/` or `runtime/` changed; the commit before the first is read from the base cache. Minutes, not a gate: `OUT/table.md` is the change's record of its own impact |
| `sh tools/neutral.sh BASE NEW OUT` | the neutrality: every corpus program and the 50 stitched LangArena programs through both compilers' `__emit-ll`, the `.ll` compared. `BASE` is a checkout with C′ built, or a base cache entry (only `NEW`'s C′ then runs); `NEUTRAL_CHANGED` names the change's own files, read apart; LangArena programs the base refuses read not comparable, and the sources are judged alone |
| `sh tools/layout-retime.sh LADIR SLUG [RUNS]` | one LangArena task compiled by C′ as it is and with only its code moved (an unused C function linked in, `tools/layout/plt.c`), timed alternately: whether the time follows where the code sits. Worth one run before a timing difference at an equal instruction count is believed; `wave-final.sh` names such tasks "layout?" (`tools/layout-flag.py`) and times each across its own layouts (`tools/layout-check.sh`). It times: run it alone |
| `sh tools/placement-probe.sh build\|time\|report OUT` | every LangArena task built once and linked again with its code at several shifts (`tools/layout-cc.sh`, a C compiler wrapper), timed by `tools/rounds.py` with one side per layout, and `tools/layout-spread.py`'s table: each task's median over its layouts, its spread across them and its noise at one layout. The regression check of a change to how code is linked or aligned; `plan` splits the timing into runs of a few minutes. It times: run `time` alone |
| `sh tools/wave-final.sh OUT [BASE_STATS]` | the final evidence: the gate, the letters' sha256 and exports, the goldens in every mode, the GC statistics, the smoke test of the packed C′, the neutrality against the base cache (`WAVE_BASE`, read as its merge base with `HEAD`) and, with `WAVE_LA=1`, the LangArena timing and its table; one line per step in `OUT/SUMMARY.txt`. Its first step compiles every test file (`tools/cases-check.sh`; `WAVE_CASES_STOP=1` ends the run there when one is refused). It runs in a private `/tmp` (a mount namespace, as the gate), so its litter check sees only what it leaves |

**The machine lock.** Instruction counts, builds, suites and the gate give the same verdict on a busy machine, so they run beside other work; only a timing needs the machine to itself. `wave-final.sh` with `WAVE_RUNNER` (the lock runner's command words) runs every step on the lock's shared side but the LangArena prod pass and its re-measure, which alone hold the whole machine; its `lock:` and `langarena:` lines say so and how long the machine was held. Without `WAVE_RUNNER`, the steps run under whatever lock the run was started with; a run started inside an exclusive lock runner (the whole machine for every step) says so in its first line and its `lock:` line. `WAVE_GROUP=1` takes the shared lock once for the shared steps instead of once a step: another checkout's timing that arrives meanwhile then waits for all of them instead of going first at the next step. Run `change-check.sh` and `base-cache.sh` on the shared side too.

## CI and the release checks

What CI runs (`.github/workflows/`), rehearsed here before a push, and the checks of what it builds and how long it takes. Each tool reads its usage from its header.

| Command | What it gives |
| --- | --- |
| `sh tools/ci-local.sh OUT [WORKFLOW...]` | the workflows' jobs in clean containers of their runners' images, without this machine's tools: the workflows named run at once, each its jobs in order on a CPU set of its own (`CI_LOCAL_CPUS`, default 4; as many at once as `LEDGER_CPUS` holds sets), held by a lock file so two rehearsals never share one. A TERM, INT or HUP kills its containers before it exits. With `CI_LOCAL_CANON` and `CI_LOCAL_CANON_SUMS` it runs the canonical check on each archive it built; with `CI_LOCAL_COMPARE` it compares its seed archive with another build of the commit |
| `sh tools/canon-check.sh ARCHIVE SRCDIR SUMS OUT` | the canonical binaries of an archive: every program the published tables were measured with, compiled by the archive's own compiler (`--release --cpu=v3`, from `SRCDIR`'s parent, as the tables' binaries were built), compared byte for byte with the listed sha256; the last line says `N of M equal` (64 programs: about 6 s at 8 jobs here) |
| `sh tools/archive-same.sh A.tar.gz B.tar.gz` | whether two release archives of one tree are the same: the same bytes for two builds of one commit (the archive and its bundled `re2c` are reproducible), else the same entries and contents with only `versions.txt`'s commit line and the entries' times apart (a pull request's job builds GitHub's merge commit); otherwise each difference |
| `python3 tools/ci-steps.py RUN.json[=REF] ...` | a CI run's step times in units of the runner's speed reference (the re2c make each job prints); `--trend RUN.json ...` (oldest first, each job's log `RUN.log` beside it) lines the steps up across releases with each run's CPU model and flags a step whose units rose in each of the last three runs or doubled on one CPU model; `--trend --fetch OWNER/REPO` reads the branch's last pull-request runs itself. The flags are alarms to read, never evidence of a speed change: the server is the measure |
| `python3 tools/suite-cpu.py JUNIT.xml [--wall S] [--base OLD.xml]` | each test file's CPU against its wall, from the properties `avant test --junit` writes for every file (its processes' user and system CPU from `wait4`, the compile's part, the largest resident set, the processes, the wall from the first start to the last end): the files that keep the most CPUs busy, the serial ones that bound the suite's wall (`--wall`, the pass's real seconds), and with `--base` the files whose CPU grew. `avant test --junit` also prints one `cpu:` line: the level the test programs compiled at, the run's CPU and the three files that used most |
| `sh tools/v4-pass.sh OUT [goldens] [std]` | the x86-64-v4 (AVX-512) code on a machine without AVX-512: the run goldens' examples and fixtures, and every `tests/cases/test_std_*.av`, compiled for `--cpu=v4` here and run under Intel SDE emulating a Sapphire Rapids CPU (`V4_SDE`, default `/opt/intel-sde-10.13.1/sde64`; a test tool under Intel's licence, never shipped). For a change to code generation or the runtime |
| `sh .github/cpu-paths.sh COMPILER` | what a CI job's suite tests on its runner: the level the test programs compile at, std.base64's codec as the runtime reports it, and the digests' and PCRE2's CPU paths; every job prints it before its suite |

**Internal variables for these checks** (never for programs): `AVANT_TEST_CPU=v4` makes `avant test` compile the test programs for that level instead of this machine's highest, and `AVANT_TEST_WRAP="WORDS"` starts every test process under those words (an emulator's command); neither reaches the test processes. `AVANT_BASE64_CODEC=plain|ssse3|sse41|sse42|avx|avx2` forces std.base64's codec (`tests/cases/test_base64_paths.av` runs every codec this CPU has against the plain one; a name the runtime does not build stops the program), as `AVANT_DIGEST_PORTABLE=1` forces std.digest's portable code.

**The CI workflows.** Every action is pinned by the commit of its release tag, the tag in a comment beside it (`tests/tools/ci-local.sh` checks every `uses:` has both). The install checks install libclang 20 and run the packaged `avant-bind` (`SMOKE_REQUIRE_BIND=1`: a helper whose libraries are missing fails the smoke test instead of being skipped). A check of the tools' tests that needs `perf` (instruction counts) declares it by where it stands, below the line its script marks, and `tests/cases/test_tools.av` runs that script once more with a `perf` that fails, so a check that would print nothing on a runner without counters fails here first.
## Sanitizers and the runtime's coverage

The runtime can be built instrumented, for checking it and never for shipping: `sh runtime/build.sh --sanitize=MODE` writes a copy of every runtime object, the vendored libraries' included, into `runtime/build/san/MODE/` (MODE `address`: AddressSanitizer with LeakSanitizer; `undefined`; `thread`; `coverage`: clang's source coverage; `fuzzer`: AddressSanitizer with libFuzzer's counters, for a libFuzzer driver of the program's own), and leaves `runtime/build/` byte for byte as it was. A compiler run with `AVANT_RUNTIME_SANITIZE=MODE` links that copy into every program it builds (each runtime object taken from the mode's directory, with the flags its `link.txt` names, the link run by `CC` when it is set and else by the clang that built it); with `AVANT_CODE_SANITIZE=address`, `thread` or `fuzzer` as well (the same mode), the program's own code is instrumented too (LLVM's sanitizer passes after the mode's pipeline). Both are internal variables of the tools below, not options for users.

| Command | What it gives |
| --- | --- |
| `sh tools/san-suite.sh OUT MODE` | the suite, the run goldens' examples and fixtures (plain, under the verifier and under the stress collector) and the LangArena programs (plain and under the verifier) with the runtime built for `address`, `undefined` or `thread` (for `thread`, the test files that run tasks, the pool and the HTTP server's loops), and the compiler built against it writing its own IR under the stress collector; every report a sanitizer writes, grouped by site (`tools/san-report.py`) in `OUT/report.txt`. The sanitizers write their reports into `OUT/reports/`, never on a program's standard error, so the suite's checks still read what the programs print. Suppressions are `tests/san/*.supp`, and the checks that cannot pass with an instrumented runtime (a test's own `malloc` or clock in front of the C library's) are `tests/san/expected.txt`, each line with its reason. One pass is a few shared runs of a few minutes each (`OUT/summary.txt` has each step's time) |
| `sh tools/rt-cov.sh OUT` | how much of the runtime the suite reaches: the suite run once plain (by the compiler built with its own coverage on, so its report of `compiler/` is measured on the compiler that ships) and once under each collector mode, with the runtime built for `coverage`; one merged report per file (lines, branches, functions) of the runtime's objects in `OUT/runtime.txt` and `OUT/runtime.lcov`, the compiler's in `OUT/compiler.lcov`, and `OUT/summary.txt`: the runtime's own files, the collector's production files and every own file under 60% of its lines |
## Fuzzing

`sh tools/fuzz.sh TARGET SECONDS OUT` fuzzes one of the standard library's parsers with libFuzzer; `sh tools/fuzz.sh --list` names the targets. A target is `tests/fuzz/TARGET/target.av` (or one directory down, `tests/fuzz/http/NAME`): one property function `fn one(data: Bytes)` that feeds the bytes to the code under test and calls `kit.fail` when a property does not hold (a parse of the printed text gives the same text, a decode of an encoding gives the bytes back, two engines or two readers agree), on the kit `tests/fuzz/kit.av` and `kit.c` (the header of `kit.av` shows a target's main). `fuzz.sh` builds the runtime's fuzzer copy once (`runtime/build.sh --sanitize=fuzzer`: AddressSanitizer and libFuzzer's edge counters on the runtime's C and the vendored parsers), links the target against it (`AVANT_RUNTIME_SANITIZE=fuzzer`, the kit's engine half `tests/fuzz/kit_engine.c`), and runs libFuzzer on one CPU for `SECONDS` from the target's checked-in corpus, with a 2 GB memory limit, 4,096-byte inputs and 10 seconds an input; `FUZZ_MODE` (`plain`, `young`, `verify`, `nursery`, `stress`) picks the collector mode. It writes the inputs that found new coverage into `OUT/TARGET/corpus/`, each failure (a failed property, a trap, a sanitizer report, a hang, a process over the limit) into `OUT/TARGET/crashes/` (replay one with `OUT/TARGET/target FILE`), and one row per run into `OUT/summary.tsv`: inputs, inputs a second, edges, features, corpus, crashes, the second of the last new edge and the plateau since. Code the compiler generates is not instrumented, so a parser written in Avant (the URL splitters, `Time.parse_iso`) is fuzzed by mutation guided by the runtime's edges only. A target may test a private function of a std module: a line `// extract: FILE fn NAME` (or `struct NAME`) copies that declaration from its file as it is into the program `fuzz.sh --source TARGET DIR` composes.

`sh tools/fuzz.sh --minimize TARGET OUT` merges a run's corpus with the checked-in one into the smallest set that keeps every edge and replaces `tests/fuzz/TARGET/corpus/` with it (the corpora stay under about 5 MB in all); `tests/cases/test_fuzz_corpus.av` compiles every target without the engine and replays every file of its corpus (`TARGET --replay DIR`) in the suite, in whatever collector mode the suite runs. A defect a target finds and nobody has fixed yet is stepped around in the target by the narrowest condition, with a comment saying what it is, so the run goes on; the comment goes with the fix.

`sh tools/fuzz.sh frontend SECONDS OUT` is the compiler's front-end fuzzer (`tests/fuzz/frontend/mutate.py`, its head says how): the suite's programs mutated by token-aware edits and deep nesting, each through `avant dump` and one in four through `avant format --check`, 10 seconds each; a signal, a hang, an internal error, a MIR verifier error or a trap of the compiler is kept once per kind in `OUT/findings/`.
## Generated programs: the differential

`tests/gen/gen.av` writes, from a seed, a well-typed program whose output the language fixes: integers of every width with their overflow, division, shift and conversion traps, floats, strings and slices, arrays (and loops that index them by their variable), hashes and sets walked in insertion order, a struct with methods, a class, arrays and hashes of objects and arrays of arrays (stores of new objects into old containers, for the barriers), linked lists and trees, an enum, a union, optionals and a failure type, closures that capture by reference, every loop form with `break` and `continue`, `switch` over integers, strings, the enum and the union, `defer`, and tasks (`spawn` joined in a fixed order, `.parallel`, a channel with one producer, a mutex several tasks add to). Every program also makes a megabyte or two of garbage every three to seven statements while its structures are live, so each collector mode collects again and again (tens of young collections under `AVANT_YOUNG_MB=1`, several full ones under `AVANT_NURSERY=0`). It leaves out what the language leaves open or what would make the output depend on more than the program: a NaN's sign and payload (a NaN prints `nan`, and no program reads a float's bits), the order tasks run in (a task prints nothing and its result is read by a join; the trap lines of two tasks are compared as a set, and a `.parallel` whose bodies trapped is compared by its count, not by which body trapped first in time), the order of a binary operator's operands (a call that prints is always a whole statement), a change to a walked container's size or order inside its walk, and time, randomness, the environment and addresses. Every program ends: functions call only earlier ones, every loop has a fixed bound, and the strings and arrays it stores are capped; each run is also limited to 8 GiB of address space, so a program that grew without bound would fail alone. About two programs in five also use the forms that can trap (an index, a slice, a divisor, a shift amount or a conversion out of range, a large literal), so about two in five end in a trap.

`tests/gen/gendiff.av` is the differential: each program is compiled `--debug`, `--release` and bare (`compile`'s default) in the verify mode (`AVANT_VERIFY=1`) and each binary is run plain and under `AVANT_GC_STRESS=1`, `AVANT_YOUNG_MB=1`, `AVANT_GC_VERIFY=1` and `AVANT_NURSERY=0`. Every side must give the same stdout, exit status and trap line. A side that fails names its stage, so two sides failing at different stages disagree even with equal statuses: for a compile, the front end, the MIR verifier, the emitter (LLVM refuses the text), LLVM, the link or the compiler itself; for a run, a trap, another status, a signal or the time limit. A program the front end refuses on every side is a refusal, a fault of the generator, counted and never run. A bare binary byte-identical to the `--release` one is not run again. A run is limited to 60 s (a stress run, which collects before every allocation, to 300 s) and to 8 GiB of address space (`GEN_RUN_VMEM_KB`, 0 for none, as a runtime built with a sanitizer needs).

| Command | What it gives |
| --- | --- |
| `sh tools/gen-diff.sh N SEED OUT` | programs `SEED` to `SEED+N-1` through the differential (`GEN_JOBS` at once, default the CPUs `ledger run` granted, else 4; `GEN_COMPILER`, default C′); `OUT/summary.txt` has the counts (programs, compiles, runs, agreements, refusals, compile failures, disagreements), the traps by kind and the programs using each feature, `OUT/results.tsv` one line per program, and each program that does not agree keeps its source, logs and outputs in `OUT/p<seed>/`, its reduced form in `OUT/reduced/<seed>/`. About 2.7 CPU-seconds a program |
| `avant run tests/gen/gendiff.av -- gen SEED FILE` | the program of one seed, to reproduce a finding |
| `avant run tests/gen/gendiff.av -- sides FILE OUT` | every side of one program: its stage and status, and the verdict |
| `avant run tests/gen/gendiff.av -- reduce FILE OUT` | shrinks a program whose sides disagree by its structure (whole statements and blocks removed, blocks unwrapped) while the same two sides still disagree in the same stages, or a program that fails to compile on every side past the front end while it still fails at that stage: `OUT/reduced.av` |

`tests/cases/test_gen_diff.av` checks the stage each side names on the programs of `tests/gen/stages/` (each stops at one stage: the front end, the link, a trap, a status of its own), then runs 16 programs from a fixed seed, one check per program (about 46 CPU-seconds on four CPUs, 15 s of wall time; 91 checks).

## Mutation testing of the checker

A refusal site is one call of the checker's `fail`, `fail_alone` or `fail_hint` (`compiler/checker.av` and `compiler/checker/*.av`). `python3 -I tools/checker-mutants.py` asks, for each site, whether a test notices when that refusal is not made: a mutant is the checker with that one call skipped.

| Command | What it gives |
| --- | --- |
| `python3 -I tools/checker-mutants.py sites` | the sites, numbered in file and line order |
| `python3 -I tools/checker-mutants.py build OUT` | a copy of the checkout in `OUT/work` whose every site calls through a guard (`fail_at(N, ...)`), and its C′: one compiler for every mutant. The internal variable `AVANT_CHECKER_SKIP=N` makes site N record nothing; unset, the copy refuses as written. About a minute |
| `python3 -I tools/checker-mutants.py run OUT MAP` | each mutant against the test files whose run executed its line, by a test map (`sh tools/test-map.sh REV`; the lines are carried to the map's tree), fastest first, until one fails: `killed`; none fails: `survived`; no test file runs the line: `unreached`. Every listed file first runs once with nothing skipped, and one that fails there is left out. `--jobs J` mutants at once, `--until S` (a step of a campaign: results append to `OUT/results.tsv`, a later run takes the rest), `--sites A-B`, `--also TEST` (a test file added to every list) |
| `python3 -I tools/checker-mutants.py report OUT` | the score and each site not killed |

A mutant that survives is a refusal no test can tell from its absence: it gets a test, or it is dead code and leaves, or its reason is written where it stands. The tests it gets are `tests/refusals/`: one program each the checker must refuse, its expected message and place at its top (`// refused: TEXT`, `// at: LINE:COL`), checked by `tests/cases/test_refusals.av` through `dump --check` (about 2 ms a program).

## Checking the documentation

`sh tools/readme-check.sh` compiles and runs every `avant` block in `README.md` and compares what it prints with what the file says; `sh tools/readme-links.sh` checks every anchor and link, a link to a heading of another Markdown file included. Given a file (`sh tools/readme-check.sh CONTRIBUTING.md`), each checks that one instead. Run both, on the file you changed, after any change to `README.md`, `DESIGN.md` or this file; the gate runs them on all three (`readme-check.sh` on `DESIGN.md` once it holds a code block).

- A block with `fn main` is a complete program: compiled, run, and expected to exit 0.
- A trailing `// => text` says the program prints that line there; a `text` block marked `output` or `stderr` states a whole output or a diagnostic.
- Any other block carries a mark in an HTML comment on the line before it (`<!-- check: ... -->`): a fragment completed into a program, an expected compile error, an expected trap, a file of a multi-file project, or a block that is shown and not compiled, with its reason. The header of `tools/readme-check.sh` lists the marks.

The programs of the README's [Testing](README.md#testing) are also exercised by `tests/cases/test_testing_docs.av`.

## The HTTP parsing on buffers

The HTTP server and clients read their bytes through functions that take a buffer and need no socket (`runtime/avant_http.c`: `http_head_parse`, `http_head_keep_alive` and `http_head_upgrade` for a request, `ws_frame_next`, `ws_close_payload` and `ws_client_frame_next` for WebSocket frames, `fetch_complete` and `resp_body_frame` for a response). `tests/fuzz/http/seam.c` includes that file and wraps them, so every instrument below reads bytes exactly as the server does. `sh tools/http-seam.sh` builds them, with AddressSanitizer and UndefinedBehaviorSanitizer on the parsing, into a scratch directory outside the checkout (it needs `runtime/build/`):

| Command | What it gives |
| --- | --- |
| `sh tools/http-seam.sh check OUT` | the suite's form (`tests/cases/test_http_seam.av`, about 9 s): the hand-written requests of `tests/fuzz/http/requests.txt` read by Avant and by llhttp, each verdict and each agreement or reading of a disagreement as the file states it, and the checked-in corpora of the four fuzz targets replayed with their properties |
| `sh tools/http-seam.sh diff OUT N [SEED]` | the differential: the cases as a table, then N generated requests (smuggling shapes: repeated and malformed `Content-Length` and `Transfer-Encoding`, folded lines, bare LF, odd versions and targets, pipelining), each disagreement reduced to its fewest parts and the shapes counted. About 1 s per 100,000 requests |
| `sh tools/http-seam.sh fuzz OUT TARGET SECONDS [CORPUS]` | one target under libFuzzer on one CPU: `request` (a head and its body's length, and the same verdict from any prefix that is not partial), `stream` (a connection's requests in one read or two), `ws` (the server's and the client's frames: limits, UTF-8, a cut frame), `response` (the client's end of a response at once or in two reads, and the body it takes). A crash or a failed property lands in `OUT/artifacts-TARGET/` |

llhttp (Node's HTTP/1 parser, sharing no code with picohttpparser) is vendored under `tests/third_party/llhttp` at the release its `PIN` names, with its licence; the tool alone compiles it, it is never linked into the runtime and never packaged. A change to how the server reads a request updates `requests.txt` with the new verdict, and a new disagreement with its reading by RFC 9112: `avant-wrong`, `llhttp-lenient`, `llhttp-strict` or `choice`.
