#!/bin/sh
# plant.sh — planted defects: does a check catch a barrier, a root or a
# card mark that a real edit could lose?
#
#   sh tools/plant.sh list [KIND...]          every plant site, one a line:
#                                             ID KIND FILE:LINE FUNCTION :: the line
#   sh tools/plant.sh prepare                 the base, once (below)
#   sh tools/plant.sh build ID                one plant's tree, built
#   sh tools/plant.sh run ID OUT [DETECTORS]  the plant built and checked
#   sh tools/plant.sh campaign OUT [KIND...]  every plant of the kinds, and the totals
#   sh tools/plant.sh totals OUT              the totals of OUT/results.tsv again
#   sh tools/plant.sh reread OUT/ID...        a plant's passes over test files
#                                             read again by the cut's rule
#                                             below, its files only read
#
# A plant is one edit of one line of the runtime or the compiler, made in a
# copy (the checkout is never touched): a barrier call removed, a root
# registered for a dummy, a card mark dropped. Every plant is a defect, so a
# plant no detector catches (it survives) is a hole in the checks.
#
# The kinds, and where the sites come from (tools/plant.py finds them; C is
# read by lines as clang-format writes it, comments and literals masked):
#   barrier    each call of avant_barrier, avant_barrier_slot,
#              avant_barrier_slot_young, avant_barrier_at and of the units'
#              own barrier helpers (a function with "barrier" in its name:
#              arr_barrier_slots, xkey_barrier) in the units outside the
#              collector (runtime/avant_*.c but avant_gc_*.c and the
#              compiler's avant_llvm.c); the plant makes the call (void)0.
#   overwrite  each avant_gc_overwrite call there; moved: each
#              avant_gc_moved call; both made (void)0.
#   card       a hand-written table in tools/plant.py: the collector's card
#              marks, its remembered-set insertions and the barrier's own
#              slow-path decisions (avant_gc_remset.c, the young trace's
#              carded scans in avant_gc_sticky.c), each with what it
#              protects. An entry names its line by its function and a
#              pattern of tokens, so an edit that renames a variable, reads
#              the header's flags another way (h->flags, a local copy,
#              avant_hdr_flags(h)) or wraps the line leaves it valid; an
#              entry whose pattern matches nothing or more than one place
#              in its function stops the tool (the table is stale or
#              ambiguous), and tests/cases/test_heap_matrix.av lists the
#              sites, so a source change that stales an entry fails the
#              suite where it is made.
#   root       each AVANT_GC_ROOT(I, &x) there, registered for a dummy
#              instead (slot I exists, x is not rooted); each
#              avant_gc_add_root, given the dummy's address; each
#              avant_gc_task_root_add, whose node then holds the object
#              without being linked into the collector's list.
#   scope      each AVANT_GC_SCOPE(N): its declarations stay, so the
#              function compiles, but the frame is never linked into the
#              thread's chain, so none of its handles is seen.
#   emitter    the barriers the compiler writes: a table of
#              compiler/llvm/emit_gc.av's forms (the holder and slot calls,
#              the inline test, the unknown-holder call, the birth barrier
#              of a slow-path allocation, the inline push's barrier and
#              test) and of compiler/mir/fresh.av's barrier before an
#              initialize, and each barrier statement compiler/mir/'s
#              lowering inserts (b.barrier, b.barrier_at), removed.
#   atomic     a table, as card's: the accesses a mutator makes to a word
#              another thread may change meanwhile (a header's flag bits,
#              the committed size, a block's start word; the runtime's in
#              the barriers, the pins and the allocation, the compiler's in
#              its inline barrier, push, pop, allocation and safepoint
#              poll), each made a plain access. On one thread it changes
#              nothing, so the kind's detector is tsan (below).
# An ID is KIND.UNIT.FUNCTION.N (N: the site's place among the function's
# sites of that kind) or KIND.NAME for a table entry: it stays the same
# while the function keeps its sites, whatever lines move; the list's last
# field is the site's line, so a call added before another in the same
# function (which renumbers N) shows as a changed line for that ID.
#
# prepare builds PLANT_DIR (default $SCRATCH/plant; with neither set the
# tool stops rather than use /tmp):
#   trace/   one run of runtime/build.sh in a copy, with the C compiler, ld,
#            objcopy, mv and rm wrapped so that every command it runs is
#            logged and every file it removes from build/ is kept; its
#            objects must be the checkout's runtime/build ones, byte for byte
#   base/    the checkout's runtime/ with its build/, lib/, tests/, examples/, tools/ and
#            avant.toml: AVANT_ROOT of an unplanted program, the directory
#            the collector's test files run from
#   cache/   what the build removes after merging it (the collector's 14
#            .unit.o, avant_stack's and avant_cov's parts, the vendored
#            libraries' objects, the hot-section merge's script)
#   build.json  the logged commands, with the base objects' sha256
#   basec/   the unplanted compiler, built as an emitter plant's compiler
#            is (bin/avant-b compiles compiler/main.av --debug, as
#            tools/letters.sh builds C'), and its sha256
# It then rebuilds every unit unplanted and requires the base's bytes: the
# rebuild is exact, so a plant that changes no byte of any object is a noop.
#
# build ID makes PLANT_DIR/p/ID/ (runtime/ and lib/ hard links of the base;
# tests/, examples/, tools/ and avant.toml links to the base's, since AVANT_ROOT is also
# the test files' root for their fixtures and goldens),
# writes the planted source file (a new file, never through a link) and
# replays only the logged commands that read what the plant changed: the
# unit's compile, then the merges, objcopy steps and section renames that
# runtime/build.sh made of that object (a collector unit: the ld -r of the
# 14 units, objcopy --keep-global-symbols=runtime/avant_rt.exports, the hot
# functions' renames, the text merge; avant_stack.c into avant_cov.o,
# avant_http.c with picohttpparser, avant_zlib.c with zlib, avant_re.c with
# PCRE2), then runtime/link-check.sh. The build's flags are runtime/build.sh's
# own, as logged, never a copy. It prints built (and the objects that
# changed), noop (no byte of any object changed: never run) or build-failed,
# and the wall time: about 1 to 5 s, against the 65 s of rebuilding the
# whole runtime. An emitter plant builds its compiler instead (half a minute
# or more), noop when it is the base compiler byte for byte. PLANT_NOOP=1
# builds a site's tree with no edit, which must come out noop.
#
# run ID OUT [DETECTORS] builds the plant when PLANT_DIR/p/ID has no status
# yet (PLANT_REBUILD=1 always) and runs the detectors (a comma list, default
# PLANT_DETECTORS or quick-matrix,own-tests,gen) that OUT/ID has no verdict of yet,
# in order, stopping at the first that fails (the kill) unless PLANT_ALL=1:
# so one run may hold every detector, or a caller may give one at a time
# and the verdicts add up. Programs are compiled by the checkout's C'
# (bin/avant-c-llvm; an emitter plant's own compiler for that kind) with
# AVANT_ROOT at the plant's tree, so they link the planted runtime. Each
# detector's log goes to OUT/ID/ and its verdict to OUT/ID/verdicts.tsv
# (detector, green, red or timeout, wall and CPU seconds, what failed). When
# the plant is killed, or every detector of the full list has a verdict, one
# line goes to OUT/results.tsv: ID KIND FILE:LINE killed-by=DETECTOR,
# survived or timed-out=DETECTORS (no verdict: run it again) (or noop,
# build-failed: such a plant is never run, so it cannot count as a kill), the seconds, each detector's verdict; and the plant's tree is
# removed (PLANT_KEEP=1 keeps it). ID base runs the detectors on the
# unplanted base, where each must be green. The detectors:
#   quick-matrix  sh tools/heap-matrix.sh run OUT/ID/quick-matrix --modes
#              verify,stress with --only for the cells whose holder is not
#              young (*__old__young, *__large__young, *__pinned__young,
#              *__tenured__young), *__survivor__old, *__mature* (rounds run
#              while the thread allocates mature), calls_*, xcalls_*, handles_*, tasks_*, bufx_*, big_*, huge_* (runtime calls on
#              just-made young arguments), views_* and *method* (a struct
#              method's store into its receiver): the verifier finds a
#              lost barrier nearly free, the stress mode a lost root or scope
#              (a root or scope plant runs the stress mode alone).
#              Skipped for a unit no matrix program reaches (avant_http.c,
#              avant_json.c, avant_os.c).
#   mature-matrix  only the *__mature* cells, verify then stress (skipped as
#              quick-matrix is).
#   matrix     the whole matrix, --modes PLANT_MATRIX_MODES (default all).
#              Both run with AVANT_ROOT, AVANT_COMPILER, HEAP_MATRIX_JOBS=J
#              and HEAP_MATRIX_FIRST=1 (the first red run ends it) unless
#              PLANT_ALL=1; skipped, and said so, in a tree without the tool.
#   matrix-cf  the whole matrix compiled with AVANT_LLVM_CALL_FORMS=1 (the
#              barrier and the push as runtime calls instead of the
#              emitter's inline copies, so the runtime's own fast paths run),
#              --modes PLANT_MATRIX_CF_MODES (default stress,verify,plain).
#   gc-MODE    the collector's test files (PLANT_GC_FILES, default every
#              tests/cases/test_gc*.av, test_heap, test_heap_waits, test_safepoints,
#              test_hash_keyed and test_tasks) run from base/ under one
#              mode, each file by its own `COMPILER test --jobs 1
#              --file-limit CUT FILE`, J at a time, with its own cut:
#              gc-verify (AVANT_GC_VERIFY=1), gc-stress (AVANT_GC_STRESS=1),
#              gc-plain, gc-young (AVANT_YOUNG_MB=1), gc-nursery
#              (AVANT_NURSERY=0); a failing file kills. gc-files is the
#              modes of PLANT_MODES (default verify,stress,plain,young,nursery)
#              in that order. Each file's row goes to
#              OUT/ID/gc-files-each.tsv: the mode, the file, its outcome,
#              its wall and CPU seconds, its cut and the cut's rule.
#              A file's cut: a planted defect can make a program spin, so
#              a plant's files are cut far below the suite's limit, by CPU
#              time; but a file slow by the machine's load alone meets a
#              fixed cut too (the collector's slowest files under the
#              stress mode used more than 300 CPU seconds at a load of 100
#              to 125), and a stop the load made says nothing of the plant.
#              So the cut is the base's own: PLANT_CUT_TIMES (3) times the
#              CPU seconds the unplanted base's run of the same file in the
#              same mode used in this campaign (OUT/base, which `campaign`
#              runs first for each gc-MODE of its list, at the suite's own
#              limit), never below PLANT_CUT_FLOOR (60 s); a file stopped
#              for its CPU at that cut used three times the base's and is a
#              kill (`spun`). Why three: CPU time moves with the load far
#              less than wall time, the base is measured on the same
#              machine in the same campaign, and a spinning program passes
#              any multiple, so a wide margin costs a spin only minutes;
#              the floor keeps a file of seconds from being cut by its
#              compile's swing. With no such measure (no base in OUT,
#              the base's file failed or was stopped itself: a cut on
#              both) the cut is
#              PLANT_FILE_LIMIT (default 300 s; 0: the suite's limit), and
#              where the multiple is past the suite's limit the cut is that
#              limit; a stop by either is no verdict (`cut`). A stop by
#              the harness's stall rule (no CPU used and no process started
#              or ended for 300 s, or the cut if less: `stall`), by the
#              clock (four times the cut: `wall`) or by the tool's own
#              bound on the file's run (`bound`) is no verdict at any cut:
#              a file that waits did not spin, and the clock is the load's
#              (so a plant that only deadlocks a file reads no verdict
#              there, never survived).
#              A failed check is a kill. A pass with a kill is red; with
#              none but a file with no verdict it is no verdict (`timeout`
#              in verdicts.tsv), run again by the next run of the plant,
#              never a kill; own-tests the same (its rows in
#              own-files-each.tsv, its cuts from the base's rows of the
#              same file and mode in either file: a base run with
#              PLANT_BASE_UNIT measures them).
#   gen        sh tools/gen-diff.sh 100 5000 OUT/ID/gen (PLANT_GEN_N,
#              PLANT_GEN_SEED) with GEN_COMPILER, GEN_REDUCE=0 and GEN_JOBS;
#              a disagreement kills; with PLANT_GEN_KINDS (a comma list of kinds) it
#              runs only for those kinds' plants and is skipped for others
#   tsan       ThreadSanitizer: tools/san-suite.sh's thread mode, its
#              build and suite steps (the threaded files), with the plant's
#              runtime instrumented, built in a copy of the plant's runtime
#              sources; a plant of the compiler's code runs with the
#              programs' code instrumented too (SAN_SUITE_CODE=1); red when
#              a program misbehaves or a report is left. For the atomic
#              kind only (PLANT_TSAN_KINDS to choose), skipped for others.
#   own-tests  the suite's files of the planted site's own unit (a table in
#              tools/plant.py: avant_http.c the HTTP files, avant_hash.c the
#              hash files, ...; a collector unit or an emitter plant
#              test_gc, test_safepoints, test_closures) under
#              AVANT_GC_STRESS=1, then AVANT_GC_VERIFY=1, then plain
#              (PLANT_OWN_MODES), each file cut as gc-MODE's are; the first
#              red pass kills. With the default
#              list it is the second check of every plant; alone it confirms a
#              survivor (run ID OUT own-tests; on the base, ID base with
#              PLANT_BASE_UNIT=runtime/avant_x.c). A plant only it kills is a
#              gap in the collector's detectors, not a hole in the checks.
# J is PLANT_JOBS, else the CPUs the runner granted (LEDGER_CPUS), else 2.
# The test harness runs a file's own programs beside it, so a detector
# uses about twice J's CPUs.
#
# campaign OUT [KIND...] first runs the base's pass of each gc-MODE in its
# list that OUT/base has no verdict of (each a runner call: the cuts'
# measures), then every site of the kinds (default all) that
# OUT/results.tsv has no line for yet (so a stopped campaign resumes),
# PLANT_PAR plants at a time (default 2); PLANT_IDS (a space list) keeps only
# those sites, in its order; after PLANT_DEADLINE (HH:MM) no plant starts. Each plant's build and each of its
# detectors is its own command, PLANT_RUNNER's words (in them {id} becomes
# the plant's ID and {step} the build or the detector) before
# `python3 -I tools/plant.py build ID` or `... run ID OUT DETECTOR`: each
# step runs under the runner's lock for minutes, and the driver holds none;
# PLANT_ONE_STEP=1 makes a plant's build and its quick detectors one call
# (the detectors of the list up to the first one not in PLANT_QUICK, default
# tsan,quick-matrix,mature-matrix,own-tests: a few minutes), and PLANT_BATCH=N
# then N plants one call (python3 -I tools/plant.py runmany OUT --dets LIST
# ID...): one wait for the runner's lock for minutes of work; every later
# detector of a plant that survived them (the whole matrix, its call forms,
# one mode's pass over the collector's files, the differential: each up to
# about ten minutes) is a call of its own, so no call holds the lock for a
# survivor's whole second tier (20 to 30 minutes, which kept a whole-machine
# request waiting as long).
# Then it prints the totals: plants, noop, build-failed, killed (by which
# detector first), survived and those with no verdict (a detector timed out).
#
# Cost (the server, shared with other work, J=2): prepare 90 s once; a
# runtime plant's build 0.4 to 11 s (median 1.1 s), an emitter plant's
# compiler 26 s. On the base: quick-matrix 70 s, the whole matrix in three
# modes about 100 s, own-tests 4 to 200 s by unit (the HTTP files, one job),
# gc-verify 161 s, gc-stress 378 s, gc-plain 126 s, gc-young 109 s,
# gc-nursery 35 s, gen 169 s. A plant killed by quick-matrix,
# own-tests or gen took a median 28 s, a survivor 62 s. A planted defect
# can make a program spin: a file's cut (above) and the matrix's 900 s
# limit stop it; the matrix's stop counts as a kill, a file's only at the
# base's multiple. Every run's output is capped at
# 20 MB a log. Stdin is /dev/null for every command the tool starts.
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
exec python3 -I "$here/plant.py" "$@"
